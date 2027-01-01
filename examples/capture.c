/* SPDX-License-Identifier: MPL-2.0 */
#include <inttypes.h>
#include <stdio.h>
#include <tactus.h>

int main(void) {
    char error[256] = {0};
    tact_config config = tact_config_default();
    config.error = error;
    config.error_capacity = sizeof error;
    tact *input = tact_open(&config);
    if (!input) {
        fprintf(stderr, "tactus: %s\n", error);
        return 1;
    }
    const tact_capabilities *caps = tact_capabilities_get(input);
    if (!caps || caps->backend == TACT_BACKEND_NONE) {
        fprintf(stderr, "tactus unavailable: %s\n",
                caps && caps->unavailable_reason
                    ? caps->unavailable_reason : "unknown reason");
        tact_close(input);
        return 1;
    }
    if (tact_set_capture(input, 1, 1) != 0) {
        tact_close(input);
        return 1;
    }

    tact_event events[64];
    for (;;) {
        const size_t count = tact_drain(input, events, 64);
        if (count == 0) break;
        for (size_t i = 0; i < count; ++i) {
            const tact_event *event = &events[i];
            if (event->flags != 0) continue;
            if (tact_event_is_device_added(event)) {
                printf("device %" PRIu32 " added\n", event->device_id);
            } else if (tact_event_is_device_removed(event)) {
                printf("device %" PRIu32 " removed\n", event->device_id);
            } else if (event->role == TACT_ROLE_GAMEPAD_SOUTH) {
                printf("south=%" PRId32 "\n", event->value);
            } else if (event->role == TACT_ROLE_GAMEPAD_LEFT_STICK_X) {
                printf("left-stick-x=%" PRId32 "\n", event->value);
            }
        }
    }

    tact_set_capture(input, 0, 0);
    tact_close(input);
    return 0;
}
