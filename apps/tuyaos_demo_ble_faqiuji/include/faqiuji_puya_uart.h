#ifndef FAQIUJI_PUYA_UART_H
#define FAQIUJI_PUYA_UART_H

#include "tuya_cloud_types.h"

VOID_T faqiuji_puya_uart_receive(CONST UINT8_T *data, UINT16_T length);
OPERATE_RET faqiuji_puya_uart_write(CONST UINT8_T *data, UINT8_T length);
VOID_T faqiuji_puya_uart_poll(VOID_T);
BOOL_T faqiuji_puya_uart_busy(VOID_T);

#endif
