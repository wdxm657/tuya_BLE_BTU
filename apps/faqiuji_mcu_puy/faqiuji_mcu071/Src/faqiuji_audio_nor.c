#include "faqiuji_audio_nor.h"
#include "gpio_config.h"
#include <string.h>

static SPI_HandleTypeDef spi;
static uint8_t verified[256];
static uint8_t available;

static void select_flash(GPIO_PinState state)
{
  HAL_GPIO_WritePin(GPIOB, FLASH_CS, state);
}

static HAL_StatusTypeDef tx(const void *data, uint16_t size)
{
  return HAL_SPI_Transmit(&spi, (uint8_t *)data, size, 10U);
}

static HAL_StatusTypeDef receive_command(const uint8_t *cmd, uint16_t cmd_size,
                                        uint8_t *data, uint16_t size)
{
  HAL_StatusTypeDef ret;
  select_flash(GPIO_PIN_RESET);
  ret = tx(cmd, cmd_size);
  if (ret == HAL_OK) {
    memset(data, 0xFF, size);
    ret = HAL_SPI_TransmitReceive(&spi, data, data, size, 15U);
  }
  select_flash(GPIO_PIN_SET);
  return ret;
}

static HAL_StatusTypeDef status(uint8_t *value)
{
  const uint8_t cmd = 0x05U;
  return receive_command(&cmd, 1U, value, 1U);
}

HAL_StatusTypeDef audio_nor_poll(void)
{
  uint8_t value;
  if (!available || status(&value) != HAL_OK) return HAL_ERROR;
  return (value & 1U) ? HAL_BUSY : HAL_OK;
}

static HAL_StatusTypeDef write_enable(void)
{
  const uint8_t cmd = 0x06U;
  uint8_t value;
  HAL_StatusTypeDef ret;
  if (audio_nor_poll() != HAL_OK) return HAL_ERROR;
  select_flash(GPIO_PIN_RESET);
  ret = tx(&cmd, 1U);
  select_flash(GPIO_PIN_SET);
  if (ret != HAL_OK || status(&value) != HAL_OK) return HAL_ERROR;
  return (value & 3U) == 2U ? HAL_OK : HAL_ERROR;
}

static uint8_t in_range(uint32_t addr, uint16_t size)
{
  return available && addr >= AUDIO_NOR_BASE && addr < AUDIO_NOR_END &&
         size != 0U && size <= AUDIO_NOR_END - addr;
}

uint32_t audio_nor_init(void)
{
  GPIO_InitTypeDef gpio = {0};
  uint8_t id[3];
  const uint8_t cmd = 0x9FU;
  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_GPIOB_CLK_ENABLE();
  __HAL_RCC_SPI2_CLK_ENABLE();
  HAL_GPIO_WritePin(GPIOA, FLASH_HOLD | FLASH_WP, GPIO_PIN_SET);
  select_flash(GPIO_PIN_SET);
  gpio.Mode = GPIO_MODE_OUTPUT_PP;
  gpio.Speed = GPIO_SPEED_FREQ_HIGH;
  gpio.Pin = FLASH_HOLD | FLASH_WP;
  HAL_GPIO_Init(GPIOA, &gpio);
  gpio.Pin = FLASH_CS;
  HAL_GPIO_Init(GPIOB, &gpio);
  gpio.Pin = FLASH_SCK | FLASH_SDO | FLASH_SDI;
  gpio.Mode = GPIO_MODE_AF_PP;
  gpio.Alternate = GPIO_AF0_SPI2;
  HAL_GPIO_Init(GPIOB, &gpio);
  spi.Instance = SPI2;
  spi.Init.Mode = SPI_MODE_MASTER;
  spi.Init.Direction = SPI_DIRECTION_2LINES;
  spi.Init.DataSize = SPI_DATASIZE_8BIT;
  spi.Init.CLKPolarity = SPI_POLARITY_LOW;
  spi.Init.CLKPhase = SPI_PHASE_1EDGE;
  spi.Init.NSS = SPI_NSS_SOFT;
  spi.Init.BaudRatePrescaler = SPI_BAUDRATEPRESCALER_2;
  spi.Init.FirstBit = SPI_FIRSTBIT_MSB;
  spi.Init.CRCCalculation = SPI_CRCCALCULATION_DISABLE;
  if (HAL_SPI_Init(&spi) != HAL_OK || receive_command(&cmd, 1U, id, 3U) != HAL_OK)
    return 0U;
  available = id[0] != 0U && id[0] != 0xFFU && id[2] == 0x15U;
  return ((uint32_t)id[0] << 16U) | ((uint32_t)id[1] << 8U) | id[2];
}

HAL_StatusTypeDef audio_nor_read(uint32_t addr, void *data, uint16_t size)
{
  const uint8_t cmd[] = {0x03U, (uint8_t)(addr >> 16U),
                         (uint8_t)(addr >> 8U), (uint8_t)addr};
  if (!in_range(addr, size)) return HAL_ERROR;
  return receive_command(cmd, sizeof(cmd), data, size);
}

HAL_StatusTypeDef audio_nor_erase(uint32_t addr)
{
  const uint8_t cmd[] = {0x20U, (uint8_t)(addr >> 16U),
                         (uint8_t)(addr >> 8U), (uint8_t)addr};
  HAL_StatusTypeDef ret;
  if (!in_range(addr, AUDIO_NOR_SECTOR) || addr % AUDIO_NOR_SECTOR != 0U ||
      write_enable() != HAL_OK) return HAL_ERROR;
  select_flash(GPIO_PIN_RESET);
  ret = tx(cmd, sizeof(cmd));
  select_flash(GPIO_PIN_SET);
  return ret;
}

HAL_StatusTypeDef audio_nor_program(uint32_t addr, const void *data, uint16_t size)
{
  const uint8_t *src = data;
  if (!in_range(addr, size)) return HAL_ERROR;
  while (size != 0U) {
    const uint8_t cmd[] = {0x02U, (uint8_t)(addr >> 16U),
                           (uint8_t)(addr >> 8U), (uint8_t)addr};
    uint16_t n = (uint16_t)(256U - (addr & 255U));
    uint32_t start;
    HAL_StatusTypeDef ret;
    if (n > size) n = size;
    if (write_enable() != HAL_OK) return HAL_ERROR;
    select_flash(GPIO_PIN_RESET);
    ret = tx(cmd, sizeof(cmd));
    if (ret == HAL_OK) ret = tx(src, n);
    select_flash(GPIO_PIN_SET);
    if (ret != HAL_OK) return ret;
    start = HAL_GetTick();
    while ((ret = audio_nor_poll()) == HAL_BUSY) {
      if (HAL_GetTick() - start >= 8U) return HAL_TIMEOUT;
    }
    if (ret != HAL_OK || audio_nor_read(addr, verified, n) != HAL_OK ||
        memcmp(src, verified, n) != 0) return HAL_ERROR;
    addr += n;
    src += n;
    size -= n;
  }
  return HAL_OK;
}
