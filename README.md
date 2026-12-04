# Smart Plant Monitoring System

## Project Overview

The Smart Plant Monitoring System is an embedded project built on an ESP32-S3 using ESP-IDF 6.1.0 and FreeRTOS. It measures soil moisture and air temperature and humidity. When the soil is confirmed to be dry, it sends an alert to four internet services: Telegram, Gmail, ntfy and Discord. It also sends a recovery message when the soil is no longer dry.

## Features

- Soil moisture reading through the ESP32 ADC
- Air temperature and humidity reading from a DHT11 sensor
- Soil state confirmed by 3 consecutive readings before any alert is sent
- Alerts sent to Telegram, Gmail (SMTP), ntfy and Discord
- Each channel retried up to 3 times, and a channel that already worked is not repeated
- A 15-minute cooldown between alerts
- A recovery message when the soil is no longer dry
- Time synchronized over NTP, with messages stamped in UTC+8
- Wi-Fi reconnects automatically if the connection drops

## Learning Objectives

- Design a multitasking embedded application with FreeRTOS tasks
- Share data safely between tasks using a queue and an event group
- Read an analog sensor with the ESP32 ADC and a digital sensor (DHT11) with a custom driver
- Connect an ESP32 to Wi-Fi and synchronize its clock with NTP
- Send notifications to Telegram, Gmail (SMTP over TLS), ntfy and Discord over HTTPS
- Handle failures with retries, cooldowns and validity checks on sensor readings
- Debug real problems such as a stack overflow, a certificate error and an unstable Wi-Fi link
- Document an embedded project and keep it in version control with a commit for each change

## System Architecture

The system has three layers: the sensors, the ESP32-S3 running the FreeRTOS tasks, and the internet services that receive the alerts.

```
Soil sensor (potentiometer) --> ADC (GPIO4) --+
                                              +--> sensor_task --> queue --> monitoring_task --> event group --> notification_task --> Telegram
DHT11 (GPIO13) -------------------------------+                                                                                  --> Gmail
                                                                                                                                  --> ntfy
Wi-Fi + NTP time ------------------------------------------------------------------------------------------------------------------> Discord
```

1. **Sensing:** `sensor_task` reads the soil ADC every second and the DHT11 every 5 seconds.
2. **Processing:** `monitoring_task` validates each reading and confirms the soil state after 3 consecutive readings.
3. **Notification:** `notification_task` waits for a confirmed DRY state and a Wi-Fi connection, then sends the alert to all four services.