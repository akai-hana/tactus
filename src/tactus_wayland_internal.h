/* SPDX-License-Identifier: MPL-2.0 */
/* Shared internal declarations for the split tactus_wayland implementation. */
#ifndef TACTUS_WAYLAND_INTERNAL_H
#define TACTUS_WAYLAND_INTERNAL_H

/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Linux/Wayland raw input backend via libinput and udev.
 *
 * Runs on the input thread. Devices and controls are exposed through generic
 * Tactus descriptors; keyboard codes map to physical roles without active
 * layout translation. Touch and tablet tools produce contact lifecycles,
 * touchpad swipe/pinch/hold gestures produce gesture events, and writable
 * evdev nodes located by libinput sysname provide keyboard LED and
 * force-feedback rumble outputs. Focus/capture gating and synthetic
 * neutralization belong to the core. Text/IME translation is not performed,
 * so TACT_FEATURE_TEXT is not offered.
 */
#if !defined(_WIN32)
#define _GNU_SOURCE
#endif

#include "tactus_backend_util.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <libinput.h>
#include <libudev.h>
#include <linux/input.h>

#include "tactus_linux_map.h"
#include "tactus_linux_util.h"

#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif
#ifndef FF_RUMBLE
#define FF_RUMBLE 0x50
#endif

#define WAYLAND_LED_BITS ((LED_MAX / 8u) + 2u)
#define WAYLAND_FF_BITS ((FF_MAX / 8u) + 2u)
#define WAYLAND_DEFAULT_TOUCH_COUNT 10u
#define WAYLAND_EVDEV_PATH_CAPACITY 256u
#define WAYLAND_TRANSFORM_SPAN 65535.0
/* libinput gesture deltas are normalized to a 1000 dpi device. */
#define WAYLAND_GESTURE_FALLBACK_COUNTS 4000.0
#define WAYLAND_GESTURE_COUNTS_PER_MM (1000.0 / 25.4)

/* Native identifiers for libinput controls that have no single evdev code. */
enum {
    WAYLAND_NATIVE_SCROLL_CONTINUOUS = 0x1001,
    WAYLAND_NATIVE_TABLET_AXIS = 0x1002,
    WAYLAND_NATIVE_TABLET_TOOL = 0x1003,
    WAYLAND_NATIVE_TABLET_PAD_BUTTON = 0x1004,
    WAYLAND_NATIVE_TABLET_PAD_RING = 0x1005,
    WAYLAND_NATIVE_TABLET_PAD_STRIP = 0x1006
};

enum {
    WAYLAND_SCROLL_CONT_X = 1,
    WAYLAND_SCROLL_CONT_Y = 2
};

enum {
    WAYLAND_TABLET_X = 1,
    WAYLAND_TABLET_Y = 2,
    WAYLAND_TABLET_PRESSURE = 3,
    WAYLAND_TABLET_DISTANCE = 4,
    WAYLAND_TABLET_TILT_X = 5,
    WAYLAND_TABLET_TILT_Y = 6,
    WAYLAND_TABLET_WHEEL = 7
};

typedef struct wayland_control_map {
    uint32_t id;
    uint32_t native_type;
    uint32_t native_code;
    tact_control_kind kind;
    tact_control_role role;
} wayland_control_map;

typedef struct wayland_output_map {
    uint32_t id;
    tact_output_kind kind;
    uint32_t native_type;
    uint32_t native_code;
} wayland_output_map;

typedef struct wayland_touch_contact {
    uint32_t id;
    int active;
    int32_t x;
    int32_t y;
} wayland_touch_contact;

typedef struct wayland_device {
    struct libinput_device *native;
    tactus_device_token *token;
    wayland_control_map *controls;
    size_t control_count;
    size_t control_capacity;
    wayland_output_map *outputs;
    size_t output_count;
    size_t output_capacity;
    uint32_t x_id;
    uint32_t y_id;
    uint32_t wheel_x_id;
    uint32_t wheel_y_id;
    double tablet_width;
    double tablet_height;
    double touch_width;
    double touch_height;
    double gesture_width;
    double gesture_height;
    uint32_t active_tool_id;
    int tool_contact_active;
    tact_contact_event tool_contact;
    wayland_touch_contact touch_contacts[TACTUS_MAX_CONTACTS];
    int evdev_fd;
    int evdev_writable;
    int ff_uploaded;
    int16_t ff_effect_id;
} wayland_device;

typedef struct wayland_state {
    const tact_host *host;
    struct libinput *libinput;
    struct udev *udev;
    wayland_device *devices;
    size_t device_count;
    size_t device_capacity;
    int wake_pipe[2];
    _Atomic int wake_pending;
} wayland_state;

#ifndef SW_LID
#define SW_LID 0x00
#endif
#ifndef SW_TABLET_MODE
#define SW_TABLET_MODE 0x01
#endif
#ifndef SW_KEYPAD_SLIDE
#define SW_KEYPAD_SLIDE 0x0a
#endif

/* libinput 1.31 added LIBINPUT_SWITCH_KEYPAD_SLIDE after LID (1) and
 * TABLET_MODE (2). Spell out its enum value so headers back to libinput 1.19
 * still compile. */
#define WAYLAND_LIBINPUT_SWITCH_KEYPAD_SLIDE 3u

/* Cross-file backend helper declarations. */
int32_t wayland_round_to_i32(double value);
int wayland_bit_set( const uint8_t *bits, size_t bits_len, unsigned bit);
tact_control_role tactus_wayland_keycode_to_role(unsigned code);
uint32_t wayland_find_control_id( const wayland_device *dev, uint32_t native_type, uint32_t native_code);
uint32_t wayland_find_control_by_role( const wayland_device *dev, tact_control_role role);
int wayland_add_control( wayland_device *dev, tactus_control_desc **descs, size_t *count, size_t *capacity, const tactus_control_desc *src);
int wayland_add_output( wayland_device *dev, tactus_output_desc **descs, size_t *count, size_t *capacity, const tactus_output_desc *src);
void wayland_free_device(wayland_device *dev);
wayland_device *wayland_find_device( wayland_state *st, struct libinput_device *native);
void wayland_open_evdev_node(wayland_device *dev);
const char *wayland_led_name(unsigned code);
int wayland_collect_outputs( wayland_device *dev, tactus_output_desc **out_descs, size_t *out_count);
int wayland_register_device( const tact_host *host, wayland_state *st, struct libinput_device *native);
void wayland_unregister_device( const tact_host *host, wayland_state *st, struct libinput_device *native);
void wayland_free_devices(wayland_state *st);
int32_t wayland_clamp_i32(int64_t value);
int32_t wayland_unit_axis(double value);
int32_t wayland_bipolar_axis(double value);
void wayland_append_entry( tactus_frame_entry *entries, size_t *count, size_t capacity, uint32_t control_id, int32_t value);
tactus_submit_time wayland_time_usec( const tact_host *host, uint64_t usec);
void wayland_emit_pointer_axes( const tact_host *host, wayland_device *dev, int32_t x, int32_t y, const tactus_submit_time *time);
int wayland_emit_wheel( const tact_host *host, wayland_device *dev, int32_t x, int32_t y, const tactus_submit_time *time);
int wayland_emit_continuous_scroll( const tact_host *host, wayland_device *dev, int32_t x, int32_t y, const tactus_submit_time *time);
void wayland_append_tablet_axes( wayland_device *dev, struct libinput_event_tablet_tool *te, tactus_frame_entry *entries, size_t *count, size_t capacity);
void wayland_submit_entries( const tact_host *host, wayland_device *dev, const tactus_frame_entry *entries, size_t count, const tactus_submit_time *time);
uint32_t wayland_tablet_contact_id(const wayland_device *dev);
void wayland_handle_tablet_event( const tact_host *host, wayland_device *dev, struct libinput_event *event, enum libinput_event_type type);
void wayland_handle_tablet_pad_event( const tact_host *host, wayland_device *dev, struct libinput_event *event, enum libinput_event_type type);
uint32_t wayland_switch_code(unsigned sw);
void wayland_handle_switch_event( const tact_host *host, wayland_device *dev, struct libinput_event *event);
tact_contact_tool wayland_tablet_tool_kind( struct libinput_event_tablet_tool *te);
void wayland_submit_tablet_contact( const tact_host *host, wayland_device *dev, struct libinput_event_tablet_tool *te, const tactus_submit_time *time, tact_contact_phase phase, uint32_t tablet_contact_id);
void wayland_handle_touch_event( const tact_host *host, wayland_device *dev, struct libinput_event *event, enum libinput_event_type type);
void wayland_handle_gesture_event( const tact_host *host, wayland_device *dev, struct libinput_event *event, enum libinput_event_type type);
void wayland_handle_event( const tact_host *host, wayland_state *st, struct libinput_event *event);
int wayland_open_restricted( const char *path, int flags, void *user_data);
void wayland_close_restricted(int fd, void *user_data);
void wayland_drain_wake(wayland_state *st);
int wayland_take_wake(wayland_state *st);
void wayland_destroy_state(wayland_state *st);
int wayland_start( const tact_host *host, void **state, char *err, size_t err_cap);
void wayland_stop(void *state);
void wayland_wake(void *state);
void wayland_flush(void *state);
void wayland_wait(void *state, int timeout_ms);
wayland_device *wayland_find_by_device_id( wayland_state *st, uint32_t device_id);
int wayland_output_scalar( void *state, uint32_t device_id, uint32_t output_id, int32_t value);
int wayland_rumble( void *state, uint32_t device_id, int32_t low, int32_t high, uint32_t duration_ms);

#endif /* TACTUS_WAYLAND_INTERNAL_H */
