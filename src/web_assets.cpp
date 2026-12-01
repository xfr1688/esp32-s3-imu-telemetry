#include "web_assets.h"

// 文件系统不可用时的内置降级页（PROGMEM，无外部依赖）
static const char kFallback[] PROGMEM = R"HTML(
<!DOCTYPE html><html lang="zh-CN"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>ESP32-S3 IMU</title>
<style>
body{font-family:system-ui,-apple-system,'Segoe UI',sans-serif;background:#0f172a;color:#e2e8f0;
margin:0;padding:24px;line-height:1.6}
.card{max-width:640px;margin:0 auto;background:#1e293b;border-radius:14px;padding:24px}
h1{font-size:20px;margin:0 0 8px}.muted{color:#94a3b8;font-size:13px}
pre{background:#0f172a;padding:12px;border-radius:8px;overflow:auto;font-size:12px}
a{color:#60a5fa}
</style></head><body><div class="card">
<h1>ESP32-S3 IMU 节点</h1>
<p class="muted">文件系统不可用，当前为内置降级页面。遥测与串口功能仍可用。</p>
<p>实时数据：<a href="/api/v1/live">/api/v1/live</a>　状态：<a href="/api/v1/status">/api/v1/status</a></p>
<pre id="out">loading...</pre>
<script>
setInterval(async()=>{try{
const r=await fetch('/api/v1/live');const j=await r.json();
document.getElementById('out').textContent=JSON.stringify(j,null,2);
}catch(e){document.getElementById('out').textContent='数据中断: '+e;}},200);
</script></div></body></html>
)HTML";

const char* webFallbackPage() {
    return kFallback;
}
static const char kOtaFallback[] PROGMEM = R"HTML(
<!DOCTYPE html><html lang="zh-CN"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>OTA 升级</title></head>
<body style="font-family:system-ui;background:#0f172a;color:#e2e8f0;padding:28px">
<div style="max-width:620px;margin:0 auto;background:#1e293b;padding:24px;border-radius:14px">
<h2>OTA 页面资源缺失</h2>
<p>OTA 接口可用，但 LittleFS 中没有 <code>/www/ota.html</code>。</p>
<p>请通过 USB 执行 <code>pio run -t uploadfs</code> 烧录前端资源。</p>
<p>状态接口：<a style="color:#60a5fa" href="/api/v1/ota/status">/api/v1/ota/status</a></p>
</div></body></html>
)HTML";

const char* otaFallbackPage() {
    return kOtaFallback;
}