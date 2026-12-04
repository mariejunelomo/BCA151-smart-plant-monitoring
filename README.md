# Smart Plant Monitoring System

## Project Overview

The Smart Plant Monitoring System is an embedded project built on an ESP32-S3 using ESP-IDF 6.1.0 and FreeRTOS. It measures soil moisture and air temperature and humidity. When the soil is confirmed to be dry, it sends an alert to four internet services: Telegram, Gmail, ntfy and Discord. It also sends a recovery message when the soil is no longer dry.