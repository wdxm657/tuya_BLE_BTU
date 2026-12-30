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
#define PWM_PLAYBACK_VOLUME_PERCENT 50
#define PWM_CYCLES_PER_SAMPLE 8U
#define PWM_DMA_HALF 1024U

enum { IDLE, RECORDING, PLAYING, CLEARING };
enum { TEST_OFF = 0, TEST_VOLUME_50 = 4, TEST_VOLUME_35, TEST_VOLUME_25 };
enum { PLAY_OK, PLAY_OPEN, PLAY_FLASH_READ, PLAY_DMA_TRANSFER, PLAY_DMA_LATE };
enum { KEY_TOGGLE_TEST, KEY_SHORT, KEY_PRESET };
static volatile uint8_t state;
static uint8_t file, repeat, next_repeat, next_file = 0xFFU;
static uint8_t test_step, test_active;
static uint32_t test_started_at;
static uint8_t pwm_error;
static volatile uint32_t pwm_irq_overruns;
static uint16_t pwm_dma_buffer[2U * PWM_DMA_HALF];
static uint32_t dma_cycles;
static volatile uint8_t playback_error;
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

static void stop_pwm_dma(void)
{
  TIM17->DIER = 0U;
  DMA1_Channel1->CCR = 0U;
  DMA1->IFCR = DMA_IFCR_CGIF1;
}

static void mute(void)
{
  TIM6->CR1 = 0U;
  running = 0U;
  stop_pwm_dma();
  test_active = 0U;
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
  __HAL_RCC_DMA_CLK_ENABLE();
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
  HAL_NVIC_SetPriority(DMA1_Channel1_IRQn, 0U, 0U);
  HAL_NVIC_EnableIRQ(DMA1_Channel1_IRQn);
  id = audio_nor_init();
  faqiuji_protocol_debug_string("F071 audio ready: NOR JEDEC=%06lx", (unsigned long)id);
}

void faqiuji_audio_report(void)
{
  faqiuji_protocol_audio_state(state == RECORDING ? 1U : state == PLAYING ? 2U : 0U, file);
}

static __forceinline void output_sample(void)
{
  if (!running) return;
  if (tail != head) {
    uint16_t duty = ring[tail & (RING_SIZE - 1U)];
    ++tail;
    TIM17->CCR1 = duty >> 8U;
  } else {
    TIM17->CCR1 = PWM_PERIOD / 2U;
    TIM6->CR1 = 0U;
    TIM17->DIER = 0U;
    underrun = !exhausted;
    running = 0U;
  }
}

void faqiuji_audio_sample_irq(void)
{
  if (!(TIM6->SR & TIM_SR_UIF)) return;
  TIM6->SR = 0U;
  output_sample();
  if (TIM6->SR & TIM_SR_UIF) ++pwm_irq_overruns;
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

static unsigned playback_volume(void)
{
  if (test_active == TEST_VOLUME_35) return 35U;
  if (test_active == TEST_VOLUME_25) return 25U;
  return PWM_PLAYBACK_VOLUME_PERCENT;
}

static int fill(void)
{
  unsigned n = (unsigned)(count - loaded), i;
  uint32_t write = head;
  int32_t volume = (int32_t)playback_volume();
  if (n > 128U) n = 128U;
  if (n == 0U) return 1;
  if (head - tail > RING_SIZE - n) return 1;
  if (file == USER_FILE && audio_nor_read(RECORD_DATA_ADDR + 2U * loaded,
                                        raw, (uint16_t)(2U * n)) != HAL_OK) {
    playback_error = PLAY_FLASH_READ;
    return 0;
  }
  for (i = 0U; i < n; ++i) {
    int32_t pcm;
    uint32_t edge = loaded + i;
    if (edge > count - 1U - edge) edge = count - 1U - edge;
    if (file == USER_FILE) {
      pcm = (int16_t)((uint16_t)raw[2U*i] | ((uint16_t)raw[2U*i+1U] << 8U));
    }
    else pcm = ((int32_t)*(const uint8_t *)(PRESET_BASE + 16U + loaded + i) - 128) * 256;
    if (edge < 128U) pcm = pcm * (int32_t)edge / 128;
    pcm = pcm * volume / 100;
    ring[write++ & (RING_SIZE - 1U)] = (uint16_t)(((pcm + 32768) * PWM_PERIOD) >> 8U);
  }
  loaded += n;
  __DMB();
  head = write;
  if (loaded == count) exhausted = 1U;
  return 1;
}

static int pwm_dma_refill(uint16_t *out)
{
  unsigned i, j;
  for (i = 0U; i < PWM_DMA_HALF; i += PWM_CYCLES_PER_SAMPLE) {
    uint16_t duty = (PWM_PERIOD / 2U) << 8U;
    if (tail < count) {
      if (tail == head) { underrun = 1U; return 0; }
      duty = ring[tail++ & (RING_SIZE - 1U)];
    }
    for (j = 0U; j < PWM_CYCLES_PER_SAMPLE; ++j) {
      uint16_t step = duty + pwm_error;
      pwm_error = (uint8_t)step;
      out[i + j] = step >> 8U;
    }
  }
  __DMB();
  return 1;
}

static int pwm_dma_start(void)
{
  DMA_HandleTypeDef map = {0};
  stop_pwm_dma();
  dma_cycles = 0U;
  if (!pwm_dma_refill(pwm_dma_buffer) ||
      !pwm_dma_refill(pwm_dma_buffer + PWM_DMA_HALF)) return 0;
  map.Instance = DMA1_Channel1;
  HAL_DMA_ChannelMap(&map, DMA_CHANNEL_MAP_TIM17_UP);
  DMA1_Channel1->CPAR = (uint32_t)&TIM17->CCR1;
  DMA1_Channel1->CMAR = (uint32_t)pwm_dma_buffer;
  DMA1_Channel1->CNDTR = 2U * PWM_DMA_HALF;
  HAL_NVIC_ClearPendingIRQ(DMA1_Channel1_IRQn);
  running = 1U;
  DMA1_Channel1->CCR = DMA_CCR_DIR | DMA_CCR_MINC | DMA_CCR_CIRC |
                       DMA_CCR_MSIZE_0 | DMA_CCR_PSIZE_0 | DMA_CCR_PL_1 |
                       DMA_CCR_HTIE | DMA_CCR_TCIE | DMA_CCR_TEIE | DMA_CCR_EN;
  TIM17->DIER = TIM_DIER_UDE;
  return 1;
}

void DMA1_Channel1_IRQHandler(void)
{
  const uint32_t boundary = DMA_ISR_HTIF1 | DMA_ISR_TCIF1;
  uint32_t flags = DMA1->ISR;
  uint32_t expected = (dma_cycles & PWM_DMA_HALF) ? DMA_ISR_TCIF1 : DMA_ISR_HTIF1;
  if (!running) { DMA1->IFCR = DMA_IFCR_CGIF1; return; }
  if (flags & DMA_ISR_TEIF1) { playback_error = PLAY_DMA_TRANSFER; goto stop; }
  if (!(flags & boundary)) return;
  if ((flags & boundary) != expected) goto late;
  DMA1->IFCR = expected == DMA_ISR_HTIF1 ? DMA_IFCR_CHTIF1 : DMA_IFCR_CTCIF1;
  dma_cycles += PWM_DMA_HALF;
  /* One extra cycle is required for the final DMA write to latch. */
  if (dma_cycles > count * PWM_CYCLES_PER_SAMPLE) goto stop;
  /* Only copy/quantize RAM here; SPI reads stay in the main loop. */
  if (!pwm_dma_refill(pwm_dma_buffer + (expected == DMA_ISR_HTIF1 ? 0U : PWM_DMA_HALF)))
    goto stop;
  if (DMA1->ISR & boundary) goto late;
  return;
late:
  playback_error = PLAY_DMA_LATE;
stop:
  stop_pwm_dma();
  TIM17->CCR1 = PWM_PERIOD / 2U;
  running = 0U;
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

static void start_sample_timer(uint32_t sample_rate)
{
  TIM6->PSC = 0U;
  TIM6->ARR = HAL_RCC_GetPCLK1Freq() / sample_rate - 1U;
  TIM6->EGR = TIM_EGR_UG;
  TIM6->SR = 0U;
  HAL_NVIC_ClearPendingIRQ(TIM6_LPTIM1_DAC_IRQn);
  TIM6->DIER = TIM_DIER_UIE;
  running = 1U;
  TIM6->CR1 = TIM_CR1_CEN;
}

static void start_test(uint8_t step)
{
  start(USER_FILE, 0U);
  test_step = test_active = step;
}

static uint8_t test_key(uint8_t key)
{
  switch (key) {
    case KEY_SHORT:
      if (test_step == TEST_OFF) return faqiuji_audio_command(7U, USER_FILE);
      if (state == RECORDING || state == CLEARING) return FAQIUJI_STATUS_BUSY;
      start_test(test_step == TEST_VOLUME_25 ? TEST_VOLUME_50 : test_step + 1U);
      break;
    case KEY_PRESET:
      if (test_step == TEST_OFF) return faqiuji_audio_command(8U, 0U);
      break;
    case KEY_TOGGLE_TEST:
      if (state == RECORDING || state == CLEARING) return FAQIUJI_STATUS_BUSY;
      if (test_step != TEST_OFF) {
        test_step = TEST_OFF;
        start(PRESET_FILE, 1U);
      } else start_test(TEST_VOLUME_50);
      break;
    default: return FAQIUJI_STATUS_BAD_PAYLOAD;
  }
  return FAQIUJI_STATUS_OK;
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
      /* Accept legacy volume commands; this build uses a fixed level. */
      break;
    case 6U:
      if (state == RECORDING || state == CLEARING) return FAQIUJI_STATUS_BUSY;
      mute(); state = CLEARING; clear_sector = AUDIO_NOR_BASE; clear_at = HAL_GetTick(); break;
    case 9U: return test_key(value);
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
      playback_error = PLAY_OK;
      if (!open_file()) { playback_error = PLAY_OPEN; goto play_error; }
      while (!exhausted && head < (test_active ? RING_SIZE : 512U))
        if (!fill()) goto play_error;
      pwm_error = 0U;
      pwm_irq_overruns = 0U;
      if (test_active)
        faqiuji_protocol_debug_string("PWM test %u: DMA x8 vol=%u%% n=%lu", test_active,
            playback_volume(),
            (unsigned long)count);
      else faqiuji_protocol_debug_string("PWM: file=%u rate=%lu samples=%lu", file,
                 (unsigned long)rate, (unsigned long)count);
      TIM17->CCR1 = PWM_PERIOD / 2U;
      amp(GPIO_PIN_SET);
      test_started_at = HAL_GetTick();
      if (test_active) {
        if (!pwm_dma_start()) goto play_error;
      } else start_sample_timer(rate);
    } else if (running) {
      if (!fill()) goto play_error;
    } else {
      if (underrun || playback_error != PLAY_OK) goto play_error;
      if (test_active)
        faqiuji_protocol_debug_string("PWM test %u done: ms=%lu n=%lu irq_late=%lu",
            test_active, (unsigned long)(HAL_GetTick() - test_started_at),
            (unsigned long)tail, (unsigned long)pwm_irq_overruns);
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
  {
    static const char * const errors[] = {"buffer", "open", "flash-read", "dma-transfer", "dma-late"};
    uint8_t step = test_active;
    mute(); state = IDLE;
    faqiuji_protocol_debug_string("PWM fail: test=%u %s n=%lu underrun=%u",
        step, errors[playback_error], (unsigned long)tail, underrun);
  }
  faqiuji_audio_report();
  return;
clear_error:
  state = IDLE;
  faqiuji_protocol_debug_string("Clear recording failed");
}
