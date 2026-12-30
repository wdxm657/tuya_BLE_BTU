#ifndef FAQIUJI_AUDIO_NOR_H
#define FAQIUJI_AUDIO_NOR_H
#include "main.h"

#define AUDIO_NOR_BASE 0x1D8000UL
#define AUDIO_NOR_END  0x200000UL
#define AUDIO_NOR_SECTOR 4096U
uint32_t audio_nor_init(void);
HAL_StatusTypeDef audio_nor_read(uint32_t addr, void *data, uint16_t size);
HAL_StatusTypeDef audio_nor_program(uint32_t addr, const void *data, uint16_t size);
HAL_StatusTypeDef audio_nor_erase(uint32_t addr);
HAL_StatusTypeDef audio_nor_poll(void);
#endif
