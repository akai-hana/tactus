#include <inttypes.h>
#include <stdio.h>
#include <tactus.h>

static void print_devices(const tactus *input) {
    tactus_device_list *devices = tactus_load_devices(input);
    if (!devices) {
        fprintf(stderr, "tactus: snapshot allocation failed\n");
        return;
    }
    printf("devices: %" PRIu32 "\n", devices->count);
    for (uint32_t i = 0; i < devices->count; ++i) {
        const tactus_device_info *device = &devices->items[i];
        printf("  [%" PRIu32 "] %s (%" PRIu32 " controls)\n",
               device->id,
               device->name ? device->name : "(unnamed)",
               device->control_count);
        for (uint32_t j = 0; j < device->control_count; ++j) {
            const tactus_control_info *control = &device->controls[j];
            printf("    control %" PRIu32 ": %s value=%" PRId32
                   " flags=0x%" PRIx32 "\n",
                   control->id,
                   control->name ? control->name : "(unnamed)",
                   control->value,
                   control->flags);
        }
    }
    tactus_unload_devices(devices);
}

static void describe_control(
    const tactus *input, uint32_t device_id, uint32_t control_id) {
    /* Demo only: a real application normally caches snapshots and refreshes
     * them on DEVICE_ADDED/DEVICE_REMOVED instead of loading per event. */
    tactus_device_list *devices = tactus_load_devices(input);
    if (!devices) return;

    const tactus_device_info *device =
        tactus_find_device(devices, device_id);
    const tactus_control_info *control =
        device ? tactus_find_control(device, control_id) : NULL;
    if (control) {
        printf("control %" PRIu32 "/%" PRIu32
               ": kind=%d role=%d native=%" PRIu32 ":0x%" PRIx32
               " usage=0x%" PRIx32 ":0x%" PRIx32 "\n",
               device_id, control_id,
               (int)control->kind, (int)control->role,
               control->native_type, control->native_code,
               control->usage_page, control->usage);
    }
    tactus_unload_devices(devices);
}

int main(void) {
    tactus *input = tactus_create(TACTUS_BACKEND_AUTO);
    if (!input) {
        fprintf(stderr, "tactus: allocation or backend selection failed\n");
        return 1;
    }

    const tactus_capabilities *caps = tactus_capabilities_get(input);
    if (!caps || caps->backend == TACTUS_BACKEND_NONE) {
        fprintf(stderr, "tactus unavailable: %s\n",
                caps && caps->unavailable_reason
                    ? caps->unavailable_reason
                    : "unknown reason");
        tactus_destroy(input);
        return 1;
    }
    printf("tactus %s on %s\n", TACTUS_VERSION_STRING,
           caps->backend_name ? caps->backend_name : "unknown");

    print_devices(input);

    if (tactus_set_capture(input, 1, 1) != 0) {
        tactus_destroy(input);
        return 1;
    }

    tactus_event events[64];
    /* Finite demo loop. A real application drains until it quits. */
    for (unsigned tick = 0; tick < 1000; ++tick) {
        size_t n;
        while ((n = tactus_drain(input, events, 64)) > 0) {
            for (size_t i = 0; i < n; ++i) {
                const tactus_event *e = &events[i];
                if (tactus_event_is_device_added(e)) {
                    printf("added device %" PRIu32 "\n", e->device_id);
                } else if (tactus_event_is_device_removed(e)) {
                    printf("removed device %" PRIu32 "\n", e->device_id);
                } else if (tactus_event_is_control(e)) {
                    if (e->role == TACTUS_ROLE_KEY_W && e->value != 0) {
                        puts("W down");
                    } else if (e->role == TACTUS_ROLE_GAMEPAD_SOUTH) {
                        printf("south=%" PRId32 "\n", e->value);
                    } else if (e->role == TACTUS_ROLE_NONE) {
                        describe_control(input, e->device_id, e->control_id);
                    }
                } else if (tactus_event_is_axis(e)) {
                    if (e->role == TACTUS_ROLE_POINTER_X) {
                        printf("pointer dx=%" PRId32 "\n", e->value);
                    } else if (e->role == TACTUS_ROLE_GAMEPAD_LEFT_STICK_X) {
                        printf("stick x=%" PRId32 "\n", e->value);
                    } else if (e->role == TACTUS_ROLE_NONE) {
                        describe_control(input, e->device_id, e->control_id);
                    }
                }
            }
        }
    }

    const uint64_t dropped = tactus_dropped_count(input);
    if (dropped != 0) {
        fprintf(stderr,
                "tactus: dropped %" PRIu64 " events; reload a snapshot\n",
                dropped);
    }

    tactus_set_capture(input, 0, 0);
    tactus_destroy(input);
    return 0;
}
