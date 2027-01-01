/* SPDX-License-Identifier: MPL-2.0 */
/* Shared internal declarations for the split tactus_x11 implementation. */
#ifndef TACTUS_X11_INTERNAL_H
#define TACTUS_X11_INTERNAL_H

/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Linux/X11 XInput2 raw input backend.
 *
 * Runs on the input thread with its own Display connection. Selects raw
 * pointer/keyboard events on the root window and blocks in poll() on the X
 * connection plus a wake pipe. Keyboard keycodes map to physical roles using
 * the standard Xorg evdev keycode offset.
 *
 * XI2 2.2 touch events are negotiated when the server supports them and
 * normalized into Tactus contact events (finger, full pressure); on servers
 * without XI2 2.2 the backend falls back to XI2 2.1 and simply receives no
 * touch events. Translated Unicode text is produced from raw key presses
 * using an XIM input context (including dead-key composition where the
 * active input method supports it) with an XLookupString fallback when XIM/XIC
 * creation is unavailable. XI2 has no native gesture protocol and X11 raw
 * input has no generic device output, so TACT_FEATURE_GESTURES and
 * TACT_FEATURE_OUTPUT are not advertised.
 *
 * Focus/capture gating and synthetic neutralization belong to the core.
 */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "tactus_backend_util.h"

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/XKBlib.h>
#include <X11/keysym.h>
#include <X11/extensions/XInput2.h>

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "tactus_linux_map.h"
#include "tactus_linux_util.h"

/* Native identifier namespaces for X11 metadata. */
enum {
    X11_NATIVE_KEYCODE = 1,
    X11_NATIVE_BUTTON = 2,
    X11_NATIVE_VALUATOR = 3
};

/* Dense pointer control ids. */
enum {
    X11_PTR_X = 1,
    X11_PTR_Y = 2,
    X11_PTR_WHEEL_X = 3,
    X11_PTR_WHEEL_Y = 4,
    X11_PTR_BUTTON_LEFT = 5,
    X11_PTR_BUTTON_RIGHT = 6,
    X11_PTR_BUTTON_MIDDLE = 7,
    X11_PTR_BUTTON_BACK = 8,
    X11_PTR_BUTTON_FORWARD = 9
};

#define X11_KEYCODE_MAX 256u

typedef struct x11_control_map {
    uint32_t id;
    uint32_t native_type;
    uint32_t native_code;
    tact_control_kind kind;
    tact_control_role role;
    double logical_min;
    double logical_max;
    int32_t target_min;
    int32_t target_max;
    double scale;
} x11_control_map;

typedef struct x11_device {
    int deviceid;
    int attachment; /* master device id for slave devices */
    int has_touch;
    tactus_device_token *token;
    x11_control_map *controls;
    size_t control_count;
    int seen;
} x11_device;

typedef struct x11_state {
    const tact_host *host;
    Display *dpy;
    int xi_opcode;
    int xi_minor;
    int touch_supported;
    XIM xim;
    XIC xic;
    int wake_pipe[2];
    _Atomic int wake_pending;
    x11_device *devices;
    size_t device_count;
    size_t device_capacity;
} x11_state;

/* Cross-file backend helper declarations. */
int32_t round_to_i32(double value);
tact_control_role tactus_x11_button_to_role(unsigned button);
tact_control_role tactus_x11_keycode_to_role(unsigned keycode);
int tactus_x11_button_to_wheel( unsigned button, int32_t *vertical, int32_t *horizontal);
x11_device *x11_find_device(x11_state *st, int deviceid);
x11_device *x11_find_attached_device(x11_state *st, int masterid);
x11_device *x11_resolve_device( x11_state *st, int sourceid, int deviceid);
x11_control_map *x11_find_control( x11_device *dev, uint32_t native_type, uint32_t native_code);
x11_control_map *x11_find_control_role( x11_device *dev, tact_control_role role);
int x11_add_control( tactus_control_desc **descs, x11_control_map **maps, size_t *count, size_t *capacity, const tactus_control_desc *src, const x11_control_map *map_src);
int x11_find_scroll_class( const XIDeviceInfo *info, int number, const XIScrollClassInfo **out);
int x11_register_info( const tact_host *host, x11_state *st, const XIDeviceInfo *info, int deferred);
void x11_remove_device_at( const tact_host *host, x11_state *st, size_t index, int unregister);
int x11_rescan( const tact_host *host, x11_state *st, int rebuild_all, int deferred);
void x11_free_state(x11_state *st);
void x11_init_input_method(x11_state *st);
int x11_start( const tact_host *host, void **state, char *err, size_t err_cap);
void x11_stop(void *state);
void x11_wake(void *state);
int x11_take_wake(x11_state *st);
void x11_drain_wake(x11_state *st);
void x11_flush(void *state);
void x11_append_entry( tactus_frame_entry *entries, size_t *count, size_t capacity, uint32_t control_id, int32_t value);
int32_t x11_normalize_absolute( double value, const x11_control_map *control);
x11_device *x11_event_device( x11_state *st, const XIRawEvent *raw);
int x11_key_down(const char keys[32], KeyCode code);
void x11_add_key_modifier( Display *dpy, const char keys[32], KeySym sym, unsigned mask, unsigned *mods);
unsigned int x11_modifier_state(x11_state *st);
void x11_emit_utf8( const tact_host *host, tactus_device_token *token, const unsigned char *text, int length);
uint32_t x11_keysym_to_unicode(KeySym keysym);
void x11_emit_key_text( const tact_host *host, x11_state *st, x11_device *dev, const XIRawEvent *raw);
int32_t x11_normalize_touch_coord(double value, int extent);
void x11_handle_touch( const tact_host *host, x11_state *st, int evtype, const XIDeviceEvent *event);
void handle_xevent( const tact_host *host, x11_state *st, XEvent *event);
void x11_wait(void *state, int timeout_ms);

#endif /* TACTUS_X11_INTERNAL_H */
