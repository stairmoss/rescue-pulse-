# rescue-pulse — System Workflow & Decision Tree

This document describes the real-time **Narcotic Overdose & Patient Distress Decision Tree** running across the ESP32-C3 SuperMini firmware (`firmware/`) and the Python Flask monitoring server (`server/`).

## Decision Tree Diagram

```mermaid
flowchart TD
    A["Start / 100ms Sensor Loop"] --> B["Shared I2C Bus (SCL=GPIO8, SDA=GPIO9)\nMutex-Locked Sequential Read"]
    B --> C["MAX3010x (0x57)\nBPM, SpO2, Finger Detect"]
    B --> D["MPU6050 (0x68)\nAccel X/Y/Z, Gyro X/Y/Z, Motion Delta"]

    C --> E{"Finger Detected?"}
    E -- "No" --> F["HR/SpO2 = 0 (Standby)\nEvaluate Motion Only"]
    E -- "Yes" --> G{"Abnormal Vitals?\nBPM < 50 or BPM > 125\nor SpO2 < 90%"}

    D --> H{"Excessive Motion?\nDelta > 450 mg or Gyro > 140 dps"}
    F --> H

    G -- "Yes (Overdose Risk)" --> I["Level: CRITICAL\nRisk Score >= 70"]
    G -- "No" --> H

    H -- "Yes" --> J["Level: WARNING\nExcessive Movement"]
    H -- "No" --> K["Level: NORMAL\nBaseline Safe"]

    I --> L["Motor Driver Vibrate Alert\n(GPIO 0, 1, 2, 3 - 6 to 8 pulses)"]
    I --> M["SIM800L Auto-SMS (GPIO 20/21)\nSend Alert to Saved Emergency Number"]
    I --> N["Flask Dashboard + Web Audio Siren\nCRITICAL Banner + Incident Log"]

    J --> O["Motor Driver Vibrate Alert\n(GPIO 0, 1, 2, 3 - 4 pulses)"]
    J --> P["Flask Dashboard + Web Audio Beep\nWARNING Banner + Incident Log"]

    K --> Q["Telemetry Stream Only\n(UDP 5555 + HTTP /api/telemetry)"]
```

## SMS Overdose Alert Flow
1. Configure the destination **Emergency SMS Number** in the **rescue-pulse** dashboard (`Save Number` -> `POST /api/phone`) or via the ESP32 WiFi Manager portal (`http://192.168.4.1`).
2. Whenever an overdose (`CRITICAL`) is detected—either on the ESP32 sensor task or by the Flask `overdose_engine.py`—the system automatically dispatches an SMS via **SIM800L** (`RX=GPIO20`, `TX=GPIO21`) to the saved number (with a 60-second cooldown to prevent SMS flooding).
