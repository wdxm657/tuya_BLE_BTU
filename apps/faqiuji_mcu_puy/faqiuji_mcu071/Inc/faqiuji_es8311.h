#ifndef FAQIUJI_ES8311_H
#define FAQIUJI_ES8311_H
#include "main.h"

#define RECORD_RATE 15625U
#define RECORD_BLOCK 512U
HAL_StatusTypeDef es8311_start(void);
void es8311_stop(void);
int es8311_read(int16_t *pcm, uint16_t count);
void es8311_log_capture(void);
void es8311_dma_irq(void);
#endif
