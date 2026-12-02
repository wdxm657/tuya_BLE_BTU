#ifndef FAQIUJI_DEVICE_H
#define FAQIUJI_DEVICE_H

#include "main.h"

#ifdef __cplusplus
extern "C" {
#endif

void faqiuji_device_init(void);
void APP_AdcConfig(void);
void APP_TimConfig(void);
void faqiuji_device_sensor_task(void *argument);
void faqiuji_device_power_task(void *argument);
void faqiuji_device_led_task(void *argument);
void faqiuji_device_ir_task(void *argument);
void faqiuji_device_control_task(void *argument);
void faqiuji_device_set_config(uint8_t mode, uint16_t max_count,
                               uint16_t standby_min);
void faqiuji_device_set_motor_speed(uint8_t motor_speed);
void faqiuji_device_set_enabled(uint8_t enabled);
uint8_t faqiuji_device_is_enabled(void);
uint8_t faqiuji_device_can_fire(void);
/* Called after the full DCT pulse; nonzero means stop the motor now. */
uint8_t faqiuji_device_on_launch_completed(void);

#ifdef __cplusplus
}
#endif

#endif
