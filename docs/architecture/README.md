# Architecture Documentation

Smart Plant Monitoring System (BCA152 Project No. 1) on an ESP32-S3 DevKitC-1 with ESP-IDF and FreeRTOS.

| Diagram | File |
|---|---|
| System block diagram | [system-block-diagram.png](system-block-diagram.png) |
| Hardware wiring diagram | [hardware-wiring-diagram.png](hardware-wiring-diagram.png) |
| FreeRTOS task architecture | [freertos-task-architecture.png](freertos-task-architecture.png) |
| Data-flow diagram | [data-flow-diagram.png](data-flow-diagram.png) |

## Pin mapping

| Device | Device pin | ESP32-S3 pin | Note |
|---|---|---|---|
| B10K potentiometer (soil input) | Signal (middle pin) | GPIO4 | ADC1 channel 3, 12 dB attenuation |
| B10K potentiometer (soil input) | Outer pins | 3V3 and GND | Reference voltage across the potentiometer |
| DHT11 module (3-pin) | S (signal) | GPIO13 | Open-drain data line, internal pull-up enabled |
| DHT11 module (3-pin) | + (VCC) | 3V3 | Power |
| DHT11 module (3-pin) | - (GND) | GND | Ground |

GPIO43 and GPIO44 carry the USB console and are not used for anything else.

## FreeRTOS tasks

| Task | Stack | Priority | Role |
|---|---|---|---|
| `sensor_task` | 4096 bytes | 5 | Reads the soil ADC every 1 s and the DHT11 every 5th cycle, then sends each sample to `sensor_queue` |
| `monitoring_task` | 4096 bytes | 5 | Validates readings and confirms the soil state after 3 consecutive readings |
| `notification_task` | 12288 bytes | 5 | Sends alert and recovery messages with retries and a 15-minute cooldown |

Shared objects: `sensor_queue` (5 items) and `plant_event_group` (soil dry, soil not dry, Wi-Fi connected, soil valid).

## Notes

- The potentiometer stands in for a capacitive soil moisture sensor, with the approval of the instructor. There is no real soil calibration.
- The pure logic (status classification, 3-reading confirmation and message formatting) is in `src/plant_logic.c` and is covered by the host-native unit tests in `test/`.
- Notification channels: Telegram, Gmail (SMTP), ntfy and Discord. WhatsApp and X were replaced with the approval of the instructor.
