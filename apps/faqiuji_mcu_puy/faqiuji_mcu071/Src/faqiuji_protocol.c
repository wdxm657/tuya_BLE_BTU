#include "faqiuji_protocol.h"
#include "faqiuji_audio.h"
#ifdef FAQIUJI_ENABLE_LAUNCHER
#include "gpio_config.h"
#include "faqiuji_launcher.h"
#include "faqiuji_device.h"
#include "faqiuji_ota.h"
#endif

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define FAQIUJI_DEBUG_FORMAT_SIZE 256U

typedef enum
{
  FAQIUJI_RX_WAIT_HEAD = 0,
  FAQIUJI_RX_WAIT_VERSION,
  FAQIUJI_RX_WAIT_CMD,
  FAQIUJI_RX_WAIT_SEQ,
  FAQIUJI_RX_WAIT_LEN,
  FAQIUJI_RX_PAYLOAD,
  FAQIUJI_RX_CRC_LOW,
  FAQIUJI_RX_CRC_HIGH,
} FAQIUJI_RX_STATE_E;

typedef struct
{
  UART_HandleTypeDef *huart;
  FAQIUJI_RX_STATE_E state;
  FAQIUJI_FRAME_T frame;
  uint8_t payload_pos;
  uint8_t crc_low;
} FAQIUJI_PROTOCOL_CTX_T;

static FAQIUJI_PROTOCOL_CTX_T sg_protocol;
static uint8_t sg_event_seq;
static FAQIUJI_USER_CONFIG_T sg_config = {20U, 20U, 0U, 0U, 1U, 0U, 100U};

const FAQIUJI_USER_CONFIG_T *faqiuji_protocol_user_config(void)
{
  return &sg_config;
}

static uint8_t faqiuji_protocol_next_seq(void)
{
  return ++sg_event_seq;
}

static uint16_t faqiuji_crc16(const uint8_t *data, uint16_t len)
{
  uint16_t crc = 0xFFFFU;
  uint16_t i;
  uint8_t bit;

  for (i = 0; i < len; i++) {
    crc ^= data[i];
    for (bit = 0; bit < 8U; bit++) {
      crc = (crc & 1U) ? (uint16_t)((crc >> 1U) ^ 0xA001U)
                       : (uint16_t)(crc >> 1U);
    }
  }
  return crc;
}

static void faqiuji_protocol_reset_parser(void)
{
  sg_protocol.state = FAQIUJI_RX_WAIT_HEAD;
  sg_protocol.payload_pos = 0U;
}

static void faqiuji_protocol_reply(uint8_t cmd, uint8_t seq,
                                   FAQIUJI_STATUS_E status)
{
  uint8_t payload[1] = {(uint8_t)status};
  faqiuji_protocol_send((uint8_t)(cmd | FAQIUJI_RESPONSE_FLAG),
                        seq, payload, sizeof(payload));
}

static FAQIUJI_STATUS_E faqiuji_protocol_config_sync(const FAQIUJI_FRAME_T *frame)
{
  FAQIUJI_USER_CONFIG_T config = sg_config;
  const uint8_t *p = frame->payload;

  if (frame->len != 7U && frame->len != 8U && frame->len != 10U)
    return FAQIUJI_STATUS_BAD_LENGTH;
  config.enabled = p[1];
  config.mode = p[2];
  config.max_count = (uint16_t)p[3] | ((uint16_t)p[4] << 8U);
  config.standby_min = (uint16_t)p[5] | ((uint16_t)p[6] << 8U);
  if (frame->len >= 8U) config.motor_speed = p[7];
  if (frame->len == 10U) {
    config.sound_mode = p[8];
    config.volume = p[9];
  }
  if (p[0] != FAQIUJI_CONFIG_SYNC_VERSION || config.enabled > 1U ||
      config.mode > 2U || config.max_count < 10U || config.max_count > 90U ||
      config.standby_min < 10U || config.standby_min > 30U ||
      config.motor_speed < 1U || config.motor_speed > 100U ||
      config.sound_mode > 1U || config.volume < 1U || config.volume > 100U)
    return FAQIUJI_STATUS_BAD_PAYLOAD;

  sg_config = config;
#ifdef FAQIUJI_ENABLE_LAUNCHER
  faqiuji_device_set_config(config.mode, config.max_count, config.standby_min);
  faqiuji_device_set_motor_speed(config.motor_speed);
  faqiuji_device_set_enabled(config.enabled);
#endif
  return FAQIUJI_STATUS_OK;
}

static void faqiuji_protocol_handle_frame(void)
{
  const FAQIUJI_FRAME_T *frame = &sg_protocol.frame;
  uint8_t status = FAQIUJI_STATUS_OK;
#ifdef FAQIUJI_ENABLE_LAUNCHER
  if (frame->cmd >= FAQIUJI_CMD_OTA_INFO &&
      frame->cmd <= FAQIUJI_CMD_OTA_REBOOT) {
    faqiuji_ota_handle(frame);
    return;
  }
  if (faqiuji_ota_busy() &&
      (frame->cmd == FAQIUJI_CMD_CONTROL_SET ||
       frame->cmd == FAQIUJI_CMD_CONFIG_SYNC)) {
    faqiuji_protocol_reply(frame->cmd, frame->seq, FAQIUJI_STATUS_BUSY);
    return;
  }
#endif
  switch (frame->cmd) {
    case FAQIUJI_CMD_AUDIO_CONTROL:
      status = frame->len == 2U ?
          faqiuji_audio_command(frame->payload[0], frame->payload[1]) :
          FAQIUJI_STATUS_BAD_LENGTH;
      faqiuji_protocol_reply(frame->cmd, frame->seq, (FAQIUJI_STATUS_E)status);
      if (status == FAQIUJI_STATUS_OK) faqiuji_audio_report();
      break;
    case FAQIUJI_CMD_PING:
      if (frame->len != 0U) {
        status = FAQIUJI_STATUS_BAD_LENGTH;
      }

      faqiuji_protocol_reply(frame->cmd, frame->seq, (FAQIUJI_STATUS_E)status);
      break;

    case (FAQIUJI_CMD_PING | FAQIUJI_RESPONSE_FLAG):
      /* A PING response is not a request and must never be answered again. */
      break;

#ifdef FAQIUJI_ENABLE_LAUNCHER
    case FAQIUJI_CMD_CONFIG_SET:
      {
        uint16_t max_count = 0U;
        uint16_t standby_min = 0U;
      if (frame->len != 5U || frame->payload[0] > 2U) {
        status = FAQIUJI_STATUS_BAD_PAYLOAD;
      } else {
        max_count = (uint16_t)frame->payload[1] |
                    ((uint16_t)frame->payload[2] << 8U);
        standby_min = (uint16_t)frame->payload[3] |
                      ((uint16_t)frame->payload[4] << 8U);
        faqiuji_device_set_config(frame->payload[0], max_count, standby_min);
      }
      faqiuji_protocol_debug_string(
          "CMD CONFIG_SET len=%u mode=%u max=%u standby=%u status=%u",
          frame->len, frame->len == 5U ? frame->payload[0] : 0U,
          max_count, standby_min, status);
      faqiuji_protocol_reply(frame->cmd, frame->seq, (FAQIUJI_STATUS_E)status);
      }
      break;

    case FAQIUJI_CMD_CONTROL_SET:
      if (frame->len != 1U) {
        status = FAQIUJI_STATUS_BAD_LENGTH;
      } else {
        faqiuji_device_set_enabled(frame->payload[0] != 0U);
      }
      faqiuji_protocol_debug_string("CMD CONTROL_SET enabled=%u status=%u",
                                    frame->len == 1U ? frame->payload[0] : 0U,
                                    status);
      faqiuji_protocol_reply(frame->cmd, frame->seq, (FAQIUJI_STATUS_E)status);
      break;

    case FAQIUJI_CMD_DUTY_SET:
      if (frame->len != 1U || frame->payload[0] < 1U ||
          frame->payload[0] > 100U) {
        status = FAQIUJI_STATUS_BAD_PAYLOAD;
      } else {
        faqiuji_device_set_motor_speed(frame->payload[0]);
      }
      faqiuji_protocol_debug_string("CMD DUTY_SET speed=%u status=%u",
                                    frame->len == 1U ? frame->payload[0] : 0U,
                                    status);
      faqiuji_protocol_reply(frame->cmd, frame->seq, (FAQIUJI_STATUS_E)status);
      break;

#endif
    case FAQIUJI_CMD_CONFIG_SYNC:
      status = faqiuji_protocol_config_sync(frame);
      faqiuji_protocol_reply(frame->cmd, frame->seq, (FAQIUJI_STATUS_E)status);
      if (status == FAQIUJI_STATUS_OK) {
        faqiuji_protocol_debug_string(
            "CMD CONFIG_SYNC en=%u mode=%u n=%u min=%u speed=%u sound=%u vol=%u",
            sg_config.enabled, sg_config.mode, sg_config.max_count,
            sg_config.standby_min, sg_config.motor_speed,
            sg_config.sound_mode, sg_config.volume);
      }
      break;

    default:
      if ((frame->cmd & FAQIUJI_RESPONSE_FLAG) != 0U) break;
      faqiuji_protocol_debug_string("CMD UNKNOWN cmd=0x%02X len=%u",
                                    frame->cmd, frame->len);
      faqiuji_protocol_reply(frame->cmd, frame->seq,
                             FAQIUJI_STATUS_UNKNOWN_CMD);
      break;
  }
}

static void faqiuji_protocol_frame_done(uint8_t crc_high)
{
  uint8_t crc_data[4U + FAQIUJI_MAX_PAYLOAD];
  uint16_t expected_crc;
  uint16_t received_crc;

  crc_data[0] = FAQIUJI_FRAME_VERSION;
  crc_data[1] = sg_protocol.frame.cmd;
  crc_data[2] = sg_protocol.frame.seq;
  crc_data[3] = sg_protocol.frame.len;
  memcpy(&crc_data[4], sg_protocol.frame.payload, sg_protocol.frame.len);

  expected_crc = faqiuji_crc16(crc_data,
                               (uint16_t)(4U + sg_protocol.frame.len));
  received_crc = (uint16_t)sg_protocol.crc_low |
                 ((uint16_t)crc_high << 8U);

  if (expected_crc == received_crc) {
    faqiuji_protocol_handle_frame();
  }
  faqiuji_protocol_reset_parser();
}

void faqiuji_protocol_init(UART_HandleTypeDef *huart)
{
  memset(&sg_protocol, 0, sizeof(sg_protocol));
  sg_protocol.huart = huart;
  sg_protocol.state = FAQIUJI_RX_WAIT_HEAD;
  sg_event_seq = 0U;
}

void faqiuji_protocol_ready(void)
{
  faqiuji_protocol_send(FAQIUJI_CMD_READY, faqiuji_protocol_next_seq(), NULL, 0U);
}

void faqiuji_protocol_input(uint8_t value)
{
  switch (sg_protocol.state) {
    case FAQIUJI_RX_WAIT_HEAD:
      if (value == FAQIUJI_FRAME_HEAD) {
        sg_protocol.state = FAQIUJI_RX_WAIT_VERSION;
      }
      break;

    case FAQIUJI_RX_WAIT_VERSION:
      if (value == FAQIUJI_FRAME_VERSION) {
        sg_protocol.state = FAQIUJI_RX_WAIT_CMD;
      } else {
        faqiuji_protocol_reset_parser();
      }
      break;

    case FAQIUJI_RX_WAIT_CMD:
      sg_protocol.frame.cmd = value;
      sg_protocol.state = FAQIUJI_RX_WAIT_SEQ;
      break;

    case FAQIUJI_RX_WAIT_SEQ:
      sg_protocol.frame.seq = value;
      sg_protocol.state = FAQIUJI_RX_WAIT_LEN;
      break;

    case FAQIUJI_RX_WAIT_LEN:
      sg_protocol.frame.len = value;
      sg_protocol.payload_pos = 0U;
      if (value > FAQIUJI_MAX_PAYLOAD) {
        faqiuji_protocol_reset_parser();
      } else if (value == 0U) {
        sg_protocol.state = FAQIUJI_RX_CRC_LOW;
      } else {
        sg_protocol.state = FAQIUJI_RX_PAYLOAD;
      }
      break;

    case FAQIUJI_RX_PAYLOAD:
      sg_protocol.frame.payload[sg_protocol.payload_pos++] = value;
      if (sg_protocol.payload_pos >= sg_protocol.frame.len) {
        sg_protocol.state = FAQIUJI_RX_CRC_LOW;
      }
      break;

    case FAQIUJI_RX_CRC_LOW:
      sg_protocol.crc_low = value;
      sg_protocol.state = FAQIUJI_RX_CRC_HIGH;
      break;

    case FAQIUJI_RX_CRC_HIGH:
      faqiuji_protocol_frame_done(value);
      break;

    default:
      faqiuji_protocol_reset_parser();
      break;
  }
}

void faqiuji_protocol_send(uint8_t cmd, uint8_t seq,
                           const uint8_t *payload, uint8_t len)
{
  uint8_t tx[7U + FAQIUJI_MAX_PAYLOAD];
  uint16_t crc;

  if (sg_protocol.huart == NULL || len > FAQIUJI_MAX_PAYLOAD ||
      (len != 0U && payload == NULL)) {
    return;
  }


  tx[0] = FAQIUJI_FRAME_HEAD;
  tx[1] = FAQIUJI_FRAME_VERSION;
  tx[2] = cmd;
  tx[3] = seq;
  tx[4] = len;
  if (len != 0U) {
    memcpy(&tx[5], payload, len);
  }

  crc = faqiuji_crc16(&tx[1], (uint16_t)(4U + len));
  tx[5U + len] = (uint8_t)crc;
  tx[6U + len] = (uint8_t)(crc >> 8U);

  (void)HAL_UART_Transmit(sg_protocol.huart, tx, (uint16_t)(7U + len), 100U);
}

void faqiuji_protocol_key_event(uint8_t pressed)
{
  uint8_t payload = pressed ? 1U : 0U;
  if (sg_protocol.huart == NULL) {
    return;
  }
  faqiuji_protocol_send(FAQIUJI_CMD_KEY_EVENT, faqiuji_protocol_next_seq(),
                        &payload, 1U);
}

void faqiuji_protocol_audio_state(uint8_t flags, uint8_t file)
{
  const uint8_t payload[] = {flags, file};
  faqiuji_protocol_send(FAQIUJI_CMD_AUDIO_STATE, faqiuji_protocol_next_seq(),
                        payload, sizeof(payload));
}

void faqiuji_protocol_debug_string(const char *format, ...)
{
  char message[FAQIUJI_DEBUG_FORMAT_SIZE];
  va_list args;
  int formatted_len;
  uint16_t remaining;
  const uint8_t *cursor;
  uint8_t chunk_len;

  if (sg_protocol.huart == NULL || format == NULL) {
    return;
  }

  va_start(args, format);
  formatted_len = vsnprintf(message, sizeof(message), format, args);
  va_end(args);

  if (formatted_len < 0) {
    return;
  }
  if (formatted_len >= (int)sizeof(message)) {
    formatted_len = (int)sizeof(message) - 1;
  }

  cursor = (const uint8_t *)message;
  remaining = (uint16_t)formatted_len;
  if (remaining == 0U) {
    faqiuji_protocol_send(FAQIUJI_CMD_DEBUG_STRING, faqiuji_protocol_next_seq(),
                          NULL, 0U);
    return;
  }

  while (remaining != 0U) {
    chunk_len = (remaining > FAQIUJI_MAX_PAYLOAD) ?
                FAQIUJI_MAX_PAYLOAD : (uint8_t)remaining;
    faqiuji_protocol_send(FAQIUJI_CMD_DEBUG_STRING, faqiuji_protocol_next_seq(),
                          cursor, chunk_len);
    cursor += chunk_len;
    remaining -= chunk_len;
  }
}

void faqiuji_protocol_status_event(FAQIUJI_EVENT_TYPE_E type,
                                   const uint8_t *data, uint8_t len)
{
  uint8_t payload[FAQIUJI_MAX_PAYLOAD];

  if (len > (FAQIUJI_MAX_PAYLOAD - 1U)) {
    return;
  }
  payload[0] = (uint8_t)type;
  if (len != 0U && data != NULL) {
    memcpy(&payload[1], data, len);
  }
  faqiuji_protocol_send(FAQIUJI_CMD_STATUS_EVENT, faqiuji_protocol_next_seq(),
                        payload, (uint8_t)(len + 1U));
}
