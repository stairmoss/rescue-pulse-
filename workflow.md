# rescue-pulse — System Workflow & Decision Tree

This document describes the complete **Narcotic Overdose & Patient Distress Decision Tree** across the ESP32-C3 SuperMini firmware (`firmware/`) and the Python Flask monitoring dashboard (`server/`).

## Decision Tree Diagram

```mermaid
flowchart TD
    A["Boot ESP32-C3 SuperMini"] --> B["WiFi Manager\nLoad NVS or SoftAP 'ResuePlu-Setup' (192.168.4.1)"]
    B --> C["UDP Discovery Responder (Port 5555)\nFlask Auto-Finds ESP32 IP"]

    C --> D["100ms Sensor Polling Loop"]
    D --> E["Shared I2C Bus (SCL=GPIO8, SDA=GPIO9)\nFreeRTOS Mutex + Bus Recovery"]

    E --> F["MAX3010x (0x57)\nBPM, SpO2, IR Raw, RED Raw, Finger Detect"]
    E --> G["MPU6050 (0x68/0x69)\nAccel X/Y/Z, Gyro X/Y/Z, Motion Delta"]

    F --> H{"Finger Detected?"}
    H -- "No" --> I["HR/SpO2 = 0 (Standby)\nEvaluate Motion Only"]
    H -- "Yes" --> J{"Abnormal Vitals?\nBPM < 50 or BPM > 125\nor SpO2 < 90%"}

    G --> K{"Excessive Motion?\nDelta > 450 mg or Gyro > 140 dps"}
    I --> K

    J -- "Yes (Overdose Risk)" --> L["Level: CRITICAL\nRisk Score >= 70"]
    J -- "No" --> K

    K -- "Yes" --> M["Level: WARNING\nExcessive Movement"]
    K -- "No" --> N["Level: NORMAL\nBaseline Safe"]

    L --> O["Motor Driver Vibrate (GPIO 0,1,2,3)\n6–8 Alert Pulses"]
    L --> P["SIM800L Auto-SMS (RX=20, TX=21)\nSend Alert to Saved Phone (60s Cooldown)"]
    L --> Q["Flask Dashboard + Web Audio Siren\nCRITICAL Banner + Raw Sensors + Log"]

    M --> R["Motor Driver Vibrate (GPIO 0,1,2,3)\n4 Alert Pulses"]
    M --> S["Flask Dashboard + Web Audio Beep\nWARNING Banner + Raw Sensors + Log"]

    N --> T["Live Stream to Dashboard\nBPM, SpO2, IR/RED, Accel/Gyro, Motor, SIM800L"]
```

## Runtime Configuration & Overdose SMS Flow
1. **Emergency Number Sync**: Saving a phone number in the **rescue-pulse** dashboard (`POST /api/phone`) updates Flask and pushes it to the ESP32 (`POST /api/config`), persisting it in NVS.
2. **Automatic Overdose SMS**: When `CRITICAL` overdose risk is detected, both the ESP32 sensor task and Flask `overdose_engine.py` enforce a 60-second cooldown and dispatch an SMS via **SIM800L** (`RX=GPIO20`, `TX=GPIO21`) containing BPM, SpO2, and motion delta.
3. **Full Sensor Visibility**: The dashboard (`server/templates/index.html`) displays live BPM, SpO2, IR/RED raw optical values, 3-axis Accelerometer (`g`), 3-axis Gyroscope (`°/s`), Motion Delta (`mg`), Motor Driver state, and SIM800L AT status.
