#include "faqiuji_record.h"
#include "faqiuji_audio_nor.h"
#include "faqiuji_es8311.h"
#include "faqiuji_protocol.h"
#include <string.h>

#define MAX_SAMPLES (5U * RECORD_RATE)
#define RECORD_PCM_GAIN 3
#define ERASE_END (AUDIO_NOR_BASE + ((256U + 2U * MAX_SAMPLES + 4095U) & ~4095UL))
#define EXPORT_MAX_SAMPLES ((RECORD_EXPORT_END - RECORD_EXPORT_BASE - 16U) / 2U)

static int16_t pcm[RECORD_BLOCK];
static uint32_t samples, sector, deadline, last_block;
static uint8_t phase, stop;
static int16_t minimum, maximum;
static uint32_t export_page[FLASH_PAGE_SIZE / sizeof(uint32_t)];
static uint32_t export_samples, export_offset;

static HAL_StatusTypeDef write_export_page(uint32_t offset)
{
  uint32_t addr = RECORD_EXPORT_BASE + offset;
  uint32_t failed_page;
  FLASH_EraseInitTypeDef erase = {0};
  HAL_StatusTypeDef ret;
  erase.TypeErase = FLASH_TYPEERASE_PAGEERASE;
  erase.PageAddress = addr;
  erase.NbPages = 1U;
  if (HAL_FLASH_Unlock() != HAL_OK) return HAL_ERROR;
  ret = HAL_FLASH_Erase(&erase, &failed_page);
  if (ret == HAL_OK) ret = HAL_FLASH_PageProgram(addr, export_page);
  (void)HAL_FLASH_Lock();
  if (ret == HAL_OK && memcmp((const void *)addr, export_page, FLASH_PAGE_SIZE) != 0)
    ret = HAL_ERROR;
  return ret;
}

static int poll_export(void)
{
  uint32_t total = 16U + export_samples * 2U;
  uint32_t offset = export_offset;
  uint32_t len;
  memset(export_page, 0xFF, sizeof(export_page));
  if (offset < total) {
    len = total - offset;
    if (len > FLASH_PAGE_SIZE) len = FLASH_PAGE_SIZE;
    if (audio_nor_read(RECORD_DATA_ADDR + offset - 16U, export_page,
                       (uint16_t)len) != HAL_OK || write_export_page(offset) != HAL_OK)
      goto failed;
    export_offset += FLASH_PAGE_SIZE;
    return 0;
  }
  /* Commit the header last so SWD cannot export a partially copied clip. */
  export_page[0] = RECORD_MAGIC;
  export_page[1] = RECORD_RATE;
  export_page[2] = export_samples;
  export_page[3] = 2U;
  len = total < FLASH_PAGE_SIZE ? total : FLASH_PAGE_SIZE;
  if (audio_nor_read(RECORD_DATA_ADDR, &export_page[4], (uint16_t)(len - 16U)) != HAL_OK ||
      write_export_page(0U) != HAL_OK) goto failed;
  faqiuji_protocol_debug_string("Record export READY: %lu samples at %u Hz",
      (unsigned long)export_samples, RECORD_RATE);
  phase = 0U;
  return 1;
failed:
  faqiuji_protocol_debug_string("Record export failed: offset=%lu", (unsigned long)offset);
  phase = 0U;
  return 1; /* External recording is still playable. */
}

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
  if (phase == 4U) return poll_export();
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
    faqiuji_protocol_debug_string("Record READY: quiet 1s, normal 2s, loud 2s");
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
      int32_t amplified = (int32_t)pcm[i] * RECORD_PCM_GAIN;
      if (amplified > INT16_MAX) amplified = INT16_MAX;
      if (amplified < INT16_MIN) amplified = INT16_MIN;
      pcm[i] = (int16_t)amplified;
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
  faqiuji_protocol_debug_string("Record saved: %lu samples raw span=%ld gain=%ux",
      (unsigned long)samples, (long)maximum - minimum, (unsigned)RECORD_PCM_GAIN);
  /* Invalidate any previous internal clip before updating its payload. */
  memset(export_page, 0xFF, sizeof(export_page));
  if (write_export_page(0U) != HAL_OK) {
    faqiuji_protocol_debug_string("Record export failed: header invalidate");
    return 1;
  }
  export_samples = samples < EXPORT_MAX_SAMPLES ? samples : EXPORT_MAX_SAMPLES;
  export_offset = FLASH_PAGE_SIZE;
  phase = 4U;
  return 0;
failed:
  faqiuji_protocol_debug_string("Record failed: stage=%u samples=%lu", phase,
                                (unsigned long)samples);
  finish();
  return -1;
}
