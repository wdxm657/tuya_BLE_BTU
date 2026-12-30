#ifndef FAQIUJI_AUDIO_H
#define FAQIUJI_AUDIO_H

#include "tuya_cloud_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define FAQIUJI_AUDIO_FACTORY_SOUND_1 0U
#define FAQIUJI_AUDIO_FACTORY_SOUND_2 1U
#define FAQIUJI_AUDIO_USER_FILE_ID 2U
OPERATE_RET faqiuji_audio_play_start(UINT8_T file_id);
OPERATE_RET faqiuji_audio_preview_start(UINT8_T file_id);
OPERATE_RET faqiuji_audio_stop(VOID_T);
OPERATE_RET faqiuji_audio_set_volume(UINT8_T volume);
UINT8_T faqiuji_audio_get_volume(VOID_T);
BOOL_T faqiuji_audio_take_play_finished(VOID_T);
BOOL_T faqiuji_audio_is_playing(VOID_T);
BOOL_T faqiuji_audio_is_playing_file(UINT8_T file_id);
OPERATE_RET faqiuji_audio_record_start(UINT8_T file_id);
OPERATE_RET faqiuji_audio_record_stop(VOID_T);
VOID_T faqiuji_audio_record_request_stop(VOID_T);
BOOL_T faqiuji_audio_is_recording(VOID_T);
BOOL_T faqiuji_audio_take_record_finished(VOID_T);
OPERATE_RET faqiuji_audio_clear_recording(VOID_T);
OPERATE_RET faqiuji_audio_record_and_play(VOID_T);
OPERATE_RET faqiuji_audio_play_preset(VOID_T);
typedef enum {
    FAQIUJI_AUDIO_KEY_TOGGLE_TEST = 0,
    FAQIUJI_AUDIO_KEY_SHORT,
    FAQIUJI_AUDIO_KEY_PRESET
} FAQIUJI_AUDIO_KEY_E;
OPERATE_RET faqiuji_audio_test_key(FAQIUJI_AUDIO_KEY_E action);
VOID_T faqiuji_audio_update_state(UINT8_T flags, UINT8_T file);
VOID_T faqiuji_audio_ack(UINT8_T seq, UINT8_T status);
VOID_T faqiuji_audio_process(VOID_T);

#ifdef __cplusplus
}
#endif

#endif
