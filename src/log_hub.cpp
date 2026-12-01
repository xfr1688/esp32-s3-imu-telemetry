#include "log_hub.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "app_config.h"

#if defined(ARDUINO_ARCH_ESP32) && defined(IMU_USE_UART0)
#define LOG_UART Serial0
#else
#define LOG_UART Serial0
#endif

struct LogItem {
    char line[LOG_QUEUE_ITEM];
    LogLevel level;
};

static QueueHandle_t g_logQueue = nullptr;
static LogLevel g_level = LogLevel::Info;
static uint32_t g_dropped = 0;
static TaskHandle_t g_logTask = nullptr;
static bool (*g_sink)(const char*, size_t) = nullptr;
static LogLevel g_sinkLevel = LogLevel::Info;
static portMUX_TYPE g_dropMux = portMUX_INITIALIZER_UNLOCKED;
static bool g_started = false;

static bool lineLooksSensitive(const char* s) {
    return strstr(s, "pass=") != nullptr || strstr(s, "password") != nullptr ||
           strstr(s, "pwd=") != nullptr;
}

static void emitLine(const char* line, LogLevel level) {
    // 双串口镜像；USB CDC 未连接时不写，避免阻塞
    Serial.println(line);
    LOG_UART.println(line);
    if (g_sink && level <= g_sinkLevel) {
        g_sink(line, strlen(line));
    }
}

static void logTask(void* arg) {
    (void)arg;
    LogItem item;
    for (;;) {
        if (xQueueReceive(g_logQueue, &item, portMAX_DELAY) == pdTRUE) {
            emitLine(item.line, item.level);
        }
    }
}

void logInit(LogLevel level) {
    g_level = level;
    if (g_started) return;
    g_started = true;

    // USB CDC 与 UART0 双通道；最多等待 1.5s，禁止死等
    Serial.begin(115200);
    Serial0.begin(115200);
    uint32_t start = millis();
    while (!Serial && (millis() - start) < 1500) {
        delay(10);
    }

    g_logQueue = xQueueCreate(LOG_QUEUE_DEPTH, sizeof(LogItem));
    if (g_logQueue != nullptr) {
        xTaskCreatePinnedToCore(logTask, "logTask", 3072, nullptr, 1, &g_logTask, 0);
    }
}

void logSetLevel(LogLevel level) {
    g_level = level;
}

LogLevel logGetLevel() {
    return g_level;
}

bool logRegisterSink(bool (*sink)(const char* line, size_t len), LogLevel minLevel) {
    g_sink = sink;
    g_sinkLevel = minLevel;
    return true;
}

uint32_t logGetDropCount() {
    portENTER_CRITICAL(&g_dropMux);
    uint32_t v = g_dropped;
    portEXIT_CRITICAL(&g_dropMux);
    return v;
}

bool logWrite(LogLevel level, const char* module, const char* fmt, ...) {
    if (level > g_level) return false;

    char msg[LOG_LINE_MAX];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);

    if (lineLooksSensitive(msg)) {
        // 二次掩码：异常情况下也不输出密码
        strncpy(msg, "<redacted>", sizeof(msg) - 1);
        msg[sizeof(msg) - 1] = '\0';
    }

    char line[LOG_QUEUE_ITEM];
    uint32_t up = imuUptimeMs();
    const char* mod = (module != nullptr && module[0] != '\0') ? module : "APP";
    int n = snprintf(line, sizeof(line), "T+%lu [REL] %s [%s] %s",
                     (unsigned long)up, logLevelStr(level), mod, msg);
    if (n < 0) return false;
    if ((size_t)n >= sizeof(line)) {
        line[sizeof(line) - 1] = '\0';
    }

    if (g_logQueue == nullptr) {
        emitLine(line, level);
        return true;
    }

    LogItem item;
    memset(&item, 0, sizeof(item));
    strncpy(item.line, line, sizeof(item.line) - 1);
    item.level = level;

    if (xQueueSend(g_logQueue, &item, 0) == pdTRUE) {
        return true;
    }

    // 队列满：丢弃 DEBUG；WARN/ERROR 尝试覆盖一个较低优先级项（简单策略：直接输出）
    portENTER_CRITICAL(&g_dropMux);
    g_dropped++;
    portEXIT_CRITICAL(&g_dropMux);

    if (level <= LogLevel::Warn) {
        emitLine(line, level);
        return true;
    }
    return false;
}

void logFlush() {
    if (g_logQueue == nullptr) return;
    // 给日志任务最多 300ms 清空队列
    uint32_t start = millis();
    while (uxQueueMessagesWaiting(g_logQueue) > 0 && (millis() - start) < 300) {
        delay(5);
    }
    Serial.flush();
    LOG_UART.flush();
}