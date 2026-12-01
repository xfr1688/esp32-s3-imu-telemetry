#include "storage_service.h"

#include <FS.h>
#include <LittleFS.h>
#include <string.h>

#include "app_config.h"
#include "fault_manager.h"
#include "log_hub.h"
#include "system_state.h"

namespace {
struct LogEntry {
    char line[LOG_QUEUE_ITEM];
};


QueueHandle_t g_logQueue = nullptr;
QueueHandle_t g_csvQueue = nullptr;
TaskHandle_t g_storeTask = nullptr;

bool g_mounted = false;
bool g_readOnly = false;
bool g_recordEnabled = false;
bool g_logSinkEnabled = true;
uint8_t g_logIndex = 0;
uint8_t g_csvIndex = 0;
uint32_t g_logSize = 0;
uint32_t g_csvSize = 0;
uint32_t g_lastTick = 0;
uint32_t g_lastRemount = 0;
bool g_lowSpace = false;
File g_logFile;
File g_csvFile;

const char* kCsvHeader =
    "timestamp_ms,seq,heading,roll,pitch,qw,qx,qy,qz,ax,ay,az,gx,gy,gz,calib_sys,voltage\n";

void buildLogPath(uint8_t idx, char* out, size_t cap) {
    snprintf(out, cap, "/log/log%u.txt", (unsigned)idx);
}

void buildCsvPath(uint8_t idx, char* out, size_t cap) {
    snprintf(out, cap, "/csv/imu_%03u.csv", (unsigned)idx);
}

void truncateTail(const char* path) {
    File f = LittleFS.open(path, "r+");
    if (!f) return;
    size_t size = f.size();
    if (size == 0) {
        f.close();
        return;
    }
    // 从尾部回退查找最后一个换行
    size_t pos = size;
    int lastNl = -1;
    uint8_t buf[64];
    while (pos > 0) {
        size_t chunk = pos > sizeof(buf) ? sizeof(buf) : pos;
        pos -= chunk;
        if (f.seek(pos)) {
            size_t got = f.read(buf, chunk);
            for (size_t i = got; i > 0; --i) {
                if (buf[i - 1] == '\n') {
                    lastNl = (int)(pos + i - 1);
                    break;
                }
            }
        }
        if (lastNl >= 0) break;
    }
    if (lastNl < 0) {
        f.close();
        LittleFS.remove(path);
        return;
    }
    size_t keep = (size_t)lastNl + 1;
    f.close();
    if (keep >= size) return;

    // ESP32 Arduino File 无 truncate：复制保留部分到临时文件后替换
    File src = LittleFS.open(path, "r");
    File tmp = LittleFS.open("/sys/trunc.tmp", "w");
    if (!src || !tmp) {
        if (src) src.close();
        if (tmp) tmp.close();
        return;
    }
    uint8_t copyBuf[128];
    size_t left = keep;
    while (left > 0) {
        size_t want = left < sizeof(copyBuf) ? left : sizeof(copyBuf);
        size_t got = src.read(copyBuf, want);
        if (got == 0) break;
        tmp.write(copyBuf, got);
        left -= got;
    }
    src.close();
    tmp.close();
    LittleFS.remove(path);
    LittleFS.rename("/sys/trunc.tmp", path);
}

void ensureDirs() {
    LittleFS.mkdir("/log");
    LittleFS.mkdir("/csv");
    LittleFS.mkdir("/sys");
    LittleFS.mkdir("/www");
}


uint8_t countFiles(const char* dir, const char* suffix) {
    uint8_t n = 0;
    File d = LittleFS.open(dir);
    if (!d || !d.isDirectory()) return 0;
    File f = d.openNextFile();
    while (f) {
        if (!f.isDirectory()) {
            const char* name = f.name();
            if (strstr(name, suffix) != nullptr) n++;
        }
        f = d.openNextFile();
    }
    return n;
}

bool openLogForAppend() {
    char path[24];
    buildLogPath(g_logIndex, path, sizeof(path));
    if (!LittleFS.exists(path)) {
        g_logSize = 0;
    } else {
        File tmp = LittleFS.open(path, "r");
        g_logSize = tmp ? tmp.size() : 0;
        if (tmp) tmp.close();
    }
    g_logFile = LittleFS.open(path, "a");
    return (bool)g_logFile;
}

void rotateLogIfNeeded() {
    if (g_logSize < LOG_FILE_SIZE) return;
    if (g_logFile) g_logFile.close();
    g_logIndex = (g_logIndex + 1) % LOG_FILE_MAX;
    char path[24];
    buildLogPath(g_logIndex, path, sizeof(path));
    if (LittleFS.exists(path)) LittleFS.remove(path);
    g_logSize = 0;
    openLogForAppend();
}

bool openCsvForAppend() {
    char path[28];
    buildCsvPath(g_csvIndex, path, sizeof(path));
    bool needHeader = !LittleFS.exists(path);
    File tmp = LittleFS.open(path, "r");
    g_csvSize = tmp ? tmp.size() : 0;
    if (tmp) tmp.close();
    g_csvFile = LittleFS.open(path, "a");
    if (g_csvFile && needHeader) {
        g_csvFile.print(kCsvHeader);
        g_csvFile.flush();
    }
    return (bool)g_csvFile;
}

void rotateCsvIfNeeded() {
    if (g_csvSize < CSV_FILE_SIZE) return;
    if (g_csvFile) g_csvFile.close();
    g_csvIndex = (g_csvIndex + 1) % CSV_FILE_MAX;
    char path[28];
    buildCsvPath(g_csvIndex, path, sizeof(path));
    if (LittleFS.exists(path)) LittleFS.remove(path);
    g_csvSize = 0;
    openCsvForAppend();
}

bool storageLogSink(const char* line, size_t len) {
    if (!g_logSinkEnabled) return false;
    return storageAppendLogLine(line, len);
}

void storeTask(void* arg) {
    (void)arg;
    LogEntry entry;
    AttitudeFrame frame;
    uint32_t lastFlush = millis();

    for (;;) {
        bool didWrite = false;
        while (g_logQueue != nullptr && xQueueReceive(g_logQueue, &entry, 0) == pdTRUE) {
            if (g_readOnly || !g_mounted) continue;
            if (!g_logFile) {
                if (!openLogForAppend()) continue;
            }
            size_t n = strlen(entry.line);
            g_logFile.write((const uint8_t*)entry.line, n);
            g_logFile.write((const uint8_t*)"\n", 1);
            g_logSize += n + 1;
            didWrite = true;
            rotateLogIfNeeded();
        }

        while (g_csvQueue != nullptr && xQueueReceive(g_csvQueue, &frame, 0) == pdTRUE) {
            if (g_readOnly || !g_mounted || !g_recordEnabled) continue;
            if (!g_csvFile) {
                if (!openCsvForAppend()) continue;
            }
            char line[192];
            int n = snprintf(
                line, sizeof(line),
                "%lu,%lu,%.2f,%.2f,%.2f,%.4f,%.4f,%.4f,%.4f,%.2f,%.2f,%.2f,%.2f,%.2f,"
                "%.2f,%u,%.2f\n",
                (unsigned long)frame.timestamp_ms, (unsigned long)frame.seq,
                frame.heading_deg, frame.roll_deg, frame.pitch_deg, frame.quat_w,
                frame.quat_x, frame.quat_y, frame.quat_z, frame.lin_acc[0], frame.lin_acc[1],
                frame.lin_acc[2], frame.gyro[0], frame.gyro[1], frame.gyro[2],
                frame.calib[0], 0.0f);
            if (n > 0) {
                g_csvFile.write((const uint8_t*)line, (size_t)n);
                g_csvFile.flush();
                g_csvSize += (uint32_t)n;
                didWrite = true;
                rotateCsvIfNeeded();
            }
        }

        uint32_t now = millis();
        if (didWrite && (now - lastFlush) >= 500) {
            if (g_logFile) g_logFile.flush();
            if (g_csvFile) g_csvFile.flush();
            lastFlush = now;
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}
}  // namespace

void storageBegin() {
    g_mounted = LittleFS.begin(true, "/littlefs", 10, "storage");
    if (!g_mounted) {
        // 再尝试一次格式化
        LittleFS.format();
        g_mounted = LittleFS.begin(false, "/littlefs", 10, "storage");
    }
    if (g_mounted) {
        ensureDirs();
        // 双 app 分区迁移后 CSV 配额 6：清理旧 006/007 残留
        for (uint8_t i = CSV_FILE_MAX; i < 8; ++i) {
            char path[28];
            buildCsvPath(i, path, sizeof(path));
            if (LittleFS.exists(path)) {
                File old = LittleFS.open(path, "r");
                if (old) old.close();
                LittleFS.remove(path);
                LOG_I("STOR", "旧 CSV 配额文件已清理 %s", path);
            }
        }
        truncateTail("/log/log0.txt");
        truncateTail("/log/log1.txt");
        truncateTail("/log/log2.txt");
        for (uint8_t i = 0; i < CSV_FILE_MAX; ++i) {
            char path[28];
            buildCsvPath(i, path, sizeof(path));
            if (LittleFS.exists(path)) truncateTail(path);
        }

        // 找到当前日志索引
        for (uint8_t i = 0; i < LOG_FILE_MAX; ++i) {
            char path[24];
            buildLogPath(i, path, sizeof(path));
            if (!LittleFS.exists(path)) {
                g_logIndex = i;
                break;
            }
        }
        for (uint8_t i = 0; i < CSV_FILE_MAX; ++i) {
            char path[28];
            buildCsvPath(i, path, sizeof(path));
            if (!LittleFS.exists(path)) {
                g_csvIndex = i;
                break;
            }
        }
        openLogForAppend();
        LOG_I("STOR", "LittleFS mounted total=%luKB used=%luKB",
              (unsigned long)(LittleFS.totalBytes() / 1024),
              (unsigned long)(LittleFS.usedBytes() / 1024));
    } else {
        g_readOnly = true;
        faultRaise(FaultCode::StoreMount, FaultLevel::Degraded, "mount failed");
        LOG_E("STOR", "LittleFS mount failed, read-only mode");
    }

    g_logQueue = xQueueCreate(LOG_QUEUE_DEPTH, sizeof(LogEntry));
    g_csvQueue = xQueueCreate(CSV_QUEUE_DEPTH, sizeof(AttitudeFrame));
    logRegisterSink(storageLogSink, LogLevel::Info);
    xTaskCreatePinnedToCore(storeTask, "storeTask", 4096, nullptr, 2, &g_storeTask, 0);
}

bool storageAppendLogLine(const char* line, size_t len) {
    if (!g_mounted || g_readOnly || g_logQueue == nullptr || line == nullptr) return false;
    LogEntry e;
    memset(&e, 0, sizeof(e));
    size_t n = len < sizeof(e.line) - 1 ? len : sizeof(e.line) - 1;
    memcpy(e.line, line, n);
    return xQueueSend(g_logQueue, &e, 0) == pdTRUE;
}

void storageAppendCsv(const AttitudeFrame& frame) {
    if (!g_mounted || g_readOnly || g_csvQueue == nullptr) return;
    xQueueSend(g_csvQueue, &frame, 0);
}

FsInfo storageInfo() {
    FsInfo info;
    memset(&info, 0, sizeof(info));
    info.mounted = g_mounted;
    info.read_only = g_readOnly;
    if (g_mounted) {
        info.total_kb = (uint32_t)(LittleFS.totalBytes() / 1024);
        info.used_kb = (uint32_t)(LittleFS.usedBytes() / 1024);
        info.log_files = countFiles("/log", ".txt");
        info.csv_files = countFiles("/csv", ".csv");
    }
    return info;
}

bool storageFormat(bool confirm) {
    if (!confirm) return false;
    if (systemOtaActive()) {
        LOG_W("STOR", "升级进行中，拒绝格式化");
        return false;
    }
    if (g_logFile) g_logFile.close();
    if (g_csvFile) g_csvFile.close();
    g_recordEnabled = false;
    LittleFS.end();
    bool ok = LittleFS.format();
    g_mounted = LittleFS.begin(false, "/littlefs", 10, "storage");
    if (g_mounted) {
        g_readOnly = false;
        ensureDirs();
        openLogForAppend();
    }
    LOG_I("STOR", "format: %s", ok ? "ok" : "failed");
    return ok;
}

void storageSetRecordEnabled(bool enabled) {
    if (enabled && systemOtaActive()) return;
    if (enabled && (g_readOnly || !g_mounted)) return;
    g_recordEnabled = enabled;
    if (!enabled && g_csvFile) {
        g_csvFile.flush();
        g_csvFile.close();
    }
}

bool storageRecordEnabled() {
    return g_recordEnabled;
}

void storageSetLogSinkEnabled(bool enabled) {
    g_logSinkEnabled = enabled;
}

bool storageIsLogSinkEnabled() {
    return g_logSinkEnabled;
}

void storageFlush() {
    if (g_logFile) g_logFile.flush();
    if (g_csvFile) g_csvFile.flush();
}

void storageTick() {
    uint32_t now = millis();
    if ((now - g_lastTick) < 1000) return;
    g_lastTick = now;

    if (!g_mounted || g_readOnly) {
        if ((now - g_lastRemount) >= 60000UL) {
            g_lastRemount = now;
            g_mounted = LittleFS.begin(false, "/littlefs", 10, "storage");
            if (g_mounted) {
                g_readOnly = false;
                ensureDirs();
                openLogForAppend();
                faultClear(FaultCode::StoreMount);
                LOG_I("STOR", "LittleFS remount success");
            }
        }
        return;
    }

    uint32_t total = LittleFS.totalBytes();
    uint32_t used = LittleFS.usedBytes();
    if (total > 0) {
        uint32_t pct = (used * 100) / total;
        if (pct >= (100 - STORAGE_SPACE_LOW_PCT) && !g_lowSpace) {
            g_lowSpace = true;
            g_recordEnabled = false;
            if (g_csvFile) {
                g_csvFile.flush();
                g_csvFile.close();
            }
            LOG_W("STOR", "space low (%lu%% used), recording stopped", (unsigned long)pct);
            faultRaise(FaultCode::StoreWrite, FaultLevel::Warning, "space low");
        } else if (pct <= (100 - STORAGE_SPACE_RECOVER_PCT)) {
            g_lowSpace = false;
        }
    }
}

bool storageReadOnly() {
    return g_readOnly || !g_mounted;
}

bool storageEnsureDir(const char* path) {
    if (!g_mounted) return false;
    return LittleFS.mkdir(path);
}

const char* storageCsvHeader() {
    return kCsvHeader;
}

uint8_t storageLogFileCount() {
    return countFiles("/log", ".txt");
}

uint8_t storageCsvFileCount() {
    return countFiles("/csv", ".csv");
}