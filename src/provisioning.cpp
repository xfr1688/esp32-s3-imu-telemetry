#include "provisioning.h"

#include <string.h>

#include "log_hub.h"
#include "wifi_manager.h"

static const char* kProvisionPage =
    "<!DOCTYPE html><html lang='zh-CN'><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<title>ESP32-S3 IMU 配网</title>"
    "<style>"
    "body{font-family:system-ui,-apple-system,'Segoe UI',sans-serif;margin:0;"
    "background:#0f172a;color:#e2e8f0;display:flex;min-height:100vh;align-items:center;"
    "justify-content:center}"
    ".card{background:#1e293b;padding:28px 24px;border-radius:16px;width:min(92vw,380px);"
    "box-shadow:0 12px 40px rgba(0,0,0,.45)}"
    "h1{font-size:20px;margin:0 0 6px}p.sub{color:#94a3b8;font-size:13px;margin:0 0 20px}"
    "label{display:block;font-size:13px;margin:14px 0 6px;color:#cbd5e1}"
    "input{width:100%;box-sizing:border-box;padding:11px 12px;border-radius:9px;"
    "border:1px solid #334155;background:#0f172a;color:#f8fafc;font-size:15px}"
    "button{width:100%;margin-top:22px;padding:12px;border:0;border-radius:9px;"
    "background:#2563eb;color:#fff;font-size:16px;font-weight:600}"
    ".err{color:#f87171;font-size:13px;margin-top:12px;min-height:18px}"
    ".hint{color:#64748b;font-size:12px;margin-top:16px;line-height:1.6}"
    "</style></head><body><div class='card'>"
    "<h1>ESP32-S3 IMU 配网</h1>"
    "<p class='sub'>输入 2.4GHz WiFi 信息，保存后设备自动重启联网</p>"
    "<form method='POST' action='/provision'>"
    "<label>WiFi 名称 (SSID)</label>"
    "<input name='ssid' maxlength='32' autocomplete='off' required>"
    "<label>WiFi 密码 (8~63 位)</label>"
    "<input name='pass' type='password' minlength='8' maxlength='63' required>"
    "<button type='submit'>保存并连接</button>"
    "</form><div class='err'>%ERR%</div>"
    "<div class='hint'>提示：本设备仅支持 2.4GHz WiFi。配网热点空闲 10 分钟会自动关闭。</div>"
    "</div></body></html>";

const char* provisioningPageHtml() {
    static char page[2600];
    const char* err = "";
    snprintf(page, sizeof(page), "%s", kProvisionPage);
    // 替换错误占位符（简单字符串替换）
    char* pos = strstr(page, "%ERR%");
    if (pos != nullptr) {
        size_t tailLen = strlen(pos + 5);
        memmove(pos + strlen(err), pos + 5, tailLen + 1);
        memcpy(pos, err, strlen(err));
    }
    return page;
}

bool provisioningValidate(const char* ssid, const char* pass, char* err, size_t errLen) {
    if (ssid == nullptr || ssid[0] == '\0') {
        if (err) snprintf(err, errLen, "SSID 不能为空");
        return false;
    }
    size_t sl = strlen(ssid);
    if (sl > 32) {
        if (err) snprintf(err, errLen, "SSID 最长为 32 字符");
        return false;
    }
    if (pass == nullptr) {
        if (err) snprintf(err, errLen, "密码不能为空");
        return false;
    }
    size_t pl = strlen(pass);
    if (pl < 8 || pl > 63) {
        if (err) snprintf(err, errLen, "密码长度必须为 8~63 位");
        return false;
    }
    return true;
}

bool provisioningSubmit(const char* ssid, const char* pass) {
    if (!provisioningValidate(ssid, pass, nullptr, 0)) return false;
    LOG_I("PROV", "credentials received for ssid=%s pass=***", ssid);
    return wifiSubmitCredentials(ssid, pass);
}