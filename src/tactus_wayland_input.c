/* SPDX-License-Identifier: MPL-2.0 */
/* Wayland input event translation and dispatch. */
#include "tactus_wayland_internal.h"


int32_t wayland_clamp_i32(int64_t value) {
    if (value > INT32_MAX) return INT32_MAX;
    if (value < INT32_MIN) return INT32_MIN;
    return (int32_t)value;
}

int32_t wayland_unit_axis(double value) {
    if (value != value) return 0;
    if (value <= 0.0) return 0;
    if (value >= 1.0) return TACT_AXIS_FULL_SCALE;
    return wayland_round_to_i32(value * (double)TACT_AXIS_FULL_SCALE);
}

int32_t wayland_bipolar_axis(double value) {
    if (value != value) return 0;
    if (value <= -1.0) return -TACT_AXIS_FULL_SCALE;
    if (value >= 1.0) return TACT_AXIS_FULL_SCALE;
    return wayland_round_to_i32(value * (double)TACT_AXIS_FULL_SCALE);
}

void wayland_append_entry(
    tactus_frame_entry *entries, size_t *count, size_t capacity,
    uint32_t control_id, int32_t value) {
    if (control_id == 0 || *count >= capacity) return;
    entries[*count] = (tactus_frame_entry){
        .control_id = control_id,
        .value = value,
        .flags = 0,
    };
    ++*count;
}

tactus_submit_time wayland_time_usec(
    const tact_host *host, uint64_t usec) {
    tactus_submit_time time;
    memset(&time, 0, sizeof(time));
    time.receipt_ns = tactus_backend_now_ns(host);
    uint64_t ns = 0;
    if (usec != 0 && tactus_timestamp_from_usec(usec, &ns) && ns != 0) {
        time.event_ns = ns;
        time.source = TACT_TIMESTAMP_KERNEL;
        time.resolution_ns = 1000;
    } else {
        time.event_ns = time.receipt_ns;
        time.source = TACT_TIMESTAMP_RECEIPT;
        time.resolution_ns = 0;
    }
    return time;
}

void wayland_emit_pointer_axes(
    const tact_host *host, wayland_device *dev, int32_t x, int32_t y,
    const tactus_submit_time *time) {
    tactus_frame_entry entries[2];
    size_t count = 0;
    if (x != 0) wayland_append_entry(entries, &count, 2, dev->x_id, x);
    if (y != 0) wayland_append_entry(entries, &count, 2, dev->y_id, y);
    if (count == 0) return;
    tactus_backend_submit_frame_timed(
        host, dev->token, time, 0, entries, count);
}

int wayland_emit_wheel(
    const tact_host *host, wayland_device *dev, int32_t x, int32_t y,
    const tactus_submit_time *time) {
    tactus_frame_entry entries[2];
    size_t count = 0;
    if (x != 0) wayland_append_entry(entries, &count, 2, dev->wheel_x_id, x);
    if (y != 0) wayland_append_entry(entries, &count, 2, dev->wheel_y_id, y);
    if (count == 0) return 0;
    tactus_backend_submit_frame_timed(
        host, dev->token, time, 0, entries, count);
    return 0;
}

int wayland_emit_continuous_scroll(
    const tact_host *host, wayland_device *dev, int32_t x, int32_t y,
    const tactus_submit_time *time) {
    const uint32_t x_id = wayland_find_control_id(
        dev, WAYLAND_NATIVE_SCROLL_CONTINUOUS, WAYLAND_SCROLL_CONT_X);
    const uint32_t y_id = wayland_find_control_id(
        dev, WAYLAND_NATIVE_SCROLL_CONTINUOUS, WAYLAND_SCROLL_CONT_Y);
    tactus_frame_entry entries[2];
    size_t count = 0;
    if (x != 0) wayland_append_entry(entries, &count, 2, x_id, x);
    if (y != 0) wayland_append_entry(entries, &count, 2, y_id, y);
    if (count == 0) return 0;
    tactus_backend_submit_frame_timed(
        host, dev->token, time, 0, entries, count);
    return 0;
}

void wayland_append_tablet_axes(
    wayland_device *dev, struct libinput_event_tablet_tool *te,
    tactus_frame_entry *entries, size_t *count, size_t capacity) {
    const uint32_t x_id = wayland_find_control_id(
        dev, WAYLAND_NATIVE_TABLET_AXIS, WAYLAND_TABLET_X);
    const uint32_t y_id = wayland_find_control_id(
        dev, WAYLAND_NATIVE_TABLET_AXIS, WAYLAND_TABLET_Y);
    if (libinput_event_tablet_tool_x_has_changed(te) &&
        dev->tablet_width > 0.0) {
        const double x = libinput_event_tablet_tool_get_x(te);
        wayland_append_entry(
            entries, count, capacity, x_id,
            wayland_unit_axis(x / dev->tablet_width));
    }
    if (libinput_event_tablet_tool_y_has_changed(te) &&
        dev->tablet_height > 0.0) {
        const double y = libinput_event_tablet_tool_get_y(te);
        wayland_append_entry(
            entries, count, capacity, y_id,
            wayland_unit_axis(y / dev->tablet_height));
    }
    if (libinput_event_tablet_tool_pressure_has_changed(te)) {
        const uint32_t id = wayland_find_control_id(
            dev, WAYLAND_NATIVE_TABLET_AXIS, WAYLAND_TABLET_PRESSURE);
        wayland_append_entry(
            entries, count, capacity, id,
            wayland_unit_axis(
                libinput_event_tablet_tool_get_pressure(te)));
    }
    if (libinput_event_tablet_tool_distance_has_changed(te)) {
        const uint32_t id = wayland_find_control_id(
            dev, WAYLAND_NATIVE_TABLET_AXIS, WAYLAND_TABLET_DISTANCE);
        wayland_append_entry(
            entries, count, capacity, id,
            wayland_unit_axis(
                libinput_event_tablet_tool_get_distance(te)));
    }
    if (libinput_event_tablet_tool_tilt_x_has_changed(te)) {
        const uint32_t id = wayland_find_control_id(
            dev, WAYLAND_NATIVE_TABLET_AXIS, WAYLAND_TABLET_TILT_X);
        wayland_append_entry(
            entries, count, capacity, id,
            wayland_bipolar_axis(
                libinput_event_tablet_tool_get_tilt_x(te) / 90.0));
    }
    if (libinput_event_tablet_tool_tilt_y_has_changed(te)) {
        const uint32_t id = wayland_find_control_id(
            dev, WAYLAND_NATIVE_TABLET_AXIS, WAYLAND_TABLET_TILT_Y);
        wayland_append_entry(
            entries, count, capacity, id,
            wayland_bipolar_axis(
                libinput_event_tablet_tool_get_tilt_y(te) / 90.0));
    }
    if (libinput_event_tablet_tool_wheel_has_changed(te)) {
        const uint32_t id = wayland_find_control_id(
            dev, WAYLAND_NATIVE_TABLET_AXIS, WAYLAND_TABLET_WHEEL);
        const int delta_discrete =
            libinput_event_tablet_tool_get_wheel_delta_discrete(te);
        const int64_t scaled = delta_discrete != 0
            ? (int64_t)delta_discrete * 120
            : (int64_t)wayland_round_to_i32(
                libinput_event_tablet_tool_get_wheel_delta(te) * 8.0);
        const int32_t value = wayland_clamp_i32(scaled);
        if (value != 0) {
            wayland_append_entry(entries, count, capacity, id, value);
        }
    }
}

void wayland_submit_entries(
    const tact_host *host, wayland_device *dev,
    const tactus_frame_entry *entries, size_t count,
    const tactus_submit_time *time) {
    if (count == 0) return;
    tactus_backend_submit_frame_timed(
        host, dev->token, time, 0, entries, count);
}

uint32_t wayland_tablet_contact_id(const wayland_device *dev) {
    size_t touch_slots = 0;
    for (size_t i = 0; i < TACTUS_MAX_CONTACTS; ++i) {
        if (dev->touch_contacts[i].id != 0 ||
            dev->touch_contacts[i].active) {
            ++touch_slots;
        }
    }
    (void)touch_slots;
    return WAYLAND_DEFAULT_TOUCH_COUNT + 1u;
}

void wayland_handle_tablet_event(
    const tact_host *host, wayland_device *dev, struct libinput_event *event,
    enum libinput_event_type type) {
    struct libinput_event_tablet_tool *te =
        libinput_event_get_tablet_tool_event(event);
    if (!te) return;

    const tactus_submit_time time = wayland_time_usec(host,
        libinput_event_tablet_tool_get_time_usec(te));
    tactus_frame_entry entries[12];
    size_t count = 0;

    if (type == LIBINPUT_EVENT_TABLET_TOOL_AXIS) {
        wayland_append_tablet_axes(
            dev, te, entries, &count, sizeof(entries) / sizeof(entries[0]));
        wayland_submit_entries(host, dev, entries, count, &time);
        if (dev->tool_contact_active) {
            wayland_submit_tablet_contact(
                host, dev, te, &time, TACT_CONTACT_PHASE_UPDATE,
                wayland_tablet_contact_id(dev));
        }
        return;
    }

    if (type == LIBINPUT_EVENT_TABLET_TOOL_PROXIMITY) {
        wayland_append_tablet_axes(
            dev, te, entries, &count, sizeof(entries) / sizeof(entries[0]));
        struct libinput_tablet_tool *tool =
            libinput_event_tablet_tool_get_tool(te);
        const enum libinput_tablet_tool_type tool_type = tool
            ? libinput_tablet_tool_get_type(tool)
            : (enum libinput_tablet_tool_type)0;
        const uint32_t tool_id = wayland_find_control_id(
            dev, WAYLAND_NATIVE_TABLET_TOOL, (uint32_t)tool_type);
        const enum libinput_tablet_tool_proximity_state state =
            libinput_event_tablet_tool_get_proximity_state(te);
        if (state == LIBINPUT_TABLET_TOOL_PROXIMITY_STATE_OUT) {
            if (dev->tool_contact_active) {
                wayland_submit_tablet_contact(
                    host, dev, te, &time, TACT_CONTACT_PHASE_CANCEL,
                    wayland_tablet_contact_id(dev));
            }
            if (dev->active_tool_id != 0) {
                wayland_append_entry(
                    entries, &count,
                    sizeof(entries) / sizeof(entries[0]),
                    dev->active_tool_id, 0);
                dev->active_tool_id = 0;
            }
        } else {
            if (dev->active_tool_id != 0 &&
                dev->active_tool_id != tool_id) {
                wayland_append_entry(
                    entries, &count,
                    sizeof(entries) / sizeof(entries[0]),
                    dev->active_tool_id, 0);
                dev->active_tool_id = 0;
            }
            if (tool_id != 0) {
                wayland_append_entry(
                    entries, &count,
                    sizeof(entries) / sizeof(entries[0]),
                    tool_id, 1);
                dev->active_tool_id = tool_id;
            }
        }
        wayland_submit_entries(host, dev, entries, count, &time);
        return;
    }

    if (type == LIBINPUT_EVENT_TABLET_TOOL_TIP) {
        wayland_append_tablet_axes(
            dev, te, entries, &count, sizeof(entries) / sizeof(entries[0]));
        const uint32_t tip_id = wayland_find_control_id(
            dev, EV_KEY, BTN_TOUCH);
        const int pressed =
            libinput_event_tablet_tool_get_tip_state(te) ==
            LIBINPUT_TABLET_TOOL_TIP_DOWN;
        wayland_append_entry(
            entries, &count, sizeof(entries) / sizeof(entries[0]),
            tip_id, pressed ? 1 : 0);
        wayland_submit_entries(host, dev, entries, count, &time);
        if (pressed && !dev->tool_contact_active) {
            wayland_submit_tablet_contact(
                host, dev, te, &time, TACT_CONTACT_PHASE_BEGIN,
                wayland_tablet_contact_id(dev));
        } else if (!pressed && dev->tool_contact_active) {
            wayland_submit_tablet_contact(
                host, dev, te, &time, TACT_CONTACT_PHASE_END,
                wayland_tablet_contact_id(dev));
        } else if (pressed && dev->tool_contact_active) {
            wayland_submit_tablet_contact(
                host, dev, te, &time, TACT_CONTACT_PHASE_UPDATE,
                wayland_tablet_contact_id(dev));
        }
        return;
    }

    if (type == LIBINPUT_EVENT_TABLET_TOOL_BUTTON) {
        const uint32_t button =
            libinput_event_tablet_tool_get_button(te);
        const uint32_t id = wayland_find_control_id(dev, EV_KEY, button);
        const int pressed =
            libinput_event_tablet_tool_get_button_state(te) ==
            LIBINPUT_BUTTON_STATE_PRESSED;
        wayland_append_entry(
            entries, &count, sizeof(entries) / sizeof(entries[0]),
            id, pressed ? 1 : 0);
        wayland_submit_entries(host, dev, entries, count, &time);
    }
}

void wayland_handle_tablet_pad_event(
    const tact_host *host, wayland_device *dev, struct libinput_event *event,
    enum libinput_event_type type) {
    struct libinput_event_tablet_pad *pe =
        libinput_event_get_tablet_pad_event(event);
    if (!pe) return;
    const tactus_submit_time time = wayland_time_usec(host,
        libinput_event_tablet_pad_get_time_usec(pe));
    tactus_frame_entry entry = { .control_id = 0, .value = 0, .flags = 0 };
    if (type == LIBINPUT_EVENT_TABLET_PAD_BUTTON) {
        const uint32_t index =
            (uint32_t)libinput_event_tablet_pad_get_button_number(pe);
        entry.control_id = wayland_find_control_id(
            dev, WAYLAND_NATIVE_TABLET_PAD_BUTTON, index);
        entry.value =
            libinput_event_tablet_pad_get_button_state(pe) ==
            LIBINPUT_BUTTON_STATE_PRESSED ? 1 : 0;
    } else if (type == LIBINPUT_EVENT_TABLET_PAD_RING) {
        const uint32_t index =
            (uint32_t)libinput_event_tablet_pad_get_ring_number(pe);
        const double position =
            libinput_event_tablet_pad_get_ring_position(pe);
        entry.control_id = wayland_find_control_id(
            dev, WAYLAND_NATIVE_TABLET_PAD_RING, index);
        entry.value = position >= 0.0
            ? wayland_unit_axis(position / 360.0)
            : 0;
    } else if (type == LIBINPUT_EVENT_TABLET_PAD_STRIP) {
        const uint32_t index =
            (uint32_t)libinput_event_tablet_pad_get_strip_number(pe);
        const double position =
            libinput_event_tablet_pad_get_strip_position(pe);
        entry.control_id = wayland_find_control_id(
            dev, WAYLAND_NATIVE_TABLET_PAD_STRIP, index);
        entry.value = position >= 0.0
            ? wayland_unit_axis(position)
            : 0;
    } else {
        return;
    }
    if (entry.control_id == 0) return;
    tactus_backend_submit_frame_timed(host, dev->token, &time, 0, &entry, 1);
}

uint32_t wayland_switch_code(unsigned sw) {
    switch (sw) {
        case LIBINPUT_SWITCH_LID: return SW_LID;
        case LIBINPUT_SWITCH_TABLET_MODE: return SW_TABLET_MODE;
        case WAYLAND_LIBINPUT_SWITCH_KEYPAD_SLIDE: return SW_KEYPAD_SLIDE;
        default: return 0;
    }
}

void wayland_handle_switch_event(
    const tact_host *host, wayland_device *dev, struct libinput_event *event) {
    struct libinput_event_switch *se =
        libinput_event_get_switch_event(event);
    if (!se) return;
    const tactus_submit_time time = wayland_time_usec(host,
        libinput_event_switch_get_time_usec(se));
    const uint32_t code =
        wayland_switch_code((unsigned)libinput_event_switch_get_switch(se));
    if (code == 0) return;
    uint32_t id = wayland_find_control_id(dev, EV_SW, code);
    if (id == 0 && code == SW_LID) {
        id = wayland_find_control_by_role(dev, TACT_ROLE_SWITCH_LID);
    } else if (id == 0 && code == SW_TABLET_MODE) {
        id = wayland_find_control_by_role(
            dev, TACT_ROLE_SWITCH_TABLET_MODE);
    }
    if (id == 0) return;
    const tactus_frame_entry entry = {
        .control_id = id,
        .value = libinput_event_switch_get_switch_state(se) ==
            LIBINPUT_SWITCH_STATE_ON ? 1 : 0,
        .flags = 0,
    };
    tactus_backend_submit_frame_timed(host, dev->token, &time, 0, &entry, 1);
}

tact_contact_tool wayland_tablet_tool_kind(
    struct libinput_event_tablet_tool *te) {
    struct libinput_tablet_tool *tool =
        libinput_event_tablet_tool_get_tool(te);
    if (!tool) return TACT_CONTACT_TOOL_PEN;
    switch (libinput_tablet_tool_get_type(tool)) {
        case LIBINPUT_TABLET_TOOL_TYPE_ERASER:
            return TACT_CONTACT_TOOL_ERASER;
        case LIBINPUT_TABLET_TOOL_TYPE_PEN:
        case LIBINPUT_TABLET_TOOL_TYPE_BRUSH:
        case LIBINPUT_TABLET_TOOL_TYPE_PENCIL:
        case LIBINPUT_TABLET_TOOL_TYPE_AIRBRUSH:
            return TACT_CONTACT_TOOL_PEN;
        default:
            return TACT_CONTACT_TOOL_PEN;
    }
}

void wayland_submit_tablet_contact(
    const tact_host *host, wayland_device *dev,
    struct libinput_event_tablet_tool *te,
    const tactus_submit_time *time,
    tact_contact_phase phase, uint32_t tablet_contact_id) {
    const double width = dev->tablet_width;
    const double height = dev->tablet_height;
    double x = 0.0;
    double y = 0.0;
    if (libinput_event_tablet_tool_x_has_changed(te) && width > 0.0) {
        x = libinput_event_tablet_tool_get_x(te) / width;
    } else if (dev->tool_contact_active) {
        x = (double)dev->tool_contact.x / (double)TACT_AXIS_FULL_SCALE;
    }
    if (libinput_event_tablet_tool_y_has_changed(te) && height > 0.0) {
        y = libinput_event_tablet_tool_get_y(te) / height;
    } else if (dev->tool_contact_active) {
        y = (double)dev->tool_contact.y / (double)TACT_AXIS_FULL_SCALE;
    }
    int32_t pressure = 0;
    if (libinput_event_tablet_tool_pressure_has_changed(te)) {
        pressure = wayland_unit_axis(
            libinput_event_tablet_tool_get_pressure(te));
    } else if (dev->tool_contact_active) {
        pressure = dev->tool_contact.pressure;
    }
    int32_t tilt_x = 0;
    int32_t tilt_y = 0;
    if (libinput_event_tablet_tool_tilt_x_has_changed(te)) {
        tilt_x = wayland_bipolar_axis(
            libinput_event_tablet_tool_get_tilt_x(te) / 90.0);
    } else if (dev->tool_contact_active) {
        tilt_x = dev->tool_contact.tilt_x;
    }
    if (libinput_event_tablet_tool_tilt_y_has_changed(te)) {
        tilt_y = wayland_bipolar_axis(
            libinput_event_tablet_tool_get_tilt_y(te) / 90.0);
    } else if (dev->tool_contact_active) {
        tilt_y = dev->tool_contact.tilt_y;
    }
    dev->tool_contact = (tact_contact_event){
        .contact_id = tablet_contact_id,
        .phase = phase,
        .tool = wayland_tablet_tool_kind(te),
        .x = wayland_unit_axis(x),
        .y = wayland_unit_axis(y),
        .pressure = pressure,
        .tilt_x = tilt_x,
        .tilt_y = tilt_y,
    };
    tactus_backend_submit_contact_timed(
        host, dev->token, time, 0, &dev->tool_contact);
    if (phase == TACT_CONTACT_PHASE_END ||
        phase == TACT_CONTACT_PHASE_CANCEL) {
        dev->tool_contact_active = 0;
    } else {
        dev->tool_contact_active = 1;
    }
}

void wayland_handle_touch_event(
    const tact_host *host, wayland_device *dev, struct libinput_event *event,
    enum libinput_event_type type) {
    struct libinput_event_touch *te = libinput_event_get_touch_event(event);
    if (!te) return;
    const int32_t seat_slot = libinput_event_touch_get_seat_slot(te);
    int32_t index = seat_slot >= 0 ? seat_slot : 0;
    if (index >= (int32_t)TACTUS_MAX_CONTACTS) index = 0;
    wayland_touch_contact *slot = &dev->touch_contacts[index];
    const uint32_t contact_id = (uint32_t)seat_slot + 1u;
    const tactus_submit_time time = wayland_time_usec(host,
        libinput_event_touch_get_time_usec(te));
    tact_contact_event contact;
    memset(&contact, 0, sizeof(contact));
    contact.contact_id = contact_id;
    contact.tool = TACT_CONTACT_TOOL_FINGER;

    switch (type) {
        case LIBINPUT_EVENT_TOUCH_DOWN:
        case LIBINPUT_EVENT_TOUCH_MOTION: {
            const int32_t x = wayland_round_to_i32(
                libinput_event_touch_get_x_transformed(
                    te, (uint32_t)TACT_AXIS_FULL_SCALE));
            const int32_t y = wayland_round_to_i32(
                libinput_event_touch_get_y_transformed(
                    te, (uint32_t)TACT_AXIS_FULL_SCALE));
            slot->id = contact_id;
            slot->x = x;
            slot->y = y;
            contact.phase = type == LIBINPUT_EVENT_TOUCH_DOWN
                ? TACT_CONTACT_PHASE_BEGIN
                : TACT_CONTACT_PHASE_UPDATE;
            contact.x = x;
            contact.y = y;
            if (type == LIBINPUT_EVENT_TOUCH_DOWN ||
                slot->active) {
                slot->active = 1;
                tactus_backend_submit_contact_timed(
                    host, dev->token, &time, 0, &contact);
            }
            break;
        }
        case LIBINPUT_EVENT_TOUCH_UP:
        case LIBINPUT_EVENT_TOUCH_CANCEL: {
            if (!slot->active) break;
            contact.phase = type == LIBINPUT_EVENT_TOUCH_UP
                ? TACT_CONTACT_PHASE_END
                : TACT_CONTACT_PHASE_CANCEL;
            contact.x = slot->x;
            contact.y = slot->y;
            slot->active = 0;
            tactus_backend_submit_contact_timed(
                host, dev->token, &time, 0, &contact);
            break;
        }
        default:
            break;
    }
}

void wayland_handle_gesture_event(
    const tact_host *host, wayland_device *dev, struct libinput_event *event,
    enum libinput_event_type type) {
    struct libinput_event_gesture *ge =
        libinput_event_get_gesture_event(event);
    if (!ge) return;
    tact_gesture_event gesture;
    memset(&gesture, 0, sizeof(gesture));
    gesture.fingers =
        (uint32_t)libinput_event_gesture_get_finger_count(ge);
    switch (type) {
        case LIBINPUT_EVENT_GESTURE_SWIPE_BEGIN:
            gesture.kind = TACT_GESTURE_SWIPE;
            gesture.phase = TACT_GESTURE_PHASE_BEGIN;
            break;
        case LIBINPUT_EVENT_GESTURE_SWIPE_UPDATE:
            gesture.kind = TACT_GESTURE_SWIPE;
            gesture.phase = TACT_GESTURE_PHASE_UPDATE;
            break;
        case LIBINPUT_EVENT_GESTURE_SWIPE_END:
            gesture.kind = TACT_GESTURE_SWIPE;
            gesture.phase = libinput_event_gesture_get_cancelled(ge)
                ? TACT_GESTURE_PHASE_CANCEL
                : TACT_GESTURE_PHASE_END;
            break;
        case LIBINPUT_EVENT_GESTURE_PINCH_BEGIN:
            gesture.kind = TACT_GESTURE_PINCH;
            gesture.phase = TACT_GESTURE_PHASE_BEGIN;
            break;
        case LIBINPUT_EVENT_GESTURE_PINCH_UPDATE:
            gesture.kind = TACT_GESTURE_PINCH;
            gesture.phase = TACT_GESTURE_PHASE_UPDATE;
            break;
        case LIBINPUT_EVENT_GESTURE_PINCH_END:
            gesture.kind = TACT_GESTURE_PINCH;
            gesture.phase = libinput_event_gesture_get_cancelled(ge)
                ? TACT_GESTURE_PHASE_CANCEL
                : TACT_GESTURE_PHASE_END;
            break;
        case LIBINPUT_EVENT_GESTURE_HOLD_BEGIN:
            gesture.kind = TACT_GESTURE_HOLD;
            gesture.phase = TACT_GESTURE_PHASE_BEGIN;
            break;
        case LIBINPUT_EVENT_GESTURE_HOLD_END:
            gesture.kind = TACT_GESTURE_HOLD;
            gesture.phase = TACT_GESTURE_PHASE_END;
            break;
        default:
            return;
    }

    if (gesture.kind == TACT_GESTURE_SWIPE ||
        gesture.kind == TACT_GESTURE_PINCH) {
        const double dx = libinput_event_gesture_get_dx(ge);
        const double dy = libinput_event_gesture_get_dy(ge);
        const double span_x = dev->gesture_width > 0.0
            ? dev->gesture_width * WAYLAND_GESTURE_COUNTS_PER_MM
            : WAYLAND_GESTURE_FALLBACK_COUNTS;
        const double span_y = dev->gesture_height > 0.0
            ? dev->gesture_height * WAYLAND_GESTURE_COUNTS_PER_MM
            : WAYLAND_GESTURE_FALLBACK_COUNTS;
        const double nx = span_x > 0.0 ? dx / span_x : 0.0;
        const double ny = span_y > 0.0 ? dy / span_y : 0.0;
        gesture.delta_x = wayland_round_to_i32(
            nx * (double)TACT_AXIS_FULL_SCALE);
        gesture.delta_y = wayland_round_to_i32(
            ny * (double)TACT_AXIS_FULL_SCALE);
    }
    if (gesture.kind == TACT_GESTURE_PINCH) {
        gesture.scale = wayland_round_to_i32(
            libinput_event_gesture_get_scale(ge) *
            (double)TACT_AXIS_FULL_SCALE);
        gesture.rotation = wayland_round_to_i32(
            libinput_event_gesture_get_angle_delta(ge) * 1000.0);
    }
    const tactus_submit_time time = wayland_time_usec(host,
        libinput_event_gesture_get_time_usec(ge));
    tactus_backend_submit_gesture_timed(
        host, dev->token, &time, 0, &gesture);
}

void wayland_handle_event(
    const tact_host *host, wayland_state *st, struct libinput_event *event) {
    const enum libinput_event_type type = libinput_event_get_type(event);

    if (type == LIBINPUT_EVENT_DEVICE_ADDED) {
        wayland_register_device(host, st, libinput_event_get_device(event));
        return;
    }
    if (type == LIBINPUT_EVENT_DEVICE_REMOVED) {
        wayland_unregister_device(host, st, libinput_event_get_device(event));
        return;
    }

    struct libinput_device *native = libinput_event_get_device(event);
    wayland_device *dev = wayland_find_device(st, native);
    if (!dev || !dev->token) return;

    switch (type) {
        case LIBINPUT_EVENT_KEYBOARD_KEY: {
            struct libinput_event_keyboard *ke =
                libinput_event_get_keyboard_event(event);
            if (!ke) break;
            const uint32_t code = libinput_event_keyboard_get_key(ke);
            const int pressed =
                libinput_event_keyboard_get_key_state(ke) ==
                LIBINPUT_KEY_STATE_PRESSED;
            const uint32_t id =
                wayland_find_control_id(dev, EV_KEY, code);
            if (id == 0) break;
            const tactus_frame_entry entry = {
                .control_id = id,
                .value = pressed ? 1 : 0,
                .flags = 0,
            };
            const tactus_submit_time time = wayland_time_usec(host,
                libinput_event_keyboard_get_time_usec(ke));
            tactus_backend_submit_frame_timed(
                host, dev->token, &time, 0, &entry, 1);
            break;
        }

        case LIBINPUT_EVENT_POINTER_MOTION: {
            struct libinput_event_pointer *pe =
                libinput_event_get_pointer_event(event);
            if (!pe) break;
            const int32_t dx = wayland_round_to_i32(
                libinput_event_pointer_get_dx_unaccelerated(pe));
            const int32_t dy = wayland_round_to_i32(
                libinput_event_pointer_get_dy_unaccelerated(pe));
            const tactus_submit_time time = wayland_time_usec(host,
                libinput_event_pointer_get_time_usec(pe));
            wayland_emit_pointer_axes(host, dev, dx, dy, &time);
            break;
        }

        case LIBINPUT_EVENT_POINTER_BUTTON: {
            struct libinput_event_pointer *pe =
                libinput_event_get_pointer_event(event);
            if (!pe) break;
            const unsigned button =
                (unsigned)libinput_event_pointer_get_button(pe);
            const int pressed =
                libinput_event_pointer_get_button_state(pe) ==
                LIBINPUT_BUTTON_STATE_PRESSED;
            uint32_t id = wayland_find_control_id(dev, EV_KEY, button);
            if (id == 0) {
                id = wayland_find_control_by_role(
                    dev, tactus_linux_button_to_role(button));
            }
            if (id == 0) break;
            const tactus_frame_entry entry = {
                .control_id = id,
                .value = pressed ? 1 : 0,
                .flags = 0,
            };
            const tactus_submit_time time = wayland_time_usec(host,
                libinput_event_pointer_get_time_usec(pe));
            tactus_backend_submit_frame_timed(
                host, dev->token, &time, 0, &entry, 1);
            break;
        }

        case LIBINPUT_EVENT_POINTER_SCROLL_WHEEL: {
            struct libinput_event_pointer *pe =
                libinput_event_get_pointer_event(event);
            if (!pe) break;
            const int32_t vertical = -wayland_round_to_i32(
                libinput_event_pointer_get_scroll_value_v120(
                    pe, LIBINPUT_POINTER_AXIS_SCROLL_VERTICAL));
            const int32_t horizontal = wayland_round_to_i32(
                libinput_event_pointer_get_scroll_value_v120(
                    pe, LIBINPUT_POINTER_AXIS_SCROLL_HORIZONTAL));
            const tactus_submit_time time = wayland_time_usec(host,
                libinput_event_pointer_get_time_usec(pe));
            wayland_emit_wheel(host, dev, horizontal, vertical, &time);
            break;
        }

        case LIBINPUT_EVENT_POINTER_SCROLL_FINGER:
        case LIBINPUT_EVENT_POINTER_SCROLL_CONTINUOUS: {
            struct libinput_event_pointer *pe =
                libinput_event_get_pointer_event(event);
            if (!pe) break;
            const int32_t vertical = -wayland_round_to_i32(
                libinput_event_pointer_get_scroll_value(
                    pe, LIBINPUT_POINTER_AXIS_SCROLL_VERTICAL));
            const int32_t horizontal = wayland_round_to_i32(
                libinput_event_pointer_get_scroll_value(
                    pe, LIBINPUT_POINTER_AXIS_SCROLL_HORIZONTAL));
            const tactus_submit_time time = wayland_time_usec(host,
                libinput_event_pointer_get_time_usec(pe));
            wayland_emit_continuous_scroll(
                host, dev, horizontal, vertical, &time);
            break;
        }

        case LIBINPUT_EVENT_TOUCH_DOWN:
        case LIBINPUT_EVENT_TOUCH_UP:
        case LIBINPUT_EVENT_TOUCH_MOTION:
        case LIBINPUT_EVENT_TOUCH_CANCEL:
            wayland_handle_touch_event(host, dev, event, type);
            break;

        case LIBINPUT_EVENT_TOUCH_FRAME:
            break;

        case LIBINPUT_EVENT_GESTURE_SWIPE_BEGIN:
        case LIBINPUT_EVENT_GESTURE_SWIPE_UPDATE:
        case LIBINPUT_EVENT_GESTURE_SWIPE_END:
        case LIBINPUT_EVENT_GESTURE_PINCH_BEGIN:
        case LIBINPUT_EVENT_GESTURE_PINCH_UPDATE:
        case LIBINPUT_EVENT_GESTURE_PINCH_END:
        case LIBINPUT_EVENT_GESTURE_HOLD_BEGIN:
        case LIBINPUT_EVENT_GESTURE_HOLD_END:
            wayland_handle_gesture_event(host, dev, event, type);
            break;

        case LIBINPUT_EVENT_TABLET_TOOL_AXIS:
        case LIBINPUT_EVENT_TABLET_TOOL_PROXIMITY:
        case LIBINPUT_EVENT_TABLET_TOOL_TIP:
        case LIBINPUT_EVENT_TABLET_TOOL_BUTTON:
            wayland_handle_tablet_event(host, dev, event, type);
            break;

        case LIBINPUT_EVENT_TABLET_PAD_BUTTON:
        case LIBINPUT_EVENT_TABLET_PAD_RING:
        case LIBINPUT_EVENT_TABLET_PAD_STRIP:
            wayland_handle_tablet_pad_event(host, dev, event, type);
            break;

        case LIBINPUT_EVENT_SWITCH_TOGGLE:
            wayland_handle_switch_event(host, dev, event);
            break;

        default:
            break;
    }
}
