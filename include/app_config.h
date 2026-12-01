#pragma once

#include <Arduino.h>

#include "types.h"

// ---------------------------------------------------------------------------
// 硬件引脚定义
// ---------------------------------------------------------------------------
#define PIN_IMU_SDA 4
#define PIN_IMU_SCL 5
#define PIN_IMU_INT 6
#define PIN_IMU_RST 10

#define PIN_LED_R 17
#define PIN_LED_G 18
#define PIN_LED_B 21

#define PIN_BAT_ADC 1
#define PIN_BOOT 0

// ---------------------------------------------------------------------------
// 时序常量
// ---------------------------------------------------------------------------
#define IMU_I2C_HZ 400000
#define IMU_I2C_TIMEOUT_MS 20
#define IMU_RESET_LOW_MS 10
#define IMU_BOOT_STABLE_MS 650
#define IMU_RETRY_DELAY_MS 500
#define IMU_RETRY_MAX 3
#define IMU_RECOVER_PERIOD_MS 5000

#define ACQ_PERIOD_MS 10       // 100 Hz 采样
#define LINK_PERIOD_MS 5       // 链路调度
#define LED_PERIOD_MS 20       // 灯语刷新
#define KEY_PERIOD_MS 10       // 按键轮询
#define BAT_PERIOD_MS 5000     // 电池采样
#define LOOP_PERIOD_MS 10
#define CLI_LINE_MAX 127

// ---------------------------------------------------------------------------
// LED
// ---------------------------------------------------------------------------
#define LED_PWM_HZ 5000
#define LED_PWM_BITS 13
#define LED_DUTY_MAX 8191
#define LED_GREEN_LIMIT 4096
#define LED_BLUE_LIMIT 4096

// ---------------------------------------------------------------------------
// 缓冲与容量
// ---------------------------------------------------------------------------
#define PROTO_JSON_CAP 640
#define PROTO_JSON_MAX 512
#define PROTO_BIN_MAX 96
#define LOG_LINE_MAX 512
#define LOG_QUEUE_DEPTH 32
#define LOG_QUEUE_ITEM 168

#define FAULT_MAX_ACTIVE 8
#define CSV_QUEUE_DEPTH 16
#define KEY_QUEUE_DEPTH 4
#define EVENT_QUEUE_DEPTH 8

#define MAX_TCP_CLIENTS 2
#define MAX_HTTP_CLIENTS 4
#define MAX_WS_CLIENTS 4

// ---------------------------------------------------------------------------
// 电池
// ---------------------------------------------------------------------------
#define BAT_ADC_SAMPLES 5
#define BAT_SAMPLE_GAP_MS 10
#define BAT_ADC_MAX 4095
#define BAT_DEFAULT_LOW_MV 3500
#define BAT_DEFAULT_CRITICAL_MV 3200
#define BAT_CRITICAL_MV 3300
#define BAT_SHUTDOWN_MV 3200
#define BAT_PERCENT_MAX_MV 4200
#define BAT_PERCENT_MID_MV 3700
#define BAT_PERCENT_LOW_MV 3300
#define BAT_PERCENT_MIN_MV 3000

// ---------------------------------------------------------------------------
// 网络
// ---------------------------------------------------------------------------
#define WIFI_CONNECT_TIMEOUT_MS 15000
#define WIFI_AP_IDLE_TIMEOUT_MS 600000UL
#define WIFI_BACKOFF_MIN_MS 1000
#define WIFI_BACKOFF_MAX_MS 30000
#define WIFI_AP_CHANNEL 6
#define WIFI_AP_MAX_STA 4

#define UDP_DEFAULT_PORT 4210
#define TCP_DEFAULT_PORT 4211
#define UDP_SUBSCRIBE_TTL_MS 120000UL
#define TCP_IDLE_TIMEOUT_MS 30000UL

// ---------------------------------------------------------------------------
// 存储
// ---------------------------------------------------------------------------
#define LOG_FILE_SIZE 524288UL
#define LOG_FILE_MAX 3
#define CSV_FILE_SIZE 1048576UL
#define CSV_FILE_MAX 6
#define STORAGE_SPACE_LOW_PCT 10
#define STORAGE_SPACE_RECOVER_PCT 20

// ---------------------------------------------------------------------------
// 电源
// ---------------------------------------------------------------------------
#define STANDBY_IDLE_MS_DEFAULT 300000UL
#define DEEP_SLEEP_WAKE_PIN 0
#define WDT_TIMEOUT_S 5

// ---------------------------------------------------------------------------
// 功能开关（1=启用）
// ---------------------------------------------------------------------------
#ifndef IMU_ENABLE_WEB
#define IMU_ENABLE_WEB 1
#endif
#ifndef IMU_ENABLE_STORAGE
#define IMU_ENABLE_STORAGE 1
#endif
#ifndef IMU_ENABLE_TCP
#define IMU_ENABLE_TCP 1
#endif
#ifndef IMU_ENABLE_RECORD
#define IMU_ENABLE_RECORD 1
#endif
#ifndef IMU_ENABLE_CLI
#define IMU_ENABLE_CLI 1
#endif
#ifndef IMU_ENABLE_POWER
#define IMU_ENABLE_POWER 1
#endif

// ---------------------------------------------------------------------------
// 协议常量
// ---------------------------------------------------------------------------
#define BIN_MAGIC 0x5AA5
#define BIN_VERSION 1
#define BIN_HEADER_LEN 6
#define BIN_CHECKSUM_LEN 2
#define BIN_TELEMETRY_PAYLOAD_LEN 56
#define BIN_TELEMETRY_FRAME_LEN 64

// ---------------------------------------------------------------------------
// 默认配置
// ---------------------------------------------------------------------------
#define CFG_MAGIC 0x494D5543UL  // "IMUC"
#define CFG_VERSION 1
#define CFG_DEFAULT_RATE_HZ 50
#define CFG_DEFAULT_RECORD_HZ 10
#define CFG_DEVICE_ID_LEN 12

// ---------------------------------------------------------------------------
// OTA
// ---------------------------------------------------------------------------
#define OTA_HOSTNAME_PREFIX "esp32-imu-"
#define OTA_ARDUINO_PORT 3232
#define OTA_IMAGE_MARGIN_BYTES 0x40000
#define OTA_MAX_CHUNK 4096
#define OTA_CONFIRM_TIMEOUT_MS 60000
#define OTA_COOLDOWN_MS 60000
#define OTA_ATTEMPT_LIMIT 3
#define OTA_SESSION_TIMEOUT_MS 300000UL
#define OTA_IDLE_TIMEOUT_MS 30000UL
#define OTA_MIN_BATTERY_MV 3450
#define OTA_ABORT_BATTERY_MV 3300
#define OTA_DEFAULT_SESSION_TIMEOUT_S 300
#define OTA_DEFAULT_IDLE_TIMEOUT_S 30

// 状态标志位
#define FLAG_LOW_BATTERY (1u << 0)
#define FLAG_MAG_INTERFERENCE (1u << 1)
#define FLAG_RESET_FRAME (1u << 2)
#define FLAG_TIME_WRAPPED (1u << 3)
#define FLAG_CALIBRATED (1u << 4)
#define FLAG_LINK_ALARM (1u << 5)
#define FLAG_STORAGE_READONLY (1u << 6)
#define FLAG_PSRAM_MISSING (1u << 7)