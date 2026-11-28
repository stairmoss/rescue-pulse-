let audioEnabled = true;
let audioCtx = null;
let lastAlarmMs = 0;

function playWarningBeep(isCritical) {
  if (!audioEnabled) return;
  const now = Date.now();
  if (now - lastAlarmMs < 1800) return;
  lastAlarmMs = now;

  try {
    if (!audioCtx) {
      const Ctx = window.AudioContext || window.webkitAudioContext;
      audioCtx = new Ctx();
    }
    if (audioCtx.state === "suspended") {
      audioCtx.resume();
    }

    const osc = audioCtx.createOscillator();
    const gain = audioCtx.createGain();
    osc.type = isCritical ? "sawtooth" : "triangle";
    osc.frequency.setValueAtTime(isCritical ? 880 : 620, audioCtx.currentTime);
    osc.frequency.setValueAtTime(isCritical ? 660 : 520, audioCtx.currentTime + 0.18);

    gain.gain.setValueAtTime(0.12, audioCtx.currentTime);
    gain.gain.exponentialRampToValueAtTime(0.001, audioCtx.currentTime + 0.42);

    osc.connect(gain);
    gain.connect(audioCtx.destination);
    osc.start();
    osc.stop(audioCtx.currentTime + 0.45);
  } catch (e) {
    // Browser autoplay policy may block until first click
  }
}

document.getElementById("btnAudio").addEventListener("click", () => {
  audioEnabled = !audioEnabled;
  document.getElementById("btnAudio").textContent = `Alarm Sound: ${audioEnabled ? "ON" : "OFF"}`;
  if (audioEnabled) playWarningBeep(false);
});

document.getElementById("btnDiscover").addEventListener("click", async () => {
  const btn = document.getElementById("btnDiscover");
  btn.textContent = "Scanning…";
  await fetch("/api/discover", { method: "POST" });
  btn.textContent = "Scan WiFi";
  pollStatus();
});

async function triggerSim(mode) {
  await fetch("/api/simulate", {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify({ mode }),
  });
  pollStatus();
}

async function controlMotor(payload) {
  await fetch("/api/motor", {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify(payload),
  });
  pollStatus();
}

async function savePhone() {
  const input = document.getElementById("emergencyPhoneInput");
  const phone = (input.value || "").trim();
  if (phone.length < 4) {
    alert("Enter a valid phone number (e.g. +15551234567)");
    return;
  }
  const res = await fetch("/api/phone", {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify({ phone }),
  });
  const data = await res.json();
  if (data.ok) {
    pollStatus();
  }
}

async function sendSms() {
  const phone = (document.getElementById("emergencyPhoneInput").value || "").trim();
  const res = await fetch("/api/sms", {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify({
      phone: phone || undefined,
      message: "RESCUE-PULSE ALERT: Manual emergency SOS from dashboard!",
    }),
  });
  const data = await res.json();
  alert(data.ok ? `SMS alert triggered to ${data.phone || "configured number"}.` : `SMS failed: ${data.error || "ESP32 offline"}`);
}

function renderChart(history) {
  const svg = document.getElementById("telemetryChart");
  if (!history || history.length < 2) {
    svg.innerHTML = `<text x="300" y="95" fill="#555" text-anchor="middle" font-size="12">Waiting for telemetry samples…</text>`;
    return;
  }

  const w = 600, h = 180, pad = 12;
  const maxIdx = history.length - 1;

  const bpmPts = history.map((p, i) => {
    const x = pad + (i / maxIdx) * (w - pad * 2);
    const y = h - pad - (Math.min(180, Math.max(0, p.bpm || 0)) / 180) * (h - pad * 2);
    return `${x.toFixed(1)},${y.toFixed(1)}`;
  }).join(" ");

  const motPts = history.map((p, i) => {
    const x = pad + (i / maxIdx) * (w - pad * 2);
    const val = Math.min(120, (p.motion_delta_mg || 0) / 10);
    const y = h - pad - (val / 120) * (h - pad * 2);
    return `${x.toFixed(1)},${y.toFixed(1)}`;
  }).join(" ");

  svg.innerHTML = `
    <polyline fill="none" stroke="#0070f3" stroke-width="2.2" points="${bpmPts}" />
    <polyline fill="none" stroke="#f59e0b" stroke-width="1.8" stroke-dasharray="4 3" points="${motPts}" />
  `;
}

async function pollStatus() {
  try {
    const res = await fetch("/api/status");
    const data = await res.json();
    const t = data.telemetry || {};
    const a = data.assessment || {};
    const devices = data.devices || [];

    const activeDev = devices.find((d) => !d.stale && d.ip && d.ip !== "0.0.0.0");
    const pill = document.getElementById("espStatusPill");
    const statusText = document.getElementById("espStatusText");

    if (activeDev) {
      pill.className = "status-pill status-online";
      statusText.textContent = `ESP32 Online (${activeDev.ip})`;
      document.getElementById("ipDisplay").textContent = activeDev.ip;
    } else {
      pill.className = "status-pill status-offline";
      statusText.textContent = t.source && t.source.startsWith("sim-") ? `Simulation (${t.source})` : "Searching WiFi…";
      document.getElementById("ipDisplay").textContent = t.ip || "0.0.0.0";
    }

    const banner = document.getElementById("alertBanner");
    const level = a.level || "NORMAL";
    banner.className = `alert-banner level-${level}`;
    document.getElementById("riskLevelBadge").textContent = level;
    document.getElementById("alertReason").textContent = a.reason || "Baseline";
    document.getElementById("riskScoreVal").textContent = a.risk_score ?? 0;

    if (a.alarm_sound) {
      playWarningBeep(level === "CRITICAL");
    }

    document.getElementById("bpmVal").textContent = t.finger_detected ? Math.round(t.bpm || 0) : "--";
    document.getElementById("spo2Val").textContent = t.finger_detected ? (t.spo2 || 0).toFixed(1) : "--";
    document.getElementById("motionVal").textContent = Math.round(t.motion_delta_mg || 0);

    const fingerBadge = document.getElementById("fingerBadge");
    fingerBadge.textContent = t.finger_detected ? "Finger OK" : "No Finger";
    fingerBadge.className = `mini-pill ${t.finger_detected ? "ok" : ""}`;

    const hrBadge = document.getElementById("hrSensorBadge");
    hrBadge.textContent = t.max3010x_connected ? "I2C 0x57 OK" : "I2C Offline";
    hrBadge.className = `mini-pill ${t.max3010x_connected ? "ok" : ""}`;

    const motBadge = document.getElementById("motionBadge");
    motBadge.textContent = t.mpu6050_connected
      ? (t.excessive_motion ? "0x68 · Excessive!" : "0x68 · Calm")
      : "0x68 Offline";
    motBadge.className = `mini-pill ${t.excessive_motion ? "crit" : (t.mpu6050_connected ? "ok" : "")}`;

    document.getElementById("rawOptical").textContent =
      `IR: ${t.ir_raw ?? 0} · RED: ${t.red_raw ?? 0}`;
    document.getElementById("rawAccel").textContent =
      `X: ${(t.accel_x_g ?? 0).toFixed(2)} · Y: ${(t.accel_y_g ?? 0).toFixed(2)} · Z: ${(t.accel_z_g ?? 1).toFixed(2)} g`;
    document.getElementById("rawGyro").textContent =
      `X: ${(t.gyro_x_dps ?? 0).toFixed(1)} · Y: ${(t.gyro_y_dps ?? 0).toFixed(1)} · Z: ${(t.gyro_z_dps ?? 0).toFixed(1)} °/s`;
    document.getElementById("rawMotor").textContent =
      `GPIO 0,1,2,3 · ${t.motor_active ? "VIBRATING" : "Idle"}`;
    document.getElementById("rawSim").textContent =
      `GPIO 20/21 · ${t.sim800_ready ? "AT Ready" : "Standby"}`;

    const motorBadge = document.getElementById("motorBadge");
    motorBadge.textContent = t.motor_active ? "Vibrating" : "Idle";
    motorBadge.className = `mini-pill ${t.motor_active ? "warn" : ""}`;

    const phoneInput = document.getElementById("emergencyPhoneInput");
    if (phoneInput && document.activeElement !== phoneInput && !phoneInput.value && data.emergency_phone) {
      phoneInput.value = data.emergency_phone;
    }

    document.getElementById("sim800Status").textContent =
      `SIM800L (RX20/TX21): ${t.sim800_ready ? "Ready" : "Standby"} · ${data.sms_status || "Idle"}`;

    renderChart(data.history || []);

    const tbody = document.getElementById("alertTableBody");
    const alerts = data.alerts || [];
    if (alerts.length === 0) {
      tbody.innerHTML = `<tr><td colspan="6" class="empty-row">No alerts recorded yet.</td></tr>`;
    } else {
      tbody.innerHTML = alerts.slice(0, 12).map((al) => `
        <tr>
          <td>${(al.timestamp || "").slice(11, 19)}</td>
          <td><span class="mini-pill ${al.level === "CRITICAL" ? "crit" : "warn"}">${al.level}</span></td>
          <td>${Math.round(al.bpm || 0)}</td>
          <td>${(al.spo2 || 0).toFixed(1)}%</td>
          <td>${Math.round(al.motion_delta_mg || 0)} mg</td>
          <td>${al.reason}</td>
        </tr>
      `).join("");
    }
  } catch (err) {
    // ignore transient fetch errors
  }
}

setInterval(pollStatus, 1000);
pollStatus();
