/* SPDX-License-Identifier: MPL-2.0 */
/* macOS backend lifecycle, run loop, and host callbacks. */
#include "tactus_macos_internal.h"


int macos_start(
    const tact_host *host, void **state, char *err, size_t err_cap) {
#if defined(TACTUS_MACOS_ACCESS_API)
    if (__builtin_available(macOS 10.15, *)) {
        IOHIDAccessType access =
            IOHIDCheckAccess(kIOHIDRequestTypeListenEvent);
        if (access == kIOHIDAccessTypeUnknown) {
            (void)IOHIDRequestAccess(kIOHIDRequestTypeListenEvent);
            access = IOHIDCheckAccess(kIOHIDRequestTypeListenEvent);
        }
        if (access != kIOHIDAccessTypeGranted) {
            snprintf(
                err, err_cap,
                "macOS: Input Monitoring permission is required for raw input");
            return -1;
        }
    }
#endif

    macos_state *st = (macos_state *)calloc(1, sizeof(*st));
    if (!st) {
        snprintf(err, err_cap, "macOS: state allocation failed");
        return -1;
    }
    st->host = host;
    macos_gc_init(st);
    atomic_init(&st->wake_pending, 0);
    mach_timebase_info_data_t timebase;
    memset(&timebase, 0, sizeof(timebase));
    if (mach_timebase_info(&timebase) == KERN_SUCCESS) {
        st->timebase_numer = (uint64_t)timebase.numer;
        st->timebase_denom = (uint64_t)timebase.denom;
    }
    tactus_backend_set_timestamp_hint(
        host, TACT_TIMESTAMP_KERNEL, macos_timestamp_resolution(st));
    st->run_loop = CFRunLoopGetCurrent();
    CFRetain(st->run_loop);

    st->manager = IOHIDManagerCreate(
        kCFAllocatorDefault, kIOHIDOptionsTypeNone);
    if (!st->manager) {
        snprintf(err, err_cap, "macOS: IOHIDManagerCreate failed");
        goto fail;
    }

    CFMutableArrayRef matches = CFArrayCreateMutable(
        kCFAllocatorDefault, 16, &kCFTypeArrayCallBacks);
    if (!matches) {
        snprintf(err, err_cap, "macOS: matching array allocation failed");
        goto fail;
    }
    static const uint32_t usages[][2] = {
        { MACOS_HID_PAGE_GENERIC_DESKTOP, MACOS_HID_USAGE_GD_POINTER },
        { MACOS_HID_PAGE_GENERIC_DESKTOP, MACOS_HID_USAGE_GD_MOUSE },
        { MACOS_HID_PAGE_GENERIC_DESKTOP, MACOS_HID_USAGE_GD_JOYSTICK },
        { MACOS_HID_PAGE_GENERIC_DESKTOP, MACOS_HID_USAGE_GD_GAMEPAD },
        { MACOS_HID_PAGE_GENERIC_DESKTOP, MACOS_HID_USAGE_GD_KEYBOARD },
        { MACOS_HID_PAGE_GENERIC_DESKTOP, MACOS_HID_USAGE_GD_KEYPAD },
        { MACOS_HID_PAGE_GENERIC_DESKTOP, MACOS_HID_USAGE_GD_MULTIAXIS },
        { MACOS_HID_PAGE_GENERIC_DESKTOP, MACOS_HID_USAGE_GD_SYSTEM_CONTROL },
        { MACOS_HID_PAGE_CONSUMER, MACOS_HID_USAGE_CONSUMER_CONTROL },
        { MACOS_HID_PAGE_DIGITIZER, MACOS_HID_USAGE_DIGITIZER },
        { MACOS_HID_PAGE_DIGITIZER, MACOS_HID_USAGE_DIGITIZER_PEN },
        { MACOS_HID_PAGE_DIGITIZER, MACOS_HID_USAGE_DIGITIZER_TOUCH_SCREEN },
        { MACOS_HID_PAGE_DIGITIZER, MACOS_HID_USAGE_DIGITIZER_TOUCH_PAD },
    };
    for (size_t i = 0; i < sizeof(usages) / sizeof(usages[0]); ++i) {
        CFDictionaryRef dict =
            macos_matching_dictionary(usages[i][0], usages[i][1]);
        if (!dict) continue;
        CFArrayAppendValue(matches, dict);
        CFRelease(dict);
    }
    IOHIDManagerSetDeviceMatchingMultiple(st->manager, matches);
    CFRelease(matches);

    CFRunLoopSourceContext source_context;
    memset(&source_context, 0, sizeof(source_context));
    source_context.info = st;
    source_context.perform = macos_wake_perform;
    st->wake_source = CFRunLoopSourceCreate(
        kCFAllocatorDefault, 0, &source_context);
    if (!st->wake_source) {
        snprintf(err, err_cap, "macOS: wake source allocation failed");
        goto fail;
    }
    CFRunLoopAddSource(
        st->run_loop, st->wake_source, kCFRunLoopDefaultMode);

    IOHIDManagerRegisterDeviceMatchingCallback(
        st->manager, macos_device_matched_callback, st);
    IOHIDManagerRegisterDeviceRemovalCallback(
        st->manager, macos_device_removal_callback, st);
    IOHIDManagerScheduleWithRunLoop(
        st->manager, st->run_loop, kCFRunLoopDefaultMode);

    const IOReturn open_result =
        IOHIDManagerOpen(st->manager, kIOHIDOptionsTypeNone);
    if (open_result != kIOReturnSuccess) {
        snprintf(
            err, err_cap,
            "macOS: IOHIDManagerOpen failed (0x%x); check Input Monitoring "
            "permission",
            (unsigned)open_result);
        goto fail;
    }

    /* Process already-connected devices before the first wait iteration. */
    (void)CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.0, false);
    macos_gc_sync(st);
    *state = st;
    return 0;

fail:
    if (st->manager) {
        IOHIDManagerRegisterDeviceMatchingCallback(st->manager, NULL, NULL);
        IOHIDManagerRegisterDeviceRemovalCallback(st->manager, NULL, NULL);
        IOHIDManagerUnscheduleFromRunLoop(
            st->manager, st->run_loop, kCFRunLoopDefaultMode);
        IOHIDManagerClose(st->manager, kIOHIDOptionsTypeNone);
        CFRelease(st->manager);
    }
    if (st->wake_source) {
        CFRunLoopRemoveSource(
            st->run_loop, st->wake_source, kCFRunLoopDefaultMode);
        CFRelease(st->wake_source);
    }
    if (st->run_loop) CFRelease(st->run_loop);
    macos_free_all_devices(st);
    free(st);
    return -1;
}

void macos_stop(void *state) {
    macos_state *st = (macos_state *)state;
    if (!st) return;
    for (size_t i = 0; i < st->device_count; ++i) {
        if (st->devices[i] && st->devices[i]->native) {
            IOHIDDeviceRegisterInputValueCallback(
                st->devices[i]->native, NULL, NULL);
        }
    }
    if (st->manager) {
        IOHIDManagerRegisterDeviceMatchingCallback(st->manager, NULL, NULL);
        IOHIDManagerRegisterDeviceRemovalCallback(st->manager, NULL, NULL);
        IOHIDManagerUnscheduleFromRunLoop(
            st->manager, st->run_loop, kCFRunLoopDefaultMode);
        IOHIDManagerClose(st->manager, kIOHIDOptionsTypeNone);
        CFRelease(st->manager);
        st->manager = NULL;
    }
    if (st->wake_source) {
        CFRunLoopRemoveSource(
            st->run_loop, st->wake_source, kCFRunLoopDefaultMode);
        CFRelease(st->wake_source);
        st->wake_source = NULL;
    }
    if (st->run_loop) {
        CFRelease(st->run_loop);
        st->run_loop = NULL;
    }
    macos_gc_shutdown(st);
    macos_free_all_devices(st);
    free(st);
}

void macos_wake(void *state) {
    macos_state *st = (macos_state *)state;
    if (!st || !st->wake_source || !st->run_loop) return;
    CFRunLoopSourceSignal(st->wake_source);
    CFRunLoopWakeUp(st->run_loop);
}

void macos_flush(void *state) {
    macos_state *st = (macos_state *)state;
    if (!st || !st->run_loop) return;
    st->flushing = 1;
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.0, false);
    st->flushing = 0;
    memset(st->key_down, 0, sizeof(st->key_down));
    st->caps_locked = 0;
    st->dead_key_state = 0;
    st->pending_high_surrogate = 0;
    for (size_t i = 0; i < st->device_count; ++i) {
        macos_hid_device *dev = st->devices[i];
        if (!dev) continue;
        for (size_t j = 0; j < dev->contact_count; ++j) {
            dev->contacts[j].active = 0;
        }
    }
    for (size_t i = 0; i < st->gc_device_count; ++i) {
        st->gc_devices[i].has_state = 0;
        st->gc_devices[i].last_buttons = 0;
        memset(st->gc_devices[i].last_axes, 0,
               sizeof(st->gc_devices[i].last_axes));
    }
    (void)atomic_exchange_explicit(
        &st->wake_pending, 0, memory_order_acq_rel);
}

void macos_wait(void *state, int timeout_ms) {
    macos_state *st = (macos_state *)state;
    if (!st || !st->run_loop) return;

    const double poll = st->gc_available
        ? MACOS_GAMECONTROLLER_POLL_INTERVAL : DBL_MAX;
    const int finite = timeout_ms >= 0;
    const double seconds = finite ? (double)timeout_ms / 1000.0 : 0.0;
    const CFAbsoluteTime deadline = finite
        ? CFAbsoluteTimeGetCurrent() + seconds : 0.0;
    for (;;) {
        if (tactus_backend_stopping(st->host)) return;
        if (atomic_exchange_explicit(
                &st->wake_pending, 0, memory_order_acq_rel) != 0) {
            return;
        }
        if (st->gc_available) macos_gc_sync(st);
        if (finite) {
            const CFAbsoluteTime remaining =
                deadline - CFAbsoluteTimeGetCurrent();
            if (remaining <= 0.0) return;
            const double slice = remaining < poll ? remaining : poll;
            CFRunLoopRunInMode(kCFRunLoopDefaultMode, slice, false);
        } else {
            CFRunLoopRunInMode(kCFRunLoopDefaultMode, poll, false);
        }
    }
}

const tact_backend_ops tactus_macos_ops = {
    .abi_version = TACT_BACKEND_ABI_VERSION,
    .name = "macos-iohid",
    .flags = TACT_FEATURE_HOTPLUG | TACT_FEATURE_CONTACTS |
        TACT_FEATURE_TEXT | TACT_FEATURE_OUTPUT |
        TACT_FEATURE_FRAME_GROUPING | TACT_FEATURE_GAMEPAD |
        TACT_FEATURE_ACTIVE_LAYOUT_TEXT | TACT_FEATURE_OUTPUT_LED |
        TACT_FEATURE_OUTPUT_REPORT,
    .start = macos_start,
    .stop = macos_stop,
    .wake = macos_wake,
    .flush = macos_flush,
    .wait = macos_wait,
    .output_scalar = macos_output_scalar,
    .output_report = macos_output_report,
};
