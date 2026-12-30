/**
 * @file app_dp_parser.c
 * @brief This is app_dp_parser file
 * @version 1.0
 * @date 2021-09-10
 *
 * @copyright Copyright 2021-2023 Tuya Inc. All Rights Reserved.
 *
 */


#include "string.h"
#include <stdarg.h>
#include <stdio.h>

#include "board.h"
#include "tal_flash.h"
#include "tal_log.h"
#include "tal_util.h"
#include "tkl_system.h"

#include "tuya_ble_api.h"
#include "tuya_ble_mutli_tsf_protocol.h"

#include "app_dp_parser.h"
#include "faqiuji_audio.h"
#include "faqiuji_mcu_protocol.h"

/***********************************************************************
 ********************* constant ( macro and enum ) *********************
 **********************************************************************/


/***********************************************************************
 ********************* struct ******************************************
 **********************************************************************/


/***********************************************************************
 ********************* variable ****************************************
 **********************************************************************/
demo_dp_t g_cmd = {0};
demo_dp_t g_rsp = {0};
UINT32_T  g_sn  = 0;
STATIC UINT8_T sg_launch_mode = 0U;
STATIC BOOL_T sg_switch_enabled = FALSE;
STATIC UINT16_T sg_auto_tease_count = 20U;
STATIC UINT16_T sg_standby_tease_min = 20U;
STATIC UINT8_T sg_motor_speed = 1U;
STATIC UINT8_T sg_sound_mode = 0U;
STATIC UINT8_T sg_volume = 100U;
STATIC BOOL_T sg_sleep_audio_active;
STATIC BOOL_T sg_sleep_audio_owner_pending;
STATIC BOOL_T sg_sleep_audio_playing;
STATIC BOOL_T sg_sleep_audio_retry;
STATIC BOOL_T sg_user_preview_reported;
STATIC UINT32_T sg_sleep_audio_retry_ms;
STATIC UINT8_T sg_comfort_sound_file = FAQIUJI_AUDIO_FACTORY_SOUND_1;
STATIC UINT8_T sg_battery_percent;
STATIC UINT8_T sg_radar_state;
STATIC UINT8_T sg_work_state;
STATIC UINT8_T sg_fault;
STATIC BOOL_T sg_battery_valid;
STATIC BOOL_T sg_radar_valid;
STATIC BOOL_T sg_work_valid;
STATIC BOOL_T sg_fault_valid;
STATIC BOOL_T sg_settings_stored;

#define FAQIUJI_DP_FLASH_MAGIC       (0x46414A51UL)
#define FAQIUJI_DP_FLASH_VERSION     (2U)
#define FAQIUJI_DP_FLASH_ERASE_SIZE  (0x1000U)

#pragma pack(1)
typedef struct {
    UINT32_T magic;
    UINT8_T version;
    UINT8_T switch_enabled;
    UINT8_T launch_mode;
    UINT8_T sound_mode;
    UINT16_T auto_tease_count;
    UINT16_T standby_tease_min;
    UINT8_T volume;
    /* Append fields to preserve the version 1 layout. */
    UINT8_T motor_speed;
} faqiuji_dp_flash_data_t;

#pragma pack()

STATIC VOID_T app_dp_set_defaults(VOID_T)
{
    sg_switch_enabled = FALSE;
    sg_launch_mode = 0U;
    sg_auto_tease_count = 20U;
    sg_standby_tease_min = 20U;
    sg_motor_speed = 1U;
    sg_sound_mode = 0U;
    sg_volume = 100U;
    sg_comfort_sound_file = FAQIUJI_AUDIO_FACTORY_SOUND_1;
}

STATIC VOID_T app_dp_capture_settings(faqiuji_dp_flash_data_t *data)
{
    data->magic = FAQIUJI_DP_FLASH_MAGIC;
    data->version = FAQIUJI_DP_FLASH_VERSION;
    data->switch_enabled = sg_switch_enabled ? 1U : 0U;
    data->launch_mode = sg_launch_mode;
    data->sound_mode = sg_sound_mode;
    data->auto_tease_count = sg_auto_tease_count;
    data->standby_tease_min = sg_standby_tease_min;
    data->motor_speed = sg_motor_speed;
    data->volume = sg_volume;
}

STATIC VOID_T app_dp_apply_settings(CONST faqiuji_dp_flash_data_t *data)
{
    sg_switch_enabled = data->switch_enabled != 0U;
    sg_launch_mode = data->launch_mode;
    sg_sound_mode = data->sound_mode;
    sg_auto_tease_count = data->auto_tease_count;
    sg_standby_tease_min = data->standby_tease_min;
    sg_motor_speed = data->version == 1U ? 1U : data->motor_speed;
    sg_volume = data->volume;
    sg_comfort_sound_file = sg_sound_mode ? FAQIUJI_AUDIO_FACTORY_SOUND_2 :
                                           FAQIUJI_AUDIO_FACTORY_SOUND_1;
}

STATIC OPERATE_RET app_dp_write_settings(CONST faqiuji_dp_flash_data_t *data)
{
    OPERATE_RET ret;

    ret = tal_flash_erase(USER_FLASH_ADDR_FAQIUJI,
                          FAQIUJI_DP_FLASH_ERASE_SIZE);
    if (ret != OPRT_OK) {
        TAL_PR_ERR("FAQIUJI flash erase failed: %d", ret);
        return ret;
    }
    ret = tal_flash_write(USER_FLASH_ADDR_FAQIUJI,
                          (CONST UCHAR_T *)data, SIZEOF(*data));
    sg_settings_stored = ret == OPRT_OK;
    TAL_PR_INFO("FAQIUJI config save ret=%d switch=%u mode=%u count=%u standby=%u sound=%u volume=%u speed=%u",
                ret, data->switch_enabled, data->launch_mode,
                data->auto_tease_count, data->standby_tease_min,
                data->sound_mode, data->volume, data->motor_speed);
    return ret;
}

STATIC OPERATE_RET app_dp_update_setting(UINT8_T id, UINT16_T value)
{
    faqiuji_dp_flash_data_t old, next;
    OPERATE_RET ret;

    app_dp_capture_settings(&old);
    next = old;
    switch (id) {
        case DP_ID_SWITCH: next.switch_enabled = (UINT8_T)value; break;
        case DP_ID_MODE: next.launch_mode = (UINT8_T)value; break;
        case DP_ID_SOUND_MODE: next.sound_mode = (UINT8_T)value; break;
        case DP_ID_AUTO_TEASE_TIME: next.auto_tease_count = value; break;
        case DP_ID_STANDBY_TEASE_TIME: next.standby_tease_min = value; break;
        case DP_ID_MOTOR_SPEED: next.motor_speed = (UINT8_T)value; break;
        case DP_ID_VOLUME: next.volume = (UINT8_T)value; break;
        default: return OPRT_INVALID_PARM;
    }
    if (!sg_settings_stored || memcmp(&old, &next, sizeof(next)) != 0) {
        ret = app_dp_write_settings(&next);
        if (ret != OPRT_OK) return ret;
        app_dp_apply_settings(&next);
    }
    faqiuji_mcu_request_config_sync();
    return OPRT_OK;
}

OPERATE_RET app_dp_load_persistent(VOID_T)
{
    faqiuji_dp_flash_data_t data = {0};
    OPERATE_RET ret;

    app_dp_set_defaults();
    sg_settings_stored = FALSE;
    ret = tal_flash_read(USER_FLASH_ADDR_FAQIUJI,
                         (UCHAR_T *)&data, SIZEOF(data));
    if (ret != OPRT_OK ||
        data.magic != FAQIUJI_DP_FLASH_MAGIC ||
        (data.version != 1U && data.version != FAQIUJI_DP_FLASH_VERSION) ||
        data.switch_enabled > 1U ||
        data.launch_mode > 2U ||
        data.sound_mode > 1U ||
        data.auto_tease_count < 10U ||
        data.auto_tease_count > 90U ||
        data.standby_tease_min < 10U ||
        data.standby_tease_min > 30U ||
        data.volume < 1U ||
        data.volume > 100U ||
        (data.version == FAQIUJI_DP_FLASH_VERSION &&
         (data.motor_speed < 1U || data.motor_speed > 100U))) {
        TAL_PR_INFO("FAQIUJI config not found, use defaults");
        return OPRT_OK;
    }

    app_dp_apply_settings(&data);
    sg_settings_stored = TRUE;
    TAL_PR_INFO("FAQIUJI config restored: switch=%u mode=%u count=%u standby=%u sound=%u volume=%u speed=%u",
                sg_switch_enabled, sg_launch_mode, sg_auto_tease_count,
                sg_standby_tease_min, sg_sound_mode, sg_volume, sg_motor_speed);
    return OPRT_OK;
}

OPERATE_RET app_dp_sync_to_mcu(VOID_T)
{
    return faqiuji_mcu_config_sync(sg_switch_enabled, sg_launch_mode,
                                   sg_auto_tease_count, sg_standby_tease_min,
                                   sg_motor_speed, sg_sound_mode, sg_volume);
}

OPERATE_RET app_dp_reset_to_defaults(VOID_T)
{
    OPERATE_RET ret;
    OPERATE_RET sync_ret;
    faqiuji_dp_flash_data_t previous, defaults;

    app_dp_capture_settings(&previous);
    app_dp_set_defaults();
    app_dp_capture_settings(&defaults);
    ret = app_dp_write_settings(&defaults);
    if (ret != OPRT_OK) {
        app_dp_apply_settings(&previous);
        return ret;
    }
    app_dp_set_work_state(FAQIUJI_MCU_WORK_STOPPED);
    sg_work_state = FAQIUJI_MCU_WORK_STOPPED;
    sg_work_valid = FALSE;
    sg_fault_valid = FALSE;

    /* Turn the PUYA motor off before the multi-sector erase. */
    faqiuji_mcu_request_config_sync();
    sync_ret = app_dp_sync_to_mcu();
    ret = faqiuji_audio_clear_recording();
    if (ret != OPRT_OK) {
        TAL_PR_ERR("FACTORY RESET: clear recording failed=%d", ret);
        return ret;
    }
    TAL_PR_INFO("FACTORY RESET: defaults saved; recording clear queued");
    return sync_ret;
}

#define FAQIUJI_SLEEP_AUDIO_RETRY_MS 1000UL

STATIC BOOL_T app_dp_is_true(CONST UINT8_T *data, UINT16_T len)
{
    return len == DT_BOOL_LEN && data[0] == 1U;
}

STATIC VOID_T app_dp_encode_value(UINT8_T *data, UINT32_T value)
{
    data[0] = (UINT8_T)(value >> 24U);
    data[1] = (UINT8_T)(value >> 16U);
    data[2] = (UINT8_T)(value >> 8U);
    data[3] = (UINT8_T)value;
}

STATIC BOOL_T app_dp_user_preview_playing(VOID_T)
{
    return !sg_sleep_audio_playing &&
           faqiuji_audio_is_playing_file(FAQIUJI_AUDIO_USER_FILE_ID);
}

STATIC OPERATE_RET app_sleep_audio_start(VOID_T)
{
    if (sg_sleep_audio_owner_pending) {
        OPERATE_RET ret = faqiuji_audio_play_start(FAQIUJI_AUDIO_USER_FILE_ID);
        if (ret == OPRT_OK || ret == OPRT_NOT_FOUND) {
            sg_sleep_audio_owner_pending = FALSE;
        }
        if (ret != OPRT_NOT_FOUND) {
            return ret;
        }
    }
    return faqiuji_audio_play_start(sg_comfort_sound_file);
}

STATIC OPERATE_RET app_dp_stop_audio(VOID_T)
{
    OPERATE_RET ret = faqiuji_audio_stop();
    if (ret == OPRT_OK && sg_sleep_audio_playing) {
        (VOID_T)faqiuji_audio_take_play_finished();
        sg_sleep_audio_playing = FALSE;
    }
    return ret;
}

STATIC OPERATE_RET app_audio_stop_recording_for_playback(VOID_T)
{
    UINT8_T recording = 0U;
    OPERATE_RET ret;

    if (!faqiuji_audio_is_recording()) {
        return OPRT_OK;
    }
    ret = faqiuji_audio_record_stop();
    TAL_PR_INFO("DP AUDIO: stop recording ret=%d", ret);
    if (!faqiuji_audio_is_recording()) {
        (VOID_T)app_dp_report(DP_ID_SOUND, &recording, DT_BOOL_LEN);
    }
    return ret;
}

STATIC UINT8_T app_dp_type(UINT8_T dp_id)
{
    if (dp_id == DP_ID_LOG_UPLOAD) return DT_STRING;
    if (dp_id == DP_ID_MODE) return DT_ENUM;
    if (dp_id == DP_ID_SOUND_MODE) return DT_ENUM;
    if (dp_id == DP_ID_WORK_STATE) return DT_ENUM;
    if (dp_id == DP_ID_RADAR_SENSE) return DT_ENUM;
    if (dp_id == DP_ID_FAULT) return DT_BITMAP;
    if (dp_id == DP_ID_BATTERY) return DT_VALUE;
    if (dp_id == DP_ID_VOLUME) return DT_VALUE;
    if (dp_id == DP_ID_MOTOR_SPEED) return DT_VALUE;
    if (dp_id == DP_ID_AUTO_TEASE_TIME ||
        dp_id == DP_ID_STANDBY_TEASE_TIME) return DT_VALUE;
    return DT_BOOL;
}

/***********************************************************************
 ********************* function ****************************************
 **********************************************************************/




STATIC OPERATE_RET app_dp_parse_one(CONST UINT8_T *buf, UINT32_T size)
{
    if (buf == NULL || size < 4 || size > sizeof(g_cmd)) {
        return OPRT_INVALID_PARM;
    }
    memcpy(&g_cmd, buf, size);
    tal_util_reverse_byte(&g_cmd.dp_data_len, SIZEOF(UINT16_T));
    if (g_cmd.dp_data_len > size - 4 || g_cmd.dp_data_len > sizeof(g_cmd.dp_data)) {
        return OPRT_INVALID_PARM;
    }
    if (g_cmd.dp_data_len != size - 4 ||
        g_cmd.dp_type != app_dp_type(g_cmd.dp_id)) {
        return OPRT_INVALID_PARM;
    }
    if (g_cmd.dp_type == DT_BOOL &&
        (g_cmd.dp_data_len != DT_BOOL_LEN || g_cmd.dp_data[0] > 1U)) {
        return OPRT_INVALID_PARM;
    }

    // TAL_PR_HEXDUMP_INFO("dp_cmd", (VOID_T*)&g_cmd, (g_cmd.dp_data_len + 4));
    // TAL_PR_INFO("DP RX: id=%u type=%u len=%u first=0x%02x",
    //             g_cmd.dp_id, g_cmd.dp_type, g_cmd.dp_data_len,
    //             g_cmd.dp_data_len ? g_cmd.dp_data[0] : 0U);

    switch (g_cmd.dp_id) {
        case DP_ID_LOG_UPLOAD:
            /* Log upload is read-only. */
            return OPRT_INVALID_PARM;
        case DP_ID_SWITCH:
            if (g_cmd.dp_data_len != DT_BOOL_LEN) {
                TAL_PR_ERR("DP SWITCH: invalid data length=%u",
                           g_cmd.dp_data_len);
                return OPRT_INVALID_PARM;
            }
            {
                BOOL_T enabled = app_dp_is_true(g_cmd.dp_data,
                                                g_cmd.dp_data_len);
                OPERATE_RET ret = app_dp_update_setting(DP_ID_SWITCH, enabled ? 1U : 0U);
                if (ret != OPRT_OK) return ret;
                g_cmd.dp_data[0] = enabled ? 1U : 0U;
                if (!enabled) {
                    app_dp_set_work_state(FAQIUJI_MCU_WORK_STOPPED);
                }
            }
            break;
        case DP_ID_MODE: {
            UINT8_T launch_mode = g_cmd.dp_data[0];
            OPERATE_RET ret;
            if (g_cmd.dp_data_len != DT_ENUM_LEN || launch_mode > 2U) {
                TAL_PR_ERR("DP MODE: unsupported value");
                return OPRT_INVALID_PARM;
            }
            ret = app_dp_update_setting(DP_ID_MODE, launch_mode);
            if (ret != OPRT_OK) return ret;
            g_cmd.dp_data[0] = launch_mode;
            break;
        }
        case DP_ID_AUTO_TEASE_TIME: {
            UINT32_T count;
            OPERATE_RET ret;
            if (g_cmd.dp_data_len != DT_VALUE_LEN) return OPRT_INVALID_PARM;
            count = ((UINT32_T)g_cmd.dp_data[0] << 24) |
                    ((UINT32_T)g_cmd.dp_data[1] << 16) |
                    ((UINT32_T)g_cmd.dp_data[2] << 8) |
                    g_cmd.dp_data[3];
            if (count < 10U) count = 10U;
            if (count > 90U) count = 90U;
            ret = app_dp_update_setting(DP_ID_AUTO_TEASE_TIME, (UINT16_T)count);
            if (ret != OPRT_OK) return ret;
            app_dp_encode_value(g_cmd.dp_data, count);
            break;
        }
        case DP_ID_STANDBY_TEASE_TIME: {
            UINT32_T minutes;
            OPERATE_RET ret;
            if (g_cmd.dp_data_len != DT_VALUE_LEN) return OPRT_INVALID_PARM;
            minutes = ((UINT32_T)g_cmd.dp_data[0] << 24) |
                      ((UINT32_T)g_cmd.dp_data[1] << 16) |
                      ((UINT32_T)g_cmd.dp_data[2] << 8) |
                      g_cmd.dp_data[3];
            if (minutes < 10U) minutes = 10U;
            if (minutes > 30U) minutes = 30U;
            ret = app_dp_update_setting(DP_ID_STANDBY_TEASE_TIME, (UINT16_T)minutes);
            if (ret != OPRT_OK) return ret;
            app_dp_encode_value(g_cmd.dp_data, minutes);
            break;
        }
        case DP_ID_SOUND_MODE: {
            UINT8_T file_id;
            BOOL_T same_file;
            OPERATE_RET audio_ret = OPRT_OK;
            OPERATE_RET ret;

            if (g_cmd.dp_data_len != DT_ENUM_LEN || g_cmd.dp_data[0] > 1U) {
                return OPRT_INVALID_PARM;
            }
            TAL_PR_INFO("DP SOUND_MODE: len=%u type=%u first=%u",
                        g_cmd.dp_data_len, g_cmd.dp_type,
                        g_cmd.dp_data_len ? g_cmd.dp_data[0] : 0);
            ret = app_dp_update_setting(DP_ID_SOUND_MODE, g_cmd.dp_data[0]);
            if (ret != OPRT_OK) return ret;
            file_id = sg_comfort_sound_file;
            same_file = faqiuji_audio_is_playing_file(file_id);
            if (!sg_sleep_audio_active) {
                audio_ret = app_audio_stop_recording_for_playback();
            }

            if (sg_sleep_audio_active) {
                if (sg_sleep_audio_playing && !same_file &&
                    !faqiuji_audio_is_playing_file(FAQIUJI_AUDIO_USER_FILE_ID) &&
                    faqiuji_audio_is_playing()) {
                    (VOID_T)app_dp_stop_audio();
                }
                break;
            }
            if (audio_ret != OPRT_OK) {
                break;
            }
            if (same_file) {
                audio_ret = app_dp_stop_audio();
                TAL_PR_INFO("DP SOUND_MODE: stop playback ret=%d", audio_ret);
            } else {
                audio_ret = faqiuji_audio_preview_start(file_id);
                TAL_PR_INFO("DP SOUND_MODE: start file=%u ret=%d", file_id, audio_ret);
            }
            break;
        }
        case DP_ID_SOUND:
            if (g_cmd.dp_data_len != DT_BOOL_LEN) {
                TAL_PR_ERR("DP SOUND: invalid data length=%u",
                           g_cmd.dp_data_len);
                return OPRT_INVALID_PARM;
            }
            {
                BOOL_T recording = app_dp_is_true(g_cmd.dp_data,
                                                  g_cmd.dp_data_len);
                OPERATE_RET ret = OPRT_OK;
                TAL_PR_INFO("DP SOUND: recording=%d", recording);
                if (recording) {
                    if (!faqiuji_audio_is_recording()) {
                        ret = faqiuji_audio_record_start(
                            FAQIUJI_AUDIO_USER_FILE_ID);
                        if (ret == OPRT_OK) {
                            sg_sleep_audio_playing = FALSE;
                        }
                    }
                } else {
                    faqiuji_audio_record_request_stop();
                }
                g_cmd.dp_data[0] = faqiuji_audio_is_recording() ? 1U : 0U;
                TAL_PR_INFO("DP SOUND: record_ret=%d final=%u", ret,
                            g_cmd.dp_data[0]);
            }
            break;
        case DP_ID_PLAY:
            TAL_PR_INFO("DP PLAY: len=%u type=%u value=%u recording=%d playing=%d",
                        g_cmd.dp_data_len, g_cmd.dp_type,
                        g_cmd.dp_data_len ? g_cmd.dp_data[0] : 0,
                        faqiuji_audio_is_recording(),
                        faqiuji_audio_is_playing());
            if (g_cmd.dp_data_len != DT_BOOL_LEN) {
                TAL_PR_ERR("DP PLAY: invalid data length=%u", g_cmd.dp_data_len);
                return OPRT_INVALID_PARM;
            }
            if (app_dp_is_true(g_cmd.dp_data, g_cmd.dp_data_len)) {
                OPERATE_RET play_ret = app_audio_stop_recording_for_playback();
                if (play_ret == OPRT_OK && !app_dp_user_preview_playing()) {
                    play_ret = faqiuji_audio_play_start(FAQIUJI_AUDIO_USER_FILE_ID);
                    if (play_ret == OPRT_OK) {
                        sg_sleep_audio_playing = FALSE;
                    }
                }
                TAL_PR_INFO("DP PLAY: start user recording file=%u ret=%d",
                            FAQIUJI_AUDIO_USER_FILE_ID, play_ret);
            } else if (app_dp_user_preview_playing()) {
                OPERATE_RET stop_ret = app_dp_stop_audio();
                TAL_PR_INFO("DP PLAY: stop playback ret=%d", stop_ret);
                /* The command already reports false; consume the internal
                 * event so it is not reported a second time. */
                faqiuji_audio_take_play_finished();
            } else {
                TAL_PR_INFO("DP PLAY: already stopped");
            }
            g_cmd.dp_data[0] = app_dp_user_preview_playing() ? 1U : 0U;
            break;
        case DP_ID_VOLUME: {
            UINT32_T volume;
            OPERATE_RET ret;
            if (g_cmd.dp_data_len != DT_VALUE_LEN) {
                TAL_PR_ERR("DP VOLUME: invalid data length=%u",
                           g_cmd.dp_data_len);
                return OPRT_INVALID_PARM;
            }
            volume = ((UINT32_T)g_cmd.dp_data[0] << 24) |
                     ((UINT32_T)g_cmd.dp_data[1] << 16) |
                     ((UINT32_T)g_cmd.dp_data[2] << 8) |
            g_cmd.dp_data[3];
            if (volume < 1) volume = 1;
            if (volume > 100) volume = 100;
            ret = app_dp_update_setting(DP_ID_VOLUME, (UINT16_T)volume);
            if (ret != OPRT_OK) return ret;
            app_dp_encode_value(g_cmd.dp_data, volume);
            break;
        }
        case DP_ID_MOTOR_SPEED: {
            UINT32_T motor_speed;
            OPERATE_RET ret;

            if (g_cmd.dp_type != DT_VALUE ||
                g_cmd.dp_data_len != DT_VALUE_LEN) {
                TAL_PR_ERR("DP MOTOR_SPEED: invalid type=%u length=%u",
                           g_cmd.dp_type, g_cmd.dp_data_len);
                return OPRT_INVALID_PARM;
            }
            motor_speed = ((UINT32_T)g_cmd.dp_data[0] << 24) |
                          ((UINT32_T)g_cmd.dp_data[1] << 16) |
                          ((UINT32_T)g_cmd.dp_data[2] << 8) |
                          g_cmd.dp_data[3];
            if (motor_speed < 1U || motor_speed > 100U) {
                TAL_PR_ERR("DP MOTOR_SPEED: out of range=%lu",
                           (unsigned long)motor_speed);
                return OPRT_INVALID_PARM;
            }
            ret = app_dp_update_setting(DP_ID_MOTOR_SPEED, (UINT16_T)motor_speed);
            if (ret != OPRT_OK) return ret;
            break;
        }
        default:
            TAL_PR_WARN("DP UNKNOWN: id=%u type=%u len=%u",
                        g_cmd.dp_id, g_cmd.dp_type, g_cmd.dp_data_len);
            return OPRT_INVALID_PARM;
    }

    /* 对 rw DP 回复确认上报 */
    return app_dp_report(g_cmd.dp_id, g_cmd.dp_data, g_cmd.dp_data_len);
}

OPERATE_RET app_dp_parser(UINT8_T *buf, UINT32_T size)
{
    OPERATE_RET result = OPRT_OK;

    if (buf == NULL || size < 4U) {
        return OPRT_INVALID_PARM;
    }
    while (size != 0U) {
        UINT32_T item_size;
        OPERATE_RET ret;
        if (size < 4U) {
            return OPRT_INVALID_PARM;
        }
        item_size = 4U + ((UINT32_T)buf[2] << 8U) + buf[3];
        if (item_size > size) {
            return OPRT_INVALID_PARM;
        }
        ret = app_dp_parse_one(buf, item_size);
        if (result == OPRT_OK && ret != OPRT_OK) {
            result = ret;
        }
        buf += item_size;
        size -= item_size;
    }
    return result;
}

OPERATE_RET app_dp_report(UINT8_T dp_id, UINT8_T* buf, UINT32_T size)
{
    UINT8_T dp_type = app_dp_type(dp_id);
    if (buf == NULL || size > sizeof(g_rsp.dp_data)) {
        return OPRT_INVALID_PARM;
    }
    /* Keep MCU state even when the phone is disconnected. */
    switch (dp_id) {
        case DP_ID_LOG_UPLOAD:
            if (size == 0U || size > APP_DP_LOG_MAX_LEN ||
                memchr(buf, '\0', size) != NULL) {
                return OPRT_INVALID_PARM;
            }
            break;
        case DP_ID_BATTERY:
            if (size != DT_VALUE_LEN || buf[0] != 0U ||
                buf[1] != 0U || buf[2] != 0U || buf[3] > 100U) {
                return OPRT_INVALID_PARM;
            }
            sg_battery_percent = buf[3];
            sg_battery_valid = TRUE;
            break;
        case DP_ID_RADAR_SENSE:
            if (size != DT_ENUM_LEN || buf[0] > 1U) {
                return OPRT_INVALID_PARM;
            }
            sg_radar_state = buf[0];
            sg_radar_valid = TRUE;
            break;
        case DP_ID_WORK_STATE:
            if (size != DT_ENUM_LEN || buf[0] > FAQIUJI_MCU_WORK_STOPPED) {
                return OPRT_INVALID_PARM;
            }
            sg_work_state = buf[0];
            sg_work_valid = TRUE;
            break;
        case DP_ID_FAULT:
            if (size != 1U || buf[0] > 3U) {
                return OPRT_INVALID_PARM;
            }
            sg_fault = buf[0];
            sg_fault_valid = TRUE;
            break;
        case DP_ID_SWITCH:
            if (size != DT_BOOL_LEN || buf[0] > 1U) {
                return OPRT_INVALID_PARM;
            }
            break;
        case DP_ID_PLAY:
            if (size != DT_BOOL_LEN || buf[0] > 1U) {
                return OPRT_INVALID_PARM;
            }
            sg_user_preview_reported = buf[0] != 0U;
            break;
        default:
            break;
    }
    memset(&g_rsp, 0, SIZEOF(demo_dp_t));

    g_rsp.dp_id = dp_id;
    g_rsp.dp_type = dp_type;
    g_rsp.dp_data_len = (UINT16_T)size;
    memcpy(g_rsp.dp_data, buf, size);
    UINT16_T rsp_len = (UINT16_T)(size + 4);

    tal_util_reverse_byte(&g_rsp.dp_data_len, SIZEOF(UINT16_T));

    // TAL_PR_HEXDUMP_INFO("dp_rsp", (VOID_T*)&g_rsp, rsp_len);

    return tuya_ble_dp_data_send(g_sn++, DP_SEND_TYPE_ACTIVE, DP_SEND_FOR_CLOUD_PANEL, DP_SEND_WITHOUT_RESPONSE, (VOID_T*)&g_rsp, rsp_len);
}

OPERATE_RET app_dp_report_log(CONST CHAR_T *text)
{
    UINT16_T length = 0U;

    if (text == NULL) {
        return OPRT_INVALID_PARM;
    }
    while (length <= APP_DP_LOG_MAX_LEN && text[length] != '\0') {
        ++length;
    }
    if (length == 0U || length > APP_DP_LOG_MAX_LEN) {
        return OPRT_INVALID_PARM;
    }
    return app_dp_report(DP_ID_LOG_UPLOAD, (UINT8_T *)text, length);
}

OPERATE_RET app_dp_report_logf(CONST CHAR_T *format, ...)
{
    CHAR_T text[APP_DP_LOG_MAX_LEN + 1U];
    va_list args;
    int length;

    if (format == NULL) {
        return OPRT_INVALID_PARM;
    }
    va_start(args, format);
    length = vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    if (length <= 0) {
        return OPRT_INVALID_PARM;
    }
    text[APP_DP_LOG_MAX_LEN] = '\0';
    return app_dp_report_log(text);
}

VOID_T app_dp_process_audio_events(VOID_T)
{
    UINT8_T value = 0;
    UINT32_T now = tkl_system_get_millisecond();

    if (faqiuji_audio_take_record_finished()) {
        app_dp_report(DP_ID_SOUND, &value, DT_BOOL_LEN);
    }

    if (faqiuji_audio_take_play_finished()) {
        if (sg_sleep_audio_playing) {
            sg_sleep_audio_playing = FALSE;
        }
    }
    if (app_dp_user_preview_playing() != sg_user_preview_reported) {
        value = app_dp_user_preview_playing() ? 1U : 0U;
        app_dp_report(DP_ID_PLAY, &value, DT_BOOL_LEN);
    }

    if (!sg_sleep_audio_active || sg_sleep_audio_playing ||
        faqiuji_audio_is_playing() || faqiuji_audio_is_recording()) {
        return;
    }
    if (sg_sleep_audio_retry &&
        (now - sg_sleep_audio_retry_ms) < FAQIUJI_SLEEP_AUDIO_RETRY_MS) {
        return;
    }
    {
        OPERATE_RET ret = app_sleep_audio_start();
        sg_sleep_audio_playing = (ret == OPRT_OK);
        sg_sleep_audio_retry = !sg_sleep_audio_playing;
        if (sg_sleep_audio_retry) {
            sg_sleep_audio_retry_ms = now;
            TAL_PR_WARN("STANDBY AUDIO: start failed ret=%d", ret);
        }
    }
}

VOID_T app_dp_set_work_state(UINT8_T work_state)
{
    if (work_state == FAQIUJI_MCU_WORK_STANDBY) {
        if (!sg_sleep_audio_active) {
            sg_sleep_audio_active = TRUE;
            sg_sleep_audio_owner_pending = TRUE;
            sg_sleep_audio_retry = FALSE;
        }
    } else {
        sg_sleep_audio_active = FALSE;
        if (sg_sleep_audio_playing && faqiuji_audio_is_playing()) {
            (VOID_T)app_dp_stop_audio();
        }
    }
}

VOID_T app_dp_report_all(VOID_T)
{
    CONST struct {
        UINT8_T id;
        UINT32_T value;
        BOOL_T valid;
    } items[] = {
        {DP_ID_SWITCH, sg_switch_enabled ? 1U : 0U, TRUE},
        {DP_ID_MODE, sg_launch_mode, TRUE},
        {DP_ID_SOUND_MODE, sg_sound_mode, TRUE},
        {DP_ID_SOUND, faqiuji_audio_is_recording() ? 1U : 0U, TRUE},
        {DP_ID_PLAY, app_dp_user_preview_playing() ? 1U : 0U, TRUE},
        {DP_ID_VOLUME, sg_volume, TRUE},
        {DP_ID_BATTERY, sg_battery_percent, sg_battery_valid},
        {DP_ID_FAULT, sg_fault, sg_fault_valid},
        {DP_ID_WORK_STATE, sg_work_state, sg_work_valid},
        {DP_ID_AUTO_TEASE_TIME, sg_auto_tease_count, TRUE},
        {DP_ID_STANDBY_TEASE_TIME, sg_standby_tease_min, TRUE},
        {DP_ID_RADAR_SENSE, sg_radar_state, sg_radar_valid},
        {DP_ID_MOTOR_SPEED, sg_motor_speed, TRUE},
    };
    UINT8_T payload[(sizeof(items) / sizeof(items[0])) * (4U + DT_VALUE_LEN)];
    UINT16_T length = 0U;
    UINT16_T i;
    OPERATE_RET ret;

    /* Send one KLV list to avoid filling the BLE event queue. */
    for (i = 0U; i < sizeof(items) / sizeof(items[0]); ++i) {
        UINT8_T type;
        if (!items[i].valid) {
            continue;
        }
        type = app_dp_type(items[i].id);
        payload[length++] = items[i].id;
        payload[length++] = type;
        payload[length++] = 0U;
        payload[length++] = type == DT_VALUE ? DT_VALUE_LEN : 1U;
        if (type == DT_VALUE) {
            payload[length++] = (UINT8_T)(items[i].value >> 24U);
            payload[length++] = (UINT8_T)(items[i].value >> 16U);
            payload[length++] = (UINT8_T)(items[i].value >> 8U);
        }
        payload[length++] = (UINT8_T)items[i].value;
    }
    ret = tuya_ble_dp_data_send(g_sn++, DP_SEND_TYPE_ACTIVE,
                                DP_SEND_FOR_CLOUD_PANEL,
                                DP_SEND_WITHOUT_RESPONSE, payload, length);
    TAL_PR_INFO("DP report all: len=%u ret=%d", length, ret);
    if (ret == OPRT_OK) {
        sg_user_preview_reported = app_dp_user_preview_playing();
    }
}
