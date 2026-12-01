#include "web_service.h"

#include <FS.h>
#include <LittleFS.h>
#include <WebServer.h>
#include <WiFi.h>
#include <esp_random.h>
#include <string.h>

#include "acq_task.h"
#include "app_config.h"
#include "battery_manager.h"
#include "config_store.h"
#include "imu_manager.h"
#include "led_manager.h"
#include "log_hub.h"
#include "ota_manager.h"
#include "power_manager.h"
#include "protocol.h"
#include "provisioning.h"
#include "storage_service.h"
#include "system_state.h"
#include "version.h"
#include "web_assets.h"
#include "wifi_manager.h"

namespace {
WebServer g_server(80);
char g_token[33] = {0};
bool g_started = false;

uint32_t g_bootId = 0;
uint32_t g_rateHitMs = 0;
uint8_t g_rateHits = 0;

String mimeFor(const String& path) {
    if (path.endsWith(".html")) return "text/html";
    if (path.endsWith(".css")) return "text/css";
    if (path.endsWith(".js")) return "application/javascript";
    if (path.endsWith(".json")) return "application/json";
    if (path.endsWith(".png")) return "image/png";
    if (path.endsWith(".svg")) return "image/svg+xml";
    return "text/plain";
}

void makeToken() {
    uint32_t a = esp_random();
    uint32_t b = esp_random();
    uint32_t c = esp_random();
    uint32_t d = esp_random();
    snprintf(g_token, sizeof(g_token), "%08lX%08lX%08lX%08lX", (unsigned long)a,
             (unsigned long)b, (unsigned long)c, (unsigned long)d);
    g_bootId = esp_random();
}

bool checkToken() {
    if (!g_server.hasHeader("X-IMU-Token")) return false;
    String supplied = g_server.header("X-IMU-Token");
    return supplied.equals(g_token);
}

bool rateLimit() {
    uint32_t now = millis();
    if ((now - g_rateHitMs) >= 1000) {
        g_rateHitMs = now;
        g_rateHits = 0;
    }
    g_rateHits++;
    return g_rateHits <= 10;
}

void sendJson(StatusSnapshot& st) {
    static char buf[3072];
    size_t len = protoEncodeJsonStatus(st, buf, sizeof(buf));
    if (len == 0) {
        g_server.send(500, "application/json", "{\"error\":\"encode\"}");
        return;
    }
    g_server.sendHeader("Cache-Control", "no-store");
    g_server.send(200, "application/json", buf);
}

void handleRoot() {
    // AP 模式下也直接进可视化主页；配网页仍可经 /provision 手动打开。
    if (LittleFS.exists("/www/index.html")) {
        File f = LittleFS.open("/www/index.html", "r");
        if (f) {
            g_server.sendHeader("Cache-Control", "no-store");
            g_server.streamFile(f, "text/html");
            f.close();
            return;
        }
    }
    if (wifiIsApMode()) {
        g_server.send_P(200, "text/html", provisioningPageHtml());
        return;
    }
    g_server.send_P(200, "text/html", webFallbackPage());
}

void handleProvisionPage() {
    g_server.send_P(200, "text/html", provisioningPageHtml());
}

void handleProvisionPost() {
    String ssid = g_server.arg("ssid");
    String pass = g_server.arg("pass");
    char err[96] = {0};
    if (!provisioningValidate(ssid.c_str(), pass.c_str(), err, sizeof(err))) {
        char page[2800];
        snprintf(page, sizeof(page), "%s", provisioningPageHtml());
        g_server.send(400, "text/html", page);
        return;
    }
    bool ok = provisioningSubmit(ssid.c_str(), pass.c_str());
    if (ok) {
        g_server.send(200, "text/html; charset=utf-8",
                      "<html><body style='font-family:system-ui;background:#0f172a;color:#e2e8f0;"
                      "padding:32px'><h2>保存成功，正在连接</h2>"
                      "<p>设备将在 30 秒内连接 WiFi，成功后本热点自动关闭。</p></body></html>");
        LOG_I("WEB", "provision submitted, connecting to %s", ssid.c_str());
    } else {
        g_server.send(500, "text/html; charset=utf-8",
                      "<html><body style='font-family:system-ui;background:#0f172a;color:#e2e8f0;"
                      "padding:32px'><h2>保存失败</h2><p>请检查凭据后重试。</p></body></html>");
    }
}

void handleBoot() {
    char buf[320];
    snprintf(buf, sizeof(buf),
             "{\"token\":\"%s\",\"device_id\":\"%s\",\"fw\":\"%s\",\"proto\":\"%s\","
             "\"boot_id\":%lu,\"mode\":\"%s\",\"ap_ssid\":\"%s\"}",
             g_token, imuDeviceId(), IMU_FW_VERSION, IMU_PROTOCOL_VERSION,
             (unsigned long)g_bootId, wifiIsApMode() ? "ap" : "sta",
             wifiIsApMode() ? wifiApSsid() : "");
    g_server.sendHeader("Cache-Control", "no-store");
    g_server.send(200, "application/json", buf);
}

void handleStatus() {
    StatusSnapshot st;
    systemBuildStatus(st);
    sendJson(st);
}

void handleLive() {
    AttitudeFrame f;
    if (!acqCopyLatest(f)) {
        g_server.send(200, "application/json", "{\"ready\":false}");
        return;
    }
    static char buf[512];
    size_t len = protoEncodeJsonLive(f, buf, sizeof(buf));
    if (len == 0) {
        g_server.send(500, "application/json", "{\"error\":\"encode\"}");
        return;
    }
    g_server.sendHeader("Cache-Control", "no-store");
    g_server.send(200, "application/json", buf);
}

void handleConfig() {
    if (!checkToken()) {
        g_server.send(401, "application/json", "{\"error\":\"unauthorized\"}");
        return;
    }
    if (!rateLimit()) {
        g_server.send(429, "application/json", "{\"error\":\"rate_limited\"}");
        return;
    }

    bool changed = false;
    if (g_server.hasArg("rate")) {
        long v = g_server.arg("rate").toInt();
        if (v >= 1 && v <= 100) changed |= configApplyRate((uint16_t)v);
    }
    if (g_server.hasArg("proto")) {
        String p = g_server.arg("proto");
        changed |= configApplyProtocol(p == "bin" ? Protocol::Bin : Protocol::Json);
    }
    if (g_server.hasArg("link")) {
        changed |= configApplyLink(g_server.arg("link") == "1");
    }
    if (g_server.hasArg("udp")) {
        String s = g_server.arg("udp");
        if (s == "off" || s.length() == 0) {
            changed |= configApplyUdp(0, 0);
        } else {
            int colon = s.indexOf(':');
            if (colon > 0) {
                String ip = s.substring(0, colon);
                long port = s.substring(colon + 1).toInt();
                IPAddress addr;
                if (addr.fromString(ip) && port > 0 && port <= 65535) {
                    uint8_t b[4] = {addr[0], addr[1], addr[2], addr[3]};
                    changed |= configApplyUdp(ipFromBytes(b[0], b[1], b[2], b[3]),
                                              (uint16_t)port);
                }
            }
        }
    }
    if (g_server.hasArg("tcp")) {
        long port = g_server.arg("tcp").toInt();
        changed |= configApplyTcp((port > 0 && port <= 65535) ? (uint16_t)port : 0);
    }
    if (g_server.hasArg("record")) {
        bool on = g_server.arg("record") == "1";
        changed |= configApplyRecord(on);
        storageSetRecordEnabled(on);
    }
    if (g_server.hasArg("log_level")) {
        String lv = g_server.arg("log_level");
        LogLevel level = LogLevel::Info;
        if (lv == "error") level = LogLevel::Error;
        else if (lv == "warn") level = LogLevel::Warn;
        else if (lv == "debug") level = LogLevel::Debug;
        changed |= configApplyLogLevel(level);
        logSetLevel(level);
    }
    if (g_server.hasArg("led_mute")) {
        bool mute = g_server.arg("led_mute") == "1";
        changed |= configApplyMute(mute);
        ledSetMuted(mute);
    }
    if (g_server.hasArg("sleep_timeout")) {
        long m = g_server.arg("sleep_timeout").toInt();
        changed |= configApplySleepTimeout((uint16_t)m);
    }

    webBroadcastConfig();
    StatusSnapshot st;
    systemBuildStatus(st);
    sendJson(st);
    (void)changed;
}

void handleControl() {
    if (!checkToken()) {
        g_server.send(401, "application/json", "{\"error\":\"unauthorized\"}");
        return;
    }
    if (!rateLimit()) {
        g_server.send(429, "application/json", "{\"error\":\"rate_limited\"}");
        return;
    }

    String cmd = g_server.arg("cmd");
    if (cmd == "cal_save") {
        bool ok = false;
        if (!imuRequestMaintenance(ImuMaintenance::SaveCal, 3000, &ok)) {
            g_server.send(409, "application/json", "{\"error\":\"busy\"}");
            return;
        }
        g_server.send(ok ? 200 : 400, "application/json",
                      ok ? "{\"ok\":true}" : "{\"error\":\"calibration_incomplete\"}");
        return;
    }
    if (cmd == "imu_reinit") {
        bool ok = false;
        imuRequestMaintenance(ImuMaintenance::Reinit, 3000, &ok);
        g_server.send(200, "application/json", ok ? "{\"ok\":true}" : "{\"error\":\"busy\"}");
        return;
    }
    if (cmd == "led_test") {
        uint16_t r = (uint16_t)g_server.arg("r").toInt();
        uint16_t g = (uint16_t)g_server.arg("g").toInt();
        uint16_t b = (uint16_t)g_server.arg("b").toInt();
        ledSetManual(r, g, b, 30000);
        g_server.send(200, "application/json", "{\"ok\":true}");
        return;
    }
    if (cmd == "led_auto") {
        ledSetManual(0, 0, 0, 1);
        g_server.send(200, "application/json", "{\"ok\":true}");
        return;
    }
    if (cmd == "reboot") {
        if (g_server.arg("confirm") != "1") {
            g_server.send(400, "application/json", "{\"error\":\"confirm_required\"}");
            return;
        }
        g_server.send(200, "application/json", "{\"ok\":true,\"reboot\":true}");
        delay(100);
        systemRequestReboot();
        return;
    }
    if (cmd == "factory") {
        if (g_server.arg("confirm") != "1") {
            g_server.send(400, "application/json", "{\"error\":\"confirm_required\"}");
            return;
        }
        g_server.send(200, "application/json", "{\"ok\":true,\"factory\":true}");
        systemRequestFactoryReset();
        return;
    }
    if (cmd == "sleep") {
        long sec = g_server.arg("sec").toInt();
        g_server.send(200, "application/json", "{\"ok\":true}");
        delay(100);
        powerDeepSleep((uint32_t)sec);
        return;
    }
    g_server.send(400, "application/json", "{\"error\":\"unknown_cmd\"}");
}

bool isDownloadAllowed(const String& path) {
    if (path.indexOf("..") >= 0) return false;
    if (path.startsWith("/log/log") && path.endsWith(".txt")) return true;
    if (path.startsWith("/csv/imu_") && path.endsWith(".csv")) return true;
    return false;
}

void handleFiles() {
    String path = g_server.arg("path");
    if (!isDownloadAllowed(path)) {
        g_server.send(400, "text/plain; charset=utf-8", "非法路径");
        return;
    }
    if (!LittleFS.exists(path)) {
        g_server.send(404, "text/plain; charset=utf-8", "暂无记录");
        return;
    }
    File f = LittleFS.open(path, "r");
    if (!f) {
        g_server.send(500, "text/plain; charset=utf-8", "打开失败");
        return;
    }
    g_server.sendHeader("Content-Disposition", "attachment; filename=\"" + path.substring(1) + "\"");
    g_server.streamFile(f, "application/octet-stream");
    f.close();
}

void handleStatic() {
    String path = g_server.uri();
    if (path.indexOf("..") >= 0) {
        g_server.send(404, "text/plain", "not found");
        return;
    }
    bool gzipOk = g_server.header("Accept-Encoding").indexOf("gzip") >= 0;
    String gz = path + ".gz";
    String filePath = (gzipOk && LittleFS.exists(gz)) ? gz : path;
    if (!LittleFS.exists(filePath)) {
        g_server.send(404, "text/plain", "not found");
        return;
    }
    File f = LittleFS.open(filePath, "r");
    if (!f) {
        g_server.send(404, "text/plain", "not found");
        return;
    }
    if (filePath.endsWith(".gz")) {
        g_server.sendHeader("Content-Encoding", "gzip");
    }
    g_server.sendHeader("Cache-Control", "max-age=3600");
    g_server.streamFile(f, mimeFor(path));
    f.close();
}

void handleNotFound() {
    String uri = g_server.uri();
    if (uri.startsWith("/www/") || uri == "/favicon.ico") {
        if (uri == "/favicon.ico") {
            g_server.send(204, "text/plain", "");
            return;
        }
        handleStatic();
        return;
    }
    if (wifiIsApMode()) {
        g_server.sendHeader("Location", "/provision");
        g_server.send(302, "text/plain", "");
        return;
    }
    g_server.send_P(200, "text/html", webFallbackPage());
}

OtaImageMeta g_otaMeta;
OtaError g_otaErr = OtaError::None;
int g_otaHttpCode = 500;
bool g_otaUploadOk = false;
bool g_otaUploadStarted = false;

int httpCodeForOtaError(OtaError err) {
    switch (err) {
        case OtaError::Auth: return 401;
        case OtaError::Busy: return 409;
        case OtaError::TooLarge: return 413;
        case OtaError::VersionRejected:
        case OtaError::Layout: return 400;
        case OtaError::Battery:
        case OtaError::Disabled: return 503;
        default: return 500;
    }
}

void sendOtaError(int httpCode, OtaError err, const char* message) {
    char buf[256];
    snprintf(buf, sizeof(buf), "{\"ok\":false,\"code\":\"%s\",\"message\":\"%s\"}",
             otaErrorString((uint16_t)err), message != nullptr ? message : "ota failed");
    g_server.send(httpCode, "application/json", buf);
}

void handleOtaPage() {
    if (!otaCompiled()) {
        g_server.send(404, "text/plain", "OTA disabled");
        return;
    }
    if (LittleFS.exists("/www/ota.html")) {
        File f = LittleFS.open("/www/ota.html", "r");
        if (f) {
            g_server.sendHeader("Cache-Control", "no-store");
            g_server.streamFile(f, "text/html");
            f.close();
            return;
        }
    }
    g_server.send_P(200, "text/html", otaFallbackPage());
}

void handleOtaStatus() {
    StatusSnapshot st;
    systemBuildStatus(st);
    char buf[640];
    size_t len = protoEncodeJsonOta(st.ota, buf, sizeof(buf));
    if (len == 0) {
        g_server.send(500, "application/json", "{\"error\":\"encode\"}");
        return;
    }
    g_server.sendHeader("Cache-Control", "no-store");
    g_server.send(200, "application/json", buf);
}

void handleOtaCancel() {
    if (!checkToken()) {
        sendOtaError(401, OtaError::Auth, "unauthorized");
        return;
    }
    if (otaRequestCancel()) {
        g_server.send(200, "application/json", "{\"ok\":true,\"cancel\":\"requested\"}");
    } else {
        sendOtaError(409, OtaError::Busy, "no active session");
    }
}

void handleOtaRollback() {
    if (!checkToken()) {
        sendOtaError(401, OtaError::Auth, "unauthorized");
        return;
    }
    if (g_server.arg("confirm") != "1") {
        sendOtaError(400, OtaError::RollbackTarget, "confirm=1 required");
        return;
    }
    if (!otaManualRollback(true)) {
        sendOtaError(409, OtaError::RollbackTarget, "no valid previous image");
        return;
    }
    g_server.send(200, "application/json", "{\"ok\":true,\"reboot\":true}");
}

void handleOtaUploadDone() {
    if (g_otaUploadOk && g_otaHttpCode == 200) {
        g_server.send(200, "application/json",
                      "{\"ok\":true,\"message\":\"firmware verified, rebooting\",\"reboot_in\":2}");
    } else {
        int code = (g_otaHttpCode == 499) ? 500 : g_otaHttpCode;
        if (code == 0) code = 500;
        sendOtaError(code, g_otaErr, "firmware upload failed");
    }
    g_otaUploadOk = false;
    g_otaUploadStarted = false;
}

void handleOtaUpload() {
    HTTPUpload& upload = g_server.upload();
    if (upload.status == UPLOAD_FILE_START) {
        g_otaUploadOk = false;
        g_otaUploadStarted = false;
        g_otaErr = OtaError::None;
        g_otaHttpCode = 500;
        memset(&g_otaMeta, 0, sizeof(g_otaMeta));

        if (!otaCompiled()) {
            g_otaErr = OtaError::Disabled;
            g_otaHttpCode = 404;
            return;
        }
        if (!checkToken()) {
            g_otaErr = OtaError::Auth;
            g_otaHttpCode = 401;
            return;
        }
        if (!g_server.hasHeader("X-IMU-Confirm") ||
            g_server.header("X-IMU-Confirm") != "1") {
            g_otaErr = OtaError::Auth;
            g_otaHttpCode = 400;
            return;
        }
        if (!g_server.hasHeader("X-Image-Version") ||
            !g_server.hasHeader("X-Image-Layout") ||
            !g_server.hasHeader("X-Image-Size")) {
            g_otaErr = OtaError::VersionRejected;
            g_otaHttpCode = 400;
            return;
        }

        String version = g_server.header("X-Image-Version");
        String sizeStr = g_server.header("X-Image-Size");
        long layout = g_server.header("X-Image-Layout").toInt();
        long size = sizeStr.toInt();
        strncpy(g_otaMeta.version, version.c_str(), sizeof(g_otaMeta.version) - 1);
        g_otaMeta.version[sizeof(g_otaMeta.version) - 1] = '\0';
        g_otaMeta.hasVersion = version.length() > 0;
        g_otaMeta.layout = (uint16_t)layout;
        g_otaMeta.hasLayout = true;
        g_otaMeta.size = size > 0 ? (uint32_t)size : 0;

        if (g_server.hasHeader("X-Image-Sha256")) {
            String sha = g_server.header("X-Image-Sha256");
            if (sha.length() == 64) {
                strncpy(g_otaMeta.sha256, sha.c_str(), sizeof(g_otaMeta.sha256) - 1);
                g_otaMeta.hasSha256 = true;
            }
        }

        if (size <= 0 || size > (long)IMU_OTA_IMAGE_MAX_BYTES) {
            g_otaErr = OtaError::TooLarge;
            g_otaHttpCode = 413;
            return;
        }
        if (g_server.hasHeader("Content-Length")) {
            long contentLength = g_server.header("Content-Length").toInt();
            if (contentLength > 0 && (contentLength < size || (contentLength - size) > 8192)) {
                g_otaErr = OtaError::TooLarge;
                g_otaHttpCode = 400;
                return;
            }
        }

        String client = g_server.client().remoteIP().toString();
        if (!otaBeginSession(OtaChannel::Web, client.c_str(), g_otaMeta, &g_otaErr)) {
            g_otaHttpCode = httpCodeForOtaError(g_otaErr);
            return;
        }
        g_otaUploadOk = true;
        g_otaUploadStarted = true;
        g_otaHttpCode = 200;
    } else if (upload.status == UPLOAD_FILE_WRITE) {
        if (!g_otaUploadOk) return;
        if (!otaWriteChunk(upload.buf, upload.currentSize, &g_otaErr)) {
            g_otaUploadOk = false;
            g_otaHttpCode = httpCodeForOtaError(g_otaErr);
        }
    } else if (upload.status == UPLOAD_FILE_END) {
        if (!g_otaUploadOk) return;
        if (!otaFinishSession(&g_otaErr)) {
            g_otaUploadOk = false;
            g_otaHttpCode = httpCodeForOtaError(g_otaErr);
        } else {
            g_otaHttpCode = 200;
        }
    } else if (upload.status == UPLOAD_FILE_ABORTED) {
        if (g_otaUploadStarted && otaIsActive()) {
            otaAbort(OtaError::Transfer);
        }
        g_otaUploadOk = false;
        g_otaUploadStarted = false;
        g_otaHttpCode = 499;
        g_otaErr = OtaError::Transfer;
    }
}

void handleOptions() {
    g_server.sendHeader("Access-Control-Allow-Origin", "*");
    g_server.sendHeader("Access-Control-Allow-Headers",
                        "X-IMU-Token, X-IMU-Confirm, X-Image-Version, X-Image-Layout, "
                        "X-Image-Size, X-Image-Sha256, Content-Type, Content-Length");
    g_server.sendHeader("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
    g_server.send(204, "text/plain", "");
}
}  // namespace

void webBegin() {
    if (!IMU_ENABLE_WEB) return;
    if (g_started) return;
    makeToken();

    const char* headers[] = {"X-IMU-Token", "X-IMU-Confirm", "X-Image-Version",
                             "X-Image-Layout", "X-Image-Size", "X-Image-Sha256",
                             "Content-Type", "Content-Length"};
    g_server.collectHeaders(headers, 8);

    g_server.on("/", HTTP_GET, handleRoot);
    g_server.on("/provision", HTTP_GET, handleProvisionPage);
    g_server.on("/provision", HTTP_POST, handleProvisionPost);
    g_server.on("/api/v1/boot", HTTP_GET, handleBoot);
    g_server.on("/api/v1/status", HTTP_GET, handleStatus);
    g_server.on("/api/v1/live", HTTP_GET, handleLive);
    g_server.on("/api/v1/config", HTTP_POST, handleConfig);
    g_server.on("/api/v1/control", HTTP_POST, handleControl);
    g_server.on("/api/v1/files", HTTP_GET, handleFiles);
    g_server.on("/ota", HTTP_GET, handleOtaPage);
    g_server.on("/api/v1/ota/upload", HTTP_POST, handleOtaUploadDone, handleOtaUpload);
    g_server.on("/api/v1/ota/apply", HTTP_POST, handleOtaUploadDone, handleOtaUpload);
    g_server.on("/api/v1/ota/status", HTTP_GET, handleOtaStatus);
    g_server.on("/api/v1/ota/cancel", HTTP_POST, handleOtaCancel);
    g_server.on("/api/v1/ota/rollback", HTTP_POST, handleOtaRollback);
    g_server.on("/api/v1/config", HTTP_OPTIONS, handleOptions);
    g_server.on("/api/v1/control", HTTP_OPTIONS, handleOptions);
    g_server.on("/api/v1/ota/upload", HTTP_OPTIONS, handleOptions);
    g_server.on("/api/v1/ota/apply", HTTP_OPTIONS, handleOptions);
    g_server.on("/api/v1/ota/cancel", HTTP_OPTIONS, handleOptions);
    g_server.on("/api/v1/ota/rollback", HTTP_OPTIONS, handleOptions);

    g_server.onNotFound(handleNotFound);

    g_server.begin();
    g_started = true;
    LOG_I("WEB", "http server started on :80 token=%s", g_token);
}

void webLoop() {
    if (!g_started) return;
    g_server.handleClient();
}

void webBroadcastConfig() {
    LOG_I("WEB", "config changed (revision=%lu)", (unsigned long)configRevision());
}

void webBroadcastEvent(EventCode ev) {
    LOG_D("WEB", "event %u", (unsigned)ev);
}

const char* webToken() {
    return g_token;
}

bool webIsStarted() {
    return g_started;
}

void webNoteClient() {
    // 内置 WebServer 不做连接计数；保留接口供上层活动检测
}