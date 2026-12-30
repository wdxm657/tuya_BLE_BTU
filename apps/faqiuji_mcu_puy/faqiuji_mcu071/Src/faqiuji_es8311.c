#include "faqiuji_es8311.h"
#include "gpio_config.h"
#include "faqiuji_protocol.h"

#define HALF_WORDS (RECORD_BLOCK * 2U)
/* ES8311 R16 ADC_SCALE: 4 selects +24 dB (chip default). */
#define ES8311_ADC_SCALE 0x04U
static I2S_HandleTypeDef i2s;
static DMA_HandleTypeDef dma;
static volatile int16_t rx[HALF_WORDS * 2U];
static volatile uint32_t produced;
static uint32_t consumed;
static volatile uint8_t fault;
static uint8_t address;
static const uint8_t diag_regs[] = {0x00, 0x01, 0x09, 0x0A, 0x0D, 0x0E,
                                    0x10, 0x14, 0x15, 0x16, 0x17, 0x18,
                                    0x1B, 0x44};
static int16_t diag_values[sizeof(diag_regs)];
static uint32_t diag_frames, diag_cfgr, diag_pr;
static uint16_t first_frames[4][2];
static struct {
  int16_t min[2], max[2];
  uint32_t count;
} windows[3];

static void wire(uint16_t pin, uint8_t high)
{
  unsigned i;
  HAL_GPIO_WritePin(GPIOB, pin, high ? GPIO_PIN_SET : GPIO_PIN_RESET);
  for (i = 0; i < 24U; ++i) __NOP();
}

static uint8_t send_byte(uint8_t data)
{
  unsigned i;
  uint8_t ack;
  for (i = 0; i < 8U; ++i) {
    wire(I2C_SDA, data & 0x80U);
    wire(I2C_SCK, 1U);
    wire(I2C_SCK, 0U);
    data <<= 1;
  }
  wire(I2C_SDA, 1U);
  wire(I2C_SCK, 1U);
  ack = HAL_GPIO_ReadPin(GPIOB, I2C_SDA) == GPIO_PIN_RESET;
  wire(I2C_SCK, 0U);
  return ack;
}

static void wire_start(void)
{
  wire(I2C_SDA, 1U);
  wire(I2C_SCK, 1U);
  wire(I2C_SDA, 0U);
  wire(I2C_SCK, 0U);
}

static void wire_stop(void)
{
  wire(I2C_SDA, 0U);
  wire(I2C_SCK, 1U);
  wire(I2C_SDA, 1U);
}

static uint8_t codec_write(uint8_t reg, uint8_t val)
{
  uint8_t ok;
  wire_start();
  ok = send_byte(address) && send_byte(reg) && send_byte(val);
  wire_stop();
  return ok;
}

static int16_t codec_read(uint8_t reg)
{
  unsigned i;
  int16_t val = -1;
  wire_start();
  if (send_byte(address) && send_byte(reg)) {
    wire_start();
    if (send_byte(address | 1U)) {
      val = 0;
      for (i = 0; i < 8U; ++i) {
        wire(I2C_SCK, 1U);
        val = (int16_t)((val << 1) |
            (HAL_GPIO_ReadPin(GPIOB, I2C_SDA) == GPIO_PIN_SET));
        wire(I2C_SCK, 0U);
      }
      /* SDA remains released for the final NACK. */
      wire(I2C_SCK, 1U);
      wire(I2C_SCK, 0U);
    }
  }
  wire_stop();
  return val;
}

HAL_StatusTypeDef es8311_start(void)
{
  static const uint8_t regs[][2] = {
    {0x00,0x80}, {0x01,0x3F}, {0x02,0x00}, {0x03,0x10},
    {0x04,0x10}, {0x05,0x00}, {0x06,0x03}, {0x07,0x00},
    {0x08,0xFF}, {0x09,0x0C}, {0x0A,0x0C}, {0x0D,0x01},
    {0x0E,0x02}, {0x0F,0x44}, {0x10,0x0C}, {0x11,0x00},
    {0x12,0x02}, {0x14,0x1A}, {0x15,0x40}, {0x16,ES8311_ADC_SCALE},
    {0x17,0xBF}, {0x1B,0x0A}, {0x1C,0x6A}, {0x37,0x08},
    {0x44,0x00}
  };
  GPIO_InitTypeDef gpio = {0};
  unsigned i;
  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_GPIOB_CLK_ENABLE();
  __HAL_RCC_SPI1_CLK_ENABLE();
  __HAL_RCC_DMA_CLK_ENABLE();
  GPIOB->BSRR = I2C_SCK | I2C_SDA;
  gpio.Pin = I2C_SCK | I2C_SDA;
  gpio.Mode = GPIO_MODE_OUTPUT_OD;
  gpio.Pull = GPIO_PULLUP;
  gpio.Speed = GPIO_SPEED_FREQ_HIGH;
  HAL_GPIO_Init(GPIOB, &gpio);
  gpio.Pin = I2S_LRCK | I2S_SCLK | I2S_ASDOUT;
  gpio.Mode = GPIO_MODE_AF_PP;
  gpio.Pull = GPIO_NOPULL;
  gpio.Alternate = GPIO_AF0_I2S1;
  HAL_GPIO_Init(GPIOA, &gpio);
  gpio.Pin = I2S_MCLK;
  gpio.Alternate = GPIO_AF0_I2S1;
  HAL_GPIO_Init(GPIOA, &gpio);

  i2s.Instance = SPI1;
  i2s.Init.Mode = I2S_MODE_MASTER_RX;
  i2s.Init.Standard = I2S_STANDARD_PHILIPS;
  i2s.Init.DataFormat = I2S_DATAFORMAT_16B;
  i2s.Init.MCLKOutput = I2S_MCLKOUTPUT_ENABLE;
  i2s.Init.CPOL = I2S_CPOL_LOW;
  /* 24 MHz / (256 * (2 * 3)) = 15625 frames/s. */
  i2s.Init.AudioFreq = I2S_AUDIOFREQ_DEFAULT;
  if (HAL_I2S_Init(&i2s) != HAL_OK) return HAL_ERROR;
  SPI1->I2SPR = SPI_I2SPR_MCKOE | 3U;
  dma.Instance = DMA1_Channel2;
  dma.Init.Direction = DMA_PERIPH_TO_MEMORY;
  dma.Init.PeriphInc = DMA_PINC_DISABLE;
  dma.Init.MemInc = DMA_MINC_ENABLE;
  dma.Init.PeriphDataAlignment = DMA_PDATAALIGN_HALFWORD;
  dma.Init.MemDataAlignment = DMA_MDATAALIGN_HALFWORD;
  dma.Init.Mode = DMA_CIRCULAR;
  dma.Init.Priority = DMA_PRIORITY_HIGH;
  if (HAL_DMA_Init(&dma) != HAL_OK) return HAL_ERROR;
  HAL_DMA_ChannelMap(&dma, DMA_CHANNEL_MAP_SPI1_RD);
  __HAL_LINKDMA(&i2s, hdmarx, dma);
  HAL_NVIC_SetPriority(DMA1_Channel2_3_IRQn, 1U, 0U);
  HAL_NVIC_EnableIRQ(DMA1_Channel2_3_IRQn);
  produced = consumed = fault = 0U;
  if (HAL_I2S_Receive_DMA(&i2s, (uint16_t *)rx, HALF_WORDS * 2U) != HAL_OK)
    return HAL_ERROR;
  address = 0x30U;
  if (!codec_write(0x00, 0x1F)) {
    address = 0x32U;
    if (!codec_write(0x00, 0x1F)) goto failed;
  }
  HAL_Delay(10U);
  for (i = 0; i < sizeof(regs) / sizeof(regs[0]); ++i)
    if (!codec_write(regs[i][0], regs[i][1])) goto failed;
  HAL_Delay(75U);
  for (i = 0; i < sizeof(diag_regs); ++i)
    diag_values[i] = codec_read(diag_regs[i]);
  diag_cfgr = SPI1->I2SCFGR;
  diag_pr = SPI1->I2SPR;
  diag_frames = 0U;
  for (i = 0; i < 3U; ++i) windows[i].count = 0U;
  /* Skip reset and microphone bias settling samples. */
  consumed = produced;
  return HAL_OK;
failed:
  es8311_stop();
  return HAL_ERROR;
}

void es8311_stop(void)
{
  (void)HAL_I2S_DMAStop(&i2s);
  CLEAR_BIT(SPI1->I2SCFGR, SPI_I2SCFGR_I2SE);
  __HAL_RCC_SPI1_FORCE_RESET();
  __HAL_RCC_SPI1_RELEASE_RESET();
  i2s.State = HAL_I2S_STATE_RESET;
}

int es8311_read(int16_t *pcm, uint16_t count)
{
  uint32_t ready = produced;
  uint32_t offset;
  unsigned i, j;
  if (fault || ready - consumed > 1U) return -1;
  if (ready == consumed) return 0;
  offset = (consumed & 1U) * HALF_WORDS;
  for (i = 0; i < count; ++i) {
    unsigned win = diag_frames < RECORD_RATE ? 0U :
                   diag_frames < 3U * RECORD_RATE ? 1U : 2U;
    for (j = 0; j < 2U; ++j) {
      int16_t val = rx[offset + i * 2U + j];
      if (diag_frames < 4U) first_frames[diag_frames][j] = (uint16_t)val;
      if (windows[win].count == 0U || val < windows[win].min[j])
        windows[win].min[j] = val;
      if (windows[win].count == 0U || val > windows[win].max[j])
        windows[win].max[j] = val;
      if (j == 0U) pcm[i] = val;
    }
    ++windows[win].count;
    ++diag_frames;
  }
  __DMB();
  if (produced != ready || fault) return -1;
  ++consumed;
  return 1;
}

void es8311_log_capture(void)
{
  unsigned i, j;
  faqiuji_protocol_debug_string("I2S CFGR=%04lX PR=%04lX dma=%lu/%lu fault=%u",
      (unsigned long)diag_cfgr, (unsigned long)diag_pr,
      (unsigned long)consumed, (unsigned long)produced, (unsigned)fault);
  for (i = 0; i < sizeof(diag_regs); i += 2U) {
    faqiuji_protocol_debug_string("ES8311 R%02X=%03X R%02X=%03X",
        (unsigned)diag_regs[i], (unsigned)(diag_values[i] & 0x1FF),
        (unsigned)diag_regs[i + 1U], (unsigned)(diag_values[i + 1U] & 0x1FF));
  }
  for (i = 0; i < 4U && i < diag_frames; ++i)
    faqiuji_protocol_debug_string("I2S raw[%u]=%04X/%04X", i,
        (unsigned)first_frames[i][0], (unsigned)first_frames[i][1]);
  for (i = 0; i < 3U; ++i) {
    if (windows[i].count == 0U) continue;
    for (j = 0; j < 2U; ++j)
      faqiuji_protocol_debug_string("I2S win=%u slot=%u n=%lu min=%d max=%d span=%ld",
          i, j, (unsigned long)windows[i].count, (int)windows[i].min[j],
          (int)windows[i].max[j], (long)windows[i].max[j] - windows[i].min[j]);
  }
}

void HAL_I2S_RxHalfCpltCallback(I2S_HandleTypeDef *handle)
{
  if (handle == &i2s) ++produced;
}

void HAL_I2S_RxCpltCallback(I2S_HandleTypeDef *handle)
{
  if (handle == &i2s) ++produced;
}

void HAL_I2S_ErrorCallback(I2S_HandleTypeDef *handle)
{
  if (handle == &i2s) fault = 1U;
}

void es8311_dma_irq(void)
{
  if (dma.Instance != NULL) HAL_DMA_IRQHandler(&dma);
}
