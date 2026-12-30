#ifndef FAQIUJI_AUDIO_H
#define FAQIUJI_AUDIO_H
#include "main.h"
void faqiuji_audio_init(void);
void faqiuji_audio_poll(void);
uint8_t faqiuji_audio_command(uint8_t command, uint8_t value);
void faqiuji_audio_report(void);
void faqiuji_audio_sample_irq(void);
#endif
