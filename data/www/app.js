(() => {
  "use strict";

  const $ = (id) => document.getElementById(id);
  const state = {
    token: "",
    last: null,
    lastMs: 0,
    windowSec: 30,
    series: { h: [], r: [], p: [], t: [] },
    online: false,
    booted: false,
  };

  const MAX_POINTS = 600;

  function setMsg(text, isErr) {
    const el = $("msg");
    el.textContent = text || "";
    el.className = "msg" + (isErr ? " err" : "");
  }

  function fmtUptime(ms) {
    const s = Math.floor(ms / 1000);
    const h = Math.floor(s / 3600);
    const m = Math.floor((s % 3600) / 60);
    const ss = s % 60;
    return (h ? h + "h " : "") + m + "m " + ss + "s";
  }

  async function boot() {
    try {
      const r = await fetch("/api/v1/boot", { cache: "no-store" });
      const j = await r.json();
      state.token = j.token || "";
      $("deviceId").textContent = j.device_id || "--";
      state.booted = true;
      setMsg("已连接设备，token 已获取");
    } catch (e) {
      setMsg("获取设备信息失败：" + e, true);
    }
  }

  function markOnline(on) {
    state.online = on;
    const dot = $("connDot");
    dot.className = "dot" + (on ? " on" : "");
  }

  async function pollLive() {
    if (state.windowSec && document.hidden) return;
    try {
      const r = await fetch("/api/v1/live", { cache: "no-store" });
      if (!r.ok) throw new Error("HTTP " + r.status);
      const j = await r.json();
      if (j.ready === false) {
        markOnline(false);
        return;
      }
      markOnline(true);
      state.last = j;
      state.lastMs = performance.now();
      pushSample(j);
      renderReadouts(j);
      drawChart();
      draw3D(j);
    } catch (e) {
      markOnline(false);
    }
  }

  function pushSample(j) {
    const t = Date.now();
    state.series.t.push(t);
    state.series.h.push(j.h);
    state.series.r.push(j.r);
    state.series.p.push(j.p);
    const cutoff = t - state.windowSec * 1000 - 2000;
    while (state.series.t.length && state.series.t[0] < cutoff) {
      state.series.t.shift();
      state.series.h.shift();
      state.series.r.shift();
      state.series.p.shift();
    }
    while (state.series.t.length > MAX_POINTS) {
      state.series.t.shift();
      state.series.h.shift();
      state.series.r.shift();
      state.series.p.shift();
    }
  }

  function renderReadouts(j) {
    $("vH").textContent = j.h.toFixed(1) + "°";
    $("vR").textContent = j.r.toFixed(1) + "°";
    $("vP").textContent = j.p.toFixed(1) + "°";
    $("view3dHint").textContent =
      "校准 [" + j.cal.join(",") + "] · " + (j.motion || "unknown");
  }

  function drawChart() {
    const c = $("chart");
    const dpr = window.devicePixelRatio || 1;
    const w = c.clientWidth, h = c.clientHeight;
    if (c.width !== Math.floor(w * dpr) || c.height !== Math.floor(h * dpr)) {
      c.width = Math.floor(w * dpr);
      c.height = Math.floor(h * dpr);
    }
    const ctx = c.getContext("2d");
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.clearRect(0, 0, w, h);

    const pad = { l: 34, r: 8, t: 8, b: 18 };
    const iw = w - pad.l - pad.r;
    const ih = h - pad.t - pad.b;

    ctx.strokeStyle = "#1b2a46";
    ctx.lineWidth = 1;
    for (let i = 0; i <= 4; i++) {
      const y = pad.t + (ih * i) / 4;
      ctx.beginPath();
      ctx.moveTo(pad.l, y);
      ctx.lineTo(pad.l + iw, y);
      ctx.stroke();
    }

    const times = state.series.t;
    if (times.length < 2) return;
    const t0 = times[0];
    const t1 = Math.max(times[times.length - 1], t0 + 1000);

    const draw = (arr, color, range, offset) => {
      ctx.strokeStyle = color;
      ctx.lineWidth = 1.6;
      ctx.beginPath();
      for (let i = 0; i < times.length; i++) {
        const x = pad.l + ((times[i] - t0) / (t1 - t0)) * iw;
        const v = Math.max(-range, Math.min(range, arr[i] - offset));
        const y = pad.t + ih * (0.5 - v / (2 * range));
        if (i === 0) ctx.moveTo(x, y);
        else ctx.lineTo(x, y);
      }
      ctx.stroke();
    };

    draw(state.series.h, "#4d8dff", 180, 180);
    draw(state.series.r, "#34d399", 180, 0);
    draw(state.series.p, "#fbbf24", 180, 0);

    ctx.fillStyle = "#6f86ab";
    ctx.font = "10px system-ui";
    ctx.fillText("-180", 4, pad.t + ih * 0.95);
    ctx.fillText("0", 18, pad.t + ih * 0.52);
    ctx.fillText("180", 8, pad.t + 8);
  }

  function draw3D(j) {
    const c = $("view3d");
    const dpr = window.devicePixelRatio || 1;
    const w = c.clientWidth, h = c.clientHeight;
    if (c.width !== Math.floor(w * dpr) || c.height !== Math.floor(h * dpr)) {
      c.width = Math.floor(w * dpr);
      c.height = Math.floor(h * dpr);
    }
    const ctx = c.getContext("2d");
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.clearRect(0, 0, w, h);

    const w4 = j.qw, x4 = j.qx, y4 = j.qy, z4 = j.qz;
    const R = [
      [1 - 2 * (y4 * y4 + z4 * z4), 2 * (x4 * y4 - w4 * z4), 2 * (x4 * z4 + w4 * y4)],
      [2 * (x4 * y4 + w4 * z4), 1 - 2 * (x4 * x4 + z4 * z4), 2 * (y4 * z4 - w4 * x4)],
      [2 * (x4 * z4 - w4 * y4), 2 * (y4 * z4 + w4 * x4), 1 - 2 * (x4 * x4 + y4 * y4)],
    ];

    const cube = [
      [-1, -1, -1], [1, -1, -1], [1, 1, -1], [-1, 1, -1],
      [-1, -1, 1], [1, -1, 1], [1, 1, 1], [-1, 1, 1],
    ];
    const edges = [
      [0, 1], [1, 2], [2, 3], [3, 0],
      [4, 5], [5, 6], [6, 7], [7, 4],
      [0, 4], [1, 5], [2, 6], [3, 7],
    ];

    const cx = w / 2, cy = h / 2;
    const scale = Math.min(w, h) * 0.16;
    const project = (p) => {
      // 设备坐标：+X 前、+Y 左、+Z 上；屏幕 y 向下
      const x = R[0][0] * p[0] + R[0][1] * p[1] + R[0][2] * p[2];
      const y = R[1][0] * p[0] + R[1][1] * p[1] + R[1][2] * p[2];
      const z = R[2][0] * p[0] + R[2][1] * p[1] + R[2][2] * p[2];
      return [cx + x * scale, cy - y * scale, z];
    };

    // 地面参考线
    ctx.strokeStyle = "#1b2a46";
    ctx.lineWidth = 1;
    ctx.beginPath();
    ctx.ellipse(cx, cy + scale * 1.15, scale * 1.4, scale * 0.35, 0, 0, Math.PI * 2);
    ctx.stroke();

    const pts = cube.map(project);
    ctx.strokeStyle = "#5b8ee8";
    ctx.lineWidth = 1.5;
    for (const [a, b] of edges) {
      ctx.beginPath();
      ctx.moveTo(pts[a][0], pts[a][1]);
      ctx.lineTo(pts[b][0], pts[b][1]);
      ctx.stroke();
    }

    // 坐标轴
    const axes = [
      [[0, 0, 0], [1.5, 0, 0], "#fb7185", "X"],
      [[0, 0, 0], [0, 1.5, 0], "#34d399", "Y"],
      [[0, 0, 0], [0, 0, 1.5], "#60a5fa", "Z"],
    ];
    for (const [a, b, color] of axes) {
      const p1 = project(a), p2 = project(b);
      ctx.strokeStyle = color;
      ctx.lineWidth = 2;
      ctx.beginPath();
      ctx.moveTo(p1[0], p1[1]);
      ctx.lineTo(p2[0], p2[1]);
      ctx.stroke();
    }

    // 前向高亮
    const front = project([0, 0, 0]);
    const frontTip = project([0, 0, 1.35]);
    ctx.strokeStyle = "#fbbf24";
    ctx.lineWidth = 3;
    ctx.beginPath();
    ctx.moveTo(front[0], front[1]);
    ctx.lineTo(frontTip[0], frontTip[1]);
    ctx.stroke();
  }

  async function pollStatus() {
    try {
      const r = await fetch("/api/v1/status", { cache: "no-store" });
      if (!r.ok) throw new Error("HTTP " + r.status);
      const s = await r.json();
      $("uptime").textContent = fmtUptime(s.uptime_ms);
      $("sysState").textContent = s.state;
      $("wifiState").textContent = s.wifi.state;
      $("stFw").textContent = s.fw;
      $("stProto").textContent = s.proto;
      $("stIp").textContent = s.wifi.ip;
      $("stRssi").textContent = s.wifi.rssi + " dBm";
      $("stCal").textContent = s.cal.state + " [" + s.cal.levels.join(",") + "]";
      $("stImu").textContent = s.imu.state;
      $("stRate").textContent = s.imu.rate + " Hz";
      $("stLink").textContent = s.link.mode + " " + s.link.rate + "Hz";
      $("stBat").textContent = (s.bat.mv / 1000).toFixed(2) + "V " + s.bat.pct + "%";
      $("stStore").textContent =
        s.storage.mounted ? s.storage.used_kb + "/" + s.storage.total_kb + " KB" : "未挂载";
      $("stFault").textContent = s.faults ? s.faults + " 个活动故障" : "无";
      $("vRate").textContent = s.imu.rate + " Hz";
      if (!state.online) markOnline(true);
    } catch (e) {
      /* 状态轮询失败由 live 轮询负责指示灯 */
    }
  }

  async function postConfig(params) {
    const body = new URLSearchParams(params).toString();
    const r = await fetch("/api/v1/config", {
      method: "POST",
      headers: { "Content-Type": "application/x-www-form-urlencoded", "X-IMU-Token": state.token },
      body,
    });
    if (!r.ok) throw new Error(await r.text());
    return r.json();
  }

  async function postControl(params) {
    const body = new URLSearchParams(params).toString();
    const r = await fetch("/api/v1/control", {
      method: "POST",
      headers: { "Content-Type": "application/x-www-form-urlencoded", "X-IMU-Token": state.token },
      body,
    });
    if (!r.ok) throw new Error(await r.text());
    return r.json();
  }

  function bindUI() {
    document.querySelectorAll("#windowSeg button").forEach((btn) => {
      btn.addEventListener("click", () => {
        document.querySelectorAll("#windowSeg button").forEach((b) => b.classList.remove("active"));
        btn.classList.add("active");
        state.windowSec = parseInt(btn.dataset.win, 10);
        state.series = { h: [], r: [], p: [], t: [] };
        drawChart();
      });
    });

    $("btnApply").addEventListener("click", async () => {
      try {
        const params = { rate: $("cfgRate").value, proto: $("cfgProto").value };
        const udp = $("cfgUdp").value.trim();
        if (udp) params.udp = udp;
        const tcp = $("cfgTcp").value.trim();
        if (tcp) params.tcp = tcp;
        params.record = $("cfgRecord").value;
        await postConfig(params);
        setMsg("配置已生效");
        pollStatus();
      } catch (e) {
        setMsg("配置失败：" + e, true);
      }
    });

    $("btnLink").addEventListener("click", async () => {
      try {
        const s = await (await fetch("/api/v1/status", { cache: "no-store" })).json();
        const on = s.link.mode === "off" ? "1" : "0";
        await postConfig({ link: on });
        setMsg(on === "1" ? "上报已开启" : "上报已暂停");
      } catch (e) {
        setMsg("操作失败：" + e, true);
      }
    });

    $("btnCal").addEventListener("click", async () => {
      try {
        await postControl({ cmd: "cal_save" });
        setMsg("校准已保存");
      } catch (e) {
        setMsg("校准未完成或保存失败", true);
      }
    });

    $("btnReinit").addEventListener("click", async () => {
      try {
        await postControl({ cmd: "imu_reinit" });
        setMsg("IMU 重置已排队");
      } catch (e) {
        setMsg("IMU 重置失败：" + e, true);
      }
    });

    $("btnLed").addEventListener("click", async () => {
      try {
        const raw = $("cfgLed").value.split(",").map((v) => parseInt(v, 10) || 0);
        await postControl({
          cmd: "led_test",
          r: raw[0] || 0,
          g: raw[1] || 0,
          b: raw[2] || 0,
        });
        setMsg("灯测试已开启 30 秒");
      } catch (e) {
        setMsg("灯测试失败：" + e, true);
      }
    });

    $("btnReboot").addEventListener("click", async () => {
      if (!confirm("确定重启设备？")) return;
      try {
        await postControl({ cmd: "reboot", confirm: "1" });
        setMsg("设备正在重启…");
      } catch (e) {
        setMsg("重启失败：" + e, true);
      }
    });

    $("btnFactory").addEventListener("click", async () => {
      if (!confirm("确定恢复出厂设置？所有配置与校准将被清除。")) return;
      try {
        await postControl({ cmd: "factory", confirm: "1" });
        setMsg("设备已恢复出厂，正在重启…");
      } catch (e) {
        setMsg("恢复出厂失败：" + e, true);
      }
    });
  }

  window.addEventListener("resize", () => {
    drawChart();
    if (state.last) draw3D(state.last);
  });

  boot().then(() => {
    bindUI();
    pollStatus();
    pollLive();
    setInterval(pollLive, 100);
    setInterval(pollStatus, 1000);
  });
})();