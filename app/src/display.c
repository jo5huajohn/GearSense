#include <zephyr/logging/log.h>
LOG_MODULE_REGISTER(gs_display, CONFIG_LOG_DEFAULT_LEVEL);

#include <string.h>
#include <zephyr/drivers/display.h>

#include "display.h"

#define BLINK_INTERVAL_MS	500
#define HEX_COLOR_PURPLE	0xa000c8

static uint8_t s_current_state = 0;

static void blink_timer_cb(lv_timer_t *timer)
{
	static bool is_purple = true;
	is_purple = !is_purple;
	lv_obj_t *bg_screen = (lv_obj_t *)lv_timer_get_user_data(timer);

	if (is_purple) {
		lv_obj_set_style_bg_color(bg_screen, lv_color_hex(HEX_COLOR_PURPLE), 0);
	} else {
		lv_obj_set_style_bg_color(bg_screen, lv_color_black(), 0);
	}
}

int display_init(lv_obj_t **bg_screen, lv_obj_t **label, lv_timer_t **timer)
{
	const struct device *display = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));
	if (!device_is_ready(display)) {
		LOG_ERR("Display is not ready");
		return 0;
	}

	*bg_screen = lv_screen_active();
	lv_obj_set_style_bg_color(*bg_screen, lv_color_black(), LV_PART_MAIN);

	*label = lv_label_create(*bg_screen);
	lv_obj_set_style_text_color(*label, lv_color_white(), LV_PART_MAIN);
	lv_obj_set_style_text_font(*label, &lv_font_montserrat_48, LV_PART_MAIN | LV_STATE_DEFAULT);
	lv_obj_align(*label, LV_ALIGN_CENTER, 0, 0);

	*timer = lv_timer_create(blink_timer_cb, BLINK_INTERVAL_MS, *bg_screen);
	lv_timer_pause(*timer);

	int ret = display_blanking_off(display);
	if (ret < 0) {
		LOG_ERR("Failed to turn blanking off (%d).", ret);
	}

	return ret;
}

void display_rpm_ui(lv_obj_t *bg_screen, lv_obj_t *label, lv_timer_t *timer, uint16_t data)
{
	if (s_current_state != 0) {
		s_current_state = 0;

		lv_timer_pause(timer);

		lv_obj_set_style_bg_color(bg_screen, lv_color_black(), LV_PART_MAIN);
		lv_obj_set_style_text_font(label, &lv_font_montserrat_48, LV_PART_MAIN | LV_STATE_DEFAULT);
	}
	
	lv_label_set_text_fmt(label, "%d", data);
}

void display_shift_ui(lv_obj_t *bg_screen, lv_obj_t *label, lv_timer_t *timer)
{
	if (s_current_state != 1) {
		s_current_state = 1;
		
		lv_obj_set_style_bg_color(bg_screen, lv_color_hex(HEX_COLOR_PURPLE), LV_PART_MAIN);
		lv_label_set_text(label, "SHIFT!");
		lv_obj_set_style_text_font(label, &lv_font_montserrat_40, 0);
		lv_timer_reset(timer);
		lv_timer_resume(timer);
	}
}
