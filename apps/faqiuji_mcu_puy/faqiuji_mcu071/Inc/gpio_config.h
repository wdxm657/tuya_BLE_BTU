#define LED_MIDDLE GPIO_PIN_9    // PF9 中档位指示灯 输出 低电平亮 高电平灭 （根据当前发球距离模式点亮对应灯，TUYA端开机时对应常亮，TUYA端关机时熄灭，TUYA端休眠时闪烁）
#define NTC_CON GPIO_PIN_13      // PC13 NTC AD采样电源开关控制 输出 常开
#define DCT_CON GPIO_PIN_14      // PC14 电磁阀控制 输出 已完成
#define RESET GPIO_PIN_15        // PC15 TUYA_蓝牙模块复位引脚，不使用，高电平即可
#define MOTOR_PWM GPIO_PIN_2     // PA2 电机PWM控制 占空比3个挡位控制电机 输出 TIM2_CH3 已完成
#define LED_LOW GPIO_PIN_1       // PB1 低档位指示灯 输出 低电平亮 高电平灭 （根据当前发球距离模式点亮对应灯，TUYA端开机时对应常亮，TUYA端关机时熄灭，TUYA端休眠时闪烁）
#define AD_BAT_IN_CON GPIO_PIN_2 // PB2 USB供电时电池电压开关 输出 常开
#define IE_PWM GPIO_PIN_8        // PA8 对射装置发射IO 38kHz的50%占空比，3ms有，3ms无，一直持续 TIM1_CH1
#define IR GPIO_PIN_11           // PA11 对射装置检测IO 输入 (有球在腔里会变成高电平，无球时低电平)
#define IR_CON GPIO_PIN_12       // PA12 对射装置开关IO 直接输出低电平 暂时不用
#define USB_DET GPIO_PIN_5       // PF5 USB插入检测 输入 (发送到TUYA端，TUYA端串口打印即可暂时不用DP响应APP)
#define CH10D_CTRL1 GPIO_PIN_6   // PF6  CH10D功放芯片使用手册V1.1
#define CH10D_CTRL2 GPIO_PIN_15  // PA15 CH10D功放芯片使用手册V1.1
#define LEIDA_IN_O GPIO_PIN_3    // PB3 雷达检测人是否存在 输入
#define CHARGE_STATE GPIO_PIN_4  // PB4 充电状态检测 输入 (发送到TUYA端，TUYA端串口打印即可暂时不用DP响应APP)
#define CHARGE_EN GPIO_PIN_5     // PB5 充电使能 输出 常开 （默认常开，由NTC温度检测控制是否需要断开或恢复）
#define UART_RX GPIO_PIN_6       // PB6 串口输出 宏定义名字是代表TUYA端的RX USART1_TX
#define UART_TX GPIO_PIN_7       // PB7 串口输入 宏定义名字是代表TUYA端的TX USART1_RX
#define LED_HIGH GPIO_PIN_8      // PB8 高档位指示灯 输出 低电平亮 高电平灭 （根据当前发球距离模式点亮对应灯，TUYA端开机时对应常亮，TUYA端关机时熄灭，TUYA端休眠时闪烁）

// ADC
#define AD_NTC GPIO_PIN_0     // PB0 NTC AD采样 (NTC温度控制)
#define AD_I_SHUNT GPIO_PIN_3 // PA3 暂时不用实现这个AD采样
#define AD_BAT GPIO_PIN_0     // PA0 电池供电时电池电压 AD采样 待实现(3.7V*2=7.4V电池，写一个电池电量软件算法进行百分比告知TUYA端，TUYA端DP通知APP)
#define AD_BAT_IN GPIO_PIN_1  // PA1 USB供电时电池电压 AD采样 待实现(3.7V*2=7.4V电池，写一个电池电量软件算法进行百分比告知TUYA端，TUYA端DP通知APP)

// IIS C962342_音频接口芯片_ES8311_规格书_WJ221363
#define I2S_LRCK GPIO_PIN_4   // PA4
#define I2S_SCLK GPIO_PIN_5   // PA5
#define I2S_MCLK GPIO_PIN_6   // PA6
#define I2S_ASDOUT GPIO_PIN_7 // PA7

// IIC C962342_音频接口芯片_ES8311_规格书_WJ221363
#define I2C_SCK GPIO_PIN_10 // PB10
#define I2C_SDA GPIO_PIN_11 // PB11

// SPI FLASH
#define FLASH_CS GPIO_PIN_12  // PB12
#define FLASH_SCK GPIO_PIN_13 // PB13
#define FLASH_SDO GPIO_PIN_14 // PB14
#define FLASH_SDI GPIO_PIN_15 // PB15
#define FLASH_HOLD GPIO_PIN_9 // PA9
#define FLASH_WP GPIO_PIN_10  // PA10
