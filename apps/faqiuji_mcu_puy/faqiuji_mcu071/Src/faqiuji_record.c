#include "faqiuji_record.h"
#include "faqiuji_audio_nor.h"
#include "faqiuji_es8311.h"
#include "faqiuji_protocol.h"

#define MAX_SAMPLES (5U * RECORD_RATE)
#define ERASE_END (AUDIO_NOR_BASE + ((256U + 2U * MAX_SAMPLES + 4095U) & ~4095UL))

static int16_t pcm[RECORD_BLOCK];
static uint32_t samples, sector, deadline, last_block;
static uint8_t phase, stop;
static int16_t minimum, maximum;

static void finish(void)
{
  if (phase == 3U) {
    es8311_stop();
    es8311_log_capture();
  }
  phase = 0U;
}

void faqiuji_record_begin(void)
{
  samples = 0U;
  minimum = 32767;
  maximum = -32768;
  stop = 0U;
  sector = AUDIO_NOR_BASE;
  deadline = HAL_GetTick();
  phase = 1U;
}

void faqiuji_record_request_stop(void) { stop = 1U; }

int faqiuji_record_poll(void)
{
  uint32_t n, i;
  int ready;
  HAL_StatusTypeDef ret;
  if (phase == 0U) return -1;
  if (phase != 3U) {
    ret = audio_nor_poll();
    if (ret == HAL_BUSY && HAL_GetTick() - deadline < 1000U) return 0;
    if (ret != HAL_OK || stop) goto failed;
    if (sector < ERASE_END) {
      if (audio_nor_erase(sector) != HAL_OK) goto failed;
      sector += AUDIO_NOR_SECTOR;
      deadline = HAL_GetTick();
      phase = 2U;
      return 0;
    }
    if (es8311_start() != HAL_OK) goto failed;
    phase = 3U;
    faqiuji_protocol_debug_string("Record READY: quiet 1 s, then speak (5 s total)");
    last_block = HAL_GetTick();
    return 0;
  }
  if (!stop && samples < MAX_SAMPLES) {
    n = MAX_SAMPLES - samples;
    if (n > RECORD_BLOCK) n = RECORD_BLOCK;
    ready = es8311_read(pcm, (uint16_t)n);
    if (ready < 0 || HAL_GetTick() - last_block > 200U) goto failed;
    if (ready == 0) return 0;
    last_block = HAL_GetTick();
    for (i = 0U; i < n; ++i) {
      if (pcm[i] < minimum) minimum = pcm[i];
      if (pcm[i] > maximum) maximum = pcm[i];
    }
    if (audio_nor_program(RECORD_DATA_ADDR + samples * 2U, pcm,
                          (uint16_t)(n * 2U)) != HAL_OK) goto failed;
    samples += n;
    if (samples < MAX_SAMPLES) return 0;
  }
  finish();
  if (samples == 0U) return -1;
  {
    const uint32_t header[4] = {RECORD_MAGIC, RECORD_RATE, samples, 2U};
    if (audio_nor_program(AUDIO_NOR_BASE, header, sizeof(header)) != HAL_OK)
      goto failed;
  }
  faqiuji_protocol_debug_string("Record saved: %lu samples, span=%ld",
      (unsigned long)samples, (long)maximum - minimum);
  return 1;
failed:
  faqiuji_protocol_debug_string("Record failed: stage=%u samples=%lu", phase,
                                (unsigned long)samples);
  finish();
  return -1;
}
