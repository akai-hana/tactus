/* SPDX-License-Identifier: MPL-2.0 */
/* Linux evdev input event translation and dispatch. */
#include "tactus_evdev_internal.h"


void evdev_free_device(evdev_device *dev) {
    if (!dev) return;
    if (dev->fd >= 0) close(dev->fd);
    free(dev->controls);
    free(dev->outputs);
    free(dev->pending);
    memset(dev, 0, sizeof(*dev));
    dev->fd = -1;
}

int evdev_reserve_pending(evdev_device *dev, size_t needed) {
    if (needed <= dev->pending_capacity) return 0;
    size_t next = dev->pending_capacity ? dev->pending_capacity : 16;
    while (next < needed) {
        if (next > SIZE_MAX / 2u) return -1;
        next *= 2;
    }
    if (next > SIZE_MAX / sizeof(*dev->pending)) return -1;
    tactus_frame_entry *grown = (tactus_frame_entry *)realloc(
        dev->pending, next * sizeof(*grown));
    if (!grown) return -1;
    dev->pending = grown;
    dev->pending_capacity = next;
    return 0;
}

int evdev_push_entry(
    evdev_device *dev, uint32_t control_id, int32_t value, uint32_t flags) {
    if (control_id == 0) return 0;
    if (evdev_reserve_pending(dev, dev->pending_count + 1) != 0) return -1;
    dev->pending[dev->pending_count++] = (tactus_frame_entry){
        .control_id = control_id,
        .value = value,
        .flags = flags,
    };
    return 0;
}

void evdev_clear_frame(evdev_device *dev) {
    for (size_t i = 0; i < dev->control_count; ++i) {
        dev->controls[i].frame_index = -1;
        dev->controls[i].relative_total = 0;
    }
    for (size_t h = 0; h < EVDEV_MAX_HATS; ++h) {
        dev->hat_dirty[h] = 0;
        dev->hat_frame_index[h] = -1;
    }
    dev->pending_count = 0;
}

evdev_control_map *evdev_find_control(
    evdev_device *dev, uint32_t native_type, uint32_t native_code) {
    for (size_t i = 0; i < dev->control_count; ++i) {
        if (dev->controls[i].native_type == native_type &&
            dev->controls[i].native_code == native_code) {
            return &dev->controls[i];
        }
    }
    return NULL;
}

int32_t evdev_clamp_i32(int64_t value) {
    if (value > INT32_MAX) return INT32_MAX;
    if (value < INT32_MIN) return INT32_MIN;
    return (int32_t)value;
}

int evdev_queue_discrete(
    evdev_device *dev, evdev_control_map *control, int32_t value) {
    if (!control) return 0;
    if (control->frame_index < 0) {
        if (evdev_reserve_pending(dev, dev->pending_count + 1) != 0) return -1;
        control->frame_index = (int)dev->pending_count;
        dev->pending[dev->pending_count++] = (tactus_frame_entry){
            .control_id = control->id,
            .value = value,
            .flags = 0,
        };
    } else {
        dev->pending[control->frame_index].value = value;
    }
    return 0;
}

int evdev_queue_relative(
    evdev_device *dev, evdev_control_map *control, int64_t delta) {
    if (!control) return 0;
    if (control->frame_index < 0) {
        if (evdev_reserve_pending(dev, dev->pending_count + 1) != 0) return -1;
        control->frame_index = (int)dev->pending_count;
        control->relative_total = 0;
        dev->pending[dev->pending_count++] = (tactus_frame_entry){
            .control_id = control->id,
            .value = 0,
            .flags = 0,
        };
    }
    if (delta > 0 && control->relative_total > INT64_MAX - delta) {
        control->relative_total = INT64_MAX;
    } else if (delta < 0 && control->relative_total < INT64_MIN - delta) {
        control->relative_total = INT64_MIN;
    } else {
        control->relative_total += delta;
    }
    dev->pending[control->frame_index].value =
        evdev_clamp_i32(control->relative_total);
    return 0;
}

int evdev_queue_hat(evdev_device *dev, unsigned hat) {
    if (hat >= EVDEV_MAX_HATS || dev->hat_control_id[hat] == 0) return 0;
    if (dev->hat_frame_index[hat] < 0) {
        if (evdev_reserve_pending(dev, dev->pending_count + 1) != 0) return -1;
        dev->hat_frame_index[hat] = (int)dev->pending_count;
        dev->pending[dev->pending_count++] = (tactus_frame_entry){
            .control_id = dev->hat_control_id[hat],
            .value = 0,
            .flags = 0,
        };
    }
    dev->hat_dirty[hat] = 1;
    return 0;
}

int32_t evdev_hat_value(int32_t raw_x, int32_t raw_y) {
    const int x = (raw_x > 0) - (raw_x < 0);
    const int y = (raw_y > 0) - (raw_y < 0);
    static const int8_t table[3][3] = {
        /* x: -1, 0, +1 */
        { 8, 1, 2 }, /* y = -1 (north) => NW, N, NE */
        { 7, 0, 3 }, /* y =  0         => W, neutral, E */
        { 6, 5, 4 }, /* y = +1 (south) => SW, S, SE */
    };
    return table[y + 1][x + 1];
}

int evdev_abs_to_value(
    const evdev_control_map *control, int32_t raw, int32_t *out) {
    return tactus_normalize_axis(
        raw, control->logical_min, control->logical_max,
        control->range_min, control->range_max, out);
}

int tactus_evdev_timestamp_from_input_event(
    int64_t tv_sec, int64_t tv_usec, uint64_t *out_ns) {
    return tactus_timestamp_from_timespec(tv_sec, tv_usec, out_ns);
}

tactus_submit_time evdev_make_report_time(
    const tact_host *host, const evdev_device *dev,
    const struct input_event *sync_event) {
    tactus_submit_time time;
    memset(&time, 0, sizeof(time));
    time.receipt_ns = tactus_backend_now_ns(host);
    uint64_t native = 0;
    if (dev && dev->clock_monotonic && sync_event &&
        tactus_evdev_timestamp_from_input_event(
            (int64_t)sync_event->time.tv_sec,
            (int64_t)sync_event->time.tv_usec, &native) &&
        native != 0) {
        time.event_ns = native;
        time.source = TACT_TIMESTAMP_KERNEL;
        time.resolution_ns = 1000;
    } else {
        time.event_ns = time.receipt_ns;
        time.source = TACT_TIMESTAMP_RECEIPT;
        time.resolution_ns = 0;
    }
    return time;
}

tactus_submit_time evdev_make_receipt_time(const tact_host *host) {
    tactus_submit_time time;
    memset(&time, 0, sizeof(time));
    const uint64_t now = tactus_backend_now_ns(host);
    time.event_ns = now;
    time.receipt_ns = now;
    time.source = TACT_TIMESTAMP_RECEIPT;
    time.resolution_ns = 0;
    return time;
}

void evdev_submit_frame(
    const tact_host *host, evdev_device *dev, const tactus_submit_time *time) {
    if (!dev->token) {
        evdev_clear_frame(dev);
        return;
    }
    for (unsigned h = 0; h < EVDEV_MAX_HATS; ++h) {
        if (!dev->hat_dirty[h]) continue;
        if (dev->hat_frame_index[h] >= 0) {
            dev->pending[dev->hat_frame_index[h]].value = evdev_hat_value(
                dev->hat_raw_x[h], dev->hat_raw_y[h]);
        }
    }
    if (dev->pending_count > 0) {
        tactus_backend_submit_frame_timed(
            host, dev->token, time, 0, dev->pending, dev->pending_count);
    }
    evdev_clear_frame(dev);
}

/* Query current kernel state for all controls on one device and submit a
 * RESYNC frame. Used on capture entry/sync_state and after SYN_DROPPED. */
int evdev_submit_sync(
    const tact_host *host, evdev_device *dev, uint32_t flags) {
    if (!dev->token || dev->fd < 0) return -1;
    evdev_clear_frame(dev);

    int have_keys = 0;
    int have_switches = 0;
    for (size_t i = 0; i < dev->control_count; ++i) {
        if (dev->controls[i].native_type == EV_KEY) have_keys = 1;
        if (dev->controls[i].native_type == EV_SW) have_switches = 1;
    }

    uint8_t key_bits[EVDEV_KEY_BITS];
    uint8_t sw_bits[EVDEV_SW_BITS];
    int key_ok = 0;
    int sw_ok = 0;
    if (have_keys) {
        memset(key_bits, 0, sizeof(key_bits));
        key_ok = ioctl(dev->fd, EVIOCGKEY(sizeof(key_bits)), key_bits) >= 0;
    }
    if (have_switches) {
        memset(sw_bits, 0, sizeof(sw_bits));
        sw_ok = ioctl(dev->fd, EVIOCGSW(sizeof(sw_bits)), sw_bits) >= 0;
    }

    for (size_t i = 0; i < dev->control_count; ++i) {
        evdev_control_map *control = &dev->controls[i];
        switch (control->native_type) {
            case EV_KEY:
                if (key_ok) {
                    evdev_push_entry(
                        dev, control->id,
                        evdev_bit_set(
                            key_bits, sizeof(key_bits),
                            control->native_code) ? 1 : 0,
                        flags);
                }
                break;
            case EV_SW:
                if (sw_ok) {
                    evdev_push_entry(
                        dev, control->id,
                        evdev_bit_set(
                            sw_bits, sizeof(sw_bits),
                            control->native_code) ? 1 : 0,
                        flags);
                }
                break;
            case EV_ABS: {
                if (control->kind == TACT_CONTROL_KIND_HAT) break;
                struct input_absinfo info;
                memset(&info, 0, sizeof(info));
                if (ioctl(dev->fd, EVIOCGABS(control->native_code),
                          &info) >= 0) {
                    int32_t value = 0;
                    if (evdev_abs_to_value(control, info.value, &value)) {
                        evdev_push_entry(dev, control->id, value, flags);
                    }
                }
                break;
            }
            default:
                break;
        }
    }

    for (unsigned h = 0; h < EVDEV_MAX_HATS; ++h) {
        if (dev->hat_control_id[h] == 0) continue;
        int got = 0;
        if (dev->hat_has_x[h]) {
            struct input_absinfo info;
            memset(&info, 0, sizeof(info));
            if (ioctl(dev->fd, EVIOCGABS(ABS_HAT0X + (int)(2u * h)),
                      &info) >= 0) {
                dev->hat_raw_x[h] = info.value;
                got = 1;
            }
        }
        if (dev->hat_has_y[h]) {
            struct input_absinfo info;
            memset(&info, 0, sizeof(info));
            if (ioctl(dev->fd, EVIOCGABS(ABS_HAT0Y + (int)(2u * h)),
                      &info) >= 0) {
                dev->hat_raw_y[h] = info.value;
                got = 1;
            }
        }
        if (got) {
            evdev_push_entry(
                dev, dev->hat_control_id[h],
                evdev_hat_value(dev->hat_raw_x[h], dev->hat_raw_y[h]), flags);
        }
    }

    const size_t count = dev->pending_count;
    if (count > 0) {
        const tactus_submit_time time = evdev_make_receipt_time(host);
        tactus_backend_submit_frame_timed(
            host, dev->token, &time, 0, dev->pending, count);
    }
    evdev_clear_frame(dev);
    return 0;
}

void evdev_handle_hat_event(
    evdev_device *dev, unsigned hat, int is_y, int32_t value) {
    if (hat >= EVDEV_MAX_HATS || dev->hat_control_id[hat] == 0) return;
    if (is_y) {
        dev->hat_raw_y[hat] = value;
    } else {
        dev->hat_raw_x[hat] = value;
    }
    evdev_queue_hat(dev, hat);
}

int32_t evdev_mt_normalize(
    int32_t raw, const struct input_absinfo *info, int bipolar) {
    if (!info || info->maximum <= info->minimum) return 0;
    int32_t value = 0;
    const int32_t lo = bipolar ? -TACT_AXIS_FULL_SCALE : 0;
    if (!tactus_normalize_axis(
            raw, info->minimum, info->maximum,
            lo, TACT_AXIS_FULL_SCALE, &value)) {
        return 0;
    }
    return value;
}

tact_contact_tool evdev_mt_tool(int32_t tool_code) {
    switch (tool_code) {
        case MT_TOOL_FINGER: return TACT_CONTACT_TOOL_FINGER;
        case MT_TOOL_PEN: return TACT_CONTACT_TOOL_PEN;
        case MT_TOOL_PALM: return TACT_CONTACT_TOOL_PALM;
        default: return TACT_CONTACT_TOOL_FINGER;
    }
}

tact_contact_event evdev_mt_make_contact(
    const evdev_device *dev, const evdev_mt_slot *slot,
    tact_contact_phase phase) {
    tact_contact_event contact;
    memset(&contact, 0, sizeof(contact));
    contact.contact_id = slot->tracking_id >= 0
        ? (uint32_t)slot->tracking_id
        : (uint32_t)(slot - dev->mt_slots) + 1u;
    contact.phase = phase;
    contact.tool = evdev_mt_tool(slot->tool_code);
    if (dev->mt_has_x) {
        contact.x = evdev_mt_normalize(slot->x_raw, &dev->mt_x_info, 0);
    }
    if (dev->mt_has_y) {
        contact.y = evdev_mt_normalize(slot->y_raw, &dev->mt_y_info, 0);
    }
    contact.pressure = dev->mt_has_pressure
        ? evdev_mt_normalize(slot->pressure_raw, &dev->mt_pressure_info, 0)
        : TACT_AXIS_FULL_SCALE;
    if (dev->mt_has_tilt_x) {
        contact.tilt_x = evdev_mt_normalize(
            slot->tilt_x_raw, &dev->mt_tilt_x_info, 1);
    }
    if (dev->mt_has_tilt_y) {
        contact.tilt_y = evdev_mt_normalize(
            slot->tilt_y_raw, &dev->mt_tilt_y_info, 1);
    }
    return contact;
}

void evdev_mt_flush_contacts(
    const tact_host *host, evdev_device *dev, const tactus_submit_time *time) {
    if (!dev->has_mt || !dev->token) return;
    for (uint32_t i = 0; i < dev->max_contacts; ++i) {
        evdev_mt_slot *slot = &dev->mt_slots[i];
        if (slot->pending_phase == 0) continue;
        const tact_contact_event contact =
            evdev_mt_make_contact(dev, slot, (tact_contact_phase)slot->pending_phase);
        tactus_backend_submit_contact_timed(
            host, dev->token, time, 0, &contact);
        slot->pending_phase = 0;
        if (contact.phase == TACT_CONTACT_PHASE_END ||
            contact.phase == TACT_CONTACT_PHASE_CANCEL) {
            slot->active = 0;
            slot->ending = 0;
            slot->tracking_id = -1;
        }
    }
}

void evdev_mt_update_slot(
    evdev_device *dev, evdev_mt_slot *slot, tact_contact_phase phase) {
    (void)dev;
    if (slot->pending_phase == 0) {
        slot->pending_phase = phase;
    } else if (slot->pending_phase != TACT_CONTACT_PHASE_BEGIN &&
               slot->pending_phase != TACT_CONTACT_PHASE_END) {
        slot->pending_phase = phase;
    }
}

void evdev_mt_reset_slot(evdev_mt_slot *slot) {
    slot->x_raw = 0;
    slot->y_raw = 0;
    slot->pressure_raw = 0;
    slot->tilt_x_raw = 0;
    slot->tilt_y_raw = 0;
    slot->tool_code = MT_TOOL_FINGER;
}

void evdev_mt_event(
    evdev_device *dev, unsigned code, int32_t value) {
    if (!dev->has_mt) return;
    if (code == ABS_MT_SLOT) {
        if (value >= 0 && (uint32_t)value < dev->max_contacts) {
            dev->mt_current_slot = (uint32_t)value;
        }
        return;
    }
    const uint32_t index = dev->mt_current_slot;
    if (index >= dev->max_contacts) return;
    evdev_mt_slot *slot = &dev->mt_slots[index];
    switch (code) {
        case ABS_MT_TRACKING_ID:
            if (value >= 0) {
                if (slot->active && slot->tracking_id == value) {
                    evdev_mt_update_slot(
                        dev, slot, TACT_CONTACT_PHASE_UPDATE);
                } else if (slot->active) {
                    /* Replace an orphaned tracking id cleanly. */
                    slot->pending_phase = TACT_CONTACT_PHASE_END;
                    slot->ending = 1;
                } else {
                    evdev_mt_reset_slot(slot);
                    slot->active = 1;
                    slot->ending = 0;
                    slot->tracking_id = value;
                    slot->pending_phase = TACT_CONTACT_PHASE_BEGIN;
                }
            } else if (slot->active) {
                slot->pending_phase = TACT_CONTACT_PHASE_END;
                slot->ending = 1;
            }
            break;
        case ABS_MT_POSITION_X:
            slot->x_raw = value;
            if (slot->active) evdev_mt_update_slot(
                dev, slot, TACT_CONTACT_PHASE_UPDATE);
            break;
        case ABS_MT_POSITION_Y:
            slot->y_raw = value;
            if (slot->active) evdev_mt_update_slot(
                dev, slot, TACT_CONTACT_PHASE_UPDATE);
            break;
        case ABS_MT_PRESSURE:
            slot->pressure_raw = value;
            if (slot->active) evdev_mt_update_slot(
                dev, slot, TACT_CONTACT_PHASE_UPDATE);
            break;
        case ABS_MT_TOOL_TYPE:
            slot->tool_code = value;
            if (slot->active) evdev_mt_update_slot(
                dev, slot, TACT_CONTACT_PHASE_UPDATE);
            break;
        case ABS_TILT_X:
            slot->tilt_x_raw = value;
            if (slot->active) evdev_mt_update_slot(
                dev, slot, TACT_CONTACT_PHASE_UPDATE);
            break;
        case ABS_TILT_Y:
            slot->tilt_y_raw = value;
            if (slot->active) evdev_mt_update_slot(
                dev, slot, TACT_CONTACT_PHASE_UPDATE);
            break;
        default:
            break;
    }
}

int evdev_add_output(
    evdev_device *dev, const tactus_output_desc *desc,
    uint32_t native_type, uint32_t native_code) {
    if (dev->output_count == dev->output_capacity) {
        size_t next = dev->output_capacity ? dev->output_capacity * 2u : 8u;
        evdev_output_map *grown = (evdev_output_map *)realloc(
            dev->outputs, next * sizeof(*grown));
        if (!grown) return -1;
        dev->outputs = grown;
        dev->output_capacity = next;
    }
    evdev_output_map *map = &dev->outputs[dev->output_count];
    map->id = (uint32_t)dev->output_count + 1u;
    map->kind = desc->kind;
    map->native_type = native_type;
    map->native_code = native_code;
    map->min_value = desc->min_value;
    map->max_value = desc->max_value;
    map->report_size = desc->report_size;
    dev->output_count++;
    return 0;
}

void evdev_handle_event(
    const tact_host *host, evdev_device *dev, const struct input_event *event) {
    if (dev->discard_until_syn) {
        if (event->type == EV_SYN && event->code == SYN_REPORT) {
            dev->discard_until_syn = 0;
            evdev_clear_frame(dev);
        }
        return;
    }

    switch (event->type) {
        case EV_SYN:
            if (event->code == SYN_DROPPED) {
                dev->discard_until_syn = 1;
                evdev_clear_frame(dev);
                if (dev->has_mt && dev->token) {
                    for (uint32_t i = 0; i < dev->max_contacts; ++i) {
                        evdev_mt_slot *slot = &dev->mt_slots[i];
                        if (!slot->active) continue;
                        tact_contact_event contact = evdev_mt_make_contact(
                            dev, slot, TACT_CONTACT_PHASE_CANCEL);
                        const tactus_submit_time cancel_time =
                            evdev_make_receipt_time(host);
                        tactus_backend_submit_contact_timed(
                            host, dev->token, &cancel_time, 0, &contact);
                        slot->active = 0;
                        slot->ending = 0;
                        slot->pending_phase = 0;
                        slot->tracking_id = -1;
                    }
                }
                evdev_submit_sync(host, dev, TACT_EVENT_FLAG_RESYNC);
            } else if (event->code == SYN_REPORT) {
                const tactus_submit_time report_time =
                    evdev_make_report_time(host, dev, event);
                evdev_mt_flush_contacts(host, dev, &report_time);
                evdev_submit_frame(host, dev, &report_time);
            }
            break;

        case EV_REL: {
            const uint32_t code = (uint32_t)event->code;
            uint32_t lookup = code;
            int32_t scale = 1;
            if (code == (uint32_t)REL_WHEEL) {
                if (dev->wheel_hi_res) break; /* hi-res event carries delta */
                scale = 120;
            } else if (code == (uint32_t)REL_HWHEEL) {
                if (dev->hwheel_hi_res) break;
                scale = 120;
            } else if (code == (uint32_t)REL_WHEEL_HI_RES) {
                if (!dev->wheel_hi_res) break;
                lookup = (uint32_t)REL_WHEEL_HI_RES;
            } else if (code == (uint32_t)REL_HWHEEL_HI_RES) {
                if (!dev->hwheel_hi_res) break;
                lookup = (uint32_t)REL_HWHEEL_HI_RES;
            }
            evdev_control_map *control =
                evdev_find_control(dev, EV_REL, lookup);
            if (control) {
                const int64_t delta =
                    (int64_t)event->value * (int64_t)scale;
                evdev_queue_relative(dev, control, delta);
            }
            break;
        }

        case EV_KEY: {
            if (event->value == 2) break; /* kernel auto-repeat: no event */
            evdev_control_map *control =
                evdev_find_control(dev, EV_KEY, (uint32_t)event->code);
            if (control) {
                evdev_queue_discrete(
                    dev, control, event->value != 0 ? 1 : 0);
            }
            break;
        }

        case EV_SW: {
            evdev_control_map *control =
                evdev_find_control(dev, EV_SW, (uint32_t)event->code);
            if (control) {
                evdev_queue_discrete(
                    dev, control, event->value != 0 ? 1 : 0);
            }
            break;
        }

        case EV_ABS: {
            const uint32_t code = (uint32_t)event->code;
            if (dev->has_mt &&
                (evdev_is_mt_abs(code) || code == ABS_TILT_X ||
                 code == ABS_TILT_Y)) {
                evdev_mt_event(dev, code, event->value);
                break;
            }
            unsigned hat = 0;
            int is_y = 0;
            if (evdev_hat_code(code, &hat, &is_y)) {
                evdev_handle_hat_event(dev, hat, is_y, event->value);
                break;
            }
            evdev_control_map *control =
                evdev_find_control(dev, EV_ABS, code);
            if (control) {
                int32_t value = 0;
                if (evdev_abs_to_value(control, event->value, &value)) {
                    evdev_queue_discrete(dev, control, value);
                }
            }
            break;
        }

        default:
            break;
    }
}

int evdev_add_control(
    evdev_device *dev,
    tactus_control_desc **descs,
    size_t *count,
    size_t *capacity,
    const tactus_control_desc *src) {
    if (*count == *capacity) {
        size_t next = *capacity ? *capacity * 2u : 32u;
        if (next < *count + 1u || next > SIZE_MAX / sizeof(*dev->controls) ||
            next > SIZE_MAX / sizeof(**descs)) {
            return -1;
        }
        tactus_control_desc *new_desc = (tactus_control_desc *)malloc(
            next * sizeof(*new_desc));
        evdev_control_map *new_map = (evdev_control_map *)malloc(
            next * sizeof(*new_map));
        if (!new_desc || !new_map) {
            free(new_desc);
            free(new_map);
            return -1;
        }
        if (*count > 0) {
            memcpy(new_desc, *descs, *count * sizeof(*new_desc));
            memcpy(new_map, dev->controls, *count * sizeof(*new_map));
        }
        free(*descs);
        free(dev->controls);
        *descs = new_desc;
        dev->controls = new_map;
        dev->control_capacity = next;
        *capacity = next;
    }

    tactus_control_desc desc = *src;
    desc.flags &= ~(uint32_t)TACT_CONTROL_FLAG_VALUE_VALID;
    desc.name = NULL;
    desc.unit = NULL;
    if (src->name) {
        desc.name = strdup(src->name);
        if (!desc.name) return -1;
    }
    if (src->unit) {
        desc.unit = strdup(src->unit);
        if (!desc.unit) {
            free((char *)desc.name);
            return -1;
        }
    }

    const uint32_t id = (uint32_t)(*count) + 1u;
    (*descs)[*count] = desc;
    dev->controls[*count] = (evdev_control_map){
        .id = id,
        .native_type = src->native_type,
        .native_code = src->native_code,
        .kind = src->kind,
        .role = src->role,
        .logical_min = src->min_value,
        .logical_max = src->max_value,
        .range_min = src->min_value,
        .range_max = src->max_value,
        .frame_index = -1,
        .relative_total = 0,
    };
    (*count)++;
    dev->control_count = *count;
    return 0;
}
