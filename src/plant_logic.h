#ifndef PLANT_LOGIC_H
#define PLANT_LOGIC_H

#include <stdbool.h>
#include <stddef.h>

/* Soil ADC thresholds. A higher ADC value means drier soil. */
#define PLANT_DRY_THRESHOLD     3000   /* above this: DRY */
#define PLANT_WET_THRESHOLD     1500   /* below this: WET */
#define PLANT_CONFIRM_READINGS  3      /* consecutive readings to confirm a change */

/* Classify an ADC value as "DRY", "NORMAL" or "WET". */
const char *plant_moisture_status(int adc_value);

/* True when the ADC value is above the dry threshold. */
bool plant_reading_is_dry(int adc_value);

/* Confirmed soil state with hysteresis (needs consecutive readings to change). */
typedef struct {
    bool confirmed_dry;
    int opposite_count;
} plant_state_t;

void plant_state_init(plant_state_t *state);

/* Clear the count of consecutive readings (used after an invalid reading). */
void plant_state_reset_count(plant_state_t *state);

/* Feed one valid reading. Returns true when the confirmed state changed. */
bool plant_state_update(plant_state_t *state, bool reading_dry);

/* Describe the air condition for a message. */
void plant_format_environment(char *buffer, size_t size, bool valid,
                              int temperature_c, int humidity_pct);

/* Build the alert and recovery messages.
 * Return the message length, or -1 if the buffer is too small. */
int plant_format_alert(char *buffer, size_t size, const char *plant_id,
                       int adc_value, const char *environment,
                       const char *timestamp);

int plant_format_recovery(char *buffer, size_t size, const char *plant_id,
                          int adc_value, const char *environment,
                          const char *timestamp);

#endif /* PLANT_LOGIC_H */