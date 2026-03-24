#include <zephyr/logging/log.h>
LOG_MODULE_REGISTER(gearsense, CONFIG_LOG_DEFAULT_LEVEL);

#include <lvgl.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>

#include "display.h"

#define PAST_RPM_INIT	255

static struct bt_uuid_16 g_discover_uuid = BT_UUID_INIT_16(0);

static struct bt_gatt_discover_params g_discover_params;
static struct bt_gatt_subscribe_params g_subscribe_params;

static const struct bt_le_conn_param g_magene_conn_params = BT_LE_CONN_PARAM_INIT(36, 36, 0, 42);

static bool g_first_reading = true;
static atomic_t g_data;

static bool eir_found(struct bt_data *data, void *user_data);

static void parse_csc_measurement(const uint8_t *data, uint16_t len)
{
	static uint16_t last_crank_revs;
	static uint16_t last_crank_time;

	if (len < 1) {
		return;
	}

	uint8_t flags = data[0];
	bool has_wheel = flags & BIT(0);
	bool has_crank = flags & BIT(1);

	if (!has_crank) {
		LOG_WRN("No crank data in packet (flags = 0x%02X).", flags);
		return;
	}

	uint8_t offset = 1U + (has_wheel ? 6U : 0U);
	if (len < (uint16_t)(offset + 4U)) {
		LOG_WRN("Packet too short for crank data.");
		return;
	}

	uint16_t crank_revs = sys_get_le16(&data[offset]);
	uint16_t crank_time = sys_get_le16(&data[offset + 2U]);

	if (!g_first_reading) {
		uint16_t delta_revs = crank_revs - last_crank_revs;
		uint16_t delta_time = crank_time - last_crank_time;

		double rpm = 0;
		if (delta_time > 0U && delta_revs > 0U) {
			rpm = ((double)delta_revs / ((double)delta_time / 1024.0)) * 60.0;
			LOG_INF("Cadence: %.1f RPM.", rpm);
		} else if (delta_revs == 0U) {
			LOG_INF("Cadence: 0 RPM.");
			if (rpm != 0) {
				rpm = 0;
			}
		}

		atomic_set(&g_data, (atomic_val_t)rpm);
	}

	last_crank_revs = crank_revs;
	last_crank_time = crank_time;
	g_first_reading = false;
}

static uint8_t notify_func(struct bt_conn *conn, struct bt_gatt_subscribe_params *params,
						   const void *data, uint16_t len)
{
	if (!data) {
		LOG_INF("Unsubscribed");
		params->value_handle = 0U;
		return BT_GATT_ITER_STOP;
	}

	parse_csc_measurement((const uint8_t *)data, len);
	return BT_GATT_ITER_CONTINUE;
}

static uint8_t discover_func(struct bt_conn *conn, const struct bt_gatt_attr *attr,
							 struct bt_gatt_discover_params *params)
{
	int ret;

	if (!attr) {
		LOG_INF("Discovery complete.");
		memset(params, 0, sizeof(*params));
		return BT_GATT_ITER_STOP;
	}

	LOG_DBG("[ATTRIBUTE] handle %u type %u.", attr->handle, params->type);

	if (params->type == BT_GATT_DISCOVER_PRIMARY) {
		memcpy(&g_discover_uuid, BT_UUID_CSC_MEASUREMENT, sizeof(g_discover_uuid));
		g_discover_params.uuid = &g_discover_uuid.uuid;
		g_discover_params.start_handle = attr->handle + 1;
		g_discover_params.type = BT_GATT_DISCOVER_CHARACTERISTIC;

		ret = bt_gatt_discover(conn, &g_discover_params);
		if (ret) {
			LOG_ERR("Discover characteristic failed (%d).", ret);
		}

	} else if (params->type == BT_GATT_DISCOVER_CHARACTERISTIC) {
		g_subscribe_params.value_handle = attr->handle + 1;

		memcpy(&g_discover_uuid, BT_UUID_GATT_CCC, sizeof(g_discover_uuid));
		g_discover_params.uuid = &g_discover_uuid.uuid;
		g_discover_params.start_handle = attr->handle + 2;
		g_discover_params.type = BT_GATT_DISCOVER_DESCRIPTOR;

		ret = bt_gatt_discover(conn, &g_discover_params);
		if (ret) {
			LOG_ERR("Discover CCC failed (%d).", ret);
		}

	} else if (params->type == BT_GATT_DISCOVER_DESCRIPTOR) {
		g_subscribe_params.notify = notify_func;
		g_subscribe_params.value = BT_GATT_CCC_NOTIFY;
		g_subscribe_params.ccc_handle = attr->handle;

		ret = bt_gatt_subscribe(conn, &g_subscribe_params);
		if (ret && ret != -EALREADY) {
		    LOG_ERR("Subscribe failed (%d).", ret);
		} else {
			LOG_INF("Subscribed — CCC=0x%04X val=0x%04X", g_subscribe_params.ccc_handle,
					g_subscribe_params.value_handle);
		}
	}

	return BT_GATT_ITER_STOP;
}

static void scan_cb(const bt_addr_le_t *addr, int8_t rssi, uint8_t type, struct net_buf_simple *ad)
{
	char dev[BT_ADDR_LE_STR_LEN];

	bt_addr_le_to_str(addr, dev, sizeof(dev));
	LOG_DBG("[DEVICE]: %s, AD evt type %u, AD data len %u, RSSI %i", dev, type,
			ad->len, rssi);

	if (type == BT_GAP_ADV_TYPE_ADV_IND ||
		type == BT_GAP_ADV_TYPE_ADV_DIRECT_IND) {
		bt_data_parse(ad, eir_found, (void *)addr);
	}
}

static void connected(struct bt_conn *conn, uint8_t conn_err)
{
	char addr[BT_ADDR_LE_STR_LEN];
	bt_addr_le_to_str(bt_conn_get_dst(conn), addr, sizeof(addr));

	if (conn_err) {
		LOG_ERR("Failed to connect to %s (%u).", addr, conn_err);
		bt_le_scan_start(BT_LE_SCAN_PASSIVE, scan_cb);
		return;
	}

	LOG_INF("Connected to %s.", addr);

	memcpy(&g_discover_uuid, BT_UUID_CSC, sizeof(g_discover_uuid));
	g_discover_params.uuid = &g_discover_uuid.uuid;
	g_discover_params.func = discover_func;
	g_discover_params.start_handle = 0x0020;
	g_discover_params.end_handle = BT_ATT_LAST_ATTRIBUTE_HANDLE;
	g_discover_params.type = BT_GATT_DISCOVER_PRIMARY;
	int ret = bt_gatt_discover(conn, &g_discover_params);
	if (ret) {
		LOG_ERR("GATT discover failed (%d).", ret);
	}
}

static int scan_start(void)
{
	struct bt_le_scan_param scan_param = {
		.type = BT_LE_SCAN_TYPE_ACTIVE,
		.options = BT_LE_SCAN_OPT_NONE,
		.interval = BT_GAP_SCAN_FAST_INTERVAL,
		.window = BT_GAP_SCAN_FAST_WINDOW,
	};

	return bt_le_scan_start(&scan_param, scan_cb);
}

static void disconnected(struct bt_conn *conn, uint8_t reason)
{
	LOG_INF("Disconnected, due to 0x%02X), restarting scan...", reason);
	g_first_reading = true;
	scan_start();
}

BT_CONN_CB_DEFINE(conn_callbacks) = {
	.connected = connected,
	.disconnected = disconnected,
};

static bool eir_found(struct bt_data *data, void *user_data)
{
	bt_addr_le_t *addr = user_data;

	switch (data->type) {
	case BT_DATA_UUID16_SOME:
	case BT_DATA_UUID16_ALL:
		if (data->data_len % sizeof(uint16_t) != 0U) {
			LOG_ERR("AD malformed");
			return true;
		}

		for (uint8_t i = 0; i < data->data_len; i += sizeof(uint16_t)) {
			const struct bt_uuid *uuid;
			uint16_t u16;

			memcpy(&u16, &data->data[i], sizeof(u16));
			uuid = BT_UUID_DECLARE_16(sys_le16_to_cpu(u16));
			if (bt_uuid_cmp(uuid, BT_UUID_CSC)) {
				continue;
			}

			int ret = bt_le_scan_stop();
			if (ret) {
				LOG_ERR("Stop LE scan failed with error code %d.", ret);
				continue;
			}

			struct bt_conn *conn = NULL;
			ret = bt_conn_le_create(addr, BT_CONN_LE_CREATE_CONN, &g_magene_conn_params, &conn);
			if (ret) {
				LOG_ERR("Failed to create connection with error code %d.", ret);
				scan_start();
			} else {
				bt_conn_unref(conn);
			}

			return false;
		}
		break;
	default:
		break;
	}

	return true;
}

int main(void)
{
	int ret = bt_enable(NULL);
	if (ret) {
		LOG_ERR("BLE init failed (error %d). Exiting...", ret);
		return 0;
	}

	ret = scan_start();
	if (ret) {
		LOG_ERR("Scanning failed to start (error %d). Exiting...", ret);
		return 0; 
	}

	lv_obj_t *bg_screen;
	lv_obj_t *data_label;
	lv_timer_t *blink_timer;

	ret = display_init(&bg_screen, &data_label, &blink_timer);
	if (ret < 0) {
		LOG_ERR("Exiting...");
		return 0;
	}

	uint8_t past_rpm = PAST_RPM_INIT;
	while (true) {
		uint32_t sleep_ms = lv_timer_handler();

		uint8_t current_rpm = atomic_get(&g_data);
		if (current_rpm != past_rpm) {
			if (current_rpm < 75) {
				display_rpm_ui(bg_screen, data_label, blink_timer, current_rpm);
			} else {
				display_shift_ui(bg_screen, data_label, blink_timer);
			}

			past_rpm = current_rpm;
		}

		k_msleep(sleep_ms);
	}

	return 0;
}
