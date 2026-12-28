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

static lv_obj_t *create_resource_bar(lv_obj_t *parent, int32_t y_offset) {

    lv_obj_t *bar = lv_bar_create(parent);

    if (bar == NULL)
        return NULL;
    lv_obj_set_size(bar, 240, 12);
    lv_bar_set_range(bar, 0, 10000);
    lv_bar_set_value(bar, 0, LV_ANIM_OFF);
    lv_obj_align(bar, LV_ALIGN_TOP_MID, 0, y_offset);

    return bar;
}

static ResourceWidget create_resource_widget(lv_obj_t *parent, const char *name, int32_t y_offset) {

    ResourceWidget widget = {0};

    widget.bar = create_resource_bar(parent, y_offset);
    if (widget.bar == NULL)
        return widget;
    widget.name_label = lv_label_create(parent);
    if (widget.name_label != NULL) {
        lv_label_set_text(widget.name_label, name);
        lv_obj_align_to(widget.name_label, widget.bar, LV_ALIGN_OUT_TOP_LEFT, 0, -4);
    }
    widget.value_label = lv_label_create(parent);
    if (widget.value_label != NULL) {
        lv_label_set_text(widget.value_label, "0.00%");
        lv_obj_align_to(widget.value_label, widget.bar, LV_ALIGN_OUT_TOP_RIGHT, 0, -4);
    }
    return widget;
}

static bool resource_widget_is_valid(const ResourceWidget *widget) {

    if (widget == NULL || widget->bar == NULL || widget->name_label == NULL || widget->value_label == NULL)
        return false;

    return true;
}

static void update_resource_widget(const ResourceWidget *widget, double utilization) {

    if (!resource_widget_is_valid(widget))
        return;

    int32_t scaled_utilization = (int32_t)(utilization * 100.0);

    char buffer[16];

    snprintf(buffer, sizeof(buffer), "%.2f%%", utilization);

    if (bsp_display_lock(0)) {
        lv_bar_set_value(widget->bar, scaled_utilization, LV_ANIM_OFF);
        lv_label_set_text(widget->value_label, buffer);
        lv_obj_align_to(widget->value_label, widget->bar, LV_ALIGN_OUT_TOP_RIGHT, 0, -4);
        bsp_display_unlock();
    }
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

        display.internal = create_resource_widget(screen, "Internal Heap", 60);
        display.psram = create_resource_widget(screen, "PSRAM", 120);
        display.stack = create_resource_widget(screen, "Stack Peak", 180);

        // Release exclusive access to LVGL.
        bsp_display_unlock();

        if (!resource_widget_is_valid(&display.internal) || (!resource_widget_is_valid(&display.psram) || (!resource_widget_is_valid(&display.stack)))) {
            printf("Resource widget initialization failed.\n");
            return;
        }
    }

    while (1) {

        SystemResourceStats stats = collect_resource_stats();

        double internal_used = calculate_heap_utilization(&stats.memory.internal);
        double psram_used = calculate_heap_utilization(&stats.memory.psram);
        double stack_used = calculate_stack_utilization(&stats.stack);

        update_resource_widget(&display.internal, internal_used);
        update_resource_widget(&display.psram, psram_used);
        update_resource_widget(&display.stack, stack_used);

        printf("Internal: %.2f%% | PSRAM: %.2f%% | Stack: %.2f%%\n", internal_used, psram_used, stack_used);

        // Block the current task for one second.
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}