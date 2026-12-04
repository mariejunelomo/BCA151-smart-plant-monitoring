#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <netdb.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <sys/time.h>
#include <stdint.h>
#include "esp_timer.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/event_groups.h"

#include "esp_log.h"
#include "esp_err.h"
#include "esp_adc/adc_oneshot.h"

#include "nvs_flash.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_tls.h"
#include "mbedtls/base64.h"

#include "telegram_credentials.h"
#include "gmail_credentials.h"
#include "gmail_root_ca.h"
#include "wifi_credentials.h"
#include "ntfy_credentials.h"
#include "discord_credentials.h"
#include "dht11.h"
#include "plant_logic.h"

static const char *TAG = "plant";

#define POT_ADC_CHANNEL ADC_CHANNEL_3
#define SENSOR_INTERVAL_MS 1000

#define SOIL_DRY_BIT BIT0
#define SOIL_NOT_DRY_BIT BIT1
#define WIFI_CONNECTED_BIT BIT2
#define SOIL_VALID_BIT BIT3

#define SOIL_DRY_THRESHOLD 3000
#define CONFIRM_READINGS 3
#define ALERT_COOLDOWN_MS 900000   /* FINAL: 15 minutes */
#define MAX_SEND_ATTEMPTS 3
#define SEND_RETRY_DELAY_MS 10000
#define PLANT_ID "PlantMonitor-01"
#define DHT_GPIO GPIO_NUM_13
#define DHT_READ_EVERY_N_CYCLES 5   /* 5 x 1 s = one DHT11 read every 5 s */
#define SOIL_READING_MAX_AGE_MS 3000
#define DHT_READING_MAX_AGE_MS 15000

typedef struct {
    int soil_moisture;
    int temperature_c;
    int humidity_pct;
    bool soil_valid;
    bool dht_valid;
    int64_t soil_timestamp_us;
    int64_t dht_timestamp_us;
} sensor_data_t;

typedef struct {
    char body[256];
    size_t length;
} telegram_response_t;

static adc_oneshot_unit_handle_t adc_handle;
static QueueHandle_t sensor_queue;
static EventGroupHandle_t plant_event_group;

static int wifi_retry_count = 0;
static bool sntp_started = false;

/* Latest ADC value, written by monitoring_task, read by notification_task. */
static volatile int latest_soil_adc = 0;
static volatile int latest_temperature_c = 0;
static volatile int latest_humidity_pct = 0;
static volatile bool latest_dht_valid = false;
static int64_t latest_soil_timestamp_us = 0;
static int64_t latest_dht_timestamp_us = 0;

/* Collect Telegram's response body so we can verify its JSON result. */
static esp_err_t telegram_http_event_handler(esp_http_client_event_t *event)
{
    telegram_response_t *response =
        (telegram_response_t *)event->user_data;

    if (event->event_id == HTTP_EVENT_ON_DATA &&
        response != NULL &&
        event->data != NULL &&
        event->data_len > 0) {

        size_t available = sizeof(response->body) - response->length - 1;
        size_t copy_length = (size_t)event->data_len;

        if (copy_length > available) {
            copy_length = available;
        }

        if (copy_length > 0) {
            memcpy(
                response->body + response->length,
                event->data,
                copy_length
            );

            response->length += copy_length;
            response->body[response->length] = '\0';
        }
    }

    return ESP_OK;
}


static bool send_telegram_message(const char *message)
{
    char encoded_message[384];
    char post_data[512];
    size_t j = 0;

    if (message == NULL) {
        ESP_LOGE(TAG, "Telegram message is NULL");
        return false;
    }

    /* URL-encode the message for application/x-www-form-urlencoded. */
    for (size_t i = 0; message[i] != '\0'; i++) {
        unsigned char c = (unsigned char)message[i];

        if ((c >= 'A' && c <= 'Z') ||
            (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {

            if (j + 1 >= sizeof(encoded_message)) {
                ESP_LOGE(TAG, "Telegram message is too long");
                return false;
            }

            encoded_message[j++] = (char)c;
        } else {
            if (j + 3 >= sizeof(encoded_message)) {
                ESP_LOGE(TAG, "Telegram message is too long");
                return false;
            }

            snprintf(
                &encoded_message[j],
                sizeof(encoded_message) - j,
                "%%%02X",
                c
            );

            j += 3;
        }
    }

    encoded_message[j] = '\0';

    int post_length = snprintf(
        post_data,
        sizeof(post_data),
        "chat_id=%s&text=%s",
        TELEGRAM_CHAT_ID,
        encoded_message
    );

    if (post_length < 0 || post_length >= sizeof(post_data)) {
        ESP_LOGE(TAG, "Telegram request data is too long");
        return false;
    }

    telegram_response_t response = {0};

    esp_http_client_config_t config = {
        .url = "https://api.telegram.org/bot" TELEGRAM_BOT_TOKEN "/sendMessage",
        .event_handler = telegram_http_event_handler,
        .user_data = &response,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 15000,
    };

    esp_http_client_handle_t client = esp_http_client_init(&config);

    if (client == NULL) {
        ESP_LOGE(TAG, "Failed to initialize Telegram HTTP client");
        return false;
    }

    esp_http_client_set_method(client, HTTP_METHOD_POST);

    esp_http_client_set_header(
        client,
        "Content-Type",
        "application/x-www-form-urlencoded"
    );

    esp_http_client_set_post_field(
        client,
        post_data,
        post_length
    );

    ESP_LOGI(TAG, "Sending Telegram notification...");

    bool success = false;
    esp_err_t err = esp_http_client_perform(client);

    if (err == ESP_OK) {
        int status_code = esp_http_client_get_status_code(client);

        if (status_code == 200 &&
            strstr(response.body, "\"ok\":true") != NULL) {
            ESP_LOGI(TAG, "Telegram notification sent successfully");
            success = true;
        } else {
            ESP_LOGE(
                TAG,
                "Telegram send failed. HTTP status: %d, response: %s",
                status_code,
                response.body
            );
        }
    } else {
        ESP_LOGE(
            TAG,
            "Telegram request failed: %s",
            esp_err_to_name(err)
        );
    }

    esp_http_client_cleanup(client);
    return success;
}


/* Send one notification to the configured ntfy topic over HTTPS. */
static bool send_ntfy_notification(const char *message)
{
    if (message == NULL) {
        ESP_LOGE(TAG, "ntfy message is NULL");
        return false;
    }

    char url[256];

    int url_length = snprintf(
        url,
        sizeof(url),
        "https://ntfy.sh/%s",
        NTFY_TOPIC
    );

    if (url_length < 0 || url_length >= sizeof(url)) {
        ESP_LOGE(TAG, "ntfy URL is invalid or too long");
        return false;
    }

    esp_http_client_config_t config = {
        .url = url,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 15000,
    };

    esp_http_client_handle_t client = esp_http_client_init(&config);

    if (client == NULL) {
        ESP_LOGE(TAG, "Failed to initialize ntfy HTTP client");
        return false;
    }

    esp_http_client_set_method(client, HTTP_METHOD_POST);

    esp_http_client_set_header(
        client,
        "Content-Type",
        "text/plain; charset=utf-8"
    );

    esp_http_client_set_post_field(
        client,
        message,
        strlen(message)
    );

    ESP_LOGI(TAG, "Sending ntfy notification...");

    bool success = false;
    esp_err_t err = esp_http_client_perform(client);

    if (err == ESP_OK) {
        int status_code = esp_http_client_get_status_code(client);

        if (status_code >= 200 && status_code < 300) {
            ESP_LOGI(TAG, "ntfy notification sent successfully");
            success = true;
        } else {
            ESP_LOGE(
                TAG,
                "ntfy send failed. HTTP status: %d",
                status_code
            );
        }
    } else {
        ESP_LOGE(
            TAG,
            "ntfy request failed: %s",
            esp_err_to_name(err)
        );
    }

    esp_http_client_cleanup(client);
    return success;
}


/* Send one notification to Discord through the configured webhook. */
static bool send_discord_notification(const char *message)
{
    if (message == NULL) {
        ESP_LOGE(TAG, "Discord message is NULL");
        return false;
    }

    /* Convert the message into a safely escaped JSON payload. */
    char json_payload[2048];
    size_t used = 0;

    const char *prefix = "{\"content\":\"";
    size_t prefix_length = strlen(prefix);

    memcpy(json_payload, prefix, prefix_length);
    used = prefix_length;

    for (const unsigned char *p = (const unsigned char *)message;
         *p != '\0'; p++) {

        char escaped[7];
        size_t escaped_length = 0;

        switch (*p) {
            case '"':
                memcpy(escaped, "\\\"", 2);
                escaped_length = 2;
                break;

            case '\\':
                memcpy(escaped, "\\\\", 2);
                escaped_length = 2;
                break;

            case '\n':
                memcpy(escaped, "\\n", 2);
                escaped_length = 2;
                break;

            case '\r':
                memcpy(escaped, "\\r", 2);
                escaped_length = 2;
                break;

            case '\t':
                memcpy(escaped, "\\t", 2);
                escaped_length = 2;
                break;

            default:
                if (*p < 0x20) {
                    int length = snprintf(
                        escaped,
                        sizeof(escaped),
                        "\\u%04x",
                        *p
                    );

                    if (length < 0 || length >= sizeof(escaped)) {
                        return false;
                    }

                    escaped_length = (size_t)length;
                } else {
                    escaped[0] = (char)*p;
                    escaped_length = 1;
                }
                break;
        }

        if (used + escaped_length + 3 > sizeof(json_payload)) {
            ESP_LOGE(TAG, "Discord message is too long");
            return false;
        }

        memcpy(json_payload + used, escaped, escaped_length);
        used += escaped_length;
    }

    memcpy(json_payload + used, "\"}", 2);
    used += 2;
    json_payload[used] = '\0';

    esp_http_client_config_t config = {
        .url = DISCORD_WEBHOOK_URL,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 15000,
    };

    esp_http_client_handle_t client = esp_http_client_init(&config);

    if (client == NULL) {
        ESP_LOGE(TAG, "Failed to initialize Discord HTTP client");
        return false;
    }

    esp_http_client_set_method(client, HTTP_METHOD_POST);

    esp_http_client_set_header(
        client,
        "Content-Type",
        "application/json"
    );

    esp_http_client_set_post_field(
        client,
        json_payload,
        (int)used
    );

    ESP_LOGI(TAG, "Sending Discord notification...");

    bool success = false;
    esp_err_t err = esp_http_client_perform(client);

    if (err == ESP_OK) {
        int status_code = esp_http_client_get_status_code(client);

        if (status_code >= 200 && status_code < 300) {
            ESP_LOGI(TAG, "Discord notification sent successfully");
            success = true;
        } else {
            ESP_LOGE(
                TAG,
                "Discord send failed. HTTP status: %d",
                status_code
            );
        }
    } else {
        ESP_LOGE(
            TAG,
            "Discord request failed: %s",
            esp_err_to_name(err)
        );
    }

    esp_http_client_cleanup(client);
    return success;
}

// ==================== GMAIL SMTP FUNCTIONS ====================

#define SMTP_HOST "smtp.gmail.com"
#define SMTP_PORT 465

static int smtp_write_all(esp_tls_t *tls, const char *data)
{
    size_t length = strlen(data);
    size_t sent = 0;

    while (sent < length) {
        ssize_t result = esp_tls_conn_write(
            tls, data + sent, length - sent
        );

        if (result <= 0) {
            ESP_LOGE(TAG, "SMTP write failed");
            return -1;
        }

        sent += result;
    }

    return 0;
}

static int smtp_read_response(esp_tls_t *tls)
{
    char line[256];
    size_t position = 0;
    int response_code = -1;

    while (1) {
        char character;
        ssize_t result = esp_tls_conn_read(tls, &character, 1);

        if (result <= 0) {
            ESP_LOGE(TAG, "SMTP response read failed");
            return -1;
        }

        if (character == '\n') {
            line[position] = '\0';

            ESP_LOGI(TAG, "SMTP: %s", line);

            if (position >= 3) {
                if (response_code == -1) {
                    response_code = atoi(line);
                }

                // A space after the response code means
                // this is the final line of the response.
                if (position < 4 || line[3] == ' ') {
                    return response_code;
                }
            }

            position = 0;
        } else if (character != '\r') {
            if (position < sizeof(line) - 1) {
                line[position++] = character;
            } else {
                ESP_LOGE(TAG, "SMTP response line too long");
                return -1;
            }
        }
    }
}

static int smtp_command(
    esp_tls_t *tls,
    const char *command,
    int expected_code
)
{
    char buffer[512];

    int length = snprintf(
        buffer,
        sizeof(buffer),
        "%s\r\n",
        command
    );

    if (length < 0 || length >= sizeof(buffer)) {
        ESP_LOGE(TAG, "SMTP command too long");
        return -1;
    }

    if (smtp_write_all(tls, buffer) != 0) {
        return -1;
    }

    int response = smtp_read_response(tls);

    if (response != expected_code) {
        ESP_LOGE(
            TAG,
            "SMTP unexpected response: %d (expected %d)",
            response,
            expected_code
        );
        return -1;
    }

    return 0;
}

static int smtp_send_base64(
    esp_tls_t *tls,
    const char *input
)
{
    unsigned char encoded[512];
    size_t encoded_length = 0;

    int result = mbedtls_base64_encode(
        encoded,
        sizeof(encoded) - 1,
        &encoded_length,
        (const unsigned char *)input,
        strlen(input)
    );

    if (result != 0) {
        ESP_LOGE(TAG, "Base64 encoding failed: %d", result);
        return -1;
    }

    encoded[encoded_length] = '\0';

    if (smtp_write_all(tls, (const char *)encoded) != 0) {
        return -1;
    }

    if (smtp_write_all(tls, "\r\n") != 0) {
        return -1;
    }

    return 0;
}

static bool send_gmail_notification(const char *message)
{
    ESP_LOGI(TAG, "Connecting to Gmail SMTP...");

    esp_tls_t *tls = esp_tls_init();

    if (tls == NULL) {
        ESP_LOGE(TAG, "Could not initialize ESP-TLS");
        return false;
    }

     esp_tls_cfg_t config = {
        .cacert_buf = (const unsigned char *)GMAIL_ROOT_CA_PEM,
        .cacert_bytes = sizeof(GMAIL_ROOT_CA_PEM),
        .timeout_ms = 15000
    };

    int connected = esp_tls_conn_new_sync(
        SMTP_HOST,
        strlen(SMTP_HOST),
        SMTP_PORT,
        &config,
        tls
    );

    if (connected != 1) {
        ESP_LOGE(TAG, "Gmail TLS connection failed");
        esp_tls_conn_destroy(tls);
        return false;
    }

    bool success = false;

    // Gmail greeting
    if (smtp_read_response(tls) != 220) {
        ESP_LOGE(TAG, "Gmail greeting failed");
        goto cleanup;
    }

    // Identify the ESP32
    if (smtp_command(tls, "EHLO esp32.local", 250) != 0) {
        goto cleanup;
    }

    // Begin authentication
    if (smtp_command(tls, "AUTH LOGIN", 334) != 0) {
        goto cleanup;
    }

    // Send Gmail address
    if (smtp_send_base64(tls, GMAIL_SENDER_EMAIL) != 0) {
        goto cleanup;
    }

    if (smtp_read_response(tls) != 334) {
        ESP_LOGE(TAG, "SMTP username authentication failed");
        goto cleanup;
    }

    // Send Gmail App Password
    if (smtp_send_base64(tls, GMAIL_APP_PASSWORD) != 0) {
        goto cleanup;
    }

    if (smtp_read_response(tls) != 235) {
        ESP_LOGE(TAG, "SMTP password authentication failed");
        goto cleanup;
    }

    // Sender address
    char command[256];

    snprintf(
        command,
        sizeof(command),
        "MAIL FROM:<%s>",
        GMAIL_SENDER_EMAIL
    );

    if (smtp_command(tls, command, 250) != 0) {
        goto cleanup;
    }

    // Recipient address
    snprintf(
        command,
        sizeof(command),
        "RCPT TO:<%s>",
        GMAIL_RECIPIENT_EMAIL
    );

    if (smtp_command(tls, command, 250) != 0) {
        goto cleanup;
    }

    // Begin email content
    if (smtp_command(tls, "DATA", 354) != 0) {
        goto cleanup;
    }

    char email[1200];

    int email_length = snprintf(
        email,
        sizeof(email),
        "From: Smart Plant Monitor <%s>\r\n"
        "To: <%s>\r\n"
        "Subject: Smart Plant Monitoring Alert\r\n"
        "MIME-Version: 1.0\r\n"
        "Content-Type: text/plain; charset=UTF-8\r\n"
        "\r\n"
        "%s\r\n"
        "\r\n.\r\n",
        GMAIL_SENDER_EMAIL,
        GMAIL_RECIPIENT_EMAIL,
        message
    );

    if (email_length < 0 || email_length >= sizeof(email)) {
        ESP_LOGE(TAG, "Email message is too long");
        goto cleanup;
    }

    if (smtp_write_all(tls, email) != 0) {
        goto cleanup;
    }

    if (smtp_read_response(tls) != 250) {
        ESP_LOGE(TAG, "Gmail rejected the email");
        goto cleanup;
    }

    ESP_LOGI(TAG, "Gmail notification sent successfully");
    success = true;

    // End SMTP session
    smtp_command(tls, "QUIT", 221);

cleanup:
    esp_tls_conn_destroy(tls);
    return success;
}

/* Called by SNTP each time the clock is synchronized. */
static void time_sync_cb(struct timeval *tv)
{
    ESP_LOGI(TAG, "Time synchronized with NTP server");
}

static void wifi_event_handler(
    void *arg,
    esp_event_base_t event_base,
    int32_t event_id,
    void *event_data
)
{
    if (event_base == WIFI_EVENT &&
        event_id == WIFI_EVENT_STA_START) {

        ESP_LOGI(TAG, "Wi-Fi started. Connecting...");
        esp_wifi_connect();

    } else if (event_base == WIFI_EVENT &&
               event_id == WIFI_EVENT_STA_DISCONNECTED) {

        xEventGroupClearBits(
            plant_event_group,
            WIFI_CONNECTED_BIT
        );

        wifi_retry_count++;

        ESP_LOGW(
            TAG,
            "Wi-Fi disconnected. Reconnecting (attempt %d)...",
            wifi_retry_count
        );

        esp_wifi_connect();

    } else if (event_base == IP_EVENT &&
               event_id == IP_EVENT_STA_GOT_IP) {

        ip_event_got_ip_t *event =
            (ip_event_got_ip_t *)event_data;

        ESP_LOGI(
            TAG,
            "Connected! IP address: " IPSTR,
            IP2STR(&event->ip_info.ip)
        );

        wifi_retry_count = 0;

        xEventGroupSetBits(
            plant_event_group,
            WIFI_CONNECTED_BIT
        );

        /* Start time synchronization once, after the first IP address. */
        if (!sntp_started) {
            esp_sntp_config_t sntp_config =
                ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
            sntp_config.sync_cb = time_sync_cb;

            if (esp_netif_sntp_init(&sntp_config) == ESP_OK) {
                sntp_started = true;
                ESP_LOGI(TAG, "SNTP started");
            } else {
                ESP_LOGW(TAG, "SNTP start failed");
            }
        }
    }
}

static void wifi_init_sta(void)
{
    /* Initialize NVS. */
    esp_err_t ret = nvs_flash_init();

    if (ret == ESP_ERR_NVS_NO_FREE_PAGES ||
        ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {

        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }

    ESP_ERROR_CHECK(ret);

    /* Initialize network interface. */
    ESP_ERROR_CHECK(esp_netif_init());

    /* Create default event loop. */
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    /* Create Wi-Fi station interface. */
    esp_netif_create_default_wifi_sta();

    /* Initialize Wi-Fi. */
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    /* Register Wi-Fi event handler. */
    ESP_ERROR_CHECK(esp_event_handler_register(
        WIFI_EVENT,
        ESP_EVENT_ANY_ID,
        &wifi_event_handler,
        NULL
    ));

    ESP_ERROR_CHECK(esp_event_handler_register(
        IP_EVENT,
        IP_EVENT_STA_GOT_IP,
        &wifi_event_handler,
        NULL
    ));

    /* Configure Wi-Fi credentials. */
    wifi_config_t wifi_config = {
        .sta = {
            .ssid = WIFI_SSID,
            .password = WIFI_PASSWORD,
            .threshold.authmode = WIFI_AUTH_WPA2_PSK,
        },
    };

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));

    ESP_ERROR_CHECK(esp_wifi_set_config(
        WIFI_IF_STA,
        &wifi_config
    ));

    /* Start Wi-Fi. */
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));

    ESP_LOGI(TAG, "Wi-Fi initialization completed.");
}



/* Sensor Task */
static void sensor_task(void *pvParameters)
{
    TickType_t last_wake_time = xTaskGetTickCount();
    sensor_data_t sensor_data = {0};
    int cycle = 0;

    ESP_LOGI(TAG, "Sensor task started");

    while (1) {
        esp_err_t adc_err = adc_oneshot_read(
            adc_handle,
            POT_ADC_CHANNEL,
            &sensor_data.soil_moisture
        );

        if (adc_err == ESP_OK) {
            sensor_data.soil_valid = true;
            sensor_data.soil_timestamp_us = esp_timer_get_time();

            /* Read the DHT11 every few cycles. */
            if (cycle % DHT_READ_EVERY_N_CYCLES == 0) {
                dht11_reading_t dht;
                esp_err_t err = dht11_read(&dht);

                if (err == ESP_OK) {
                    sensor_data.temperature_c = dht.temperature_c;
                    sensor_data.humidity_pct = dht.humidity_pct;
                    sensor_data.dht_valid = true;
                    sensor_data.dht_timestamp_us = esp_timer_get_time();
                } else {
                    sensor_data.dht_valid = false;

                    ESP_LOGW(
                        TAG,
                        "DHT11 read failed: %s",
                        esp_err_to_name(err)
                    );
                }
            }

        } else {
            sensor_data.soil_valid = false;

            ESP_LOGW(
                TAG,
                "Soil ADC read failed: %s. Reporting invalid sample.",
                esp_err_to_name(adc_err)
            );
        }

        /* Send both valid readings and sensor failure reports. */
        xQueueSend(sensor_queue, &sensor_data, portMAX_DELAY);

        cycle++;

        vTaskDelayUntil(
            &last_wake_time,
            pdMS_TO_TICKS(SENSOR_INTERVAL_MS)
        );
    }
}

/* Classify soil moisture using temporary ADC thresholds. */
static const char *get_moisture_status(int adc_value)
{
    if (adc_value > 3000) {
        return "DRY";
    } else if (adc_value >= 1500) {
        return "NORMAL";
    } else {
        return "WET";
    }
}



/* Monitoring Task */
static void monitoring_task(void *pvParameters)
{
    sensor_data_t received_data;

    bool confirmed_dry = false;
    int opposite_count = 0;

    ESP_LOGI(TAG, "Monitoring task started");

    while (1) {
        if (xQueueReceive(
                sensor_queue,
                &received_data,
                pdMS_TO_TICKS(1000)
            ) == pdTRUE) {

            int64_t now_us = esp_timer_get_time();

            /* Reject failed soil readings. */
            if (!received_data.soil_valid) {
                xEventGroupClearBits(
                    plant_event_group,
                    SOIL_VALID_BIT
                );

                opposite_count = 0;

                ESP_LOGW(
                    TAG,
                    "Soil reading invalid. Soil state confirmation paused."
                );

                continue;
            }

            /* Reject readings that are already too old. */
            int64_t soil_age_us =
                now_us - received_data.soil_timestamp_us;

            if (received_data.soil_timestamp_us <= 0 ||
                soil_age_us < 0 ||
                soil_age_us >
                    (int64_t)SOIL_READING_MAX_AGE_MS * 1000) {

                xEventGroupClearBits(
                    plant_event_group,
                    SOIL_VALID_BIT
                );

                opposite_count = 0;

                ESP_LOGW(
                    TAG,
                    "Soil reading stale or invalid. Ignoring sample."
                );

                continue;
            }

            /* Publish the latest valid soil reading. */
            latest_soil_adc = received_data.soil_moisture;
            latest_soil_timestamp_us =
                received_data.soil_timestamp_us;

            xEventGroupSetBits(
                plant_event_group,
                SOIL_VALID_BIT
            );

            const char *status =
                get_moisture_status(received_data.soil_moisture);

            /* Check DHT11 validity and freshness independently. */
            int64_t dht_age_us =
                now_us - received_data.dht_timestamp_us;

            bool dht_fresh =
                received_data.dht_valid &&
                received_data.dht_timestamp_us > 0 &&
                dht_age_us >= 0 &&
                dht_age_us <=
                    (int64_t)DHT_READING_MAX_AGE_MS * 1000;

            if (dht_fresh) {
                latest_temperature_c =
                    received_data.temperature_c;
                latest_humidity_pct =
                    received_data.humidity_pct;
                latest_dht_timestamp_us =
                    received_data.dht_timestamp_us;
                latest_dht_valid = true;

                ESP_LOGI(
                    TAG,
                    "Soil ADC: %d | Status: %s | "
                    "Temp: %d C | Humidity: %d %%",
                    received_data.soil_moisture,
                    status,
                    received_data.temperature_c,
                    received_data.humidity_pct
                );
            } else {
                latest_dht_valid = false;

                ESP_LOGI(
                    TAG,
                    "Soil ADC: %d | Status: %s | "
                    "DHT11: unavailable or stale",
                    received_data.soil_moisture,
                    status
                );
            }

            /* Confirm soil state using consecutive readings. */
            bool reading_dry =
                received_data.soil_moisture > SOIL_DRY_THRESHOLD;

            if (reading_dry == confirmed_dry) {
                opposite_count = 0;
            } else {
                opposite_count++;

                if (opposite_count >= CONFIRM_READINGS) {
                    confirmed_dry = reading_dry;
                    opposite_count = 0;

                    ESP_LOGI(
                        TAG,
                        "Confirmed state change: %s",
                        confirmed_dry ? "DRY" : "NOT DRY"
                    );

                    if (confirmed_dry) {
                        xEventGroupClearBits(
                            plant_event_group,
                            SOIL_NOT_DRY_BIT
                        );
                        xEventGroupSetBits(
                            plant_event_group,
                            SOIL_DRY_BIT
                        );
                    } else {
                        xEventGroupClearBits(
                            plant_event_group,
                            SOIL_DRY_BIT
                        );
                        xEventGroupSetBits(
                            plant_event_group,
                            SOIL_NOT_DRY_BIT
                        );
                    }
                }
            }

        } else {
            /* Queue timeout: check whether the last soil reading expired. */
            int64_t now_us = esp_timer_get_time();

            if (latest_soil_timestamp_us <= 0 ||
                (now_us - latest_soil_timestamp_us) >
                    (int64_t)SOIL_READING_MAX_AGE_MS * 1000) {

                xEventGroupClearBits(
                    plant_event_group,
                    SOIL_VALID_BIT
                );

                opposite_count = 0;

                ESP_LOGW(
                    TAG,
                    "No fresh soil reading received. Soil state marked invalid."
                );
            }
        }
    }
}

/* Wait up to timeout_ms for the clock to be set by SNTP. */
static void wait_for_time_sync(int timeout_ms)
{
    int waited = 0;

    while (time(NULL) < 1700000000 && waited < timeout_ms) {
        vTaskDelay(pdMS_TO_TICKS(500));
        waited += 500;
    }
}

/* Current local time (UTC+8) for messages, or a notice if not synced. */
static void format_timestamp(char *buffer, size_t size)
{
    time_t now = time(NULL);

    if (now < 1700000000) {   /* clock still near 1970: not synced yet */
        snprintf(buffer, size, "time not synced");
        return;
    }

    struct tm local_time;
    localtime_r(&now, &local_time);
    strftime(buffer, size, "%Y-%m-%d %H:%M:%S", &local_time);
}

/* Describe the latest DHT11 reading for use in messages. */
static void format_environment(char *buffer, size_t size)
{
    if (latest_dht_valid) {
        snprintf(
            buffer,
            size,
            "%d C, %d %% humidity",
            latest_temperature_c,
            latest_humidity_pct
        );
    } else {
        snprintf(buffer, size, "unavailable (sensor error)");
    }
}



/* Send one message to Telegram, Gmail, ntfy, and Discord.
 * Each successful channel is skipped during subsequent retries.
 * must_stay_set: event bits that must remain set after each retry.
 * Returns true if at least one channel delivered the message. */
static bool deliver_message(const char *message, EventBits_t must_stay_set)
{
    bool telegram_ok = false;
    bool gmail_ok = false;
    bool ntfy_ok = false;
    bool discord_ok = false;

    for (int attempt = 1; attempt <= MAX_SEND_ATTEMPTS; attempt++) {

        /* Check required conditions before every delivery attempt. */
        EventBits_t bits = xEventGroupGetBits(plant_event_group);

        if ((bits & must_stay_set) != must_stay_set) {
            ESP_LOGW(
                TAG,
                "Delivery cancelled: required condition is no longer valid."
            );
            break;
        }

        ESP_LOGI(
            TAG,
            "Notification delivery attempt %d of %d",
            attempt,
            MAX_SEND_ATTEMPTS
        );

        /* Retry only channels that have not delivered successfully. */
        if (!telegram_ok) {
            telegram_ok = send_telegram_message(message);
        }

        if (!gmail_ok) {
            gmail_ok = send_gmail_notification(message);
        }

        if (!ntfy_ok) {
            ntfy_ok = send_ntfy_notification(message);
        }

        if (!discord_ok) {
            discord_ok = send_discord_notification(message);
        }

        /* Stop early if every channel succeeded. */
        if (telegram_ok && gmail_ok && ntfy_ok && discord_ok) {
            break;
        }

        if (attempt < MAX_SEND_ATTEMPTS) {
            ESP_LOGW(
                TAG,
                "Some notification channels failed. Retrying in %d seconds.",
                SEND_RETRY_DELAY_MS / 1000
            );

            vTaskDelay(pdMS_TO_TICKS(SEND_RETRY_DELAY_MS));

            /* Check conditions again before the next attempt. */
            bits = xEventGroupGetBits(plant_event_group);

            if ((bits & must_stay_set) != must_stay_set) {
                ESP_LOGW(
                    TAG,
                    "Retry cancelled: condition changed or Wi-Fi lost."
                );
                break;
            }
        }
    }

    bool delivered =
        telegram_ok || gmail_ok || ntfy_ok || discord_ok;

    ESP_LOGI(
        TAG,
        "Delivery results: Telegram=%s, Gmail=%s, ntfy=%s, Discord=%s",
        telegram_ok ? "OK" : "FAILED",
        gmail_ok ? "OK" : "FAILED",
        ntfy_ok ? "OK" : "FAILED",
        discord_ok ? "OK" : "FAILED"
    );

    if (!delivered) {
        ESP_LOGE(TAG, "Notification was not delivered to any channel.");
    }

    return delivered;
}

/* Notification Task */
static void notification_task(void *pvParameters)
{
    TickType_t last_alert_tick = 0;
    bool alert_sent_before = false;
    bool delivered_this_episode = false;
    bool was_dry = false;
    bool recovery_pending = false;
    bool alert_handled_this_episode = false;

    char message[220];
    char environment[48];
    char timestamp[32];

    ESP_LOGI(TAG, "Notification task started");

    while (1) {

        EventBits_t bits = xEventGroupGetBits(plant_event_group);

        bool soil_dry = (bits & SOIL_DRY_BIT) != 0;
        bool soil_valid = (bits & SOIL_VALID_BIT) != 0;
        bool wifi_connected = (bits & WIFI_CONNECTED_BIT) != 0;

        /* Handle entry into a new DRY episode. */
        if (soil_dry && !was_dry) {
            was_dry = true;
            delivered_this_episode = false;
            alert_handled_this_episode = false;

            ESP_LOGW(TAG, "ALERT: Soil is confirmed DRY!");
        }

        /* Handle recovery from a DRY episode. */
        if (!soil_dry && was_dry) {
            was_dry = false;

            ESP_LOGI(TAG, "Soil condition is no longer DRY.");

            recovery_pending = delivered_this_episode;
            delivered_this_episode = false;
            alert_handled_this_episode = false;
        }

        /* Send the DRY alert when all required conditions are valid. */
        if (soil_dry &&
            soil_valid &&
            wifi_connected &&
            !alert_handled_this_episode) {

            TickType_t now = xTaskGetTickCount();

            if (alert_sent_before &&
                (now - last_alert_tick) <
                    pdMS_TO_TICKS(ALERT_COOLDOWN_MS)) {

                TickType_t remaining =
                    pdMS_TO_TICKS(ALERT_COOLDOWN_MS) -
                    (now - last_alert_tick);

                ESP_LOGW(
                    TAG,
                    "Alert suppressed: cooldown active (%lu seconds remaining).",
                    (unsigned long)(remaining / configTICK_RATE_HZ)
                );

                /* Do not repeatedly check this same DRY episode. */
                alert_handled_this_episode = true;

            } else {

                format_environment(environment, sizeof(environment));

                wait_for_time_sync(15000);
                format_timestamp(timestamp, sizeof(timestamp));

                snprintf(
                    message,
                    sizeof(message),
                    "[%s] ALERT: Soil is DRY (ADC %d). Air: %s. Time: %s (UTC+8). "
                    "Reason: %d consecutive readings above %d. Water your plant.",
                    PLANT_ID,
                    latest_soil_adc,
                    environment,
                    timestamp,
                    CONFIRM_READINGS,
                    SOIL_DRY_THRESHOLD
                );

                if (deliver_message(
                        message,
                        SOIL_DRY_BIT |
                        SOIL_VALID_BIT |
                        WIFI_CONNECTED_BIT)) {

                    last_alert_tick = xTaskGetTickCount();
                    alert_sent_before = true;
                    delivered_this_episode = true;
                    alert_handled_this_episode = true;

                } else {
                    ESP_LOGE(
                        TAG,
                        "Alert delivery failed or was cancelled. Will check conditions again."
                    );
                }
            }
        }

        /* Send recovery only if the DRY alert was delivered. */
        if (recovery_pending &&
            soil_valid &&
            wifi_connected) {

            format_environment(environment, sizeof(environment));

            wait_for_time_sync(15000);
            format_timestamp(timestamp, sizeof(timestamp));

            snprintf(
                message,
                sizeof(message),
                "[%s] RECOVERY: Soil is no longer DRY (ADC %d). Air: %s. Time: %s (UTC+8). "
                "Reason: %d consecutive readings at or below %d.",
                PLANT_ID,
                latest_soil_adc,
                environment,
                timestamp,
                CONFIRM_READINGS,
                SOIL_DRY_THRESHOLD
            );

            if (!deliver_message(
                    message,
                    SOIL_NOT_DRY_BIT |
                    SOIL_VALID_BIT |
                    WIFI_CONNECTED_BIT)) {

                ESP_LOGE(TAG, "Recovery notice NOT delivered.");
            }

            recovery_pending = false;
        }

        /* Recheck sensor validity, soil state, and Wi-Fi every second. */
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

/* Main Application */
void app_main(void)
{
    /* Initialize ADC. */
    adc_oneshot_unit_init_cfg_t init_config = {
        .unit_id = ADC_UNIT_1,
    };

    ESP_ERROR_CHECK(
        adc_oneshot_new_unit(&init_config, &adc_handle)
    );

    adc_oneshot_chan_cfg_t channel_config = {
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };

    ESP_ERROR_CHECK(
        adc_oneshot_config_channel(
            adc_handle,
            POT_ADC_CHANNEL,
            &channel_config
        )
    );

    /* Philippines time (UTC+8). */
    setenv("TZ", "PST-8", 1);
    tzset();

    /* Initialize DHT11 data pin. */
    ESP_ERROR_CHECK(dht11_init(DHT_GPIO));

    /* Create sensor queue. */
    sensor_queue = xQueueCreate(5, sizeof(sensor_data_t));

    if (sensor_queue == NULL) {
        ESP_LOGE(TAG, "Failed to create sensor queue");
        return;
    }

    /* Create Event Group. */
    plant_event_group = xEventGroupCreate();

    if (plant_event_group == NULL) {
        ESP_LOGE(TAG, "Failed to create Event Group");
        return;
    }

    /* Initialize Wi-Fi only after the Event Group exists. */
    wifi_init_sta();

    /* Create FreeRTOS tasks. */
    if (xTaskCreate(
            sensor_task,
            "sensor_task",
            4096,
            NULL,
            5,
            NULL
        ) != pdPASS) {
        ESP_LOGE(TAG, "Failed to create sensor_task");
        ESP_ERROR_CHECK(ESP_FAIL);
    }

    if (xTaskCreate(
            monitoring_task,
            "monitoring_task",
            4096,
            NULL,
            5,
            NULL
        ) != pdPASS) {
        ESP_LOGE(TAG, "Failed to create monitoring_task");
        ESP_ERROR_CHECK(ESP_FAIL);
    }

    if (xTaskCreate(
            notification_task,
            "notification_task",
            12288,
            NULL,
            5,
            NULL
        ) != pdPASS) {
        ESP_LOGE(TAG, "Failed to create notification_task");
        ESP_ERROR_CHECK(ESP_FAIL);
    }

    ESP_LOGI(TAG, "Smart Plant Monitoring System started");
}
