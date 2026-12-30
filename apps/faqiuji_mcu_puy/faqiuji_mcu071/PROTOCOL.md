# 发球机控制串口协议

PUYA 通信为 `115200 8N1`。TUYA `PD3/TX` 接 F071 `PB7/USART1_RX`，
TUYA `PA0/RX` 接 F071 `PB6/USART1_TX`。TUYA 在 `board.h` 选择 UART0 用途：
`SHOUQUAN=0` 使用上述 PUYA 引脚；`SHOUQUAN=1` 使用 `PB1/PB7` 和
`9600 8N1` 做产测授权，不与 PUYA 通信。两种固件都支持按键长按 3 秒解绑。

## 帧格式

```text
AA 01 CMD SEQ LEN PAYLOAD... CRC_L CRC_H
```

CRC 为 Modbus/IBM CRC16，初值 `0xFFFF`，多项式 `0xA001`，校验范围是
`VERSION` 到 `PAYLOAD`，低字节先发送。

## 命令

| CMD | 请求数据 | 应答 CMD | 应答数据 |
| --- | --- | --- | --- |
| `0x01` PING | 空 | `0x81` | `STATUS` |
| `0x14` CONFIG_SET | `mode, max_count_lo, max_count_hi, standby_min_lo, standby_min_hi` | `0x94` | `STATUS` |
| `0x15` CONTROL_SET | `enabled` | `0x95` | `STATUS` |
| `0x16` CONFIG_SYNC | `version, enabled, mode, max_count_lo, max_count_hi, standby_min_lo, standby_min_hi, motor_speed, sound_mode, volume` | `0x96` | `STATUS` |
| `0x20` KEY_EVENT | `pressed` | 无 | 按键状态变化主动上报 |
| `0x21` STATUS_EVENT | `event_type, event_data...` | 无 | 传感器/工作状态主动上报 |
| `0x22` DEBUG_STRING | UTF-8/ASCII 字符串字节 | 无 | PUYA 端调试文本主动上报 |
| `0x24` READY | 空 | 无 | F071 启动后通知 TUYA 重新下发配置 |
| `0x30` OTA_INFO | 空 | `0xB0` | 查询运行槽、备用槽和 OTA 状态 |
| `0x31` OTA_BEGIN | `base:u32, size:u32, crc32:u32, version:u32` | `0xB1` | 开始备用槽更新 |
| `0x32` OTA_DATA | `offset:u32, bytes...` | `0xB2` | 顺序写入数据，最多 60 字节 |
| `0x33` OTA_END | 空 | `0xB3` | 校验并提交新镜像 |
| `0x34` OTA_ABORT | 空 | `0xB4` | 取消会话/撤销尚未启动的新镜像 |
| `0x35` OTA_REBOOT | 空 | `0xB5` | 收到应答后延时重启 |

应答命令为请求命令加 `0x80`，应答中的 `SEQ` 原样返回。

`KEY_EVENT` 的 `PAYLOAD` 长度为 1：`0x00` 表示松开，`0x01` 表示按下；
该事件没有应答，仅在按键状态稳定变化时由控制单片机主动发送。

`CONFIG_SET` 的模式值为：`0=固定10米`、`1=固定20米`、`2=随机3-20米`。
随机距离由 PUYA 控制单片机本地计算，TUYA 端只下发模式。

`CONFIG_SYNC` 版本字段为 `0x01`，新 TUYA 固件发送 10 字节；F071 仍接收
旧的 7/8 字节配置。TUYA 持久化用户配置，F071 仅在 RAM 中保存副本，
读取、校验并更新后以同一 `SEQ` 返回状态。无回执或忙最多尝试三次；
收到失败状态（非忙）直接停止本轮。录音和试听是操作命令，不随配置恢复。

`DEBUG_STRING` 由 PUYA 端调用 `faqiuji_protocol_debug_string()` 发送，支持
`%d`、`%u`、`%x`、`%s`、`%f` 和精度控制等 `printf` 格式，例如：

```c
faqiuji_protocol_debug_string("battery=%dmV voltage=%.2fV", battery_mv,
                              voltage);
```

TUYA 端使用 `TAL_PR_INFO` 输出为 `MCU DEBUG: ...`。格式化后的字符串单次最多
保留 255 个字符，超过 64 字节时会自动拆分为多个调试帧；每个调试帧沿用正常
协议的 CRC 校验。

`STATUS_EVENT` 的事件定义如下：

```text
0x01 KEY         byte 1: 0=released, 1=pressed
0x02 USB         byte 1: 0=removed, 1=inserted
0x03 CHARGE      byte 1: 0=not charging, 1=charging
0x04 BATTERY     byte 1: battery percentage
0x05 BALL        byte 1: 0=absent, 1=present
0x06 RADAR       byte 1: 0=not detected, 1=detected
0x07 TEMPERATURE byte 1-2: NTC ADC raw, little endian
0x08 WORK        byte 1: 0=work, 1=standby, 2=charging,
                  3=charge_done, 4=stopped
0x09 COUNT       byte 1-2: automatic launch count, little endian
```

## PUYA APP OTA

OTA 命令仅由运行中的 PUYA APP 处理，IAP 不接收串口 OTA 数据。TUYA 端
将 APP 附件 OTA 通道 10 的固件流通过本节 UART 协议转发到 PUYA。

多字节整数均为小端。OTA DATA 使用 stop-and-wait：下一包的 offset 必须等于
已接收字节数；完整重复的包仅在内容与已接收数据完全相同才视为成功，便于
发送端在 ACK 丢失后重试。每包最多 60 字节图像数据，因此请求 payload 不超过
64 字节。图像大小最多 48 KB，所有发布固件统一链接到 A 区 `0x08004000`。
APP 始终在 A 区运行，下载只写 B 区 `0x08010000`；IAP 重启后将校验完整的
B 区镜像安装到 A 区，再启动 A。B 区不执行固件。

`OTA_INFO` 成功响应的 payload 长 24 字节：

```text
0 status (0=OK)
1 protocol version (2: unified image, A execution / B download)
2..5 running slot base
6..9 download area base (B, 0x08010000)
10..13 slot capacity
14..17 running APP version
18 max OTA_DATA image bytes (60)
19 busy (0/1)
20..23 received offset
```

其余 OTA 响应 payload 长 5 字节：`status, received_offset:u32`。状态码
`0x05` Flash error、`0x06` bad offset、`0x07` image CRC/vector error、
`0x08` invalid OTA state。BEGIN 可使用与当前会话完全相同的参数重试；
不同参数的 BEGIN 在会话期间返回 BUSY。活动传输 30 秒无成功 BEGIN/DATA
后超时，未提交槽不参与启动。

推荐主机流程：查询 INFO，确认协议版本为 2、运行区为 A、下载区为 B；
发送 BEGIN；按 60 字节以内严格连续下发 DATA，每包等待相同 SEQ 的应答；
发送 END 并确认成功；再单独发送 REBOOT。ACK 丢失时使用原 SEQ 和原 payload
重试。ABORT 撤销已提交但尚未重启的新槽。写入、CRC 校验和入口向量检查通过
后才提交 B 区待安装记录。下载失败时 A 不会被擦除。IAP 安装时保留 B 镜像和
记录，复制后验证 A 的 CRC 并最后提交 A 的启动记录；安装中断电后重新安装。
成功安装后保留 B，A 的同代有效记录可避免重复安装。

APP A 的 OTA metadata 第三页是永久 factory-fallback guard。第一次把 A 作为
运行区安装新固件前由 IAP 置位；不可擦除这页作为常规清理操作，否则空 metadata 下的
工厂向量回退判断可能再次生效。

状态码：

```text
0x00 OK
0x01 BAD_LENGTH
0x02 BAD_PAYLOAD
0x03 UNKNOWN_CMD
0x04 BUSY
0x05 FLASH_ERROR (OTA)
0x06 BAD_OFFSET (OTA)
0x07 IMAGE_CRC_OR_VECTOR_ERROR (OTA)
0x08 BAD_OTA_STATE (OTA)
```

仅TUYA端每2秒主动发送一次`PING`，PUYA端收到请求后回复`0x81`。
TUYA端收到有效的`0x81`后将通信心跳标志置1；连续两个PING周期未收到有效回复
时清零。心跳标志由0变1时，TUYA端将保存的全部配置同步给PUYA端；其他时间
配置修改只发送对应的配置命令。
