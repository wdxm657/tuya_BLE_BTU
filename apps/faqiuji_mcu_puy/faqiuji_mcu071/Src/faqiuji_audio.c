#include "faqiuji_audio.h"
#include "faqiuji_audio_nor.h"
#include "faqiuji_es8311.h"
#include "faqiuji_protocol.h"
#include "faqiuji_record.h"
#include "gpio_config.h"

#define PRESET_BASE 0x08008000UL
#define PRESET_END  0x08020000UL
#define PWM_PERIOD 192U
#define RING_SIZE 1024U
#define USER_FILE 2U
#define PRESET_FILE 3U
#define RECORD_PLAYBACK_GAIN 32

enum { IDLE, RECORDING, PLAYING, CLEARING };
static uint8_t state, file, repeat, next_repeat, next_file = 0xFFU, volume = 50U;
static uint32_t rate, count, loaded, gap, clear_sector, clear_at;
static uint16_t ring[RING_SIZE];
static volatile uint32_t head, tail;
static volatile uint8_t running, exhausted, underrun;
static uint8_t raw[256];

static void amp(GPIO_PinState level)
{
  HAL_GPIO_WritePin(GPIOF, CH10D_CTRL1, level);
  HAL_GPIO_WritePin(GPIOA, CH10D_CTRL2, level);
}

static void mute(void)
{
  TIM6->CR1 = 0U;
  running = 0U;
  TIM17->CCR1 = PWM_PERIOD / 2U;
  amp(GPIO_PIN_RESET);
  TIM17->CCR1 = 0U;
}

void faqiuji_audio_init(void)
{
  GPIO_InitTypeDef gpio = {0};
  uint32_t id;
  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_GPIOB_CLK_ENABLE();
  __HAL_RCC_GPIOF_CLK_ENABLE();
  __HAL_RCC_TIM17_CLK_ENABLE();
  __HAL_RCC_TIM6_CLK_ENABLE();
  amp(GPIO_PIN_RESET);
  gpio.Mode = GPIO_MODE_OUTPUT_PP;
  gpio.Pin = CH10D_CTRL1;
  HAL_GPIO_Init(GPIOF, &gpio);
  gpio.Pin = CH10D_CTRL2;
  HAL_GPIO_Init(GPIOA, &gpio);
  gpio.Pin = GPIO_PIN_9;
  gpio.Mode = GPIO_MODE_AF_PP;
  gpio.Speed = GPIO_SPEED_FREQ_HIGH;
  gpio.Alternate = GPIO_AF2_TIM17;
  HAL_GPIO_Init(GPIOB, &gpio);
  TIM17->PSC = 0U;
  TIM17->ARR = PWM_PERIOD - 1U;
  TIM17->CCMR1 = TIM_CCMR1_OC1M_1 | TIM_CCMR1_OC1M_2 | TIM_CCMR1_OC1PE;
  TIM17->CCER = TIM_CCER_CC1E;
  TIM17->BDTR = TIM_BDTR_MOE;
  TIM17->EGR = TIM_EGR_UG;
  TIM17->CR1 = TIM_CR1_CEN;
  HAL_NVIC_SetPriority(TIM6_LPTIM1_DAC_IRQn, 1U, 0U);
  HAL_NVIC_EnableIRQ(TIM6_LPTIM1_DAC_IRQn);
  id = audio_nor_init();
  faqiuji_protocol_debug_string("F071 audio ready: NOR JEDEC=%06lx", (unsigned long)id);
}

void faqiuji_audio_report(void)
{
  faqiuji_protocol_audio_state(state == RECORDING ? 1U : state == PLAYING ? 2U : 0U, file);
}

void faqiuji_audio_sample_irq(void)
{
  TIM6->SR = 0U;
  if (!running) return;
  if (tail != head) {
    TIM17->CCR1 = ring[tail & (RING_SIZE - 1U)];
    ++tail;
  } else {
    TIM17->CCR1 = PWM_PERIOD / 2U;
    TIM6->CR1 = 0U;
    underrun = !exhausted;
    running = 0U;
  }
}

static int open_file(void)
{
  uint32_t h[4];
  if (file == USER_FILE) {
    if (audio_nor_poll() != HAL_OK ||
        audio_nor_read(AUDIO_NOR_BASE, h, sizeof(h)) != HAL_OK ||
        h[1] != RECORD_RATE || h[3] != 2U || h[2] > 5U * RECORD_RATE) return 0;
  } else {
    const volatile uint32_t *p = (const volatile uint32_t *)PRESET_BASE;
    unsigned i;
    for (i = 0; i < 4U; ++i) h[i] = p[i];
    if (h[1] != 16000U || h[3] != 1U || h[2] > PRESET_END - PRESET_BASE - 16U) return 0;
  }
  if (h[0] != RECORD_MAGIC || h[2] == 0U) return 0;
  count = h[2];
  rate = h[1];
  loaded = head = tail = 0U;
  exhausted = underrun = 0U;
  return 1;
}

static int fill(void)
{
  unsigned n = (unsigned)(count - loaded), i;
  uint32_t write = head;
  if (n > 128U) n = 128U;
  if (n == 0U) return 1;
  if (head - tail > RING_SIZE - n) return 1;
  if (file == USER_FILE && audio_nor_read(RECORD_DATA_ADDR + 2U * loaded,
                                        raw, (uint16_t)(2U * n)) != HAL_OK) return 0;
  for (i = 0U; i < n; ++i) {
    int32_t pcm;
    uint32_t edge = loaded + i;
    if (edge > count - 1U - edge) edge = count - 1U - edge;
    if (file == USER_FILE) {
      pcm = (int16_t)((uint16_t)raw[2U*i] | ((uint16_t)raw[2U*i+1U] << 8U));
      pcm *= RECORD_PLAYBACK_GAIN;
      if (pcm > 32767) pcm = 32767;
      if (pcm < -32768) pcm = -32768;
    }
    else pcm = ((int32_t)*(const uint8_t *)(PRESET_BASE + 16U + loaded + i) - 128) * 256;
    if (edge < 128U) pcm = pcm * (int32_t)edge / 128;
    pcm = pcm * volume / 100;
    ring[write++ & (RING_SIZE - 1U)] = (uint16_t)((pcm + 32768) * PWM_PERIOD / 65536);
  }
  loaded += n;
  __DMB();
  head = write;
  if (loaded == count) exhausted = 1U;
  return 1;
}

static void start(uint8_t id, uint8_t loop)
{
  mute();
  file = id;
  repeat = loop;
  rate = 0U;
  gap = HAL_GetTick();
  state = PLAYING;
}

uint8_t faqiuji_audio_command(uint8_t command, uint8_t value)
{
  switch (command) {
    case 1U: case 7U:
      if (value != USER_FILE) return FAQIUJI_STATUS_BAD_PAYLOAD;
      if (state == RECORDING || state == CLEARING) return FAQIUJI_STATUS_BUSY;
      mute(); file = USER_FILE; next_file = command == 7U ? USER_FILE : 0xFFU;
      next_repeat = 1U;
      faqiuji_record_begin(); state = RECORDING; break;
    case 2U:
      if (state == RECORDING) { next_file = 0xFFU; faqiuji_record_request_stop(); }
      break;
    case 3U: case 8U:
      if (command == 3U && value != USER_FILE) return FAQIUJI_STATUS_BAD_PAYLOAD;
      if (state == CLEARING) return FAQIUJI_STATUS_BUSY;
      if (command == 8U) value = PRESET_FILE;
      if (state == RECORDING) {
        next_file = value;
        next_repeat = command == 8U;
        faqiuji_record_request_stop();
      }
      else start(value, command == 8U);
      break;
    case 4U:
      if (state == PLAYING) { mute(); state = IDLE; }
      next_file = 0xFFU;
      break;
    case 5U:
      if (value > 100U) return FAQIUJI_STATUS_BAD_PAYLOAD;
      volume = value; break;
    case 6U:
      if (state == RECORDING || state == CLEARING) return FAQIUJI_STATUS_BUSY;
      mute(); state = CLEARING; clear_sector = AUDIO_NOR_BASE; clear_at = HAL_GetTick(); break;
    default: return FAQIUJI_STATUS_UNKNOWN_CMD;
  }
  return FAQIUJI_STATUS_OK;
}

void faqiuji_audio_poll(void)
{
  if (state == RECORDING) {
    int ret = faqiuji_record_poll();
    if (ret != 0) {
      if (next_file != 0xFFU && (ret > 0 || next_file != USER_FILE))
        start(next_file, next_repeat);
      else state = IDLE;
      next_file = 0xFFU;
      faqiuji_audio_report();
    }
  } else if (state == PLAYING) {
    if (rate == 0U) {
      if ((int32_t)(HAL_GetTick() - gap) < 0) return;
      if (!open_file()) goto play_error;
      while (!exhausted && head < 512U) if (!fill()) goto play_error;
      faqiuji_protocol_debug_string("PWM: file=%u rate=%lu samples=%lu", file,
          (unsigned long)rate, (unsigned long)count);
      TIM17->CCR1 = PWM_PERIOD / 2U;
      amp(GPIO_PIN_SET);
      TIM6->PSC = 0U;
      TIM6->ARR = HAL_RCC_GetPCLK1Freq() / rate - 1U;
      TIM6->EGR = TIM_EGR_UG;
      TIM6->SR = 0U;
      TIM6->DIER = TIM_DIER_UIE;
      running = 1U;
      TIM6->CR1 = TIM_CR1_CEN;
    } else if (running) {
      if (!fill()) goto play_error;
    } else {
      if (underrun) goto play_error;
      mute();
      if (repeat) { rate = 0U; gap = HAL_GetTick() + 2000U; }
      else { state = IDLE; faqiuji_audio_report(); }
    }
  } else if (state == CLEARING) {
    HAL_StatusTypeDef ret = audio_nor_poll();
    if (ret == HAL_BUSY && HAL_GetTick() - clear_at < 1000U) return;
    if (ret != HAL_OK) goto clear_error;
    if (clear_sector >= AUDIO_NOR_END) {
      state = IDLE;
      faqiuji_protocol_debug_string("Recording cleared");
    } else {
      if (audio_nor_erase(clear_sector) != HAL_OK) goto clear_error;
      clear_sector += AUDIO_NOR_SECTOR;
      clear_at = HAL_GetTick();
    }
  }
  return;
play_error:
  mute(); state = IDLE;
  faqiuji_protocol_debug_string("Playback failed: file=%u underrun=%u", file, underrun);
  faqiuji_audio_report();
  return;
clear_error:
  state = IDLE;
  faqiuji_protocol_debug_string("Clear recording failed");
}
