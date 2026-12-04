
#include <stdio.h>
#include <string.h>
#include "plant_logic.h"

static int tests_run = 0;
static int tests_failed = 0;

#define CHECK(condition, description) do { \
    tests_run++; \
    if (condition) { \
        printf("[PASS] %s\n", description); \
    } else { \
        printf("[FAIL] %s (line %d)\n", description, __LINE__); \
        tests_failed++; \
    } \
} while (0)

static void test_moisture_status(void)
{
    CHECK(strcmp(plant_moisture_status(0), "WET") == 0,
          "ADC 0 is WET");
    CHECK(strcmp(plant_moisture_status(1499), "WET") == 0,
          "ADC 1499 is WET");
    CHECK(strcmp(plant_moisture_status(1500), "NORMAL") == 0,
          "ADC 1500 is NORMAL");
    CHECK(strcmp(plant_moisture_status(3000), "NORMAL") == 0,
          "ADC 3000 is NORMAL");
    CHECK(strcmp(plant_moisture_status(3001), "DRY") == 0,
          "ADC 3001 is DRY");
    CHECK(strcmp(plant_moisture_status(4095), "DRY") == 0,
          "ADC 4095 is DRY");

    CHECK(!plant_reading_is_dry(3000),
          "ADC 3000 does not trigger DRY");
    CHECK(plant_reading_is_dry(3001),
          "ADC 3001 triggers DRY");
}

static void test_hysteresis(void)
{
    plant_state_t state;
    plant_state_init(&state);

    CHECK(!state.confirmed_dry && state.opposite_count == 0,
          "Initial state is not DRY with zero count");

    CHECK(!plant_state_update(&state, true),
          "First DRY reading does not change state");
    CHECK(state.opposite_count == 1,
          "First DRY reading increments count to one");

    CHECK(!plant_state_update(&state, true),
          "Second DRY reading does not change state");
    CHECK(state.opposite_count == 2,
          "Second DRY reading increments count to two");

    CHECK(plant_state_update(&state, true),
          "Third DRY reading confirms DRY");
    CHECK(state.confirmed_dry && state.opposite_count == 0,
          "Confirmed DRY state resets counter");

    CHECK(!plant_state_update(&state, false),
          "One opposite reading does not confirm recovery");
    CHECK(state.opposite_count == 1,
          "Opposite reading increments recovery count");

    CHECK(!plant_state_update(&state, true),
          "Noisy DRY reading does not change confirmed state");
    CHECK(state.opposite_count == 0,
          "Reading matching confirmed state resets opposite count");

    CHECK(!plant_state_update(&state, false),
          "First recovery reading does not change state");
    CHECK(!plant_state_update(&state, false),
          "Second recovery reading does not change state");
    CHECK(plant_state_update(&state, false),
          "Third recovery reading confirms recovery");

    CHECK(!state.confirmed_dry && state.opposite_count == 0,
          "Recovery returns state to not DRY");

    CHECK(!plant_state_update(&state, true),
          "New DRY sequence starts at one reading");
    plant_state_reset_count(&state);
    CHECK(state.opposite_count == 0,
          "Explicit reset clears consecutive reading count");

    CHECK(!plant_state_update(&state, true),
          "After reset, first DRY reading starts a new count");
    CHECK(!plant_state_update(&state, true),
          "After reset, second DRY reading does not confirm");
    CHECK(plant_state_update(&state, true),
          "After reset, third DRY reading confirms DRY");
}

static void test_environment_formatting(void)
{
    char buffer[100];

    plant_format_environment(buffer, sizeof(buffer), true, 27, 50);
    CHECK(strcmp(buffer, "27 C, 50 % humidity") == 0,
          "Valid environmental reading is formatted correctly");

    plant_format_environment(buffer, sizeof(buffer), false, 0, 0);
    CHECK(strcmp(buffer, "unavailable (sensor error)") == 0,
          "Invalid environmental reading shows unavailable message");
}

static void test_alert_formatting(void)
{
    char buffer[512];

    const char *expected =
        "[PlantMonitor-01] ALERT: Soil is DRY (ADC 4095). "
        "Air: 27 C, 50 % humidity. "
        "Time: 2026-12-04 14:55:17 (UTC+8). "
        "Reason: 3 consecutive readings above 3000. Water your plant.";

    int length = plant_format_alert(
        buffer, sizeof(buffer),
        "PlantMonitor-01", 4095,
        "27 C, 50 % humidity",
        "2026-12-04 14:55:17"
    );

    CHECK(length == (int)strlen(expected),
          "Alert returns correct message length");
    CHECK(strcmp(buffer, expected) == 0,
          "Alert message exactly matches required format");
}

static void test_recovery_formatting(void)
{
    char buffer[512];

    const char *expected =
        "[PlantMonitor-01] RECOVERY: Soil is no longer DRY (ADC 1271). "
        "Air: 26 C, 48 % humidity. "
        "Time: 2026-12-04 14:58:06 (UTC+8). "
        "Reason: 3 consecutive readings at or below 3000.";

    int length = plant_format_recovery(
        buffer, sizeof(buffer),
        "PlantMonitor-01", 1271,
        "26 C, 48 % humidity",
        "2026-12-04 14:58:06"
    );

    CHECK(length == (int)strlen(expected),
          "Recovery returns correct message length");
    CHECK(strcmp(buffer, expected) == 0,
          "Recovery message exactly matches required format");
}

static void test_small_buffers(void)
{
    char buffer[8];

    CHECK(plant_format_alert(
              buffer, sizeof(buffer),
              "PlantMonitor-01", 4095,
              "27 C, 50 % humidity",
              "2026-12-04 14:55:17") == -1,
          "Alert rejects a buffer that is too small");

    CHECK(plant_format_recovery(
              buffer, sizeof(buffer),
              "PlantMonitor-01", 1271,
              "26 C, 48 % humidity",
              "2026-12-04 14:58:06") == -1,
          "Recovery rejects a buffer that is too small");
}

int main(void)
{
    printf("=== Plant Logic Unit Tests ===\n\n");

    test_moisture_status();
    test_hysteresis();
    test_environment_formatting();
    test_alert_formatting();
    test_recovery_formatting();
    test_small_buffers();

    printf("\n=== Test Summary ===\n");
    printf("Tests run: %d\n", tests_run);
    printf("Passed:    %d\n", tests_run - tests_failed);
    printf("Failed:    %d\n", tests_failed);

    return tests_failed == 0 ? 0 : 1;
}
