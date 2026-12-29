#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <inttypes.h>
#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "bsp/esp-bsp.h"
#include "lvgl.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "sdkconfig.h"


typedef struct HeapStats {
    size_t total, free, largest_free;
} HeapStats;

typedef struct SystemMemoryStats {
    HeapStats internal, psram;
} SystemMemoryStats;

typedef struct StackStats {
    size_t total, min_free, max_used;
} StackStats;

typedef struct UptimeStats {
    int64_t total_secs, hours, mins, secs;
} UptimeStats;

typedef struct SystemResourceStats {
    SystemMemoryStats memory;
    StackStats stack;
    UptimeStats uptime;
} SystemResourceStats;

typedef struct ResourceWidget {
    lv_obj_t *bar;
    lv_obj_t *name_label;
    lv_obj_t *value_label;
} ResourceWidget;

typedef struct ResourceDisplay {
    ResourceWidget internal;
    ResourceWidget psram;
    ResourceWidget stack;

    lv_obj_t *title_label;
    lv_obj_t *uptime_label;
} ResourceDisplay;

typedef struct ResourceWidgetValues {
    int32_t scaled_utilization;
    char text[16];
} ResourceWidgetValues;

typedef struct ResourceDisplayValues {
    ResourceWidgetValues internal;
    ResourceWidgetValues psram;
    ResourceWidgetValues stack;

    char uptime_text[32];
} ResourceDisplayValues;





static double calculate_heap_utilization(const HeapStats *stats) {

    if (stats->total == 0)
        return 0.0;

    double utilization = ((double)(stats->total - stats->free) / stats->total) * 100;

    return utilization;
}

static double calculate_stack_utilization(const StackStats *stats) {

    if (stats->total == 0)
        return 0.0;

    double utilization = ((double)(stats->max_used) / stats->total) * 100;

    return utilization;

}

static UptimeStats collect_uptime_stats(void) {

    UptimeStats stats;

    int64_t timer_value = esp_timer_get_time();

    stats.total_secs = timer_value / 1000000;
    stats.hours = stats.total_secs / 3600;
    stats.mins = (stats.total_secs / 60) % 60;
    stats.secs = stats.total_secs % 60;

    return stats;

}

static StackStats collect_main_stack_stats(void) {

    StackStats stats;
    
    size_t total = CONFIG_ESP_MAIN_TASK_STACK_SIZE;
    size_t min_free = uxTaskGetStackHighWaterMark(NULL);
    size_t max_used = total - min_free;

    stats.total = total;
    stats.min_free = min_free;
    stats.max_used = max_used;

    return stats;

}

static HeapStats collect_heap_stats(uint32_t caps) {

    HeapStats stats;
    stats.total = heap_caps_get_total_size(caps);
    stats.free = heap_caps_get_free_size(caps);
    stats.largest_free = heap_caps_get_largest_free_block(caps);

    return stats;

}

static SystemMemoryStats collect_memory_stats(void) {

    HeapStats heap_stats = collect_heap_stats(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    HeapStats psram_stats = collect_heap_stats(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);

    SystemMemoryStats system_stats;
    system_stats.internal = heap_stats;
    system_stats.psram = psram_stats;

    return system_stats;

}

static SystemResourceStats collect_resource_stats(void) {

    SystemResourceStats stats;

    stats.memory = collect_memory_stats();
    stats.stack = collect_main_stack_stats();
    stats.uptime = collect_uptime_stats();

    return stats;
}

static lv_obj_t *create_resource_bar(lv_obj_t *parent, int32_t y_offset, lv_color_t color) {

    lv_obj_t *bar = lv_bar_create(parent);

    if (bar == NULL)
        return NULL;
    lv_obj_set_size(bar, 240, 12);
    lv_bar_set_range(bar, 0, 10000);
    lv_bar_set_value(bar, 0, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(bar, color, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x444444), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_align(bar, LV_ALIGN_TOP_MID, 0, y_offset);

    return bar;
}

static ResourceWidget create_resource_widget(lv_obj_t *parent, const char *name, int32_t y_offset, lv_color_t color) {

    ResourceWidget widget = {0};

    widget.bar = create_resource_bar(parent, y_offset, color);
    if (widget.bar == NULL)
        return widget;
    widget.name_label = lv_label_create(parent);
    if (widget.name_label != NULL) {
        lv_label_set_text(widget.name_label, name);
        lv_obj_set_style_text_color(widget.name_label, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
        lv_obj_align_to(widget.name_label, widget.bar, LV_ALIGN_OUT_TOP_LEFT, 0, -4);
    }
    widget.value_label = lv_label_create(parent);
    if (widget.value_label != NULL) {
        lv_label_set_text(widget.value_label, "0.00%");
        lv_obj_set_style_text_color(widget.value_label, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
        lv_obj_align_to(widget.value_label, widget.bar, LV_ALIGN_OUT_TOP_RIGHT, 0, -4);
    }
    return widget;
}

static bool resource_widget_is_valid(const ResourceWidget *widget) {

    if (widget == NULL || widget->bar == NULL || widget->name_label == NULL || widget->value_label == NULL)
        return false;

    return true;
}

static bool resource_display_is_valid(const ResourceDisplay *display) {

    return display != NULL &&
           resource_widget_is_valid(&display->internal) &&
           resource_widget_is_valid(&display->psram) &&
           resource_widget_is_valid(&display->stack) &&
           display->title_label != NULL && display->uptime_label != NULL;
}
// Precondition: Caller must hold the display mutex.
static void update_resource_widget(const ResourceWidget *widget, const ResourceWidgetValues *values) {

    if (!resource_widget_is_valid(widget) || values == NULL)
        return;
    
    lv_bar_set_value(widget->bar, values->scaled_utilization, LV_ANIM_OFF);
    lv_label_set_text(widget->value_label, values->text);
    lv_obj_align_to(widget->value_label, widget->bar, LV_ALIGN_OUT_TOP_RIGHT, 0, -4);  
}

static lv_obj_t *create_display_label(
    lv_obj_t *parent, const char *text, lv_align_t alignment, int32_t x_offset, int32_t y_offset
) {

    lv_obj_t *label = lv_label_create(parent);
    if (label != NULL) {
        lv_label_set_text(label, text);
        lv_obj_set_style_text_color(label, lv_color_hex(0xE0E0E0), LV_PART_MAIN);
        lv_obj_align(label, alignment, x_offset, y_offset);
    }
    return label;
}
// Precondition: Caller must hold the display mutex.
static void update_uptime_label(lv_obj_t *label, const char *text) {

    if (label == NULL || text == NULL)
        return;
    
    lv_label_set_text(label, text);
    lv_obj_align(label, LV_ALIGN_BOTTOM_MID, 0, -12);
}

static ResourceWidgetValues prepare_resource_widget_values(double utilization) {

    ResourceWidgetValues values = {0};

    values.scaled_utilization = (int32_t)(utilization * 100.0);

    snprintf(values.text, sizeof(values.text), "%.2f%%", utilization);

    return values;
}

static ResourceDisplayValues prepare_resource_display_values(const SystemResourceStats *stats) {

    ResourceDisplayValues values = {0};

    double internal_used = calculate_heap_utilization(&stats->memory.internal);
    double psram_used = calculate_heap_utilization(&stats->memory.psram);
    double stack_used = calculate_stack_utilization(&stats->stack);

    values.internal = prepare_resource_widget_values(internal_used);
    values.psram = prepare_resource_widget_values(psram_used);
    values.stack = prepare_resource_widget_values(stack_used);

    snprintf(
        values.uptime_text, sizeof(values.uptime_text),
        "Uptime: %02" PRId64 ":%02" PRId64 ":%02" PRId64,
        stats->uptime.hours, stats->uptime.mins, stats->uptime.secs);

    return values;
}

static void update_resource_display(const ResourceDisplay *display, const SystemResourceStats *stats) {

    if (stats == NULL || !resource_display_is_valid(display))
        return;

    ResourceDisplayValues values = prepare_resource_display_values(stats);

    if (bsp_display_lock(0)) {
        update_resource_widget(&display->internal, &values.internal);
        update_resource_widget(&display->psram, &values.psram);
        update_resource_widget(&display->stack, &values.stack);
        update_uptime_label(display->uptime_label, values.uptime_text);
        bsp_display_unlock();
    }
}

static void button_event_handler(lv_event_t *event) {

    static uint32_t counter = 0;
    printf("Button pressed: %" PRIu32 "\n", ++counter);
}

static lv_obj_t *create_test_button(lv_obj_t *parent) {

    lv_obj_t *button = lv_button_create(parent);
    if (button == NULL)
        return NULL;

    lv_obj_set_size(button, 100, 30);
    lv_obj_align(button, LV_ALIGN_TOP_MID, 0, 170);
    lv_obj_t *label = lv_label_create(button);
    lv_label_set_text(label, "Press Me");
    lv_obj_center(label);
    lv_obj_add_event_cb(button, button_event_handler, LV_EVENT_CLICKED, NULL);

    return button;
}

void app_main(void) {

    // Initialize the LCD, touchscreen, and LVGL.
    if (bsp_display_start() == NULL) {
        printf("Display initialization failed.\n");
        return;
    }

    // Enabled the LCD backlight.
    bsp_display_backlight_on();

    ResourceDisplay display = {0};

    if (bsp_display_lock(0)) {

        lv_obj_t *screen = lv_screen_active();

        lv_obj_set_style_bg_color(screen, lv_color_hex(0x121212), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, LV_PART_MAIN);

        create_test_button(screen);

        display.internal = create_resource_widget(screen, "Internal Heap", 50, lv_color_hex(0xE4007B));
        display.psram = create_resource_widget(screen, "PSRAM", 95, lv_color_hex(0x4CAF50));
        display.stack = create_resource_widget(screen, "Stack Peak", 140, lv_color_hex(0xE43200));

        display.title_label = create_display_label(screen, "SYSTEM RESOURCE MONITOR", LV_ALIGN_TOP_MID, 0, 8);
        display.uptime_label = create_display_label(screen, "Uptime: 00:00:00", LV_ALIGN_BOTTOM_MID, 0, -12);

        // Release exclusive access to LVGL.
        bsp_display_unlock();

    }

    if (!resource_display_is_valid(&display)) {
        printf("Resource display initialization failed.\n");
        return;
    }
    
    printf("Main task: %s\n", pcTaskGetName(NULL));

    while (1) {

        SystemResourceStats stats = collect_resource_stats();

        update_resource_display(&display, &stats);

        // Block the current task for one second.
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}