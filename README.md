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