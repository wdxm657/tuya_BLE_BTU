#ifndef FAQIUJI_RECORD_H
#define FAQIUJI_RECORD_H
#include "faqiuji_audio_nor.h"

#define RECORD_MAGIC 0x31415146UL
#define RECORD_EXPORT_BASE 0x08008000UL
#define RECORD_EXPORT_END  0x08020000UL
#define RECORD_DATA_ADDR (AUDIO_NOR_BASE + 256U)
void faqiuji_record_begin(void);
void faqiuji_record_request_stop(void);
int faqiuji_record_poll(void);
#endif
