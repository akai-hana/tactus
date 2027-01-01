/* SPDX-License-Identifier: MPL-2.0 */
/* Shared internal declarations for the split tactus_macos implementation. */
#ifndef TACTUS_MACOS_INTERNAL_H
#define TACTUS_MACOS_INTERNAL_H

/* SPDX-License-Identifier: MPL-2.0 */
/*
 * macOS IOHIDManager raw input backend.
 *
 * Runs on the input thread: creates an IOHIDManager matched to Generic Desktop
 * pointer/mouse/joystick/gamepad/keyboard/keypad/multiaxis/system-control,
 * Consumer Control, and digitizer collections (generic/pen/touch screen/touch
 * pad), schedules it on the thread's CFRunLoop, enumerates input elements, and
 * submits generic control/axis frames from IOHID value callbacks. Device
 * matching/removal callbacks maintain hotplug state.
 *
 * Digitizer collections with a tip/range signal are also translated into
 * multi-contact events with normalized coordinates, pressure, and tilt.
 * Keyboard controls still expose physical HID usages; in addition, presses are
 * translated through the active keyboard layout with UCKeyTranslate (including
 * dead-key composition and surrogate pairs) into text events. Output and
 * feature HID elements are exposed as writable outputs (LED values and raw
 * reports). GameController framework controllers are exposed through a
 * dynamic Objective-C runtime adapter as ordinary gamepad devices. There is no
 * native gesture protocol, so no gestures are synthesized. A CFRunLoopSource
 * wakes the loop for capture changes and shutdown. Focus/capture gating and
 * synthetic neutralization belong to the core.
 */
#include "tactus_backend_util.h"
#include "tactus_gamepad.h"

#include <Availability.h>
#include <Carbon/Carbon.h>
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/hid/IOHIDDevice.h>
#include <IOKit/hid/IOHIDElement.h>
#include <IOKit/hid/IOHIDKeys.h>
#include <IOKit/hid/IOHIDManager.h>
#include <IOKit/hid/IOHIDUsageTables.h>
#include <IOKit/hid/IOHIDValue.h>
#include <mach/mach_time.h>
#include <objc/message.h>
#include <objc/runtime.h>
#if defined(__MAC_OS_X_VERSION_MAX_ALLOWED) && __MAC_OS_X_VERSION_MAX_ALLOWED >= 101500
#include <IOKit/hidsystem/IOHIDLib.h>
#define TACTUS_MACOS_ACCESS_API 1
#endif

#include <float.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MACOS_HID_PAGE_GENERIC_DESKTOP 0x01u
#define MACOS_HID_PAGE_KEYBOARD 0x07u
#define MACOS_HID_PAGE_BUTTON 0x09u
#define MACOS_HID_PAGE_CONSUMER 0x0Cu
#define MACOS_HID_PAGE_DIGITIZER 0x0Du

#define MACOS_HID_USAGE_GD_POINTER 0x01u
#define MACOS_HID_USAGE_GD_MOUSE 0x02u
#define MACOS_HID_USAGE_GD_JOYSTICK 0x04u
#define MACOS_HID_USAGE_GD_GAMEPAD 0x05u
#define MACOS_HID_USAGE_GD_KEYBOARD 0x06u
#define MACOS_HID_USAGE_GD_KEYPAD 0x07u
#define MACOS_HID_USAGE_GD_MULTIAXIS 0x08u
#define MACOS_HID_USAGE_GD_SYSTEM_CONTROL 0x80u
#define MACOS_HID_USAGE_GD_X 0x30u
#define MACOS_HID_USAGE_GD_Y 0x31u
#define MACOS_HID_USAGE_GD_Z 0x32u
#define MACOS_HID_USAGE_GD_RX 0x33u
#define MACOS_HID_USAGE_GD_RY 0x34u
#define MACOS_HID_USAGE_GD_RZ 0x35u
#define MACOS_HID_USAGE_GD_SLIDER 0x36u
#define MACOS_HID_USAGE_GD_DIAL 0x37u
#define MACOS_HID_USAGE_GD_WHEEL 0x38u
#define MACOS_HID_USAGE_GD_HAT_SWITCH 0x39u
#define MACOS_HID_USAGE_CONSUMER_CONTROL 0x01u
#define MACOS_HID_USAGE_CONSUMER_AC_PAN 0x0238u
#define MACOS_HID_USAGE_DIGITIZER 0x01u
#define MACOS_HID_USAGE_DIGITIZER_PEN 0x02u
#define MACOS_HID_USAGE_DIGITIZER_TOUCH_SCREEN 0x04u
#define MACOS_HID_USAGE_DIGITIZER_TOUCH_PAD 0x05u
#define MACOS_HID_USAGE_DIGITIZER_STYLUS 0x20u
#define MACOS_HID_USAGE_DIGITIZER_PUCK 0x21u
#define MACOS_HID_USAGE_DIGITIZER_FINGER 0x22u
#define MACOS_HID_USAGE_DIGITIZER_TIP_SWITCH 0x42u
#define MACOS_HID_USAGE_DIGITIZER_ERASER 0x45u
#define MACOS_HID_USAGE_DIGITIZER_IN_RANGE 0x32u
#define MACOS_HID_USAGE_DIGITIZER_CONTACT_ID 0x51u
#define MACOS_HID_USAGE_DIGITIZER_PRESSURE 0x30u
#define MACOS_HID_USAGE_DIGITIZER_TILT_X 0x3Du
#define MACOS_HID_USAGE_DIGITIZER_TILT_Y 0x3Eu
#define MACOS_HID_PAGE_LED 0x08u
#define MACOS_MAX_CONTACTS TACTUS_MAX_CONTACTS
#define MACOS_GAMECONTROLLER_POLL_INTERVAL 0.008

enum {
    MACOS_NATIVE_HID = 1,
    MACOS_NATIVE_HID_OUTPUT_LED = 2,
    MACOS_NATIVE_HID_FEATURE_LED = 3,
    MACOS_NATIVE_HID_OUTPUT_REPORT = 4,
    MACOS_NATIVE_HID_FEATURE_REPORT = 5,
    MACOS_NATIVE_GAMECONTROLLER = 6
};

enum {
    MACOS_PTR_X = 1,
    MACOS_PTR_Y = 2,
    MACOS_PTR_WHEEL_X = 3,
    MACOS_PTR_WHEEL_Y = 4,
    MACOS_PTR_BUTTON_LEFT = 5,
    MACOS_PTR_BUTTON_RIGHT = 6,
    MACOS_PTR_BUTTON_MIDDLE = 7,
    MACOS_PTR_BUTTON_BACK = 8,
    MACOS_PTR_BUTTON_FORWARD = 9
};

typedef struct macos_control_map {
    uint32_t id;
    IOHIDElementRef element;
    uint32_t usage_page;
    uint32_t usage;
    uint32_t native_code;
    tact_control_kind kind;
    tact_control_role role;
    int32_t logical_min;
    int32_t logical_max;
    int32_t target_min;
    int32_t target_max;
    int scale_120;
    int has_last;
    int32_t last_value;
} macos_control_map;

typedef struct macos_element_slot {
    IOHIDElementRef element;
    size_t control_index;
} macos_element_slot;

typedef struct macos_contact_slot {
    IOHIDElementRef collection;
    IOHIDElementRef tip;
    IOHIDElementRef eraser;
    IOHIDElementRef in_range;
    IOHIDElementRef contact_id_element;
    IOHIDElementRef x;
    IOHIDElementRef y;
    IOHIDElementRef pressure;
    IOHIDElementRef tilt_x;
    IOHIDElementRef tilt_y;
    uint32_t native_id;
    int has_native_id;
    int tip_value;
    int eraser_value;
    int range_value;
    int active;
    int32_t x_value;
    int32_t y_value;
    int32_t pressure_value;
    int32_t tilt_x_value;
    int32_t tilt_y_value;
    tact_contact_tool tool;
} macos_contact_slot;

typedef struct macos_output_map {
    uint32_t id;
    tact_output_kind kind;
    uint32_t native_type;
    uint32_t native_code;
    uint32_t usage_page;
    uint32_t usage;
    uint32_t report_id;
    uint32_t report_size;
    int32_t min_value;
    int32_t max_value;
    IOHIDElementRef element;
    char name[64];
} macos_output_map;

typedef struct macos_hid_device {
    struct macos_state *owner;
    IOHIDDeviceRef native;
    tactus_device_token *token;
    macos_control_map *controls;
    size_t control_count;
    size_t control_capacity;
    macos_element_slot *element_map;
    size_t element_map_capacity;
    macos_contact_slot *contacts;
    size_t contact_count;
    size_t contact_capacity;
    macos_output_map *outputs;
    size_t output_count;
    size_t output_capacity;
} macos_hid_device;

typedef struct macos_gc_device {
    void *controller;
    tactus_device_token *token;
    uint32_t button_ids[15];
    uint32_t last_buttons;
    uint32_t axis_ids[6];
    int32_t last_axes[6];
    int has_state;
} macos_gc_device;

typedef struct macos_state {
    const tact_host *host;
    IOHIDManagerRef manager;
    CFRunLoopRef run_loop;
    CFRunLoopSourceRef wake_source;
    _Atomic int wake_pending;
    uint64_t timebase_numer;
    uint64_t timebase_denom;
    macos_hid_device **devices;
    size_t device_count;
    size_t device_capacity;
    int flushing;
    uint8_t key_down[256];
    int caps_locked;
    UInt32 dead_key_state;
    uint32_t pending_high_surrogate;
    int gc_available;
    macos_gc_device gc_devices[8];
    size_t gc_device_count;
} macos_state;

/* Cross-file backend helper declarations. */
int32_t macos_clamp_i32(int64_t value);
tact_control_role tactus_macos_hid_button_to_role(unsigned usage);
tact_control_role tactus_macos_hid_usage_to_role(uint32_t usage);
tact_control_role macos_element_role( uint32_t class_flags, uint32_t page, uint32_t usage, int axis);
uint32_t macos_top_level_class(uint32_t page, uint32_t usage);
uint32_t macos_property_u32(IOHIDDeviceRef device, CFStringRef key);
void macos_property_string( IOHIDDeviceRef device, CFStringRef key, char *out, size_t capacity);
uint64_t macos_value_timestamp( const macos_state *st, IOHIDValueRef value);
uint32_t macos_timestamp_resolution(const macos_state *st);
tactus_submit_time macos_hid_time( const macos_state *st, uint64_t timestamp_ns);
int macos_convert_value( const macos_control_map *control, CFIndex raw, int32_t *out);
void macos_free_hid_device(macos_hid_device *dev);
size_t macos_element_hash(IOHIDElementRef element);
int macos_build_element_map(macos_hid_device *dev);
macos_control_map *macos_find_control( macos_hid_device *dev, IOHIDElementRef element);
macos_hid_device *macos_find_device( macos_state *st, IOHIDDeviceRef native);
int macos_add_control( macos_hid_device *dev, tactus_control_desc **descs, size_t *count, size_t *capacity, const tactus_control_desc *desc, const macos_control_map *map);
const char *macos_control_name( uint32_t class_flags, uint32_t page, tact_control_kind kind);
int macos_build_control( IOHIDDeviceRef native, macos_hid_device *dev, tactus_control_desc **descs, size_t *count, size_t *capacity, IOHIDElementRef element, uint32_t class_flags);
IOHIDElementRef macos_contact_collection( IOHIDElementRef element, uint32_t *usage_out);
macos_contact_slot *macos_contact_slot_for( macos_hid_device *dev, IOHIDElementRef collection, uint32_t usage);
void macos_scan_contact_element( macos_hid_device *dev, IOHIDElementRef element);
int macos_add_output( macos_hid_device *dev, const macos_output_map *map);
int macos_scan_output_element( macos_hid_device *dev, IOHIDElementRef element);
int macos_read_element_raw( IOHIDDeviceRef native, IOHIDElementRef element, CFIndex *out);
int macos_normalize_contact_axis( IOHIDElementRef element, CFIndex raw, int tilt, int32_t *out);
void macos_init_contacts( IOHIDDeviceRef native, macos_hid_device *dev);
uint32_t macos_contact_id(const macos_contact_slot *slot, size_t index);
void macos_emit_contact( macos_state *st, macos_hid_device *dev, size_t index, const macos_contact_slot *slot, tact_contact_phase phase, uint32_t contact_id, uint64_t timestamp);
void macos_handle_contact_element( macos_state *st, macos_hid_device *dev, IOHIDElementRef element, CFIndex raw, uint64_t timestamp);
uint8_t macos_hid_usage_to_vk(uint32_t usage);
uint32_t macos_keyboard_modifier_mask(const macos_state *st);
void macos_submit_text_scalar( macos_state *st, tactus_device_token *token, uint64_t timestamp, uint32_t value);
void macos_translate_key( macos_state *st, macos_hid_device *dev, uint32_t usage, uint64_t timestamp);
void macos_handle_keyboard_element( macos_state *st, macos_hid_device *dev, uint32_t usage, int press, uint64_t timestamp);
macos_hid_device *macos_register_device_control_lists( const tact_host *host, macos_state *st, IOHIDDeviceRef native);
void macos_device_matched_callback( void *context, IOReturn result, void *sender, IOHIDDeviceRef device);
void macos_device_removal_callback( void *context, IOReturn result, void *sender, IOHIDDeviceRef device);
void macos_input_value_callback( void *context, IOReturn result, void *sender, IOHIDValueRef value);
void macos_wake_perform(void *info);
CFDictionaryRef macos_matching_dictionary( uint32_t usage_page, uint32_t usage);
void macos_free_all_devices(macos_state *st);
uint64_t macos_now_ns(const macos_state *st);
void *macos_objc_id(void *obj, const char *name);
void *macos_objc_id_ulong(void *obj, const char *name, unsigned long arg);
unsigned long macos_objc_ulong(void *obj, const char *name);
float macos_objc_float(void *obj, const char *name);
int macos_objc_bool(void *obj, const char *name);
void *macos_objc_retain(void *obj);
void macos_objc_release(void *obj);
int macos_gc_button_pressed(void *gamepad, int index);
float macos_gc_axis_value(void *gamepad, int index);
int macos_gc_register( macos_state *st, macos_gc_device *dev, void *controller);
void macos_gc_sync(macos_state *st);
void macos_gc_init(macos_state *st);
void macos_gc_shutdown(macos_state *st);
int macos_start( const tact_host *host, void **state, char *err, size_t err_cap);
void macos_stop(void *state);
void macos_wake(void *state);
void macos_flush(void *state);
void macos_wait(void *state, int timeout_ms);
macos_hid_device *macos_find_hid_by_device_id( macos_state *st, uint32_t device_id);
int macos_output_scalar( void *state, uint32_t device_id, uint32_t output_id, int32_t value);
int macos_output_report( void *state, uint32_t device_id, uint32_t output_id, const uint8_t *data, size_t size);

#endif /* TACTUS_MACOS_INTERNAL_H */
