/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Adapter between the public tactus_backend.h callback contract and the
 * core's internal input-thread vtable.
 */
#include "tactus_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct tactus_public_adapter {
    tact_host host;
    const tact_backend_ops *ops;
    void *state;
    tact *core;
} tactus_public_adapter;

static tactus_public_adapter *adapter_of(tact *core) {
    return core ? (tactus_public_adapter *)core->backend : NULL;
}

static uint64_t host_now_ns(void *user) {
    (void)user;
    return tact_now_ns();
}

static int host_stopping(void *user) {
    return tactus_internal_stopping((const tact *)user);
}

static uint32_t host_device_id(const tactus_device_token *device) {
    return tactus_core_device_id(device);
}

static tactus_device_token *host_register_device(
    void *user, const tact_device_desc *desc) {
    return tactus_core_register_device((tact *)user, (const tactus_device_desc *)desc);
}

static tactus_device_token *host_register_device_deferred(
    void *user, const tact_device_desc *desc) {
    return tactus_core_register_device_deferred(
        (tact *)user, (const tactus_device_desc *)desc);
}

static void host_publish_device_added(void *user, tactus_device_token *device) {
    tactus_core_publish_device_added((tact *)user, device);
}

static int host_discard_device(void *user, tactus_device_token *device) {
    return tactus_core_discard_device((tact *)user, device);
}

static int host_unregister_device(void *user, tactus_device_token *device) {
    return tactus_core_unregister_device((tact *)user, device);
}

static void host_submit_frame(
    void *user, tactus_device_token *device, const tact_submit_time *time,
    uint32_t frame, const tact_frame_entry *entries, size_t count) {
    if (time) {
        tactus_core_submit_frame_timed(
            (tact *)user, device, (const tactus_submit_time *)time,
            frame, (const tactus_frame_entry *)entries, count);
    } else {
        tactus_core_submit_frame(
            (tact *)user, device, 0, frame,
            (const tactus_frame_entry *)entries, count);
    }
}

static void host_submit_contact(
    void *user, tactus_device_token *device, const tact_submit_time *time,
    uint32_t frame, const tact_contact_event *contact) {
    if (time) {
        tactus_core_submit_contact_timed(
            (tact *)user, device, (const tactus_submit_time *)time,
            frame, contact);
    } else {
        tactus_core_submit_contact((tact *)user, device, 0, frame, contact);
    }
}

static void host_submit_gesture(
    void *user, tactus_device_token *device, const tact_submit_time *time,
    uint32_t frame, const tact_gesture_event *gesture) {
    if (time) {
        tactus_core_submit_gesture_timed(
            (tact *)user, device, (const tactus_submit_time *)time,
            frame, gesture);
    } else {
        tactus_core_submit_gesture((tact *)user, device, 0, frame, gesture);
    }
}

static void host_submit_text(
    void *user, tactus_device_token *device, const tact_submit_time *time,
    uint32_t frame, uint32_t codepoint) {
    if (time) {
        tactus_core_submit_text_timed(
            (tact *)user, device, (const tactus_submit_time *)time,
            frame, codepoint);
    } else {
        tactus_core_submit_text((tact *)user, device, 0, frame, codepoint);
    }
}

static void host_set_timestamp_hint(
    void *user, uint32_t source, uint32_t resolution_ns) {
    tactus_core_set_timestamp_hint((tact *)user, source, resolution_ns);
}

static void host_append_diagnostic(void *user, const char *line) {
    tactus_core_append_diagnostic((tact *)user, line);
}

static void adapter_init_host(tactus_public_adapter *adapter, tact *core) {
    memset(&adapter->host, 0, sizeof(adapter->host));
    adapter->host.abi_version = TACT_BACKEND_ABI_VERSION;
    adapter->host.user_data = core;
    adapter->host.now_ns = host_now_ns;
    adapter->host.stopping = host_stopping;
    adapter->host.device_id = host_device_id;
    adapter->host.register_device = host_register_device;
    adapter->host.register_device_deferred = host_register_device_deferred;
    adapter->host.publish_device_added = host_publish_device_added;
    adapter->host.discard_device = host_discard_device;
    adapter->host.unregister_device = host_unregister_device;
    adapter->host.submit_frame = host_submit_frame;
    adapter->host.submit_contact = host_submit_contact;
    adapter->host.submit_gesture = host_submit_gesture;
    adapter->host.submit_text = host_submit_text;
    adapter->host.set_timestamp_hint = host_set_timestamp_hint;
    adapter->host.append_diagnostic = host_append_diagnostic;
}

static int public_adapter_start(tact *core, char *err, size_t err_cap) {
    const tact_backend_ops *ops = core ? core->public_ops : NULL;
    if (!ops || !ops->start) {
        if (err && err_cap) {
            snprintf(err, err_cap, "custom backend has no start callback");
        }
        return -1;
    }
    tactus_public_adapter *adapter =
        (tactus_public_adapter *)calloc(1, sizeof(*adapter));
    if (!adapter) {
        if (err && err_cap) snprintf(err, err_cap, "adapter allocation failed");
        return -1;
    }
    adapter->ops = ops;
    adapter->core = core;
    adapter_init_host(adapter, core);
    core->backend = adapter;
    void *state = NULL;
    err[0] = '\0';
    const int rc = ops->start(&adapter->host, &state, err, err_cap);
    if (rc != 0) {
        core->backend = NULL;
        free(adapter);
        return -1;
    }
    adapter->state = state;
    return 0;
}

static void public_adapter_stop(tact *core) {
    tactus_public_adapter *adapter = adapter_of(core);
    if (!adapter) return;
    if (adapter->ops->stop) adapter->ops->stop(adapter->state);
    core->backend = NULL;
    free(adapter);
}

static void public_adapter_wake(tact *core) {
    tactus_public_adapter *adapter = adapter_of(core);
    if (adapter && adapter->ops->wake) adapter->ops->wake(adapter->state);
}

static void public_adapter_flush(tact *core) {
    tactus_public_adapter *adapter = adapter_of(core);
    if (adapter && adapter->ops->flush) adapter->ops->flush(adapter->state);
}

static void public_adapter_sync_state(tact *core) {
    tactus_public_adapter *adapter = adapter_of(core);
    if (adapter && adapter->ops->sync_state) {
        adapter->ops->sync_state(adapter->state);
    }
}

static void public_adapter_wait(tact *core) {
    tactus_public_adapter *adapter = adapter_of(core);
    if (adapter && adapter->ops->wait) adapter->ops->wait(adapter->state);
}

static int public_adapter_output_scalar(
    tact *core, uint32_t device_id, uint32_t output_id, int32_t value) {
    tactus_public_adapter *adapter = adapter_of(core);
    if (!adapter || !adapter->ops->output_scalar) return -1;
    return adapter->ops->output_scalar(
        adapter->state, device_id, output_id, value);
}

static int public_adapter_rumble(
    tact *core, uint32_t device_id, int32_t low, int32_t high,
    uint32_t duration_ms) {
    tactus_public_adapter *adapter = adapter_of(core);
    if (!adapter || !adapter->ops->rumble) return -1;
    return adapter->ops->rumble(
        adapter->state, device_id, low, high, duration_ms);
}

static int public_adapter_output_report(
    tact *core, uint32_t device_id, uint32_t output_id,
    const uint8_t *data, size_t size) {
    tactus_public_adapter *adapter = adapter_of(core);
    if (!adapter || !adapter->ops->output_report) return -1;
    return adapter->ops->output_report(
        adapter->state, device_id, output_id, data, size);
}

void *tactus_public_adapter_state(const tact *core) {
    if (!core || !core->backend || !core->public_ops) return NULL;
    const tactus_public_adapter *adapter =
        (const tactus_public_adapter *)core->backend;
    return adapter->ops == core->public_ops ? adapter->state : NULL;
}

void tactus_public_adapter_fill(
    tact *core, const tactus_registry_entry *entry,
    tactus_backend_ops *storage) {
    memset(storage, 0, sizeof(*storage));
    storage->name = entry->name;
    storage->flags = entry->flags;
    storage->start = public_adapter_start;
    storage->stop = public_adapter_stop;
    storage->wake = public_adapter_wake;
    storage->flush = public_adapter_flush;
    storage->sync_state = public_adapter_sync_state;
    storage->wait = public_adapter_wait;
    storage->output_scalar = public_adapter_output_scalar;
    storage->rumble = public_adapter_rumble;
    storage->output_report = public_adapter_output_report;
    core->public_ops = entry->public_ops;
    core->current_entry = entry;
}
