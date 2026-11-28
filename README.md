# ResuePlu — Narcotic Overdose & Patient Monitor System

Real-time ESP32-C3 SuperMini + Python Flask monitoring system with a Vercel-inspired dark dashboard, shared I2C sensor bus (`MAX3010x` + `MPU6050`), haptic motor driver alerts, SIM800L GSM SMS notifications, and built-in WiFi Manager with UDP auto-discovery.

## Hardware Pinout (ESP32-C3 SuperMini)

| Peripheral | Signal | ESP32-C3 GPIO | Notes |
|---|---|---|---|
| **MAX3010x** (HR/SpO2) | SCL / SDA | `GPIO 8` / `GPIO 9` | I2C `0x57` (shared bus) |
| **MPU6050** (Accel/Gyro) | SCL / SDA | `GPIO 8` / `GPIO 9` | I2C `0x68` / `0x69` (shared bus) |
| **Motor Driver** (H-Bridge) | IN1, IN2, IN3, IN4 | `GPIO 0, 1, 2, 3` | Vibration alert on motion/overdose |
| **SIM800L** (GSM SMS) | RX / TX | `GPIO 20` / `GPIO 21` | UART1 @ 9600 baud (console via USB-JTAG) |

### How the Shared I2C Bus Issue is Solved
Both `MAX3010x` (`0x57`) and `MPU6050` (`0x68`) share `GPIO 8` (SCL) and `GPIO 9` (SDA):
- `i2c_bus.c` initializes a single `i2c_master_bus_handle_t` on `I2C_NUM_0` with internal pull-ups and glitch filtering (`glitch_ignore_cnt = 7`).
- All reads/writes are serialized through a FreeRTOS mutex (`s_bus_mutex`) in a single polling task, preventing bus contention.
- Automatic bus scan (`i2c_bus_scan`) runs on boot and `i2c_bus_recover()` toggles 9 SCL clocks if SDA ever latches low.

## 1. Build & Flash Firmware (ESP-IDF v5.x)

```bash
cd firmware
idf.py set-target esp32c3
idf.py menuconfig   # Optional: adjust thresholds or emergency phone
idf.py build
idf.py -p /dev/ttyACM0 flash monitor
```

### Built-in WiFi Manager
1. On first boot (or if saved WiFi fails), the ESP32 starts SoftAP **`ResuePlu-Setup`**.
2. Connect and open `http://192.168.4.1` to enter your WiFi SSID, password, and emergency SMS number.
3. Once connected, the ESP32 responds to UDP discovery probes on port `5555` so the Flask server finds it automatically.

## 2. Run the Python Flask Dashboard

```bash
python3 -m venv .venv
source .venv/bin/activate
pip install -r requirements.txt
python3 server/app.py
```

Open `http://localhost:5000` in your browser.
