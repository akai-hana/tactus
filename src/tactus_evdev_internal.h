/* SPDX-License-Identifier: MPL-2.0 */
/* Shared internal declarations for the split tactus_evdev implementation. */
#ifndef TACTUS_EVDEV_INTERNAL_H
#define TACTUS_EVDEV_INTERNAL_H

/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Linux evdev generic raw input backend.
 *
 * Runs on the input thread: opens readable /dev/input/event* devices, watches
 * /dev/input for hotplug via inotify, and blocks in poll() on device
 * descriptors, inotify, and a wake pipe. Every advertised control class is
 * exposed through generic device/control descriptors: keyboard/media keys,
 * pointer buttons and relative axes, gamepad/joystick buttons and absolute
 * axes, hats, switches, generic vendor controls, protocol-B multi-touch
 * contacts, keyboard LED outputs, and force-feedback rumble. Multi-touch
 * aggregate axes are consumed into normalized contact events instead of
 * being exposed as ordinary controls. Keyboard identity is physical/HID
 * based with no active-layout translation (TACT_FEATURE_TEXT is not offered).
 */
#if !defined(_WIN32)
#define _GNU_SOURCE
#endif

#include "tactus_backend_util.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "tactus_linux_map.h"
#include "tactus_linux_util.h"

#include <linux/input.h>

#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif
#ifndef REL_WHEEL_HI_RES
#define REL_WHEEL_HI_RES 0x0b
#endif
#ifndef REL_HWHEEL_HI_RES
#define REL_HWHEEL_HI_RES 0x0c
#endif

#define EVDEV_MAX_HATS 4u
#define EVDEV_INPUT_DIR "/dev/input"
#define EVDEV_PATH_CAPACITY 128u
#define EVDEV_KEY_BITS ((KEY_MAX / 8u) + 2u)
#define EVDEV_REL_BITS ((REL_MAX / 8u) + 2u)
#define EVDEV_ABS_BITS ((ABS_MAX / 8u) + 2u)
#define EVDEV_SW_BITS ((SW_MAX / 8u) + 2u)
#define EVDEV_LED_BITS ((LED_MAX / 8u) + 2u)
#define EVDEV_FF_BITS ((FF_MAX / 8u) + 2u)

#ifndef MT_TOOL_FINGER
#define MT_TOOL_FINGER 0
#endif
#ifndef MT_TOOL_PEN
#define MT_TOOL_PEN 1
#endif
#ifndef MT_TOOL_PALM
#define MT_TOOL_PALM 2
#endif
#ifndef FF_RUMBLE
#define FF_RUMBLE 0x50
#endif

typedef struct evdev_control_map {
    uint32_t id;
    uint32_t native_type;
    uint32_t native_code;
    tact_control_kind kind;
    tact_control_role role;

    /* Absolute axis source logical bounds and target normalized bounds. */
    int32_t logical_min;
    int32_t logical_max;
    int32_t range_min;
    int32_t range_max;

    /* Pending per-frame state; frame_index is -1 when not in this frame. */
    int frame_index;
    int64_t relative_total;
} evdev_control_map;

typedef struct evdev_output_map {
    uint32_t id;
    tact_output_kind kind;
    uint32_t native_type;
    uint32_t native_code;
    int32_t min_value;
    int32_t max_value;
    uint32_t report_size;
} evdev_output_map;

typedef struct evdev_mt_slot {
    int active;
    int ending;
    int pending_phase;
    int32_t tracking_id;
    int32_t x_raw;
    int32_t y_raw;
    int32_t pressure_raw;
    int32_t tilt_x_raw;
    int32_t tilt_y_raw;
    int32_t tool_code;
} evdev_mt_slot;

typedef struct evdev_device {
    int fd;
    int writable;
    char path[EVDEV_PATH_CAPACITY];
    dev_t node_dev;
    ino_t node_ino;
    dev_t node_rdev;

    int wheel_hi_res;
    int hwheel_hi_res;
    int discard_until_syn;
    int clock_monotonic;
    tactus_device_token *token;

    evdev_control_map *controls;
    size_t control_count;
    size_t control_capacity;

    uint32_t hat_control_id[EVDEV_MAX_HATS];
    int hat_has_x[EVDEV_MAX_HATS];
    int hat_has_y[EVDEV_MAX_HATS];
    int32_t hat_raw_x[EVDEV_MAX_HATS];
    int32_t hat_raw_y[EVDEV_MAX_HATS];
    int hat_dirty[EVDEV_MAX_HATS];
    int hat_frame_index[EVDEV_MAX_HATS];

    /* Protocol-B multi-touch contact state. */
    int has_mt;
    uint32_t max_contacts;
    uint32_t mt_current_slot;
    int mt_has_tracking;
    int mt_has_x;
    int mt_has_y;
    int mt_has_pressure;
    int mt_has_tilt_x;
    int mt_has_tilt_y;
    struct input_absinfo mt_x_info;
    struct input_absinfo mt_y_info;
    struct input_absinfo mt_pressure_info;
    struct input_absinfo mt_tilt_x_info;
    struct input_absinfo mt_tilt_y_info;
    evdev_mt_slot mt_slots[TACTUS_MAX_CONTACTS];

    /* Output descriptors and native code mapping. */
    evdev_output_map *outputs;
    size_t output_count;
    size_t output_capacity;
    int ff_uploaded;
    int16_t ff_effect_id;

    /* Pending entries for the current SYN_REPORT frame. */
    tactus_frame_entry *pending;
    size_t pending_count;
    size_t pending_capacity;
} evdev_device;

typedef struct evdev_state {
    const tact_host *host;
    evdev_device *devices;
    size_t device_count;
    size_t device_capacity;

    int wake_pipe[2];
    int inotify_fd;
    _Atomic int wake_pending;

    struct pollfd *pollfds;
    size_t *poll_indices;
    size_t poll_capacity;
} evdev_state;

enum evdev_key_category {
    EVDEV_KEY_CATEGORY_NONE = 0,
    EVDEV_KEY_CATEGORY_KEYBOARD,
    EVDEV_KEY_CATEGORY_MEDIA,
    EVDEV_KEY_CATEGORY_POINTER_BUTTON,
    EVDEV_KEY_CATEGORY_GAMEPAD_BUTTON,
    EVDEV_KEY_CATEGORY_JOYSTICK_BUTTON,
    EVDEV_KEY_CATEGORY_TABLET_BUTTON,
    EVDEV_KEY_CATEGORY_OTHER,
};

/* Cross-file backend helper declarations. */
int evdev_bit_set(const uint8_t *bits, size_t bits_len, unsigned bit);
int evdev_any_bits(const uint8_t *bits, size_t bits_len);
tact_control_role tactus_evdev_button_to_role(unsigned button);
tact_control_role tactus_evdev_keycode_to_role(unsigned code);
tact_control_role tactus_evdev_gamepad_button_to_role(unsigned button);
uint32_t tactus_evdev_keycode_to_hid_usage(unsigned code);
uint32_t tactus_evdev_media_keycode_to_hid_usage(unsigned code);
int evdev_hat_code(unsigned code, unsigned *hat, int *is_y);
int evdev_is_mt_abs(unsigned code);
int evdev_skip_key(unsigned code);
enum evdev_key_category evdev_key_kind( unsigned code, tact_control_role *role_out, uint32_t *usage_page, uint32_t *usage);
uint32_t evdev_abs_hid_usage(unsigned code);
tact_control_role evdev_abs_role(unsigned code, int gamepad, int joystick);
void evdev_free_device(evdev_device *dev);
int evdev_reserve_pending(evdev_device *dev, size_t needed);
int evdev_push_entry( evdev_device *dev, uint32_t control_id, int32_t value, uint32_t flags);
void evdev_clear_frame(evdev_device *dev);
evdev_control_map *evdev_find_control( evdev_device *dev, uint32_t native_type, uint32_t native_code);
int32_t evdev_clamp_i32(int64_t value);
int evdev_queue_discrete( evdev_device *dev, evdev_control_map *control, int32_t value);
int evdev_queue_relative( evdev_device *dev, evdev_control_map *control, int64_t delta);
int evdev_queue_hat(evdev_device *dev, unsigned hat);
int32_t evdev_hat_value(int32_t raw_x, int32_t raw_y);
int evdev_abs_to_value( const evdev_control_map *control, int32_t raw, int32_t *out);
int tactus_evdev_timestamp_from_input_event( int64_t tv_sec, int64_t tv_usec, uint64_t *out_ns);
tactus_submit_time evdev_make_report_time( const tact_host *host, const evdev_device *dev, const struct input_event *sync_event);
tactus_submit_time evdev_make_receipt_time(const tact_host *host);
void evdev_submit_frame( const tact_host *host, evdev_device *dev, const tactus_submit_time *time);
int evdev_submit_sync( const tact_host *host, evdev_device *dev, uint32_t flags);
void evdev_handle_hat_event( evdev_device *dev, unsigned hat, int is_y, int32_t value);
int32_t evdev_mt_normalize( int32_t raw, const struct input_absinfo *info, int bipolar);
tact_contact_tool evdev_mt_tool(int32_t tool_code);
tact_contact_event evdev_mt_make_contact( const evdev_device *dev, const evdev_mt_slot *slot, tact_contact_phase phase);
void evdev_mt_flush_contacts( const tact_host *host, evdev_device *dev, const tactus_submit_time *time);
void evdev_mt_update_slot( evdev_device *dev, evdev_mt_slot *slot, tact_contact_phase phase);
void evdev_mt_reset_slot(evdev_mt_slot *slot);
void evdev_mt_event( evdev_device *dev, unsigned code, int32_t value);
int evdev_add_output( evdev_device *dev, const tactus_output_desc *desc, uint32_t native_type, uint32_t native_code);
void evdev_handle_event( const tact_host *host, evdev_device *dev, const struct input_event *event);
int evdev_add_control( evdev_device *dev, tactus_control_desc **descs, size_t *count, size_t *capacity, const tactus_control_desc *src);
void evdev_free_descs(tactus_control_desc *descs, size_t count);
int evdev_register_device( const tact_host *host, evdev_device *dev);
int evdev_open_device( const tact_host *host, const char *path, evdev_device *out);
int evdev_has_path(const evdev_state *st, const char *path);
int evdev_same_node(const evdev_device *dev, const char *path);
int evdev_reserve_device(evdev_state *st, size_t needed);
void evdev_remove_at( const tact_host *host, evdev_state *st, size_t index);
void evdev_remove_missing( const tact_host *host, evdev_state *st);
DIR *evdev_open_input_dir(void);
void evdev_scan_dir( const tact_host *host, evdev_state *st, DIR *dir);
void evdev_rescan(const tact_host *host, evdev_state *st);
void evdev_drain_wake(evdev_state *st);
int evdev_take_wake(evdev_state *st);
void evdev_drain_inotify(evdev_state *st);
void evdev_free_state(evdev_state *st);
int evdev_setup_wake_pipe(evdev_state *st);
int evdev_reserve_poll(evdev_state *st, size_t needed);
int evdev_start( const tact_host *host, void **state, char *err, size_t err_cap);
void evdev_stop(void *state);
void evdev_wake(void *state);
int evdev_drain_fd(int fd);
void evdev_flush(void *state);
void evdev_sync_state(void *state);
int evdev_read_device( const tact_host *host, evdev_device *dev);
void evdev_wait(void *state, int timeout_ms);
evdev_device *evdev_find_by_device_id( evdev_state *st, uint32_t device_id);
int evdev_output_scalar( void *state, uint32_t device_id, uint32_t output_id, int32_t value);
int evdev_rumble( void *state, uint32_t device_id, int32_t low, int32_t high, uint32_t duration_ms);

#endif /* TACTUS_EVDEV_INTERNAL_H */
