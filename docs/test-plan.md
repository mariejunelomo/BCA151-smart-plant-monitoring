# Test Plan and Channel-Access Checklist

Project: Smart Plant Monitoring System (BCA152 Project No. 1)
Board: ESP32-S3 DevKitC-1, ESP-IDF 6.1.0, PlatformIO

## 1. Test method

All tests were run on the real board. The potentiometer was turned to its dry end (ADC about 4095) or its wet end (ADC near 0) to create dry and wet conditions. Results were read from the serial monitor and from the receiving apps.

## 2. Test cases

| ID | Test | Procedure | Acceptance check | Result |
|---|---|---|---|---|
| T1 | Startup and sensing | Power the board and watch the serial monitor | Boots without a crash. Soil ADC, temperature and humidity are printed with units | Passed |
| T2 | Dry and wet states | Turn the potentiometer to the dry end, then the wet end | State changes to DRY after 3 consecutive readings above 3000, then back to NOT DRY | Passed |
| T3 | Invalid sensor reading | Watch a failed DHT11 read | The failure is logged and the status shows DHT11 as unavailable. No old value is reported | Passed |
| T4 | Notification policy | Trigger a second dry alert during the cooldown | The alert is suppressed and the log shows the cooldown | Passed (docs/results/test-c-cooldown-suppression.log) |
| T5 | Loss of connectivity | Watch the log when the hotspot connection drops | Wi-Fi loss is detected, sensor readings continue, and the board reconnects | Passed |
| T6 | Service error | Watch the log when a service fails | The error is logged and the send is retried up to 3 times, with no endless loop | Passed (ntfy time-out, Discord certificate error) |
| T7 | Delivery on all channels | Trigger a dry alert and a recovery | One real message on each channel with matching readings | Passed for Telegram, Gmail, ntfy and Discord |
| T8 | Restart and recovery | Press the reset button | The board restarts, resumes monitoring and prints no credentials | Passed |

## 3. Channel-access checklist

| Channel | Required by the brief | Used in this project | Access activated | Delivery tested | Notes |
|---|---|---|---|---|---|
| Gmail (SMTP) | Yes | Yes | Yes (App Password) | Yes | SMTP over TLS on port 465 |
| Telegram | Yes | Yes | Yes (bot token and chat ID) | Yes | Bot API sendMessage |
| WhatsApp | Yes | No | Not used | No | Replaced by ntfy with the approval of the instructor |
| X (formerly Twitter) | Yes | No | Not used | No | Replaced by Discord with the approval of the instructor |
| ntfy | No (replacement) | Yes | Yes (private topic) | Yes | HTTPS POST to the topic |
| Discord | No (replacement) | Yes | Yes (webhook) | Yes | HTTPS POST of a JSON message |

## 4. Evidence

- Serial logs and phone screenshots are shown in the technical report (docs/technical-report.pdf), section 6.
- The cooldown test log is saved in docs/results/test-c-cooldown-suppression.log.
- Static analysis (Cppcheck 2.11) is described in the README and in the technical report.