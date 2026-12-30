#include "board.h"
#include "tal_uart.h"
#include "tkl_system.h"
#include "faqiuji_mcu_protocol.h"
#include "faqiuji_puya_uart.h"

#if !SHOUQUAN
#define PUYA_RX_SIZE 512U
#define PUYA_RX_MASK (PUYA_RX_SIZE - 1U)
#define PUYA_RESPONSE_GUARD_MS 60U

static UINT8_T rx_buffer[PUYA_RX_SIZE];
static volatile UINT16_T rx_head, rx_tail;
static BOOL_T guard_active;
static UINT32_T guard_since;

VOID_T faqiuji_puya_uart_receive(CONST UINT8_T *data, UINT16_T length)
{
    UINT16_T head = rx_head;
    UINT16_T free = (rx_tail - head - 1U) & PUYA_RX_MASK;

    /* Copy the DMA callback data before the SDK reuses its buffer. */
    if (length > free) return;
    while (length-- != 0U) {
        rx_buffer[head] = *data++;
        head = (head + 1U) & PUYA_RX_MASK;
    }
    rx_head = head;
}
#endif

OPERATE_RET faqiuji_puya_uart_write(CONST UINT8_T *data, UINT8_T length)
{
#if SHOUQUAN
    (VOID_T)data;
    (VOID_T)length;
    return OPRT_NOT_SUPPORTED;
#else
    INT32_T sent = tal_uart_write(TUYA_UART_NUM_0, data, length);
    if (sent == length) {
        guard_since = tkl_system_get_millisecond();
        guard_active = TRUE;
        return OPRT_OK;
    }
    return sent < 0 ? sent : OPRT_COM_ERROR;
#endif
}

VOID_T faqiuji_puya_uart_poll(VOID_T)
{
#if !SHOUQUAN
    while (rx_tail != rx_head) {
        UINT16_T tail = rx_tail;
        UINT8_T byte = rx_buffer[tail];
        rx_tail = (tail + 1U) & PUYA_RX_MASK;
        faqiuji_mcu_protocol_input(&byte, 1U);
    }
#endif
}

BOOL_T faqiuji_puya_uart_busy(VOID_T)
{
#if SHOUQUAN
    return FALSE;
#else
    if (rx_tail != rx_head) return TRUE;
    if (guard_active && tkl_system_get_millisecond() - guard_since >= PUYA_RESPONSE_GUARD_MS) {
        guard_active = FALSE;
    }
    return guard_active;
#endif
}
