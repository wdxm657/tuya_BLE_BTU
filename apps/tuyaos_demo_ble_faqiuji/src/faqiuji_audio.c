#include "faqiuji_audio.h"
#include "faqiuji_mcu_protocol.h"
#include "tkl_system.h"
#include "tal_log.h"

enum { RECORD = 1, RECORD_STOP, PLAY, STOP, VOLUME, CLEAR, RECORD_AND_PLAY, PLAY_PRESET,
       AUDIO_TEST_KEY };

static UINT8_T s_state, s_file, s_finished;
static UINT8_T s_volume = 50U;
static UINT8_T s_pending_seq, s_confirmed_state, s_confirmed_file;
static BOOL_T s_pending;
static UINT32_T s_sent_ms;

static OPERATE_RET send(UINT8_T command, UINT8_T value)
{
    UINT8_T payload[] = {command, value};
    OPERATE_RET ret;
    if (command == VOLUME || command == CLEAR) {
        return faqiuji_mcu_send(FAQIUJI_MCU_CMD_AUDIO_CONTROL, payload, sizeof(payload));
    }
    ret = faqiuji_mcu_send_tracked(FAQIUJI_MCU_CMD_AUDIO_CONTROL, payload,
                                   sizeof(payload), &s_pending_seq);
    s_pending = (ret == OPRT_OK);
    s_sent_ms = tkl_system_get_millisecond();
    return ret;
}

VOID_T faqiuji_audio_update_state(UINT8_T flags, UINT8_T file)
{
    s_confirmed_state = flags;
    s_confirmed_file = file;
    if (s_pending) return;
    s_finished |= (s_state & ~flags);
    s_state = flags;
    s_file = file;
}

VOID_T faqiuji_audio_ack(UINT8_T seq, UINT8_T status)
{
    if (!s_pending || seq != s_pending_seq) return;
    s_pending = FALSE;
    if (status != 0U) faqiuji_audio_update_state(s_confirmed_state, s_confirmed_file);
}

VOID_T faqiuji_audio_process(VOID_T)
{
    if (s_pending && tkl_system_get_millisecond() - s_sent_ms >= 500U) {
        TAL_PR_WARN("PUYA audio ACK timeout: seq=%u", s_pending_seq);
        faqiuji_audio_ack(s_pending_seq, 1U);
    }
}

OPERATE_RET faqiuji_audio_record_start(UINT8_T file)
{
    OPERATE_RET ret = send(RECORD, file);
    if (ret == OPRT_OK) s_state = FAQIUJI_AUDIO_STATE_RECORDING;
    return ret;
}

OPERATE_RET faqiuji_audio_record_and_play(VOID_T)
{
    OPERATE_RET ret;
    /* Only PUYA knows whether capture is still active. */
    ret = send(RECORD_AND_PLAY, FAQIUJI_AUDIO_USER_FILE_ID);
    if (ret == OPRT_OK) s_state = FAQIUJI_AUDIO_STATE_RECORDING;
    return ret;
}

OPERATE_RET faqiuji_audio_record_stop(VOID_T)
{
    OPERATE_RET ret = send(RECORD_STOP, 0U);
    if (ret == OPRT_OK) s_state &= ~FAQIUJI_AUDIO_STATE_RECORDING;
    return ret;
}

OPERATE_RET faqiuji_audio_play_preset(VOID_T)
{
    return send(PLAY_PRESET, 0U);
}

OPERATE_RET faqiuji_audio_test_key(FAQIUJI_AUDIO_KEY_E action)
{
    return send(AUDIO_TEST_KEY, (UINT8_T)action);
}

VOID_T faqiuji_audio_record_request_stop(VOID_T) { (VOID_T)faqiuji_audio_record_stop(); }

OPERATE_RET faqiuji_audio_play_start(UINT8_T file)
{
    OPERATE_RET ret = send(PLAY, file);
    if (ret == OPRT_OK) {
        s_state = FAQIUJI_AUDIO_STATE_PLAYING;
        s_file = file;
    }
    return ret;
}

OPERATE_RET faqiuji_audio_preview_start(UINT8_T file) { return faqiuji_audio_play_start(file); }

OPERATE_RET faqiuji_audio_stop(VOID_T)
{
    OPERATE_RET ret = send(STOP, 0U);
    if (ret == OPRT_OK) s_state &= ~FAQIUJI_AUDIO_STATE_PLAYING;
    return ret;
}

OPERATE_RET faqiuji_audio_set_volume(UINT8_T volume)
{
    s_volume = volume;
    return send(VOLUME, volume);
}

UINT8_T faqiuji_audio_get_volume(VOID_T) { return s_volume; }
OPERATE_RET faqiuji_audio_clear_recording(VOID_T) { return send(CLEAR, 0U); }
BOOL_T faqiuji_audio_is_recording(VOID_T) { return (s_state & FAQIUJI_AUDIO_STATE_RECORDING) != 0U; }
BOOL_T faqiuji_audio_is_playing(VOID_T) { return (s_state & FAQIUJI_AUDIO_STATE_PLAYING) != 0U; }
BOOL_T faqiuji_audio_is_playing_file(UINT8_T file) { return faqiuji_audio_is_playing() && s_file == file; }

static BOOL_T take(UINT8_T flag)
{
    BOOL_T result = (s_finished & flag) != 0U;
    s_finished &= ~flag;
    return result;
}

BOOL_T faqiuji_audio_take_record_finished(VOID_T) { return take(FAQIUJI_AUDIO_STATE_RECORDING); }
BOOL_T faqiuji_audio_take_play_finished(VOID_T) { return take(FAQIUJI_AUDIO_STATE_PLAYING); }
