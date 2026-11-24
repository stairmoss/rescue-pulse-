"""ResuePlu Narcotic Monitor System — Python Flask Backend."""

from __future__ import annotations

from collections import deque
from datetime import datetime, timezone
import threading
import time
from typing import Any

from flask import Flask, jsonify, render_template, request
import requests

from discovery import Esp32DiscoveryService
from overdose_engine import evaluate_narcotic_risk

app = Flask(__name__)

_state_lock = threading.Lock()
_history: deque[dict[str, Any]] = deque(maxlen=60)
_alerts: deque[dict[str, Any]] = deque(maxlen=30)
_latest_telemetry: dict[str, Any] = {
    "device": "resueplu-esp32",
    "ip": None,
    "uptime_sec": 0,
    "max3010x_connected": False,
    "finger_detected": False,
    "bpm": 0.0,
    "spo2": 0.0,
    "ir_raw": 0,
    "red_raw": 0,
    "abnormal_hr": False,
    "mpu6050_connected": False,
    "accel_x_g": 0.0,
    "accel_y_g": 0.0,
    "accel_z_g": 1.0,
    "gyro_x_dps": 0.0,
    "gyro_y_dps": 0.0,
    "gyro_z_dps": 0.0,
    "motion_delta_mg": 0.0,
    "excessive_motion": False,
    "motor_active": False,
    "sim800_ready": False,
    "source": "waiting",
}
_latest_assessment = evaluate_narcotic_risk(_latest_telemetry).to_dict()


def _ingest_sample(payload: dict[str, Any], source: str = "esp32") -> dict[str, Any]:
    global _latest_telemetry, _latest_assessment
    assessment = evaluate_narcotic_risk(payload)
    enriched = {
        **_latest_telemetry,
        **payload,
        "source": source,
        "received_at": datetime.now(timezone.utc).isoformat(),
    }

    with _state_lock:
        _latest_telemetry = enriched
        _latest_assessment = assessment.to_dict()
        _history.append({
            "t": datetime.now(timezone.utc).strftime("%H:%M:%S"),
            "bpm": enriched.get("bpm", 0),
            "spo2": enriched.get("spo2", 0),
            "motion_delta_mg": enriched.get("motion_delta_mg", 0),
            "risk_score": assessment.risk_score,
        })
        if assessment.level in ("WARNING", "CRITICAL"):
            _alerts.appendleft({
                "level": assessment.level,
                "reason": assessment.reason,
                "bpm": enriched.get("bpm", 0),
                "spo2": enriched.get("spo2", 0),
                "motion_delta_mg": enriched.get("motion_delta_mg", 0),
                "timestamp": assessment.timestamp,
            })

    return {"telemetry": enriched, "assessment": _latest_assessment}


discovery = Esp32DiscoveryService(on_telemetry=lambda p: _ingest_sample(p, source="esp32-udp"))
discovery.start()


def _poll_discovered_esp32() -> None:
    while True:
        devices = discovery.get_devices()
        active = next((d for d in devices if not d.get("stale") and d.get("ip") not in (None, "0.0.0.0")), None)
        if active:
            try:
                resp = requests.get(f"http://{active['ip']}:{active.get('port', 80)}/api/telemetry", timeout=1.5)
                if resp.ok:
                    _ingest_sample(resp.json(), source="esp32-http")
            except requests.RequestException:
                pass
        time.sleep(1.0)


threading.Thread(target=_poll_discovered_esp32, daemon=True).start()


@app.route("/")
def index():
    return render_template("index.html")


@app.route("/api/status", methods=["GET"])
def api_status():
    with _state_lock:
        return jsonify({
            "telemetry": _latest_telemetry,
            "assessment": _latest_assessment,
            "history": list(_history),
            "alerts": list(_alerts),
            "devices": discovery.get_devices(),
        })


@app.route("/api/telemetry/ingest", methods=["POST"])
def api_ingest():
    payload = request.get_json(silent=True) or {}
    result = _ingest_sample(payload, source="esp32-push")
    return jsonify({"ok": True, **result})


@app.route("/api/discover", methods=["POST"])
def api_discover():
    devices = discovery.scan_once(timeout=0.8)
    return jsonify({"devices": devices})


@app.route("/api/motor", methods=["POST"])
def api_motor():
    body = request.get_json(silent=True) or {}
    devices = discovery.get_devices()
    target = next((d for d in devices if not d.get("stale") and d.get("ip") not in (None, "0.0.0.0")), None)

    forwarded = False
    if target:
        try:
            r = requests.post(
                f"http://{target['ip']}:{target.get('port', 80)}/api/motor",
                json=body,
                timeout=1.5,
            )
            forwarded = r.ok
        except requests.RequestException:
            forwarded = False

    with _state_lock:
        if "active" in body:
            _latest_telemetry["motor_active"] = bool(body["active"])
        elif "pulse" in body:
            _latest_telemetry["motor_active"] = True

    return jsonify({"ok": True, "forwarded": forwarded, "motor_active": _latest_telemetry["motor_active"]})


@app.route("/api/sms", methods=["POST"])
def api_sms():
    body = request.get_json(silent=True) or {}
    devices = discovery.get_devices()
    target = next((d for d in devices if not d.get("stale") and d.get("ip") not in (None, "0.0.0.0")), None)
    if not target:
        return jsonify({"ok": False, "error": "No ESP32 discovered on WiFi"}), 404

    try:
        r = requests.post(
            f"http://{target['ip']}:{target.get('port', 80)}/api/sms",
            json={"message": body.get("message", "RESUEPLU MANUAL ALERT: Check patient immediately!")},
            timeout=3.0,
        )
        return jsonify({"ok": r.ok, "response": r.json() if r.ok else {}})
    except requests.RequestException as exc:
        return jsonify({"ok": False, "error": str(exc)}), 502


@app.route("/api/simulate", methods=["POST"])
def api_simulate():
    """Allow testing UI, overdose risk engine, and warning alarm without hardware attached."""
    body = request.get_json(silent=True) or {}
    mode = body.get("mode", "normal")

    presets = {
        "normal": {
            "max3010x_connected": True,
            "mpu6050_connected": True,
            "finger_detected": True,
            "bpm": 74.0,
            "spo2": 98.2,
            "motion_delta_mg": 42.0,
            "excessive_motion": False,
            "abnormal_hr": False,
            "motor_active": False,
            "sim800_ready": True,
        },
        "motion": {
            "max3010x_connected": True,
            "mpu6050_connected": True,
            "finger_detected": True,
            "bpm": 108.0,
            "spo2": 95.5,
            "motion_delta_mg": 780.0,
            "excessive_motion": True,
            "abnormal_hr": False,
            "motor_active": True,
            "sim800_ready": True,
        },
        "overdose": {
            "max3010x_connected": True,
            "mpu6050_connected": True,
            "finger_detected": True,
            "bpm": 41.0,
            "spo2": 85.4,
            "motion_delta_mg": 610.0,
            "excessive_motion": True,
            "abnormal_hr": True,
            "motor_active": True,
            "sim800_ready": True,
        },
    }

    sample = presets.get(mode, presets["normal"])
    result = _ingest_sample(sample, source=f"sim-{mode}")
    return jsonify({"ok": True, **result})


if __name__ == "__main__":
    app.run(host="0.0.0.0", port=5000, debug=False)
