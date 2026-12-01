(() => {
  "use strict";

  const $ = (id) => document.getElementById(id);
  const state = { token: "", file: null, xhr: null, pct: 0, polling: null, active: false };

  function setMsg(text, isErr) {
    const el = $("msg");
    el.textContent = text || "";
    el.className = "msg" + (isErr ? " err" : "");
  }

  function setProgress(pct, phase, detail) {
    state.pct = Math.max(state.pct, Math.min(100, pct));
    $("bar").style.width = state.pct + "%";
    $("pct").textContent = state.pct + "%";
    if (phase) $("phase").textContent = phase;
    if (detail) $("detail").textContent = detail;
  }

  function fmtBytes(n) {
    if (!n) return "0 B";
    if (n > 1024 * 1024) return (n / 1024 / 1024).toFixed(2) + " MiB";
    if (n > 1024) return (n / 1024).toFixed(1) + " KiB";
    return n + " B";
  }

  async function boot() {
    const r = await fetch("/api/v1/boot", { cache: "no-store" });
    const j = await r.json();
    state.token = j.token || "";
    $("mode").textContent = j.mode === "ap" ? "AP 配网" : "STA";
  }

  function applyStatus(s) {
    $("fw").textContent = s.active_version || "--";
    $("slot").textContent = "ota_" + (s.active_slot || 0);
    $("layout").textContent = s.layout_version || 2;
    $("rollback").textContent = s.rollback_available ? "可用" : "不可用（无有效旧版本）";
    $("maxSize").textContent = fmtBytes(s.image_max_bytes);
    $("usedSize").textContent = fmtBytes(s.bytes_received || 0) + " / " + fmtBytes(s.total_bytes || 0);
    $("lastResult").textContent =
      (s.last_result || "none") + (s.last_error ? " · " + s.last_error : "");
    $("hostname").textContent = s.hostname || "--";
    $("ardHost").textContent = s.hostname || "--";
    $("arduino").textContent = (s.hostname || "--") + ":3232";
    if (s.state === "pending_verify") {
      setProgress(100, "等待健康确认", "新固件已启动，60 秒内完成自检后自动确认");
    } else if (s.state === "valid") {
      setProgress(100, "升级完成", "新固件已确认有效");
    } else if (s.state === "failed") {
      setProgress(state.pct, "升级失败", s.last_error || "请查看串口日志");
    } else if (s.state === "rolled_back") {
      setProgress(100, "已回滚", "设备已切回上一版本");
    }
  }

  async function pollStatus() {
    try {
      const r = await fetch("/api/v1/ota/status", { cache: "no-store" });
      if (!r.ok) throw new Error("HTTP " + r.status);
      const s = await r.json();
      applyStatus(s);
      if (state.active && (s.state === "receiving" || s.state === "verifying")) {
        setProgress(Math.max(state.pct, s.progress || 0),
                    s.state === "verifying" ? "校验中" : "写入中",
                    "设备进度 " + (s.progress || 0) + "%");
      }
      $("connDot").className = "dot on";
    } catch (e) {
      $("connDot").className = "dot warn";
    }
  }

  function parseVersionFromName(name) {
    const m = /(\d+)\.(\d+)\.(\d+)/.exec(name || "");
    return m ? m[1] + "." + m[2] + "." + m[3] : "";
  }

  function bind() {
    $("file").addEventListener("change", (e) => {
      state.file = e.target.files[0] || null;
      if (!state.file) return;
      const v = parseVersionFromName(state.file.name);
      if (v) $("version").value = v;
      setMsg("已选择 " + state.file.name + " · " + fmtBytes(state.file.size));
    });

    $("btnUpload").addEventListener("click", () => {
      if (!state.file) { setMsg("请先选择 firmware.bin", true); return; }
      if (!$("confirm").checked) { setMsg("请勾选确认后再升级", true); return; }
      const version = $("version").value.trim();
      if (!/^\d+\.\d+\.\d+$/.test(version)) {
        setMsg("目标版本格式必须为 MAJOR.MINOR.PATCH，例如 1.2.0", true);
        return;
      }
      const layout = parseInt($("layoutInput").value, 10);
      const xhr = new XMLHttpRequest();
      state.xhr = xhr;
      state.active = true;
      state.pct = 0;
      setMsg("正在上传，请勿断电/关闭页面");
      setProgress(0, "准备上传", "文件 " + fmtBytes(state.file.size));
      xhr.open("POST", "/api/v1/ota/upload");
      xhr.setRequestHeader("X-IMU-Token", state.token);
      xhr.setRequestHeader("X-IMU-Confirm", "1");
      xhr.setRequestHeader("X-Image-Version", version);
      xhr.setRequestHeader("X-Image-Layout", String(layout));
      xhr.setRequestHeader("X-Image-Size", String(state.file.size));
      xhr.upload.onprogress = (e) => {
        if (!e.lengthComputable) return;
        const pct = 5 + Math.floor((e.loaded * 65) / e.total);
        setProgress(pct, "上传中", "已发送 " + fmtBytes(e.loaded) + " / " + fmtBytes(e.total));
      };
      xhr.onload = async () => {
        state.active = false;
        let body = {};
        try { body = JSON.parse(xhr.responseText || "{}"); } catch (e) { body = {}; }
        if (xhr.status === 200) {
          setProgress(95, "切换分区", "设备即将重启并执行 60 秒健康确认");
          setMsg(body.message || "升级成功，设备正在重启");
          setTimeout(pollStatus, 3000);
        } else {
          setMsg("升级失败：" + (body.code || xhr.status) + " " + (body.message || ""), true);
          setProgress(state.pct, "失败", body.code || "请查看串口日志");
        }
        state.xhr = null;
      };
      xhr.onerror = () => {
        state.active = false;
        setMsg("上传连接中断，设备仍运行旧固件", true);
        setProgress(state.pct, "连接中断", "可重新尝试");
        state.xhr = null;
      };
      const fd = new FormData();
      fd.append("firmware", state.file, state.file.name);
      xhr.send(fd);
    });

    $("btnCancel").addEventListener("click", async () => {
      if (state.xhr) state.xhr.abort();
      try {
        await fetch("/api/v1/ota/cancel", {
          method: "POST",
          headers: { "X-IMU-Token": state.token },
        });
      } catch (e) { /* ignore */ }
      state.active = false;
      setMsg("已请求取消；如传输已结束，请以设备状态为准");
    });

    $("btnRollback").addEventListener("click", async () => {
      if (!confirm("确定回滚到上一版本并重启？")) return;
      try {
        const r = await fetch("/api/v1/ota/rollback", {
          method: "POST",
          headers: {
            "Content-Type": "application/x-www-form-urlencoded",
            "X-IMU-Token": state.token,
          },
          body: "confirm=1",
        });
        if (!r.ok) throw new Error(await r.text());
        setMsg("回滚已安排，设备正在重启");
      } catch (e) {
        setMsg("回滚失败：" + e, true);
      }
    });
  }

  boot().then(() => {
    bind();
    pollStatus();
    setInterval(pollStatus, 1000);
  }).catch((e) => setMsg("初始化失败：" + e, true));
})();