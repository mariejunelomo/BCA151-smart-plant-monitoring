#include "plant_logic.h"

#include <stdio.h>

const char *plant_moisture_status(int adc_value)
{
    if (adc_value > PLANT_DRY_THRESHOLD) {
        return "DRY";
    } else if (adc_value >= PLANT_WET_THRESHOLD) {
        return "NORMAL";
    } else {
        return "WET";
    }
}

bool plant_reading_is_dry(int adc_value)
{
    return adc_value > PLANT_DRY_THRESHOLD;
}

void plant_state_init(plant_state_t *state)
{
    state->confirmed_dry = false;
    state->opposite_count = 0;
}

void plant_state_reset_count(plant_state_t *state)
{
    state->opposite_count = 0;
}

bool plant_state_update(plant_state_t *state, bool reading_dry)
{
    if (reading_dry == state->confirmed_dry) {
        state->opposite_count = 0;
        return false;
    }

    state->opposite_count++;

    if (state->opposite_count >= PLANT_CONFIRM_READINGS) {
        state->confirmed_dry = reading_dry;
        state->opposite_count = 0;
        return true;
    }

    return false;
}

void plant_format_environment(char *buffer, size_t size, bool valid,
                              int temperature_c, int humidity_pct)
{
    if (valid) {
        snprintf(buffer, size, "%d C, %d %% humidity",
                 temperature_c, humidity_pct);
    } else {
        snprintf(buffer, size, "unavailable (sensor error)");
    }
}

int plant_format_alert(char *buffer, size_t size, const char *plant_id,
                       int adc_value, const char *environment,
                       const char *timestamp)
{
    int length = snprintf(
        buffer, size,
        "[%s] ALERT: Soil is DRY (ADC %d). Air: %s. Time: %s (UTC+8). "
        "Reason: %d consecutive readings above %d. Water your plant.",
        plant_id, adc_value, environment, timestamp,
        PLANT_CONFIRM_READINGS, PLANT_DRY_THRESHOLD);

    return (length < 0 || (size_t)length >= size) ? -1 : length;
}

int plant_format_recovery(char *buffer, size_t size, const char *plant_id,
                          int adc_value, const char *environment,
                          const char *timestamp)
{
    int length = snprintf(
        buffer, size,
        "[%s] RECOVERY: Soil is no longer DRY (ADC %d). Air: %s. Time: %s (UTC+8). "
        "Reason: %d consecutive readings at or below %d.",
        plant_id, adc_value, environment, timestamp,
        PLANT_CONFIRM_READINGS, PLANT_DRY_THRESHOLD);

    return (length < 0 || (size_t)length >= size) ? -1 : length;
}