# Test Plan and Channel-Access Checklist

Project: Smart Plant Monitoring System (BCA152 Project No. 1)
Board: ESP32-S3 DevKitC-1 (N16R8)
Framework: ESP-IDF 6.1.0
Build environment: PlatformIO

## 1. Test Method

The project uses two testing methods:

- **Host-native unit testing:** Hardware-independent plant logic is compiled and tested on a computer using GCC. These tests cover soil-status classification, dry-reading detection, consecutive-reading confirmation, and notification message formatting.
- **Hardware testing:** The integrated firmware is uploaded to the real ESP32-S3 board. A B10K potentiometer substitutes for the soil moisture sensor, while a DHT11 provides temperature and humidity readings. Results are observed through the serial monitor and notification channels.

The potentiometer is used to simulate changing soil conditions. It does not provide calibrated real soil moisture measurements.

## 2. Automated Unit Tests

The host-native test program is `test/test_plant_logic.c`. It tests the shared logic implemented in `src/plant_logic.c`.

| Test area | Coverage |
|---|---|
| Soil-status classification | WET, NORMAL and DRY boundary values |
| Dry-reading detection | ADC threshold boundary |
| Consecutive-reading confirmation | Three consecutive readings required to confirm a state change |
| Counter reset | Opposite readings reset the confirmation counter |
| Environment formatting | Valid and unavailable sensor readings |
| Alert formatting | Exact dry-alert message content |
| Recovery formatting | Exact recovery-message content |
| Buffer handling | Insufficient output-buffer size |

**Result:** 36 tests passed, 0 failed.

The recorded output is saved in `docs/results/unit-test-results.txt`.

These tests verify hardware-independent logic. They do not verify sensor calibration or physical hardware behavior.

## 3. Hardware Test Cases

| ID | Test | Procedure | Acceptance check | Result |
|---|---|---|---|---|
| T1 | Startup and sensing | Power the board and observe the serial monitor | Board boots, tasks start, and sensor readings are printed | Passed |
| T2 | Dry and wet states | Turn the potentiometer between wet and dry positions | DRY is confirmed after 3 consecutive readings above 3000; recovery is confirmed after 3 consecutive non-dry readings | Passed |
| T3 | Invalid sensor reading | Observe a failed DHT11 read | Failure is logged and the environment is reported as unavailable instead of using an old reading | Passed |
| T4 | Notification cooldown | Trigger repeated dry alerts during the 15-minute cooldown, then trigger a fresh DRY transition after expiry | Alerts during cooldown are suppressed; a new alert is delivered after cooldown expiry | Passed (see both cooldown logs below) |
| T5 | Loss of connectivity | Observe the system during hotspot disconnection | Wi-Fi loss is detected, sensor readings continue, and the board reconnects | Passed |
| T6 | Notification service error | Observe a failed notification service request | The error is logged and the system retries up to 3 times without an endless loop | Passed (ntfy timeout and Discord certificate error observed) |
| T7 | Delivery on all channels | Trigger a dry alert and a recovery | Messages are successfully delivered through all four configured channels | Passed for Telegram, Gmail, ntfy and Discord |
| T8 | Restart and recovery | Press the board reset button | Board restarts and resumes monitoring without printing credentials | Passed |

## 4. Hardware Integration Test

After integrating the shared plant logic module into the firmware, the system was uploaded and tested again on the ESP32-S3 board.

The serial output confirmed:

- ESP32-S3 booted successfully.
- Wi-Fi connected and obtained an IP address.
- NTP time synchronization succeeded.
- Sensor, monitoring and notification tasks started.
- DHT11 temperature and humidity readings were received.
- Potentiometer readings changed between WET, NORMAL and DRY classifications.
- DRY was confirmed after three consecutive dry readings.
- The dry alert was successfully delivered through Telegram, Gmail, ntfy and Discord.
- NOT DRY was confirmed after three consecutive non-dry readings.
- The recovery message was successfully delivered through all four channels.

The serial log recorded:

`Delivery results: Telegram=OK, Gmail=OK, ntfy=OK, Discord=OK`

This successful delivery result was observed for both the dry alert and recovery notification.

The complete serial output is saved in `docs/results/hardware-integration-test.log`.

**Hardware limitation:** The test used a potentiometer instead of a real soil moisture sensor. It verifies the ADC input, soil-state logic and notification workflow, but does not establish real soil moisture calibration.

## 5. Channel-Access Checklist

| Channel | Required by the brief | Used in this project | Access configured | Delivery tested | Notes |
|---|---|---|---|---|---|
| Gmail (SMTP) | Yes | Yes | Yes | Yes | SMTP over TLS on port 465 |
| Telegram | Yes | Yes | Yes | Yes | Telegram Bot API |
| WhatsApp | Yes | No | Not used | No | Replaced by ntfy with instructor approval |
| X (formerly Twitter) | Yes | No | Not used | No | Replaced by Discord with instructor approval |
| ntfy | No (replacement) | Yes | Yes | Yes | HTTPS POST to a private topic |
| Discord | No (replacement) | Yes | Yes | Yes | HTTPS POST using a webhook |

## 6. Evidence

- Unit-test output: `docs/results/unit-test-results.txt`
- Hardware integration serial output: `docs/results/hardware-integration-test.log`
- Earlier accelerated cooldown test: `docs/results/test-c-cooldown-suppression.log`
- Full 15-minute hardware cooldown test: `docs/results/cooldown-15-minute-hardware-test.log`
- Technical report: `docs/technical-report.pdf`
- Static analysis results: documented in the README and technical report.

### Full 15-minute cooldown verification

The full-duration test was performed on the ESP32-S3 using the potentiometer to simulate soil conditions.

- First alert successfully delivered to all four channels at 13:20:39.838.
- Two subsequent DRY transitions during the cooldown were suppressed, with 649 and 407 seconds remaining.
- After the cooldown expired, the potentiometer was moved to NOT DRY and then back to DRY to create a fresh confirmed state transition.
- The second alert was successfully delivered to Telegram, Gmail, ntfy and Discord at 13:39:01.401.
- The interval between successful alert deliveries was 18 minutes and 21.563 seconds.

**Result: Passed.** The 15-minute cooldown was verified on actual ESP32-S3 hardware. A fresh DRY state transition is required to trigger another alert after the cooldown expires; the firmware does not automatically resend an alert while the state remains continuously DRY.

The project uses a potentiometer as a soil sensor substitute, so real soil calibration remains future work.
