# Smart Plant Monitoring System

<p align="center">
  <img alt="ESP32-S3" src="https://img.shields.io/badge/ESP32--S3-dual_core-red">
  <img alt="ESP-IDF" src="https://img.shields.io/badge/ESP--IDF-6.1.0-red">
  <img alt="FreeRTOS" src="https://img.shields.io/badge/FreeRTOS-native_APIs-brightgreen">
  <img alt="PlatformIO" src="https://img.shields.io/badge/PlatformIO-project-orange">
  <img alt="Unit tests" src="https://img.shields.io/badge/unit_tests-36_passing-brightgreen">
  <img alt="Cppcheck" src="https://img.shields.io/badge/cppcheck-0_high_%7C_0_medium-brightgreen">
  <img alt="Notifications" src="https://img.shields.io/badge/notifications-Telegram_Gmail_ntfy_Discord-blue">
</p>

<p align="center">
  <a href="#project-overview">Overview</a> ·
  <a href="#system-architecture">Architecture</a> ·
  <a href="#task-design">Tasks</a> ·
  <a href="#inter-task-communication">Communication</a> ·
  <a href="#state-machine">State machine</a> ·
  <a href="#building-the-project">Build</a> ·
  <a href="#unit-testing">Tests</a> ·
  <a href="#functional-verification">Verification</a> ·
  <a href="#engineering-decisions">Decisions</a> ·
  <a href="#limitations">Limits</a>
</p>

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

## FreeRTOS Architecture

The application uses three FreeRTOS tasks, one queue and one event group. All three tasks run at the same priority (5).

| Task | Stack size | Priority | Role |
|---|---|---|---|
| `sensor_task` | 4096 bytes | 5 | Reads the soil ADC and the DHT11 and sends the data to the queue |
| `monitoring_task` | 4096 bytes | 5 | Validates readings and confirms the soil state |
| `notification_task` | 12288 bytes | 5 | Sends the alerts and recovery messages |

| Object | Type | Purpose |
|---|---|---|
| `sensor_queue` | Queue (5 items) | Carries sensor readings from `sensor_task` to `monitoring_task` |
| `plant_event_group` | Event group | Shares the soil state and the Wi-Fi state between tasks |

The Wi-Fi events are handled by the ESP-IDF event loop, not by a task of this project. `sensor_task` uses `vTaskDelayUntil` so that readings stay evenly spaced at 1 second.

## Hardware / Simulated Components

| Component | Description |
|---|---|
| ESP32-S3 DevKitC-1 | Microcontroller board (ESP32-S3-N16R8) running the firmware, connected to the laptop by USB |
| B10K potentiometer | Stands in for the soil moisture sensor. Turning it toward one end gives a dry reading and toward the other end a wet reading |
| DHT11 module (3-pin) | Digital temperature and humidity sensor with a built-in pull-up resistor |
| Breadboard and jumper wires | Connect the parts to the ESP32-S3 |
| Phone hotspot (2.4 GHz) | Wi-Fi network that gives the ESP32 internet access |

The potentiometer is used in place of a real soil probe. The code reads it the same way it would read an analog soil moisture sensor.

## Pin Configuration

| Device | Device pin | ESP32-S3 pin | Notes |
|---|---|---|---|
| Potentiometer (soil sensor) | Signal (middle pin) | GPIO4 | ADC1 channel 3, 12 dB attenuation |
| Potentiometer (soil sensor) | Outer pins | 3V3 and GND | Power for the potentiometer |
| DHT11 module | S (signal) | GPIO13 | Open-drain data line with the internal pull-up enabled |
| DHT11 module | + (VCC) | 3V3 | Power |
| DHT11 module | - (GND) | GND | Ground |

GPIO43 and GPIO44 are used by the USB console, so nothing else is connected to them.

## Task Design

### sensor_task

- Runs every 1 second, using `vTaskDelayUntil` so the timing stays even
- Reads the soil ADC on every cycle
- Reads the DHT11 once every 5 cycles
- Marks a reading as invalid if the ADC read or the DHT11 read fails
- Sends every sample, including failure reports, to `sensor_queue`

### monitoring_task

- Waits up to 1 second for a sample from `sensor_queue`
- Rejects soil readings that are invalid or older than 3 seconds
- Accepts DHT11 readings only if they are less than 15 seconds old
- Compares each reading with the dry threshold (ADC above 3000)
- Changes the confirmed soil state only after 3 consecutive readings disagree with the current state
- Sets the soil dry, soil not dry and soil valid bits in `plant_event_group`

### notification_task

- Checks `plant_event_group` once every second
- Starts a new dry episode when the soil is confirmed dry
- Sends the dry alert only when the soil reading is valid and Wi-Fi is connected
- Blocks a new alert for 15 minutes after the last one (cooldown)
- Tries each channel up to 3 times, 10 seconds apart, and skips a channel that already worked
- Cancels a delivery if the soil state, the soil validity or Wi-Fi changes during the attempt
- Sends a recovery message only if the dry alert was delivered
- Waits up to 15 seconds for NTP time before stamping a message

## Inter-Task Communication

### Queue

`sensor_queue` holds up to 5 `sensor_data_t` items. `sensor_task` sends to it and `monitoring_task` receives from it. Each item contains:

- the soil ADC value and whether it is valid
- the temperature and humidity and whether they are valid
- a timestamp for the soil reading and one for the DHT11 reading

### Event group

`plant_event_group` carries the shared state between tasks:

| Bit | Name | Set by | Meaning |
|---|---|---|---|
| BIT0 | `SOIL_DRY_BIT` | `monitoring_task` | Soil is confirmed dry |
| BIT1 | `SOIL_NOT_DRY_BIT` | `monitoring_task` | Soil is confirmed not dry |
| BIT2 | `WIFI_CONNECTED_BIT` | Wi-Fi event handler | Wi-Fi has an IP address |
| BIT3 | `SOIL_VALID_BIT` | `monitoring_task` | The latest soil reading is valid and fresh |

### Shared variables

`monitoring_task` also stores the latest soil, temperature and humidity values in variables that `notification_task` reads when it builds a message. These variables are not protected by a mutex, because each one is written by only one task.

## State Machine

The system tracks one confirmed soil state, which changes only after 3 consecutive readings point the other way.

```mermaid
stateDiagram-v2
    [*] --> NOT_DRY
    NOT_DRY --> DRY: 3 consecutive readings above 3000
    DRY --> NOT_DRY: 3 consecutive readings at or below 3000
```

| State | Meaning | What the system does |
|---|---|---|
| NOT_DRY | Soil is confirmed not dry (starting state) | Keeps reading and sending nothing |
| DRY | Soil is confirmed dry | Sends the dry alert if Wi-Fi is connected, the reading is valid and no cooldown is active |

Other rules:

- An invalid or stale soil reading resets the count of consecutive readings.
- When the state goes from DRY back to NOT_DRY, a recovery message is sent only if the dry alert was delivered.
- The labels WET (below 1500), NORMAL (1500 to 3000) and DRY (above 3000) appear in the serial log for display. Only the dry threshold of 3000 changes the state.

## Repository Structure

```text
BCA151-smart-plant-monitoring/
├── .vscode/
│   └── extensions.json
├── docs/
│   ├── architecture/
│   │   ├── README.md
│   │   ├── data-flow-diagram.png
│   │   ├── freertos-task-architecture.png
│   │   ├── hardware-wiring-diagram.png
│   │   └── system-block-diagram.png
│   ├── results/
│   │   ├── hardware-integration-test.log
│   │   ├── cooldown-15-minute-hardware-test.log
│   │   ├── test-c-cooldown-suppression.log
│   │   └── unit-test-results.txt
│   ├── technical-report.pdf
│   └── test-plan.md
├── include/
│   └── gmail_root_ca.h
├── src/
│   ├── CMakeLists.txt
│   ├── dht11.c
│   ├── dht11.h
│   ├── main.c
│   ├── plant_logic.c
│   └── plant_logic.h
├── test/
│   └── test_plant_logic.c
├── .gitignore
├── CMakeLists.txt
├── config.example
├── partitions.csv
├── platformio.ini
├── README.md
├── sdkconfig.defaults
└── sdkconfig.esp32-s3-devkitc-1
```

| File or folder | Purpose |
|---|---|
| `src/main.c` | Main application: FreeRTOS tasks, Wi-Fi, NTP, sensor monitoring and notification services |
| `src/dht11.c`, `src/dht11.h` | DHT11 sensor driver |
| `src/plant_logic.c`, `src/plant_logic.h` | Soil-status classification, consecutive-reading confirmation and message formatting |
| `test/test_plant_logic.c` | Host-native automated unit tests |
| `docs/test-plan.md` | Test cases and verification checklist |
| `docs/results/` | Saved unit-test, cooldown and hardware integration results |
| `docs/architecture/` | Block, wiring, task and data-flow diagrams with the pin mapping |
| `docs/technical-report.pdf` | Project technical report |
| `include/gmail_root_ca.h` | Public root certificate used for Gmail SMTP |
| `config.example` | Example configuration showing required credential settings |
| `platformio.ini` | PlatformIO project and ESP32-S3 settings |
| `sdkconfig.defaults` | Default ESP-IDF configuration |
| `sdkconfig.esp32-s3-devkitc-1` | Board-specific ESP-IDF build configuration |
| `partitions.csv` | ESP32 flash partition table |
| `CMakeLists.txt`, `src/CMakeLists.txt` | ESP-IDF build configuration files |
| `.vscode/extensions.json` | Recommended VS Code extensions |
| `.gitignore` | Excludes credentials, generated files and local build artifacts |

The Wi-Fi, Telegram, Gmail, ntfy and Discord credential headers are stored locally and excluded from Git using `.gitignore`. They must be configured on each development computer. Never upload these credential files to GitHub.

## Getting Started

### What you need

- ESP32-S3 DevKitC-1 board and a USB cable
- B10K potentiometer and a DHT11 module, wired as in the Pin Configuration section
- VS Code with the PlatformIO extension
- A 2.4 GHz Wi-Fi network (a phone hotspot works)
- A Telegram bot, a Gmail account with an App Password, an ntfy topic and a Discord webhook

### Get the code

````
git clone https://github.com/mariejunelomo/BCA151-smart-plant-monitoring.git
````

Open the folder in VS Code with PlatformIO.

### Create the credential files

These files hold private keys, so they are not on GitHub. Create each one in the `include` folder and replace the placeholder values with your own.

`include/wifi_credentials.h`

````
#define WIFI_SSID "your-wifi-name"
#define WIFI_PASSWORD "your-wifi-password"
````

`include/telegram_credentials.h`

````
#define TELEGRAM_BOT_TOKEN "your-bot-token"
#define TELEGRAM_CHAT_ID "your-chat-id"
````

`include/gmail_credentials.h`

````
#define GMAIL_SENDER_EMAIL "sender@gmail.com"
#define GMAIL_APP_PASSWORD "your-app-password"
#define GMAIL_RECIPIENT_EMAIL "recipient@example.com"
````

`include/ntfy_credentials.h`

````
#define NTFY_TOPIC "your-topic-name"
````

`include/discord_credentials.h`

````
#define DISCORD_WEBHOOK_URL "https://discord.com/api/webhooks/your-webhook"
````

Never commit these files. They are listed in `.gitignore` to keep them out of the repository.

## Building the Project

The project uses PlatformIO with the ESP-IDF framework (version 6.1.0) for the ESP32-S3 DevKitC-1 board.

### Using the PlatformIO buttons in VS Code

1. Open the project folder in VS Code.
2. Click the check mark in the bottom bar to **Build**.
3. Connect the board with the USB cable.
4. Click the arrow in the bottom bar to **Upload**.
5. Click the plug icon in the bottom bar to open the **Serial Monitor**.

### Using the command line

Run these commands in the PlatformIO terminal inside the project folder:

```
pio run
pio run -t upload
pio device monitor
```

To build, upload and open the monitor in one command:

```
pio run -t upload -t monitor
```

### Before you build

- Create the five credential files described in the Getting Started section. The build fails if one of them is missing.
- Use a 2.4 GHz Wi-Fi network.
- The build setting `CONFIG_MBEDTLS_CERTIFICATE_BUNDLE_CROSS_SIGNED_VERIFY=y` in `sdkconfig.esp32-s3-devkitc-1` must stay enabled, or the Discord alert fails with a certificate error.

## Unit Testing

The project includes a host-native automated unit test suite for the shared plant logic module. The tests use GCC and can run on a computer without an ESP32 board.

The test source is `test/test_plant_logic.c`, and the logic being tested is implemented in `src/plant_logic.c`.

The test suite covers:

- Soil status classification at ADC boundary values
- Dry-reading detection using the configured threshold
- Three-consecutive-reading confirmation of DRY and NOT_DRY states
- Resetting the consecutive-reading counter when readings change
- Valid and invalid environment message formatting
- Exact dry alert and recovery message formatting
- Handling of insufficient output-buffer sizes

**Test result:** 36 tests passed, 0 failed.

The recorded output is saved in `docs/results/unit-test-results.txt`.

These tests verify the shared logic independently of the ESP32 hardware. Hardware-dependent functions, sensor drivers and network notification services are verified separately through the functional and hardware integration tests.

## Static Code Analysis

Static analysis was run with the PlatformIO code checker (Cppcheck 2.11):

```
pio check
```

| Severity | Findings |
|---|---|
| High | 0 |
| Medium | 0 |
| Low | 3 |

The result was **PASSED**. The 3 low-severity findings are all `unusedFunction` style warnings and are false positives:

| Function | Why it is reported | Why it is a false positive |
|---|---|---|
| `dht11_init` | Defined in `dht11.c` but called from `main.c` | cppcheck looked at the files one at a time |
| `dht11_read` | Defined in `dht11.c` but called from `main.c` | cppcheck looked at the files one at a time |
| `app_main` | Never called by the project code | ESP-IDF calls it at startup |

## Functional Verification

The system was tested on the real ESP32-S3 board. The B10K potentiometer was turned to simulate dry and wet soil conditions, and the DHT11 provided air temperature and humidity readings. Results were observed through the serial monitor.

| Test | Expected result | Result |
|---|---|---|
| Soil reading | ADC value changes when the potentiometer is turned | Passed. Values from 0 to 4095 were read |
| DHT11 reading | Temperature and humidity are printed | Passed. Readings were observed during hardware testing |
| Wi-Fi connection | The board connects to the hotspot and gets an IP address | Passed. Wi-Fi connection was established |
| Time sync | The clock is set over NTP | Passed. `Time synchronized with NTP server` was logged |
| Dry detection | The state changes to DRY after 3 consecutive readings above 3000 | Passed. `Confirmed state change: DRY` was logged |
| Dry alert | The alert is sent to all four channels | Passed. Telegram, Gmail, ntfy and Discord all reported successful delivery |
| Recovery | A recovery message is sent after the soil is no longer dry | Passed. `Confirmed state change: NOT DRY` was followed by successful delivery to all four channels |
| Cooldown suppression | Repeated DRY transitions during the 15-minute cooldown are suppressed | Passed. The accelerated test is saved in `docs/results/test-c-cooldown-suppression.log`; the full-duration hardware test is saved in `docs/results/cooldown-15-minute-hardware-test.log` |
| Cooldown expiry | A fresh DRY transition after cooldown expiry can send another alert | Passed on ESP32-S3 hardware. Successful all-channel deliveries were 18 minutes and 21.563 seconds apart |

The full 15-minute test confirmed that two repeated DRY transitions were suppressed, with 649 and 407 seconds remaining. After the cooldown expired, the potentiometer was moved to NOT DRY and then back to DRY. The resulting alert was successfully delivered to Telegram, Gmail, ntfy and Discord.

**Important behavior:** The firmware does not automatically resend an alert while the soil remains continuously DRY. After the cooldown expires, a fresh confirmed DRY state transition is required to trigger another alert.

### Hardware Integration Test

After integrating the shared plant logic module into the firmware, the system was uploaded and tested again on the ESP32-S3 board.

The serial output confirmed:

- ESP32-S3 booted successfully
- Wi-Fi connected and obtained an IP address
- NTP time synchronization succeeded
- The sensor, monitoring and notification tasks started
- DHT11 temperature and humidity readings were received
- Potentiometer readings changed between WET, NORMAL and DRY classifications
- The monitoring task confirmed DRY after three consecutive dry readings
- The dry alert was successfully delivered through Telegram, Gmail, ntfy and Discord
- The monitoring task confirmed NOT_DRY after three consecutive non-dry readings
- The recovery message was successfully delivered through all four notification channels

The serial log recorded:

`Delivery results: Telegram=OK, Gmail=OK, ntfy=OK, Discord=OK`

This result was observed for both the dry alert and the recovery notification.

The complete serial output is saved in `docs/results/hardware-integration-test.log`.

The integration test used a potentiometer as a substitute for the soil moisture sensor. It verifies the ADC input, soil-state logic and notification workflow, but does not establish real soil moisture calibration.

Messages include the plant name, ADC value, available temperature and humidity readings, timestamp in UTC+8 and the reason for the alert.

## Soil Moisture Interpretation

The soil input is read with the 12-bit ESP32 ADC (0 to 4095, 12 dB attenuation). A **higher ADC value means drier soil**.

The firmware does not compute a moisture percentage. It converts the raw ADC value into a status:

| ADC value | Status | Effect |
|---|---|---|
| Below 1500 | WET | Shown in the serial log only |
| 1500 to 3000 | NORMAL | Shown in the serial log only |
| Above 3000 | DRY | Starts the alert after 3 consecutive readings |

**Reference conditions.** With the potentiometer standing in for the soil sensor, the two reference conditions were its two ends of travel. The dry end gave an ADC value of about 4095, and the wet end gave a value near 0 in the test logs (`docs/results/`).

**Basis for the thresholds.** The thresholds divide the ADC range into three zones. They were checked by turning the potentiometer through the range and confirming that the expected status and alerts followed. They have **not** been calibrated with real dry and wet soil. A real capacitive soil sensor would need its own readings in dry, moist and wet soil before the thresholds are final.

The status classification is covered by the host-native unit tests in `test/test_plant_logic.c`.

## Engineering Decisions

| Decision | Reason |
|---|---|
| Three FreeRTOS tasks (sense, monitor, notify) | Each task has one job, so a slow network send never delays the sensor readings |
| A queue between `sensor_task` and `monitoring_task` | Passes every sample safely from one task to the other, including failure reports |
| An event group for the soil and Wi-Fi state | The notification task can check several conditions at once and cancel a delivery if one of them changes |
| Soil state confirmed by 3 consecutive readings | One noisy reading cannot trigger or clear an alert |
| Stale and invalid readings are rejected | An old or failed reading is never used to decide an alert |
| 15-minute cooldown between alerts | Stops the same dry soil from sending repeated messages |
| Up to 3 attempts per channel, and a channel that worked is not repeated | One failing service does not block the others, and nobody gets duplicate messages |
| Recovery message only after a delivered alert | The user is told the soil recovered only if they were told it was dry |
| Potentiometer used as the soil input | Dry and wet soil can be simulated by turning the knob, so the alert logic can be tested without real soil |
| DHT11 module (3-pin) with a custom driver | The 3-pin module has its pull-up resistor on the board, so it needs no extra parts |
| Telegram, Gmail, ntfy and Discord as the notification channels | WhatsApp and X were replaced with ntfy and Discord with the approval of the course instructor|
| Gmail sent over SMTP with TLS and an App Password | The ESP32 talks to the mail server directly, with a pinned root certificate in `gmail_root_ca.h` |
| Credentials kept in header files listed in `.gitignore` | Passwords and tokens never reach GitHub |
| `notification_task` stack raised to 12288 bytes | The Discord message buffer made the original 6144 bytes overflow |
| Wi-Fi power save turned off with `esp_wifi_set_ps(WIFI_PS_NONE)` | The phone hotspot connection dropped while power save was on |
| `CONFIG_MBEDTLS_CERTIFICATE_BUNDLE_CROSS_SIGNED_VERIFY=y` | Discord's certificate chain is cross-signed, and verification failed without this setting |

## Limitations

- The soil moisture sensor is replaced by a potentiometer, so the system was not tested with real soil
- The dry threshold (ADC above 3000) is fixed in the code and has not been calibrated for a real soil sensor
- The DHT11 is a low-cost sensor with limited accuracy, and it is read only once every 5 seconds
- Alerts need Wi-Fi and internet access. If the connection is lost, no alert can be sent until it returns
- The ESP32 supports only 2.4 GHz Wi-Fi, so a 5 GHz network cannot be used
- Wi-Fi name, password, tokens and keys are compiled into the firmware through header files, so changing them needs a rebuild and an upload
- Messages are limited by fixed-size buffers in the code (256 characters for the message text)
- A dry episode that starts within 15 minutes of the last alert gets no new alert, because of the cooldown
- The shared sensor variables are not protected by a mutex, which is acceptable here because each is written by one task
- The system currently monitors a single plant

## Future Improvements

- Replace the potentiometer with a real capacitive soil moisture sensor and calibrate the dry and wet thresholds with real soil
- Upgrade the DHT11 to a DHT22 for better accuracy
- Add a small display or LEDs that show the plant status without a phone
- Add a pump or valve that waters the plant automatically when the soil is dry
- Store alerts in flash memory when Wi-Fi is down and send them when the connection returns
- Add a Wi-Fi setup page (such as WiFiManager) so the network name and password can be changed without rebuilding
- Keep the tokens and keys in secure storage instead of compiling them into the firmware
- Expand the automated unit tests to cover additional hardware-independent logic
- Monitor several plants with several sensors, and add a web dashboard with a history of the readings

## References and Acknowledgments

### References

- Espressif Systems. ESP-IDF Programming Guide. https://docs.espressif.com/projects/esp-idf/
- FreeRTOS documentation. https://www.freertos.org/
- PlatformIO documentation. https://docs.platformio.org/
- Telegram Bot API. https://core.telegram.org/bots/api
- ntfy documentation. https://docs.ntfy.sh/
- Discord webhooks documentation. https://discord.com/developers/docs/resources/webhook
- DHT11 temperature and humidity sensor datasheet

### Acknowledgments

- Course instructor: Asst. Prof. Paul Rodolf P. Castor, M.Sc., for the project requirements and the required README structure
- Claude (an AI assistant by Anthropic) was used to help troubleshoot problems during testing and to help draft this README

### Group Members

- Marie June Lomo
- Kate Alexia Pansoy
- Ivan Lindel Hayahay

Section B186
