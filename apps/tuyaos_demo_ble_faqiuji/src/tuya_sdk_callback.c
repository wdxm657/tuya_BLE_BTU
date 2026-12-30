/**
 * @file tuya_sdk_callback.c
 * @brief This is tuya_sdk_callback file
 * @version 1.0
 * @date 2021-09-10
 *
 * @copyright Copyright 2021-2023 Tuya Inc. All Rights Reserved.
 *
 */


#include "string.h"

#include "board.h"

#include "tkl_wakeup.h"
#include "tkl_system.h"

#include "tal_log.h"
#include "tal_sleep.h"
#include "tal_sw_timer.h"
#include "tal_rtc.h"
#include "tal_watchdog.h"
#include "tal_gpio.h"
#include "tal_flash.h"
#include "tal_i2c.h"
#include "tal_bluetooth.h"
#include "tal_oled.h"
#include "tal_sdk_test.h"

#include "tuya_ble_api.h"
#include "tuya_ble_ota.h"
#include "tuya_ble_attach_ota.h"
#include "tuya_ble_main.h"
#include "tuya_sdk_callback.h"
#include "tuya_ble_protocol_callback.h"
#include "tuya_ble_mutli_tsf_protocol.h"
#if defined(TUYA_SDK_TEST) && (TUYA_SDK_TEST == 1)
#include "tuya_ble_bulkdata_demo.h"
#endif
#include "app_config.h"
#include "app_dp_parser.h"
#include "faqiuji_mcu_protocol.h"
#include "faqiuji_audio.h"

/***********************************************************************
 ********************* constant ( macro and enum ) *********************
 **********************************************************************/
#if defined(TUYA_SDK_TEST) && (TUYA_SDK_TEST == 1)
#define  TUYA_BLE_BULKDATA_BLOCK_SIZE 512
#endif
#define SHOUQUAN 0
#define BLE_LED_BLINK_MS 500U

/***********************************************************************
 ********************* struct ******************************************
 **********************************************************************/


/***********************************************************************
 ********************* variable ****************************************
 **********************************************************************/
UINT16_T tal_app_server_conn_handle = 0xFFFF;

typedef enum {
    BLE_LED_OFF = 0,
    BLE_LED_BLUE_BLINK,
    BLE_LED_GREEN_BLINK,
    BLE_LED_GREEN_SOLID,
} BLE_LED_MODE_E;

STATIC TIMER_ID s_ble_led_timer;
STATIC BLE_LED_MODE_E s_ble_led_mode;
STATIC BOOL_T s_ble_led_on;

/* DP定时上报（向APP周期性通知） */

/* 设备状态DP定时上报（向APP周期性通知 work_state） */
STATIC TIMER_ID s_work_state_report_timer_id = NULL;

TAL_UART_CFG_T tal_uart_cfg = {
    .rx_buffer_size = 256,
    .open_mode = O_BLOCK,
    {
        #if !SHOUQUAN
        .baudrate = 115200,
        #else
        .baudrate = 9600,
        #endif
        .parity = TUYA_UART_PARITY_TYPE_NONE,
        .databits = TUYA_UART_DATA_LEN_8BIT,
        .stopbits = TUYA_UART_STOP_LEN_1BIT,
        .flowctrl = TUYA_UART_FLOWCTRL_NONE,
    }
};

TAL_BLE_ADV_PARAMS_T tal_adv_param = {
    .adv_interval_min = TY_ADV_INTERVAL*8/5,
    .adv_interval_max = TY_ADV_INTERVAL*8/5,
    .adv_type = TAL_BLE_ADV_TYPE_CS_UNDIR,
};

#if defined(TUYA_SDK_TEST) && (TUYA_SDK_TEST == 1)
STATIC VOID_T tuya_pre_sleep_cb(VOID_T);
STATIC VOID_T tuya_post_wakeup_cb(VOID_T);
STATIC TUYA_SLEEP_CB_T tal_sleep_cb = {
    .pre_sleep_cb = tuya_pre_sleep_cb,
    .post_wakeup_cb = tuya_post_wakeup_cb,
};

STATIC TUYA_BLE_BULKDATA_EXTERNAL_PARAM_T tuya_ble_external_param = {
    .type = 1,
    .flag = NEED_PARSING_BY_APP,
};
STATIC TUYA_BLE_BULKDATA_CB_T tuya_ble_bulkdata_cb = {0};
#endif/***********************************************************************
 ********************* function ****************************************
 **********************************************************************/

/***********************************************************************
 ********************* static callback wrappers ************************
 **********************************************************************/

/***********************************************************************
 ********************* DP 定时上报 **************************************
 **********************************************************************/

STATIC VOID_T faqiuji_ble_led_write(VOID_T)
{
    tal_gpio_write(LED_BT_B, s_ble_led_on && s_ble_led_mode == BLE_LED_BLUE_BLINK
                          ? TUYA_GPIO_LEVEL_LOW : TUYA_GPIO_LEVEL_HIGH);
    tal_gpio_write(LED_BT_G, s_ble_led_on && (s_ble_led_mode == BLE_LED_GREEN_BLINK ||
                                         s_ble_led_mode == BLE_LED_GREEN_SOLID)
                          ? TUYA_GPIO_LEVEL_LOW : TUYA_GPIO_LEVEL_HIGH);
}

STATIC VOID_T faqiuji_ble_led_blink(TIMER_ID timer_id, VOID_T *arg)
{
    (VOID_T)timer_id;
    (VOID_T)arg;
    s_ble_led_on = !s_ble_led_on;
    faqiuji_ble_led_write();
}

STATIC VOID_T faqiuji_ble_led_update(VOID_T)
{
    BLE_LED_MODE_E mode;

    switch (tuya_ble_connect_status_get()) {
        case BONDING_CONN:
            mode = BLE_LED_GREEN_SOLID;
            break;
        case BONDING_UNCONN:
        case BONDING_UNAUTH_CONN:
            mode = BLE_LED_GREEN_BLINK;
            break;
        default:
            mode = BLE_LED_BLUE_BLINK;
            break;
    }

    if (mode == s_ble_led_mode) {
        return;
    }

    if (s_ble_led_timer != NULL &&
        (s_ble_led_mode == BLE_LED_BLUE_BLINK || s_ble_led_mode == BLE_LED_GREEN_BLINK)) {
        (VOID_T)tal_sw_timer_stop(s_ble_led_timer);
    }

    s_ble_led_on = FALSE;
    faqiuji_ble_led_write();
    s_ble_led_mode = mode;
    s_ble_led_on = TRUE;
    faqiuji_ble_led_write();

    if (s_ble_led_timer != NULL && mode != BLE_LED_GREEN_SOLID) {
        (VOID_T)tal_sw_timer_start(s_ble_led_timer, BLE_LED_BLINK_MS, TAL_TIMER_CYCLE);
    }
}

STATIC VOID_T tuya_ble_evt_callback(TAL_BLE_EVT_PARAMS_T *p_event)
{
    switch (p_event->type) {
        case TAL_BLE_STACK_INIT: {
            TAL_PR_INFO("TAL_BLE_STACK_INIT_SUCCESS");
        } break;

        case TAL_BLE_EVT_PERIPHERAL_CONNECT: {
            TAL_PR_INFO("connected");
            tal_app_server_conn_handle = p_event->ble_event.connect.peer.conn_handle;

            tuya_ble_connected_handler();

        } break;

        case TAL_BLE_EVT_CENTRAL_CONNECT_DISCOVERY: {
            TAL_PR_INFO("TAL_BLE_EVT_CENTRAL_CONNECT_DISCOVERY");
        } break;

        case TAL_BLE_EVT_DISCONNECT: {
            TAL_PR_INFO("disconnect: 0x%02x", p_event->ble_event.disconnect.reason);

            tuya_ble_disconnected_handler();

#if defined(TUYA_BLE_FEATURE_ATTACH_OTA_ENABLE) && (TUYA_BLE_FEATURE_ATTACH_OTA_ENABLE == 1)
            tuya_ble_attach_ota_disconn_handler();
#endif

#if defined(TUYA_BLE_FEATURE_OTA_ENABLE) && (TUYA_BLE_FEATURE_OTA_ENABLE == 1)
            if (tuya_ble_ota_disconn_handler() == 1) {
                tal_ble_advertising_start(&tal_adv_param);
            }
#else
            tal_ble_advertising_start(&tal_adv_param);
#endif
            tal_app_server_conn_handle = 0xFFFF;

        } break;

        case TAL_BLE_EVT_ADV_REPORT: {
#if defined(TUYA_BLE_FEATURE_PRODUCT_TEST_ENABLE) && (TUYA_BLE_FEATURE_PRODUCT_TEST_ENABLE == 1)
            extern VOID_T tuya_ble_prod_beacon_handler(VOID_T* buf);
            tuya_ble_prod_beacon_handler(&p_event->ble_event.adv_report);
#endif
//            TAL_PR_INFO("TAL_BLE_EVT_ADV_REPORT");
        } break;

        case TAL_BLE_EVT_CONN_PARAM_REQ: {
            TAL_PR_INFO("TAL_BLE_EVT_CONN_PARAM_REQ");
            // Accepting parameters requested by peer.
            TAL_BLE_PEER_INFO_T peer_info = {0};
            peer_info.conn_handle = p_event->ble_event.conn_param.conn_handle;
            tal_ble_conn_param_update(peer_info, &p_event->ble_event.conn_param.conn);
        } break;

        case TAL_BLE_EVT_CONN_PARAM_UPDATE: {
            TAL_PR_INFO("conn param update: min-%dms, max-%dms, latency-%d, timeout-%dms", \
                (UINT16_T)(p_event->ble_event.conn_param.conn.min_conn_interval*1.25),     \
                (UINT16_T)(p_event->ble_event.conn_param.conn.max_conn_interval*1.25),     \
                (UINT16_T)(p_event->ble_event.conn_param.conn.latency),              \
                (UINT16_T)(p_event->ble_event.conn_param.conn.conn_sup_timeout*10) );
        } break;

        case TAL_BLE_EVT_CONN_RSSI: {
            TAL_PR_INFO("TAL_BLE_EVT_CONN_RSSI");
        } break;

        case TAL_BLE_EVT_MTU_REQUEST: {
            TAL_PR_INFO("mtu is set to 0x%X(%d)", p_event->ble_event.exchange_mtu.mtu, p_event->ble_event.exchange_mtu.mtu);
        } break;

        case TAL_BLE_EVT_MTU_RSP: {
            TAL_PR_INFO("TAL_BLE_EVT_MTU_RSP");
        } break;

        case TAL_BLE_EVT_NOTIFY_TX: {
//            TAL_PR_INFO("TAL_BLE_EVT_NOTIFY_TX");
        } break;

        case TAL_BLE_EVT_WRITE_REQ: {
            tuya_ble_gatt_receive_data(p_event->ble_event.data_report.report.p_data, p_event->ble_event.data_report.report.len);

//            TAL_BLE_DATA_T tal_data = {0};
//            tal_data.len = p_event->ble_event.data_report.report.len;
//            tal_data.p_data = p_event->ble_event.data_report.report.p_data;
//            tal_ble_server_common_send(&tal_data);
//            TAL_PR_HEXDUMP_INFO("RX", p_event->ble_event.data_report.report.p_data, p_event->ble_event.data_report.report.len);
        } break;

        case TAL_BLE_EVT_READ_RX: {
            TAL_PR_INFO("TAL_BLE_EVT_READ_RX");
        } break;

        default: {
        } break;
    }

#if defined(TUYA_SDK_TEST) && (TUYA_SDK_TEST == 1)
    tal_sdk_test_ble_evt_callback(p_event);
#endif
}

#if defined(ENABLE_LOG) && (ENABLE_LOG == 1)

STATIC VOID_T tuya_log_output_cb(IN CONST CHAR_T *str)
{
    VOID_T tkl_system_log_output(CONST UINT8_T *buf, UINT32_T size);
    tkl_system_log_output((VOID_T*)str, strlen((VOID_T*)str));
}

#endif

STATIC VOID_T tuya_uart_irq_rx_cb(TUYA_UART_NUM_E port_id, VOID_T *buff, UINT16_T len)
{
    if (port_id == TUYA_UART_NUM_0) {
        #if !SHOUQUAN
        faqiuji_mcu_protocol_input(buff, len);
        #else
        UINT8_T* TEST = (UINT8_T*)buff;
        for (size_t i = 0; i < len; i++)
        {
            tal_log_print_raw("%2x", TEST[i]);
            /* code */
        }
        tal_log_print_raw("\r\n");
        tuya_ble_common_uart_receive_data(buff, len);
        #endif
    } else {
#if defined(TUYA_SDK_TEST) && (TUYA_SDK_TEST == 1)
        test_cmd_send(TEST_ID_GET(TEST_GID_UART, TEST_CID_RX_UART_PORT), (VOID_T*)&port_id, SIZEOF(UINT32_T));
        test_cmd_send(TEST_ID_GET(TEST_GID_UART, TEST_CID_RX_UART_DATA), buff, len);
#endif
    }
}

#if defined(TUYA_SDK_TEST) && (TUYA_SDK_TEST == 1)

STATIC VOID_T tuya_pre_sleep_cb(VOID_T)
{
}

STATIC VOID_T tuya_post_wakeup_cb(VOID_T)
{
}

VOID_T tuya_ble_bulkdata_info_cb(TUYA_BLE_BULKDATA_INFO_T* info)
{
//    info->total_length = 0;
//    info->total_crc32 = 0;
    info->block_length = TUYA_BLE_BULKDATA_BLOCK_SIZE;
}

VOID_T tuya_ble_bulkdata_report_cb(UINT8_T* p_block_buf, UINT32_T block_length, UINT32_T block_number)
{
    UINT32_T read_addr = BOARD_FLASH_SDK_TEST_START_ADDR + block_number*TUYA_BLE_BULKDATA_BLOCK_SIZE;
    tuya_ble_nv_read(read_addr, p_block_buf, block_length);
}

#endif

STATIC VOID_T faqiuji_record_key_process(VOID_T)
{
    enum { PRESET_MS = 3000U, TEST_MS = 5000U };
    STATIC TUYA_GPIO_LEVEL_E raw = TUYA_GPIO_LEVEL_HIGH;
    STATIC TUYA_GPIO_LEVEL_E stable = TUYA_GPIO_LEVEL_HIGH;
    STATIC UINT32_T changed;
    STATIC UINT32_T pressed_at;
    STATIC UINT8_T prompted;
    TUYA_GPIO_LEVEL_E level;
    UINT32_T now = tkl_system_get_millisecond();

    if (tal_gpio_read(BOARD_KEY_PIN, &level) != OPRT_OK) return;
    if (level != raw) {
        raw = level;
        changed = now;
    }
    if (raw != stable && now - changed >= 30U) {
        stable = raw;
        if (stable == TUYA_GPIO_LEVEL_LOW) {
            pressed_at = changed;
            prompted = 0U;
        } else {
            UINT32_T held = changed - pressed_at;
            OPERATE_RET ret;
            CONST CHAR_T *action;
            if (held >= TEST_MS) {
                action = "toggle PWM test";
                ret = faqiuji_audio_test_key(FAQIUJI_AUDIO_KEY_TOGGLE_TEST);
            } else if (held >= PRESET_MS) {
                action = "preset";
                ret = faqiuji_audio_test_key(FAQIUJI_AUDIO_KEY_PRESET);
            } else {
                action = "short press";
                ret = faqiuji_audio_test_key(FAQIUJI_AUDIO_KEY_SHORT);
            }
            TAL_PR_DEBUG("Audio key: %s ret=%d", action, ret);
        }
    }
    if (raw == TUYA_GPIO_LEVEL_LOW && stable == TUYA_GPIO_LEVEL_LOW) {
        UINT32_T held = now - pressed_at;
        if (held >= TEST_MS && prompted < 2U) {
            TAL_PR_DEBUG("Audio key: 5s, release to enter/exit PWM test");
            prompted = 2U;
        } else if (held >= PRESET_MS && prompted == 0U) {
            TAL_PR_DEBUG("Audio key: 3s, release for preset playback");
            prompted = 1U;
        }
    }
}
STATIC VOID_T faqiuji_board_io_init(VOID_T)
{
    TUYA_GPIO_BASE_CFG_T high_cfg = {
        .mode = TUYA_GPIO_PUSH_PULL,
        .direct = TUYA_GPIO_OUTPUT,
        .level = TUYA_GPIO_LEVEL_HIGH,
    };
    tal_gpio_init(LED_BT_G, &high_cfg);
    tal_gpio_init(LED_BT_B, &high_cfg);
}

OPERATE_RET app_config_info_set(VOID_T)
{
    tal_common_info_t tal_common_info   = {0};
    tal_common_info.p_firmware_name     = (UINT8_T*)FIRMWARE_NAME;
    tal_common_info.p_firmware_version  = (UINT8_T*)FIRMWARE_VERSION;
    tal_common_info.firmware_version    = FIRMWARE_VERSION_HEX;
    tal_common_info.p_hardware_version  = (UINT8_T*)HARDWARE_VERSION;
    tal_common_info.hardware_version    = HARDWARE_VERSION_HEX;
    tal_common_info.p_sdk_version       = (UINT8_T*)"0.2.0";
    tal_common_info.p_kernel_version    = (UINT8_T*)"0.0.1";
    return tal_common_info_init(&tal_common_info);
}

OPERATE_RET tuya_init_first(VOID_T)
{
#if defined(TUYA_SDK_TEST) && (TUYA_SDK_TEST == 1)
// 测试上电时序，上电后先打开一个GPIO输出高电平
    TUYA_GPIO_BASE_CFG_T gpio_cfg = {
        .mode = TUYA_GPIO_PUSH_PULL,
        .direct = TUYA_GPIO_OUTPUT,
        .level = TUYA_GPIO_LEVEL_LOW,
    };
    tal_gpio_init(BOARD_POWER_ON_PIN, &gpio_cfg);
    tal_gpio_write(BOARD_POWER_ON_PIN, TUYA_GPIO_LEVEL_HIGH);
#endif

    extern VOID_T tuya_memory_init(VOID_T);
    tuya_memory_init();

    app_config_info_set();

    tal_rtc_init();

    return OPRT_OK;
}

OPERATE_RET tuya_init_second(VOID_T)
{
#if defined(ENABLE_LOG) && (ENABLE_LOG == 1)
    tal_log_create_manage_and_init(TAL_LOG_LEVEL_DEBUG, 1024, tuya_log_output_cb);
#endif

    tal_sw_timer_init();

    tal_ble_bt_init(TAL_BLE_ROLE_PERIPERAL, tuya_ble_evt_callback);

    return OPRT_OK;
}

OPERATE_RET tuya_init_third(VOID_T)
{
    TUYA_GPIO_BASE_CFG_T key_cfg = {
        .mode = TUYA_GPIO_PULLUP,
        .direct = TUYA_GPIO_INPUT,
        .level = TUYA_GPIO_LEVEL_HIGH,
    };
    faqiuji_board_io_init();
    return tal_gpio_init(BOARD_KEY_PIN, &key_cfg);
}

OPERATE_RET tuya_init_last(VOID_T)
{
    OPERATE_RET ret = tal_uart_init(TUYA_UART_NUM_0, &tal_uart_cfg);
    if (ret != OPRT_OK) return ret;

    (VOID_T)faqiuji_mcu_protocol_init();
    tal_uart_rx_reg_irq_cb(TUYA_UART_NUM_0, tuya_uart_irq_rx_cb);
    (VOID_T)app_dp_load_persistent();

    tuya_ble_protocol_init();
    (VOID_T)tal_sw_timer_create(faqiuji_ble_led_blink, NULL, &s_ble_led_timer);

#if defined(TUYA_SDK_TEST) && (TUYA_SDK_TEST == 1)
    tal_sdk_test_init();
#endif

    tal_ble_advertising_start(&tal_adv_param);

#if defined(TUYA_SDK_TEST) && (TUYA_SDK_TEST == 1)
    // if (tal_oled_init() == OPRT_OK) {
    //     tal_oled_show_string(12, 1, (VOID_T*)"TuyaOS Demo", 16);
    // }

    tal_cpu_sleep_callback_register(&tal_sleep_cb);

    tuya_ble_bulkdata_cb.info_cb = tuya_ble_bulkdata_info_cb;
    tuya_ble_bulkdata_cb.report_cb = tuya_ble_bulkdata_report_cb;
    tuya_ble_bulk_data_init(&tuya_ble_external_param, &tuya_ble_bulkdata_cb);

#if defined(APP_PRODUCT_TEST) && (APP_PRODUCT_TEST == 1)
    app_product_test_init();
#endif // APP_PRODUCT_TEST
#endif
    // tuya_ble_device_unbind();
    
    return OPRT_OK;
}

OPERATE_RET tuya_main_loop(VOID_T)
{
#if !TUYA_BLE_USE_OS
    tuya_ble_main_tasks_exec();
#endif
    faqiuji_ble_led_update();
#if !SHOUQUAN
    faqiuji_mcu_protocol_process();
    faqiuji_audio_process();
    faqiuji_record_key_process();
    app_dp_process_audio_events();
#endif
//    tal_watchdog_refresh();
    return (tuya_ble_sleep_allowed_check() == TRUE);
}

UINT16_T tuya_app_get_conn_handle(VOID_T)
{
    return tal_app_server_conn_handle;
}
