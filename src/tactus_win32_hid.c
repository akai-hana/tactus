/* SPDX-License-Identifier: MPL-2.0 */
/* Windows Raw Input HID enumeration and control translation. */
#include "tactus_win32_internal.h"


void win32_hid_note_contact_cap(
    win32_hid_device *dev, uint32_t class_flags,
    uint32_t usage_page, uint32_t usage,
    uint16_t link_collection, uint8_t report_id) {
    if ((class_flags & TACT_DEVICE_CLASS_TABLET) == 0) return;
    if (usage_page != WIN32_HID_PAGE_DIGITIZER) return;
    if (usage != WIN32_DIGITIZER_TIP_SWITCH &&
        usage != WIN32_DIGITIZER_IN_RANGE &&
        usage != WIN32_DIGITIZER_CONTACT_ID) {
        return;
    }
    for (size_t i = 0; i < dev->contact_count; ++i) {
        if (dev->contacts[i].link_collection == link_collection &&
            dev->contacts[i].report_id == report_id) {
            return;
        }
    }
    if (dev->contact_count >= WIN32_MAX_CONTACTS) return;
    if (dev->contact_count == dev->contact_capacity) {
        size_t next = dev->contact_capacity
            ? dev->contact_capacity * 2u : 4u;
        if (next > WIN32_MAX_CONTACTS) next = WIN32_MAX_CONTACTS;
        win32_contact_slot *grown = (win32_contact_slot *)realloc(
            dev->contacts, next * sizeof(*grown));
        if (!grown) return;
        dev->contacts = grown;
        dev->contact_capacity = next;
    }
    win32_contact_slot *slot = &dev->contacts[dev->contact_count++];
    memset(slot, 0, sizeof(*slot));
    slot->link_collection = link_collection;
    slot->report_id = report_id;
}

int win32_hid_parse_button_caps(
    win32_hid_device *dev, uint32_t class_flags, const HIDP_CAPS *caps) {
    if (caps->NumberInputButtonCaps == 0) return 0;
    if (caps->NumberInputButtonCaps > WIN32_MAX_HID_CAPS) return -1;
    const USHORT cap_count = caps->NumberInputButtonCaps;
    HIDP_BUTTON_CAPS *button_caps =
        (HIDP_BUTTON_CAPS *)calloc(cap_count, sizeof(*button_caps));
    if (!button_caps) return -1;
    USHORT length = cap_count;
    NTSTATUS status =
        HidP_GetButtonCaps(HidP_Input, button_caps, &length, dev->preparsed);
    if (status != HIDP_STATUS_SUCCESS) {
        free(button_caps);
        return -1;
    }
    int result = 0;
    for (USHORT i = 0; i < length && result == 0; ++i) {
        const HIDP_BUTTON_CAPS *cap = &button_caps[i];
        if (cap->ReportID != 0) dev->has_report_ids = 1;
        USAGE first = 0, last = 0;
        if (cap->IsRange) {
            first = cap->Range.UsageMin;
            last = cap->Range.UsageMax;
            if (last < first) continue;
        } else {
            first = cap->NotRange.Usage;
            last = first;
        }
        for (uint32_t usage = first; usage <= last; ++usage) {
            if (usage == 0) {
                continue;
            }
            win32_hid_note_contact_cap(
                dev, class_flags, cap->UsagePage, usage,
                cap->LinkCollection, cap->ReportID);
            win32_hid_control control;
            memset(&control, 0, sizeof(control));
            control.kind = TACT_CONTROL_KIND_BUTTON;
            control.role = win32_hid_button_role(
                class_flags, cap->UsagePage, usage);
            control.usage_page = cap->UsagePage;
            control.usage = usage;
            control.native_type = WIN32_NATIVE_HID;
            control.native_code =
                ((uint32_t)cap->UsagePage << 16) | (usage & 0xFFFFu);
            control.report_id = cap->ReportID;
            control.link_collection = cap->LinkCollection;
            control.logical_min = 0;
            control.logical_max = 1;
            control.target_min = 0;
            control.target_max = 1;
            control.bit_size = 1;
            control.group_index = -1;

            int duplicate = 0;
            for (size_t j = 0; j < dev->control_count; ++j) {
                const win32_hid_control *existing = &dev->controls[j];
                if (existing->report_id == control.report_id &&
                    existing->link_collection == control.link_collection &&
                    existing->usage_page == control.usage_page &&
                    existing->usage == control.usage) {
                    duplicate = 1;
                    break;
                }
            }
            if (duplicate) {
                continue;
            }
            if (dev->control_count >= WIN32_MAX_HID_CONTROLS) {
                result = -1;
                break;
            }
            int group_index = -1;
            for (size_t g = 0; g < dev->group_count; ++g) {
                if (dev->groups[g].usage_page == cap->UsagePage &&
                    dev->groups[g].link_collection == cap->LinkCollection &&
                    dev->groups[g].report_id == cap->ReportID) {
                    group_index = (int)g;
                    break;
                }
            }
            if (group_index < 0) {
                if (dev->group_count >= WIN32_MAX_HID_GROUPS) {
                    result = -1;
                    break;
                }
                if (dev->group_count == dev->group_capacity) {
                    size_t next = dev->group_capacity
                        ? dev->group_capacity * 2u : 8u;
                    if (next > WIN32_MAX_HID_GROUPS)
                        next = WIN32_MAX_HID_GROUPS;
                    win32_button_group *grown =
                        (win32_button_group *)realloc(
                            dev->groups, next * sizeof(*grown));
                    if (!grown) {
                        result = -1;
                        break;
                    }
                    dev->groups = grown;
                    dev->group_capacity = next;
                }
                group_index = (int)dev->group_count;
                dev->groups[dev->group_count++] = (win32_button_group){
                    .usage_page = cap->UsagePage,
                    .link_collection = cap->LinkCollection,
                    .report_id = cap->ReportID,
                };
            }
            control.group_index = group_index;
            if (dev->control_count == dev->control_capacity) {
                size_t next = dev->control_capacity
                    ? dev->control_capacity * 2u : 16u;
                if (next > WIN32_MAX_HID_CONTROLS) {
                    next = WIN32_MAX_HID_CONTROLS;
                }
                win32_hid_control *grown = (win32_hid_control *)realloc(
                    dev->controls, next * sizeof(*grown));
                if (!grown) {
                    result = -1;
                    break;
                }
                dev->controls = grown;
                dev->control_capacity = next;
            }
            control.id = (uint32_t)dev->control_count + 1u;
            dev->controls[dev->control_count++] = control;
        }
    }
    free(button_caps);
    return result;
}

int win32_hid_add_value_control(
    win32_hid_device *dev, uint32_t class_flags, const HIDP_VALUE_CAPS *cap,
    uint32_t usage) {
    if (dev->control_count >= WIN32_MAX_HID_CONTROLS) return -1;
    const int64_t lmin64 = (int64_t)cap->LogicalMin;
    const int64_t lmax64 = (int64_t)cap->LogicalMax;
    if (lmax64 <= lmin64 || lmin64 < INT32_MIN || lmax64 > INT32_MAX) return 0;
    const int32_t lmin = (int32_t)lmin64;
    const int32_t lmax = (int32_t)lmax64;

    win32_hid_control control;
    memset(&control, 0, sizeof(control));
    control.usage_page = cap->UsagePage;
    control.usage = usage;
    control.native_type = WIN32_NATIVE_HID;
    control.native_code =
        ((uint32_t)cap->UsagePage << 16) | (usage & 0xFFFFu);
    control.report_id = cap->ReportID;
    control.link_collection = cap->LinkCollection;
    control.logical_min = lmin;
    control.logical_max = lmax;
    control.bit_size = cap->BitSize;
    control.has_null = cap->HasNull ? 1 : 0;
    control.group_index = -1;

    if (cap->UsagePage == WIN32_HID_PAGE_GENERIC &&
        usage == WIN32_GD_HAT_SWITCH) {
        control.kind = TACT_CONTROL_KIND_HAT;
        control.target_min = 0;
        control.target_max = 8;
    } else if (cap->UsagePage == WIN32_HID_PAGE_GENERIC &&
               win32_hid_is_generic_axis(usage)) {
        control.kind = cap->IsAbsolute
            ? TACT_CONTROL_KIND_ABSOLUTE_AXIS
            : TACT_CONTROL_KIND_RELATIVE_AXIS;
        control.role = win32_hid_axis_role(
            class_flags, cap->UsagePage, usage);
        if (cap->IsAbsolute) {
            const int bipolar = lmin < 0 && lmax > 0;
            control.flags =
                bipolar ? (uint32_t)TACT_CONTROL_FLAG_BIPOLAR : 0u;
            control.target_min =
                bipolar ? -TACT_AXIS_FULL_SCALE : 0;
            control.target_max = TACT_AXIS_FULL_SCALE;
        }
    } else if (cap->UsagePage == WIN32_HID_PAGE_DIGITIZER &&
               win32_hid_is_digitizer_axis(usage)) {
        control.kind = cap->IsAbsolute
            ? TACT_CONTROL_KIND_ABSOLUTE_AXIS
            : TACT_CONTROL_KIND_RELATIVE_AXIS;
        if (cap->IsAbsolute) {
            const int bipolar = lmin < 0 && lmax > 0;
            control.flags =
                bipolar ? (uint32_t)TACT_CONTROL_FLAG_BIPOLAR : 0u;
            control.target_min =
                bipolar ? -TACT_AXIS_FULL_SCALE : 0;
            control.target_max = TACT_AXIS_FULL_SCALE;
        }
    } else if (cap->UsagePage == WIN32_HID_PAGE_DIGITIZER &&
               win32_hid_is_digitizer_button(usage)) {
        control.kind = TACT_CONTROL_KIND_BUTTON;
        control.target_min = 0;
        control.target_max = 1;
    } else if (cap->UsagePage == WIN32_HID_PAGE_KEYBOARD ||
               cap->UsagePage == WIN32_HID_PAGE_BUTTON) {
        control.kind = TACT_CONTROL_KIND_BUTTON;
        control.role = win32_hid_button_role(
            class_flags, cap->UsagePage, usage);
        control.target_min = 0;
        control.target_max = 1;
    } else if (cap->UsagePage == WIN32_HID_PAGE_CONSUMER) {
        control.role = win32_hid_consumer_usage_to_role(usage);
        if (!cap->IsAbsolute) {
            control.kind = TACT_CONTROL_KIND_RELATIVE_AXIS;
        } else if (lmax - lmin == 1 || cap->BitSize <= 1) {
            control.kind = TACT_CONTROL_KIND_BUTTON;
            control.target_min = 0;
            control.target_max = 1;
        } else {
            const int bipolar = lmin < 0 && lmax > 0;
            control.kind = TACT_CONTROL_KIND_ABSOLUTE_AXIS;
            control.flags =
                bipolar ? (uint32_t)TACT_CONTROL_FLAG_BIPOLAR : 0u;
            control.target_min =
                bipolar ? -TACT_AXIS_FULL_SCALE : 0;
            control.target_max = TACT_AXIS_FULL_SCALE;
        }
    } else if (!cap->IsAbsolute) {
        control.kind = TACT_CONTROL_KIND_RELATIVE_AXIS;
    } else if (lmax - lmin == 1 || cap->BitSize <= 1) {
        control.kind = TACT_CONTROL_KIND_BUTTON;
        control.target_min = 0;
        control.target_max = 1;
    } else {
        const int bipolar = lmin < 0 && lmax > 0;
        control.kind = TACT_CONTROL_KIND_ABSOLUTE_AXIS;
        control.flags =
            bipolar ? (uint32_t)TACT_CONTROL_FLAG_BIPOLAR : 0u;
        control.target_min =
            bipolar ? -TACT_AXIS_FULL_SCALE : 0;
        control.target_max = TACT_AXIS_FULL_SCALE;
    }

    if (control.kind == TACT_CONTROL_KIND_RELATIVE_AXIS) {
        control.target_min = 0;
        control.target_max = 0;
    }

    for (size_t j = 0; j < dev->control_count; ++j) {
        const win32_hid_control *existing = &dev->controls[j];
        if (existing->report_id == control.report_id &&
            existing->link_collection == control.link_collection &&
            existing->usage_page == control.usage_page &&
            existing->usage == control.usage) {
            return 0;
        }
    }
    if (dev->control_count == dev->control_capacity) {
        size_t next = dev->control_capacity
            ? dev->control_capacity * 2u : 16u;
        if (next > WIN32_MAX_HID_CONTROLS) next = WIN32_MAX_HID_CONTROLS;
        win32_hid_control *grown = (win32_hid_control *)realloc(
            dev->controls, next * sizeof(*grown));
        if (!grown) return -1;
        dev->controls = grown;
        dev->control_capacity = next;
    }
    control.id = (uint32_t)dev->control_count + 1u;
    dev->controls[dev->control_count++] = control;
    return 1;
}

int win32_hid_parse_value_caps(
    win32_hid_device *dev, uint32_t class_flags, const HIDP_CAPS *caps) {
    if (caps->NumberInputValueCaps == 0) return 0;
    if (caps->NumberInputValueCaps > WIN32_MAX_HID_CAPS) return -1;
    const USHORT cap_count = caps->NumberInputValueCaps;
    HIDP_VALUE_CAPS *value_caps =
        (HIDP_VALUE_CAPS *)calloc(cap_count, sizeof(*value_caps));
    if (!value_caps) return -1;
    USHORT length = cap_count;
    NTSTATUS status =
        HidP_GetValueCaps(HidP_Input, value_caps, &length, dev->preparsed);
    if (status != HIDP_STATUS_SUCCESS) {
        free(value_caps);
        return -1;
    }
    int result = 0;
    for (USHORT i = 0; i < length && result == 0; ++i) {
        const HIDP_VALUE_CAPS *cap = &value_caps[i];
        if (cap->ReportID != 0) dev->has_report_ids = 1;
        USAGE first = 0, last = 0;
        if (cap->IsRange) {
            first = cap->Range.UsageMin;
            last = cap->Range.UsageMax;
            if (last < first) continue;
        } else {
            first = cap->NotRange.Usage;
            last = first;
        }
        for (uint32_t usage = first; usage <= last; ++usage) {
            if (usage != 0) {
                win32_hid_note_contact_cap(
                    dev, class_flags, cap->UsagePage, usage,
                    cap->LinkCollection, cap->ReportID);
                const int added = win32_hid_add_value_control(
                    dev, class_flags, cap, usage);
                if (added < 0) {
                    result = -1;
                    break;
                }
            }
        }
    }
    free(value_caps);
    return result;
}

int win32_hid_add_output(
    win32_hid_device *dev, tact_output_kind kind,
    uint32_t native_type, uint8_t report_id, uint16_t link_collection,
    uint32_t usage_page, uint32_t usage, uint32_t report_size,
    int32_t min_value, int32_t max_value, const char *name) {
    for (size_t i = 0; i < dev->output_count; ++i) {
        const win32_output_map *existing = &dev->outputs[i];
        if (existing->native_type == native_type &&
            existing->report_id == report_id &&
            existing->link_collection == link_collection &&
            existing->usage_page == usage_page &&
            existing->usage == usage) {
            return 0;
        }
    }
    if (dev->output_count >= 256u) return -1;
    if (dev->output_count == dev->output_capacity) {
        size_t next = dev->output_capacity ? dev->output_capacity * 2u : 8u;
        if (next > 256u) next = 256u;
        win32_output_map *grown = (win32_output_map *)realloc(
            dev->outputs, next * sizeof(*grown));
        if (!grown) return -1;
        dev->outputs = grown;
        dev->output_capacity = next;
    }
    win32_output_map *output = &dev->outputs[dev->output_count];
    memset(output, 0, sizeof(*output));
    output->id = (uint32_t)dev->output_count + 1u;
    output->kind = kind;
    output->native_type = native_type;
    output->native_code = (usage_page << 16) | (usage & 0xFFFFu);
    output->report_id = report_id;
    output->link_collection = link_collection;
    output->usage_page = usage_page;
    output->usage = usage;
    output->report_size = report_size;
    output->min_value = min_value;
    output->max_value = max_value;
    snprintf(output->name, sizeof(output->name), "%s", name);
    dev->output_count++;
    return 0;
}

int win32_hid_parse_led_caps(
    win32_hid_device *dev, HIDP_REPORT_TYPE report_type,
    uint32_t native_type, uint16_t cap_count, uint32_t report_size) {
    if (cap_count == 0) return 0;
    if (cap_count > WIN32_MAX_HID_CAPS) return -1;
    HIDP_VALUE_CAPS *value_caps =
        (HIDP_VALUE_CAPS *)calloc(cap_count, sizeof(*value_caps));
    if (!value_caps) return -1;
    USHORT length = cap_count;
    const NTSTATUS status = HidP_GetValueCaps(
        report_type, value_caps, &length, dev->preparsed);
    if (status != HIDP_STATUS_SUCCESS) {
        free(value_caps);
        return -1;
    }
    int result = 0;
    for (USHORT i = 0; i < length && result == 0; ++i) {
        const HIDP_VALUE_CAPS *cap = &value_caps[i];
        if (cap->UsagePage != 0x08u) continue; /* LED page */
        USAGE first = 0, last = 0;
        if (cap->IsRange) {
            first = cap->Range.UsageMin;
            last = cap->Range.UsageMax;
            if (last < first) continue;
        } else {
            first = cap->NotRange.Usage;
            last = first;
        }
        for (uint32_t usage = first; usage <= last; ++usage) {
            if (usage == 0) continue;
            char name[64];
            snprintf(name, sizeof(name), "HID LED 0x%02X",
                     (unsigned)usage);
            result = win32_hid_add_output(
                dev, TACT_OUTPUT_KIND_LED, native_type,
                cap->ReportID, cap->LinkCollection,
                cap->UsagePage, usage, report_size, 0, 1, name);
            if (result != 0) break;
        }
    }
    free(value_caps);
    return result;
}

int win32_hid_parse_output_caps(
    win32_hid_device *dev, const HIDP_CAPS *caps) {
    int result = win32_hid_parse_led_caps(
        dev, HidP_Output, WIN32_NATIVE_HID_OUTPUT_LED,
        caps->NumberOutputValueCaps, caps->OutputReportByteLength);
    if (result != 0) return -1;
    result = win32_hid_parse_led_caps(
        dev, HidP_Feature, WIN32_NATIVE_HID_FEATURE_LED,
        caps->NumberFeatureValueCaps, caps->FeatureReportByteLength);
    if (result != 0) return -1;
    if (caps->OutputReportByteLength > 0) {
        result = win32_hid_add_output(
            dev, TACT_OUTPUT_KIND_OUTPUT_REPORT,
            WIN32_NATIVE_HID_OUTPUT_REPORT, 0, 0, 0, 0,
            caps->OutputReportByteLength, 0, 0, "HID Output Report");
        if (result != 0) return -1;
    }
    if (caps->FeatureReportByteLength > 0) {
        result = win32_hid_add_output(
            dev, TACT_OUTPUT_KIND_FEATURE_REPORT,
            WIN32_NATIVE_HID_FEATURE_REPORT, 0, 0, 0, 0,
            caps->FeatureReportByteLength, 0, 0, "HID Feature Report");
        if (result != 0) return -1;
    }
    return 0;
}

/* ------------------------------------------------------------------------- */
/* HID device lifetime and descriptor registration.                          */

wchar_t *win32_wcsdup(const wchar_t *text) {
    if (!text) return NULL;
    const size_t length = wcslen(text);
    if (length > (SIZE_MAX / sizeof(wchar_t)) - 1u) return NULL;
    wchar_t *copy = (wchar_t *)malloc((length + 1u) * sizeof(wchar_t));
    if (!copy) return NULL;
    memcpy(copy, text, (length + 1u) * sizeof(wchar_t));
    return copy;
}

int win32_utf16_to_utf8(
    const wchar_t *source, char *destination, size_t destination_capacity) {
    if (!source || !destination || destination_capacity == 0) return 0;
    const int written = WideCharToMultiByte(
        CP_UTF8, 0, source, -1, destination,
        (int)(destination_capacity > INT_MAX ? INT_MAX : destination_capacity),
        NULL, NULL);
    if (written <= 0) {
        destination[0] = '\0';
        return 0;
    }
    destination[destination_capacity - 1u] = '\0';
    return 1;
}

void win32_hid_free_device(
    const tact_host *host, win32_hid_device *dev, int unregister_device) {
    if (!dev) return;
    if (unregister_device && dev->token && host) {
        tactus_backend_unregister_device(host, dev->token);
    }
    dev->token = NULL;
    if (dev->file && dev->file != INVALID_HANDLE_VALUE) CloseHandle(dev->file);
    if (dev->raw_handle) dev->raw_handle = NULL;
    free(dev->path);
    if (dev->preparsed) HidD_FreePreparsedData(dev->preparsed);
    free(dev->controls);
    free(dev->groups);
    free(dev->outputs);
    free(dev->contacts);
    free(dev->usage_scratch);
    free(dev->frame_entries);
    memset(dev, 0, sizeof(*dev));
}

const char *win32_hid_kind_name(tact_control_kind kind) {
    switch (kind) {
        case TACT_CONTROL_KIND_BUTTON: return "HID Button";
        case TACT_CONTROL_KIND_SWITCH: return "HID Switch";
        case TACT_CONTROL_KIND_HAT: return "HID Hat";
        case TACT_CONTROL_KIND_RELATIVE_AXIS: return "HID Relative Axis";
        case TACT_CONTROL_KIND_ABSOLUTE_AXIS: return "HID Absolute Axis";
        default: return "HID Control";
    }
}

int win32_hid_register(
    const tact_host *host, win32_hid_device *dev, uint32_t class_flags,
    uint32_t vendor_id, uint32_t product_id, const char *name) {
    if (dev->control_count == 0) return -1;
    tactus_control_desc *descs = (tactus_control_desc *)calloc(
        dev->control_count, sizeof(*descs));
    if (!descs) return -1;
    for (size_t i = 0; i < dev->control_count; ++i) {
        win32_hid_control *control = &dev->controls[i];
        snprintf(control->name, sizeof(control->name),
                 "%s 0x%04X:%04X", win32_hid_kind_name(control->kind),
                 (unsigned)control->usage_page, (unsigned)control->usage);
        int32_t min_value = 0;
        int32_t max_value = 0;
        const char *unit = NULL;
        switch (control->kind) {
            case TACT_CONTROL_KIND_BUTTON:
            case TACT_CONTROL_KIND_SWITCH:
                min_value = 0;
                max_value = 1;
                break;
            case TACT_CONTROL_KIND_HAT:
                min_value = 0;
                max_value = 8;
                break;
            case TACT_CONTROL_KIND_RELATIVE_AXIS:
                min_value = INT32_MIN;
                max_value = INT32_MAX;
                unit = "count";
                break;
            case TACT_CONTROL_KIND_ABSOLUTE_AXIS:
                min_value = control->target_min;
                max_value = control->target_max;
                unit = "normalized";
                break;
            default:
                break;
        }
        descs[i] = (tactus_control_desc){
            .kind = control->kind,
            .flags = control->flags,
            .role = control->role,
            .usage_page = control->usage_page,
            .usage = control->usage,
            .native_type = control->native_type,
            .native_code = control->native_code,
            .min_value = min_value,
            .max_value = max_value,
            .neutral_value = 0,
            .initial_value = 0,
            .initial_valid = 0,
            .name = control->name,
            .unit = unit,
        };
    }
    tactus_output_desc *out_descs = NULL;
    if (dev->output_count > 0) {
        out_descs = (tactus_output_desc *)calloc(
            dev->output_count, sizeof(*out_descs));
        if (!out_descs) {
            free(descs);
            return -1;
        }
        for (size_t i = 0; i < dev->output_count; ++i) {
            const win32_output_map *output = &dev->outputs[i];
            out_descs[i] = (tactus_output_desc){
                .kind = output->kind,
                .flags = 0,
                .usage_page = output->usage_page,
                .usage = output->usage,
                .native_type = output->native_type,
                .native_code = output->native_code,
                .min_value = output->min_value,
                .max_value = output->max_value,
                .report_size = output->report_size,
                .name = output->name,
            };
        }
    }
    uint32_t max_contacts = 0;
    if ((class_flags & TACT_DEVICE_CLASS_TABLET) != 0 &&
        dev->contact_count > 0) {
        max_contacts = (uint32_t)dev->contact_count;
        if (max_contacts > 64u) max_contacts = 64u;
    }
    const tactus_device_desc device = {
        .class_flags = class_flags,
        .vendor_id = vendor_id,
        .product_id = product_id,
        .bus = 0,
        .name = name,
        .controls = descs,
        .control_count = (uint32_t)dev->control_count,
        .max_contacts = max_contacts,
        .outputs = out_descs,
        .output_count = (uint32_t)dev->output_count,
    };
    dev->token = tactus_backend_register_device(host, &device);
    free(descs);
    free(out_descs);
    return dev->token ? 0 : -1;
}

int win32_hid_open(
    const tact_host *host, HANDLE raw_handle, const wchar_t *path,
    win32_hid_device *dev) {
    memset(dev, 0, sizeof(*dev));
    dev->raw_handle = raw_handle;
    dev->path = win32_wcsdup(path);
    if (!dev->path) return -1;

    HANDLE file = CreateFileW(
        path, GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
        OPEN_EXISTING, 0, NULL);
    int file_writable = 1;
    if (file == INVALID_HANDLE_VALUE) {
        file_writable = 0;
        file = CreateFileW(
            path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
            OPEN_EXISTING, 0, NULL);
    }
    if (file == INVALID_HANDLE_VALUE) {
        win32_hid_free_device(host, dev, 0);
        return -1;
    }
    dev->file_writable = file_writable;

    PHIDP_PREPARSED_DATA preparsed = NULL;
    if (!HidD_GetPreparsedData(file, &preparsed) || !preparsed) {
        CloseHandle(file);
        win32_hid_free_device(host, dev, 0);
        return -1;
    }
    dev->preparsed = preparsed;

    HIDP_CAPS caps;
    memset(&caps, 0, sizeof(caps));
    if (HidP_GetCaps(preparsed, &caps) != HIDP_STATUS_SUCCESS) {
        CloseHandle(file);
        win32_hid_free_device(host, dev, 0);
        return -1;
    }
    const uint32_t class_flags =
        win32_hid_top_level_class(caps.UsagePage, caps.Usage);
    if (class_flags == 0) {
        CloseHandle(file);
        win32_hid_free_device(host, dev, 0);
        return -1;
    }

    uint32_t vendor_id = 0;
    uint32_t product_id = 0;
    HIDD_ATTRIBUTES attributes;
    memset(&attributes, 0, sizeof(attributes));
    attributes.Size = sizeof(attributes);
    if (HidD_GetAttributes(file, &attributes)) {
        vendor_id = attributes.VendorID;
        product_id = attributes.ProductID;
    }

    char name[160];
    name[0] = '\0';
    wchar_t product[128];
    memset(product, 0, sizeof(product));
    if (HidD_GetProductString(file, product, sizeof(product)) &&
        product[0] != L'\0') {
        (void)win32_utf16_to_utf8(product, name, sizeof(name));
    }
    if (name[0] == '\0') {
        snprintf(name, sizeof(name), "%s",
                 win32_hid_class_label(class_flags));
    }

    int parsed = win32_hid_parse_button_caps(dev, class_flags, &caps);
    if (parsed == 0) {
        parsed = win32_hid_parse_value_caps(dev, class_flags, &caps);
    }
    if (parsed != 0 || dev->control_count == 0) {
        win32_hid_free_device(host, dev, 0);
        return -1;
    }
    if (caps.UsagePage == WIN32_HID_PAGE_DIGITIZER) {
        dev->digitizer_usage = caps.Usage;
    }
    if (dev->file_writable &&
        win32_hid_parse_output_caps(dev, &caps) != 0) {
        dev->output_count = 0;
    }
    if (dev->group_count > 0) {
        dev->usage_capacity = WIN32_MAX_USAGES;
        dev->usage_scratch =
            (USAGE *)calloc(dev->usage_capacity, sizeof(*dev->usage_scratch));
        if (!dev->usage_scratch) {
            win32_hid_free_device(host, dev, 0);
            return -1;
        }
    }
    dev->file = file;

    const int registered = win32_hid_register(
        host, dev, class_flags, vendor_id, product_id, name);
    if (registered != 0) {
        win32_hid_free_device(host, dev, 0);
        return -1;
    }
    return 0;
}

/* ------------------------------------------------------------------------- */
/* HID report decoding. Raw Input cannot query state, so values are decoded  */
/* from every report and only changes are emitted for stateful controls.      */

int win32_hid_control_value(
    const win32_hid_control *control, ULONG raw, int32_t *out) {
    if (!control) return 0;
    return tactus_hid_decode_value(
        control->kind, control->logical_min, control->logical_max,
        control->target_min, control->target_max, control->bit_size,
        (uint32_t)raw, out);
}

int win32_hid_frame_add(
    win32_hid_device *dev, uint32_t control_id, int32_t value) {
    if (dev->frame_count == dev->frame_capacity) {
        const size_t next = dev->frame_capacity
            ? dev->frame_capacity * 2u : 16u;
        tactus_frame_entry *grown = (tactus_frame_entry *)realloc(
            dev->frame_entries, next * sizeof(*grown));
        if (!grown) return 0;
        dev->frame_entries = grown;
        dev->frame_capacity = next;
    }
    dev->frame_entries[dev->frame_count++] = (tactus_frame_entry){
        .control_id = control_id,
        .value = value,
        .flags = 0,
    };
    return 1;
}

void win32_hid_record_stateful(
    win32_hid_device *dev, win32_hid_control *control, int32_t value) {
    /* win32_flush clears has_last. Suppress neutral absent controls on the
     * first report after a flush instead of emitting a zero event for every
     * button/axis that was not present in that report. Non-neutral values are
     * still emitted immediately, and later changes to zero remain visible. */
    if (!control->has_last && value == 0) {
        control->has_last = 1;
        control->last_value = 0;
        return;
    }
    if (control->has_last && control->last_value == value) return;
    if (!win32_hid_frame_add(dev, control->id, value)) return;
    control->has_last = 1;
    control->last_value = value;
}

int win32_hid_query_usage_raw(
    win32_hid_device *dev, uint32_t page, uint32_t usage,
    uint16_t link_collection, int report_id,
    const BYTE *report_data, UINT report_size, ULONG *out_raw) {
    const win32_hid_control *control = NULL;
    for (size_t i = 0; i < dev->control_count; ++i) {
        const win32_hid_control *candidate = &dev->controls[i];
        if ((int)candidate->report_id == report_id &&
            candidate->link_collection == link_collection &&
            candidate->usage_page == page &&
            candidate->usage == usage) {
            control = candidate;
            break;
        }
    }
    if (!control) return 0;
    ULONG raw = 0;
    const NTSTATUS status = HidP_GetUsageValue(
        HidP_Input, page, link_collection, usage, &raw,
        dev->preparsed, (PCHAR)report_data, (ULONG)report_size);
    if (status == HIDP_STATUS_NULL) return 0;
    if (status != HIDP_STATUS_SUCCESS) return 0;
    if (out_raw) *out_raw = raw;
    return 1;
}

int win32_hid_query_contact_value(
    win32_hid_device *dev, uint32_t page, uint32_t usage,
    uint16_t link_collection, int report_id,
    const BYTE *report_data, UINT report_size, int32_t *out_value) {
    const win32_hid_control *control = NULL;
    ULONG raw = 0;
    for (size_t i = 0; i < dev->control_count; ++i) {
        const win32_hid_control *candidate = &dev->controls[i];
        if ((int)candidate->report_id == report_id &&
            candidate->link_collection == link_collection &&
            candidate->usage_page == page &&
            candidate->usage == usage) {
            control = candidate;
            break;
        }
    }
    if (!control) return 0;
    const NTSTATUS status = HidP_GetUsageValue(
        HidP_Input, page, link_collection, usage, &raw,
        dev->preparsed, (PCHAR)report_data, (ULONG)report_size);
    if (status == HIDP_STATUS_NULL) return 0;
    if (status != HIDP_STATUS_SUCCESS) return 0;
    int32_t value = 0;
    if (!win32_hid_control_value(control, raw, &value)) return 0;
    if (out_value) *out_value = value;
    return 1;
}

int win32_hid_query_contact_flag(
    win32_hid_device *dev, uint32_t usage, uint16_t link_collection,
    int report_id, const BYTE *report_data, UINT report_size, int *out_present) {
    *out_present = 0;
    USAGE usages[8];
    ULONG usage_length = 8;
    NTSTATUS status = HidP_GetUsages(
        HidP_Input, WIN32_HID_PAGE_DIGITIZER, link_collection,
        usages, &usage_length, dev->preparsed,
        (PCHAR)report_data, (ULONG)report_size);
    if (status == HIDP_STATUS_SUCCESS) {
        for (ULONG i = 0; i < usage_length; ++i) {
            if ((uint32_t)usages[i] == usage) {
                *out_present = 1;
                return 1;
            }
        }
        return 1;
    }
    int32_t value = 0;
    if (win32_hid_query_contact_value(
            dev, WIN32_HID_PAGE_DIGITIZER, usage, link_collection,
            report_id, report_data, report_size, &value)) {
        *out_present = value != 0;
        return 1;
    }
    return 0;
}

void win32_hid_submit_contact(
    const tact_host *host, win32_hid_device *dev, uint64_t timestamp,
    uint32_t contact_id, tact_contact_phase phase,
    tact_contact_tool tool, int32_t x, int32_t y,
    int32_t pressure, int32_t tilt_x, int32_t tilt_y) {
    const tact_contact_event contact = {
        .contact_id = contact_id,
        .phase = phase,
        .tool = tool,
        .x = x,
        .y = y,
        .pressure = pressure,
        .tilt_x = tilt_x,
        .tilt_y = tilt_y,
    };
    (void)tactus_backend_submit_contact(
        host, dev->token, timestamp, 0, &contact);
}

void win32_hid_process_contacts(
    const tact_host *host, win32_hid_device *dev, uint8_t report_id,
    const BYTE *report_data, UINT report_size, uint64_t timestamp) {
    if (dev->contact_count == 0) return;
    const tact_contact_tool tool =
        dev->digitizer_usage == WIN32_DIGITIZER_PEN
            ? TACT_CONTACT_TOOL_PEN : TACT_CONTACT_TOOL_FINGER;
    for (size_t i = 0; i < dev->contact_count; ++i) {
        win32_contact_slot *slot = &dev->contacts[i];
        if (slot->report_id != report_id) continue;
        int tip = 0;
        int in_range = 0;
        const int have_tip = win32_hid_query_contact_flag(
            dev, WIN32_DIGITIZER_TIP_SWITCH, slot->link_collection,
            report_id, report_data, report_size, &tip);
        (void)win32_hid_query_contact_flag(
            dev, WIN32_DIGITIZER_IN_RANGE, slot->link_collection,
            report_id, report_data, report_size, &in_range);
        if (!have_tip) {
            /* Some collections only expose In Range; treat it as contact
             * presence when Tip Switch is absent. */
            tip = in_range;
        }
        int32_t x = slot->x, y = slot->y;
        int32_t pressure = slot->pressure;
        if (win32_hid_query_contact_value(
                dev, WIN32_HID_PAGE_GENERIC, WIN32_GD_X,
                slot->link_collection, report_id, report_data,
                report_size, &x)) {
            slot->x = x;
        } else {
            x = slot->x;
        }
        if (win32_hid_query_contact_value(
                dev, WIN32_HID_PAGE_GENERIC, WIN32_GD_Y,
                slot->link_collection, report_id, report_data,
                report_size, &y)) {
            slot->y = y;
        } else {
            y = slot->y;
        }
        if (win32_hid_query_contact_value(
                dev, WIN32_HID_PAGE_DIGITIZER, WIN32_DIGITIZER_PRESSURE,
                slot->link_collection, report_id, report_data,
                report_size, &pressure)) {
            slot->pressure = pressure;
        } else {
            pressure = slot->pressure;
        }
        int32_t tilt = 0;
        if (win32_hid_query_contact_value(
                dev, WIN32_HID_PAGE_DIGITIZER, WIN32_DIGITIZER_TILT_X,
                slot->link_collection, report_id, report_data,
                report_size, &tilt)) {
            const win32_hid_control *control = NULL;
            for (size_t c = 0; c < dev->control_count; ++c) {
                if (dev->controls[c].report_id == report_id &&
                    dev->controls[c].link_collection == slot->link_collection &&
                    dev->controls[c].usage_page == WIN32_HID_PAGE_DIGITIZER &&
                    dev->controls[c].usage == WIN32_DIGITIZER_TILT_X) {
                    control = &dev->controls[c];
                    break;
                }
            }
            if (control && control->logical_min >= 0 && control->target_min >= 0) {
                tilt = tilt * 2 - TACT_AXIS_FULL_SCALE;
            }
            slot->tilt_x = tilt;
        }
        tilt = 0;
        if (win32_hid_query_contact_value(
                dev, WIN32_HID_PAGE_DIGITIZER, WIN32_DIGITIZER_TILT_Y,
                slot->link_collection, report_id, report_data,
                report_size, &tilt)) {
            const win32_hid_control *control = NULL;
            for (size_t c = 0; c < dev->control_count; ++c) {
                if (dev->controls[c].report_id == report_id &&
                    dev->controls[c].link_collection == slot->link_collection &&
                    dev->controls[c].usage_page == WIN32_HID_PAGE_DIGITIZER &&
                    dev->controls[c].usage == WIN32_DIGITIZER_TILT_Y) {
                    control = &dev->controls[c];
                    break;
                }
            }
            if (control && control->logical_min >= 0 && control->target_min >= 0) {
                tilt = tilt * 2 - TACT_AXIS_FULL_SCALE;
            }
            slot->tilt_y = tilt;
        }
        int have_id = 0;
        uint32_t native_id = 0;
        ULONG raw_id = 0;
        if (win32_hid_query_usage_raw(
                dev, WIN32_HID_PAGE_DIGITIZER, WIN32_DIGITIZER_CONTACT_ID,
                slot->link_collection, report_id, report_data,
                report_size, &raw_id)) {
            have_id = 1;
            native_id = (uint32_t)raw_id;
        } else {
            int32_t decoded_id = 0;
            if (win32_hid_query_contact_value(
                    dev, WIN32_HID_PAGE_DIGITIZER, WIN32_DIGITIZER_CONTACT_ID,
                    slot->link_collection, report_id, report_data,
                    report_size, &decoded_id)) {
                have_id = 1;
                native_id = (uint32_t)decoded_id;
            }
        }
        const uint32_t next_id = have_id ? native_id + 1u
                                         : (uint32_t)(i + 1u);
        if (slot->active && next_id != slot->contact_id) {
            win32_hid_submit_contact(
                host, dev, timestamp, slot->contact_id,
                TACT_CONTACT_PHASE_CANCEL, tool,
                slot->x, slot->y, slot->pressure,
                slot->tilt_x, slot->tilt_y);
            slot->active = 0;
        }
        if (!slot->active) slot->contact_id = next_id;
        if (tip) {
            if (!slot->active) {
                slot->active = 1;
                win32_hid_submit_contact(
                    host, dev, timestamp, slot->contact_id,
                    TACT_CONTACT_PHASE_BEGIN, tool, x, y,
                    pressure, slot->tilt_x, slot->tilt_y);
            } else {
                win32_hid_submit_contact(
                    host, dev, timestamp, slot->contact_id,
                    TACT_CONTACT_PHASE_UPDATE, tool, x, y,
                    pressure, slot->tilt_x, slot->tilt_y);
            }
        } else if (slot->active) {
            slot->active = 0;
            win32_hid_submit_contact(
                host, dev, timestamp, slot->contact_id,
                TACT_CONTACT_PHASE_END, tool, slot->x, slot->y,
                slot->pressure, slot->tilt_x, slot->tilt_y);
        }
    }
}

void win32_hid_process_report(
    const tact_host *host, win32_state *st, win32_hid_device *dev,
    const BYTE *report_data, UINT report_size, uint64_t timestamp) {
    (void)st;
    if (!host || !dev || !dev->preparsed || !dev->token || !report_data ||
        report_size == 0) {
        return;
    }
    uint8_t report_id = 0;
    if (dev->has_report_ids) {
        report_id = report_data[0];
    }
    dev->frame_count = 0;

    /* Button arrays: one HidP_GetUsages call per (page, link, report ID). */
    for (size_t g = 0; g < dev->group_count; ++g) {
        const win32_button_group *group = &dev->groups[g];
        if (group->report_id != report_id) continue;
        if (!dev->usage_scratch || dev->usage_capacity == 0) continue;
        ULONG usage_length = (ULONG)dev->usage_capacity;
        const NTSTATUS status = HidP_GetUsages(
            HidP_Input, group->usage_page, group->link_collection,
            dev->usage_scratch, &usage_length, dev->preparsed,
            (PCHAR)report_data, (ULONG)report_size);
        if (status != HIDP_STATUS_SUCCESS) continue;
        for (size_t i = 0; i < dev->control_count; ++i) {
            win32_hid_control *control = &dev->controls[i];
            if (control->kind != TACT_CONTROL_KIND_BUTTON ||
                control->group_index != (int)g) {
                continue;
            }
            int present = 0;
            for (ULONG u = 0; u < usage_length; ++u) {
                if ((uint32_t)dev->usage_scratch[u] == control->usage) {
                    present = 1;
                    break;
                }
            }
            win32_hid_record_stateful(dev, control, present ? 1 : 0);
        }
    }

    /* Value controls (axes, hats, binary value caps, consumer controls). */
    for (size_t i = 0; i < dev->control_count; ++i) {
        win32_hid_control *control = &dev->controls[i];
        if (control->kind == TACT_CONTROL_KIND_BUTTON &&
            control->group_index >= 0) {
            continue;
        }
        if (control->report_id != report_id) continue;
        ULONG raw = 0;
        const NTSTATUS status = HidP_GetUsageValue(
            HidP_Input, control->usage_page, control->link_collection,
            control->usage, &raw, dev->preparsed, (PCHAR)report_data,
            (ULONG)report_size);
        if (status == HIDP_STATUS_NULL) {
            if (control->kind == TACT_CONTROL_KIND_RELATIVE_AXIS) continue;
            win32_hid_record_stateful(dev, control, 0);
            continue;
        }
        if (status != HIDP_STATUS_SUCCESS) continue;
        int32_t value = 0;
        if (!win32_hid_control_value(control, raw, &value)) continue;
        if (control->kind == TACT_CONTROL_KIND_RELATIVE_AXIS) {
            if (value != 0) {
                (void)win32_hid_frame_add(dev, control->id, value);
            }
        } else {
            win32_hid_record_stateful(dev, control, value);
        }
    }

    win32_hid_process_contacts(
        host, dev, report_id, report_data, report_size, timestamp);
    if (dev->frame_count > 0) {
        (void)tactus_backend_submit_frame(
            host, dev->token, timestamp, 0, dev->frame_entries,
            dev->frame_count);
        dev->frame_count = 0;
    }
}

void win32_hid_handle_raw(
    const tact_host *host, win32_state *st, win32_hid_device *dev,
    const RAWHID *hid) {
    if (!dev || !hid || hid->dwSizeHid == 0 || hid->dwCount == 0) return;
    uint64_t timestamp = tactus_backend_now_ns(host);
    for (DWORD i = 0; i < hid->dwCount; ++i) {
        const BYTE *report_data = hid->bRawData +
            (size_t)i * (size_t)hid->dwSizeHid;
        win32_hid_process_report(
            host, st, dev, report_data, (UINT)hid->dwSizeHid, timestamp);
        timestamp = tactus_backend_now_ns(host);
    }
}

/* ------------------------------------------------------------------------- */
/* HID enumeration and hotplug reconciliation.                               */

int win32_hid_reserve(win32_state *st, size_t needed) {
    if (needed <= st->hid_capacity) return 0;
    size_t next = st->hid_capacity ? st->hid_capacity * 2u : 8u;
    while (next < needed) {
        if (next > SIZE_MAX / 2u) return -1;
        next *= 2u;
    }
    if (next > SIZE_MAX / sizeof(win32_hid_device)) return -1;
    win32_hid_device *grown = (win32_hid_device *)realloc(
        st->hid_devices, next * sizeof(*grown));
    if (!grown) return -1;
    st->hid_devices = grown;
    st->hid_capacity = next;
    return 0;
}

wchar_t *win32_raw_device_path(HANDLE handle) {
    UINT length = 0;
    const UINT first = GetRawInputDeviceInfoW(
        handle, RIDI_DEVICENAME, NULL, &length);
    if (first == (UINT)-1 || length == 0) return NULL;
    if ((size_t)length >= SIZE_MAX / sizeof(wchar_t)) return NULL;
    wchar_t *path =
        (wchar_t *)calloc((size_t)length + 1u, sizeof(wchar_t));
    if (!path) return NULL;
    UINT capacity = length;
    const UINT got = GetRawInputDeviceInfoW(
        handle, RIDI_DEVICENAME, path, &capacity);
    if (got == (UINT)-1 || path[0] == L'\0') {
        free(path);
        return NULL;
    }
    path[length] = L'\0';
    return path;
}

win32_hid_device *win32_find_hid_by_handle(
    win32_state *st, HANDLE raw_handle) {
    if (!st || !raw_handle) return NULL;
    for (size_t i = 0; i < st->hid_count; ++i) {
        if (st->hid_devices[i].raw_handle == raw_handle) {
            return &st->hid_devices[i];
        }
    }
    /* Handles may be reissued after a device change; reconcile by path. */
    wchar_t *path = win32_raw_device_path(raw_handle);
    if (!path) return NULL;
    win32_hid_device *found = NULL;
    for (size_t i = 0; i < st->hid_count; ++i) {
        if (st->hid_devices[i].path &&
            wcscmp(st->hid_devices[i].path, path) == 0) {
            st->hid_devices[i].raw_handle = raw_handle;
            found = &st->hid_devices[i];
            break;
        }
    }
    free(path);
    return found;
}

void win32_hid_rescan(const tact_host *host, win32_state *st) {
    if (!host || !st) return;
    UINT count = 0;
    const UINT queried = GetRawInputDeviceList(
        NULL, &count, (UINT)sizeof(RAWINPUTDEVICELIST));
    if (queried == (UINT)-1 || count == 0) {
        if (count == 0) {
            for (size_t i = 0; i < st->hid_count; ++i) {
                win32_hid_free_device(host, &st->hid_devices[i], 1);
            }
            st->hid_count = 0;
        }
        return;
    }
    if ((size_t)count > SIZE_MAX / sizeof(RAWINPUTDEVICELIST)) return;
    RAWINPUTDEVICELIST *list = (RAWINPUTDEVICELIST *)calloc(
        count, sizeof(*list));
    if (!list) return;
    UINT got = count;
    if (GetRawInputDeviceList(list, &got, (UINT)sizeof(*list)) == (UINT)-1) {
        free(list);
        return;
    }
    for (size_t i = 0; i < st->hid_count; ++i) {
        st->hid_devices[i].seen = 0;
    }

    for (UINT i = 0; i < got; ++i) {
        if (list[i].dwType != RIM_TYPEHID) continue;
        wchar_t *path = win32_raw_device_path(list[i].hDevice);
        if (!path) continue;
        win32_hid_device *existing = NULL;
        for (size_t j = 0; j < st->hid_count; ++j) {
            if (st->hid_devices[j].path &&
                wcscmp(st->hid_devices[j].path, path) == 0) {
                existing = &st->hid_devices[j];
                break;
            }
        }
        if (existing) {
            existing->seen = 1;
            existing->raw_handle = list[i].hDevice;
            free(path);
            continue;
        }
        if (win32_hid_reserve(st, st->hid_count + 1u) != 0) {
            free(path);
            continue;
        }
        win32_hid_device candidate;
        if (win32_hid_open(
                host, list[i].hDevice, path, &candidate) == 0) {
            candidate.seen = 1;
            st->hid_devices[st->hid_count++] = candidate;
        }
        free(path);
    }
    free(list);

    size_t kept = 0;
    for (size_t i = 0; i < st->hid_count; ++i) {
        win32_hid_device *device = &st->hid_devices[i];
        if (!device->seen) {
            win32_hid_free_device(host, device, 1);
            continue;
        }
        if (kept != i) st->hid_devices[kept] = *device;
        ++kept;
    }
    st->hid_count = kept;
}
