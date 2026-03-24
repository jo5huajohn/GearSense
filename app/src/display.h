#ifndef GEARSENSE_DISPLAY_H
#define GEARSENSE_DISPLAY_H

#include <lvgl.h>

int display_init(lv_obj_t **bg_screen, lv_obj_t **label, lv_timer_t **timer);

void display_rpm_ui(lv_obj_t *bg_screen, lv_obj_t *label, lv_timer_t *timer, uint16_t data);

void display_shift_ui(lv_obj_t *bg_screen, lv_obj_t *label, lv_timer_t *timer);

#endif
