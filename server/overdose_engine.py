"""Narcotic overdose and patient distress risk evaluation engine."""

from __future__ import annotations

from dataclasses import dataclass, asdict
from datetime import datetime, timezone
from typing import Any


@dataclass
class Assessment:
    risk_score: int
    level: str  # NORMAL | ELEVATED | WARNING | CRITICAL
    reason: str
    alarm_sound: bool
    vibrate_motor: bool
    timestamp: str

    def to_dict(self) -> dict[str, Any]:
        return asdict(self)


def evaluate_narcotic_risk(telemetry: dict[str, Any]) -> Assessment:
    """Compute narcotic overdose / distress risk from MAX3010x + MPU6050 telemetry."""
    bpm = float(telemetry.get("bpm", 0.0) or 0.0)
    spo2 = float(telemetry.get("spo2", 0.0) or 0.0)
    finger = bool(telemetry.get("finger_detected", False))
    excessive_motion = bool(telemetry.get("excessive_motion", False))
    motion_delta = float(telemetry.get("motion_delta_mg", 0.0) or 0.0)
    abnormal_hr = bool(telemetry.get("abnormal_hr", False))

    score = 0
    reasons: list[str] = []

    if finger and bpm > 0:
        if bpm < 45:
            score += 55
            reasons.append(f"Severe bradycardia ({bpm:.0f} BPM) — respiratory/opioid depression risk")
        elif bpm < 55:
            score += 30
            reasons.append(f"Low heart rate ({bpm:.0f} BPM)")
        elif bpm > 135:
            score += 45
            reasons.append(f"Severe tachycardia ({bpm:.0f} BPM) — stimulant toxicity risk")
        elif bpm > 115:
            score += 25
            reasons.append(f"Elevated heart rate ({bpm:.0f} BPM)")

    if finger and spo2 > 0:
        if spo2 < 88:
            score += 50
            reasons.append(f"Critical hypoxia (SpO2 {spo2:.0f}%)")
        elif spo2 < 92:
            score += 30
            reasons.append(f"Low oxygen saturation (SpO2 {spo2:.0f}%)")

    if excessive_motion or motion_delta > 450:
        score += 35
        reasons.append(f"Excessive patient movement ({motion_delta:.0f} mg)")
    elif motion_delta > 250:
        score += 15
        reasons.append(f"Restless motion ({motion_delta:.0f} mg)")

    if abnormal_hr and score < 50:
        score = 55
        if not reasons:
            reasons.append("Abnormal cardiac rhythm flagged by sensor")

    score = min(100, score)

    if score >= 70:
        level = "CRITICAL"
    elif score >= 45:
        level = "WARNING"
    elif score >= 20:
        level = "ELEVATED"
    else:
        level = "NORMAL"

    return Assessment(
        risk_score=score,
        level=level,
        reason=" • ".join(reasons) if reasons else "Vitals and motion within safe baseline",
        alarm_sound=(level in ("WARNING", "CRITICAL") or excessive_motion),
        vibrate_motor=(level in ("WARNING", "CRITICAL") or excessive_motion),
        timestamp=datetime.now(timezone.utc).isoformat(),
    )
