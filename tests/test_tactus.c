/* SPDX-License-Identifier: MPL-2.0 */
#include "../src/tactus_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef TACTUS_HAS_X11
#include <X11/keysym.h>
#endif
#ifdef TACTUS_HAS_WIN32
#include <windows.h>
#endif
#ifdef TACTUS_HAS_EVDEV
#include <linux/input-event-codes.h>
#endif
#ifdef TACTUS_HAS_WAYLAND
#include <xkbcommon/xkbcommon-keysyms.h>
#endif

static int checks = 0;
static int failures = 0;

#define CHECK(cond)                                                        \
    do {                                                                   \
        checks++;                                                          \
        if (!(cond)) {                                                     \
            failures++;                                                    \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                  \
    } while (0)

#define CHECK_EQ(actual, expected)                                         \
    do {                                                                   \
        checks++;                                                          \
        long long a_ = (long long)(actual);                                \
        long long e_ = (long long)(expected);                              \
        if (a_ != e_) {                                                    \
            failures++;                                                    \
            fprintf(stderr, "FAIL %s:%d: %s == %lld, expected %lld\n",     \
                    __FILE__, __LINE__, #actual, a_, e_);                  \
        }                                                                  \
    } while (0)

static tactus_ring *make_ring(void) {
    tactus_ring *ring = (tactus_ring *)calloc(1, sizeof(*ring));
    CHECK(ring != NULL);
    if (!ring) return NULL;
    tactus_ring_init(ring);
    return ring;
}

static tactus_event make_event(uint32_t type, uint32_t code, int32_t value, int32_t value_y) {
    tactus_event event;
    memset(&event, 0, sizeof(event));
    event.type = type;
    event.code = code;
    event.value = value;
    event.value_y = value_y;
    return event;
}

static size_t drain_all(tactus *input, tactus_event *out, size_t capacity) {
    size_t total = 0;
    while (total < capacity) {
        size_t n = tactus_drain(input, out + total, capacity - total);
        if (n == 0) break;
        total += n;
    }
    return total;
}

static void test_ring_order_and_wrap(void) {
    tactus_ring *ring = make_ring();
    if (!ring) return;

    tactus_event out[512];
    for (int i = 0; i < 10; ++i) {
        tactus_event event = make_event(TACTUS_EVENT_KEY, TACTUS_KEY_A, i, 0);
        tactus_ring_push(ring, &event);
    }
    size_t got = tactus_ring_drain(ring, out, 4);
    CHECK_EQ(got, 4);
    for (size_t i = 0; i < got; ++i) CHECK_EQ(out[i].value, (int)i);
    got = tactus_ring_drain(ring, out, 512);
    CHECK_EQ(got, 6);
    for (size_t i = 0; i < got; ++i) CHECK_EQ(out[i].value, (int)(i + 4));

    /* Wrap around the ring many times without overflow. */
    int expected = 0;
    for (int round = 0; round < 20; ++round) {
        for (int i = 0; i < 500; ++i) {
            tactus_event event = make_event(
                TACTUS_EVENT_MOUSE_MOTION, 0, expected++, 0);
            tactus_ring_push(ring, &event);
        }
        got = tactus_ring_drain(ring, out, 512);
        CHECK_EQ(got, 500);
        for (size_t i = 0; i < got; ++i) {
            CHECK_EQ(out[i].value, (int)(round * 500 + (int)i));
        }
        CHECK_EQ(tactus_ring_dropped(ring), 0);
    }
    free(ring);
}

static void test_ring_overflow_drops_oldest(void) {
    tactus_ring *ring = make_ring();
    if (!ring) return;

    const size_t extra = 7;
    for (size_t i = 0; i < TACTUS_RING_CAPACITY + extra; ++i) {
        tactus_event event = make_event(TACTUS_EVENT_KEY, TACTUS_KEY_A, (int32_t)i, 0);
        tactus_ring_push(ring, &event);
    }
    CHECK_EQ(tactus_ring_dropped(ring), extra);

    tactus_event *out = (tactus_event *)malloc(TACTUS_RING_CAPACITY * sizeof(*out));
    CHECK(out != NULL);
    if (!out) {
        free(ring);
        return;
    }
    size_t got = tactus_ring_drain(ring, out, TACTUS_RING_CAPACITY + 1);
    CHECK_EQ(got, TACTUS_RING_CAPACITY);
    CHECK_EQ(out[0].value, extra);
    CHECK_EQ(out[TACTUS_RING_CAPACITY - 1].value, TACTUS_RING_CAPACITY + extra - 1);
    CHECK_EQ(tactus_ring_drain(ring, out, 1), 0);

    /* After overflow the ring remains usable and ordered. */
    tactus_event event = make_event(TACTUS_EVENT_KEY, TACTUS_KEY_B, 99, 0);
    tactus_ring_push(ring, &event);
    got = tactus_ring_drain(ring, out, 16);
    CHECK_EQ(got, 1);
    CHECK_EQ(out[0].value, 99);
    CHECK_EQ(tactus_ring_dropped(ring), extra);

    free(out);
    free(ring);
}

static void test_clock_shared_and_monotonic(void) {
    uint64_t t0 = tactus_now_ns();
    CHECK(t0 > 0);
    uint64_t t1 = tactus_now_ns();
    CHECK(t1 >= t0);

    tactus_test_clock_set(123456789ull);
    CHECK_EQ(tactus_now_ns(), 123456789ull);
    tactus_test_clock_set(223456789ull);
    CHECK_EQ(tactus_now_ns(), 223456789ull);
    tactus_test_clock_clear();
    CHECK(tactus_now_ns() > 0);
}

static void test_public_helpers(void) {
    CHECK_EQ(TACTUS_VERSION_MAJOR, 0);
    CHECK_EQ(TACTUS_VERSION_MINOR, 1);
    CHECK_EQ(TACTUS_VERSION_PATCH, 0);
    CHECK(strcmp(TACTUS_VERSION_STRING, "0.1.0") == 0);

    tactus_event key_down = make_event(TACTUS_EVENT_KEY, TACTUS_KEY_W, 1, 0);
    tactus_event key_up = make_event(TACTUS_EVENT_KEY, TACTUS_KEY_W, 0, 0);
    tactus_event mouse_down =
        make_event(TACTUS_EVENT_MOUSE_BUTTON, TACTUS_KEY_MOUSE_LEFT, 1, 0);
    tactus_event mouse_up =
        make_event(TACTUS_EVENT_MOUSE_BUTTON, TACTUS_KEY_MOUSE_LEFT, 0, 0);
    tactus_event motion = make_event(TACTUS_EVENT_MOUSE_MOTION, 0, 1, 2);
    tactus_event wheel = make_event(TACTUS_EVENT_WHEEL, 0, 120, 0);
    tactus_event synthetic = key_up;
    synthetic.flags = TACTUS_EVENT_FLAG_SYNTHETIC;

    CHECK(tactus_event_is_down(&key_down));
    CHECK(!tactus_event_is_down(&key_up));
    CHECK(!tactus_event_is_down(&motion));
    CHECK(!tactus_event_is_down(&wheel));
    CHECK(tactus_event_is_up(&key_up));
    CHECK(!tactus_event_is_up(&key_down));
    CHECK(!tactus_event_is_up(&motion));
    CHECK(!tactus_event_is_up(&wheel));
    CHECK(tactus_event_is_down(&mouse_down));
    CHECK(tactus_event_is_up(&mouse_up));
    CHECK(tactus_event_is_synthetic(&synthetic));
    CHECK(!tactus_event_is_synthetic(&key_down));
    CHECK(!tactus_event_is_down(NULL));
    CHECK(!tactus_event_is_up(NULL));
    CHECK(!tactus_event_is_synthetic(NULL));

    CHECK(strcmp(tactus_key_name(TACTUS_KEY_A), "A") == 0);
    CHECK(strcmp(tactus_key_name(TACTUS_KEY_Z), "Z") == 0);
    CHECK(strcmp(tactus_key_name(TACTUS_KEY_0), "0") == 0);
    CHECK(strcmp(tactus_key_name(TACTUS_KEY_9), "9") == 0);
    CHECK(strcmp(tactus_key_name(TACTUS_KEY_F1), "F1") == 0);
    CHECK(strcmp(tactus_key_name(TACTUS_KEY_F12), "F12") == 0);
    CHECK(strcmp(tactus_key_name(TACTUS_KEY_ESCAPE), "ESCAPE") == 0);
    CHECK(strcmp(tactus_key_name(TACTUS_KEY_CAPS_LOCK), "CAPS_LOCK") == 0);
    CHECK(strcmp(tactus_key_name(TACTUS_KEY_LEFT_SHIFT), "LEFT_SHIFT") == 0);
    CHECK(strcmp(tactus_key_name(TACTUS_KEY_SLASH), "SLASH") == 0);
    CHECK(strcmp(tactus_key_name(TACTUS_KEY_PAGE_DOWN), "PAGE_DOWN") == 0);
    CHECK(strcmp(tactus_key_name(TACTUS_KEY_KP_0), "KP_0") == 0);
    CHECK(strcmp(tactus_key_name(TACTUS_KEY_KP_9), "KP_9") == 0);
    CHECK(strcmp(tactus_key_name(TACTUS_KEY_KP_ENTER), "KP_ENTER") == 0);
    CHECK(strcmp(tactus_key_name(TACTUS_KEY_NUM_LOCK), "NUM_LOCK") == 0);
    CHECK(strcmp(tactus_key_name(TACTUS_KEY_PRINT_SCREEN), "PRINT_SCREEN") == 0);
    CHECK(strcmp(tactus_key_name(TACTUS_KEY_MENU), "MENU") == 0);
    CHECK(strcmp(tactus_key_name(TACTUS_KEY_MOUSE_LEFT), "MOUSE_LEFT") == 0);
    CHECK(strcmp(tactus_key_name(TACTUS_KEY_MOUSE_FORWARD), "MOUSE_FORWARD") == 0);
    CHECK(strcmp(tactus_key_name(TACTUS_KEY_UNKNOWN), "UNKNOWN") == 0);
    CHECK(strcmp(tactus_key_name((tactus_key)105), "UNKNOWN") == 0);
    CHECK(strcmp(tactus_key_name((tactus_key)119), "UNKNOWN") == 0);
    CHECK(strcmp(tactus_key_name(TACTUS_KEY_COUNT), "UNKNOWN") == 0);
    CHECK(strcmp(tactus_key_name((tactus_key)999), "UNKNOWN") == 0);
    CHECK(strcmp(tactus_key_name((tactus_key)-1), "UNKNOWN") == 0);

    /* Every key in range except UNKNOWN and the reserved gap is named. */
    for (int code = 1; code < TACTUS_KEY_COUNT; ++code) {
        if (code >= 105 && code < 120) continue;
        CHECK(strcmp(tactus_key_name((tactus_key)code), "UNKNOWN") != 0);
    }
}

static void test_backend_selection(void) {
    tactus *none = tactus_create(TACTUS_BACKEND_NONE);
    CHECK(none != NULL);
    if (none) {
        const tactus_capabilities *caps = tactus_capabilities_get(none);
        CHECK(caps != NULL);
        CHECK_EQ(caps->backend, TACTUS_BACKEND_NONE);
        CHECK_EQ(caps->flags, 0);
        CHECK(caps->backend_name != NULL);
        CHECK(strcmp(caps->backend_name, "none") == 0);
        CHECK(caps->unavailable_reason != NULL);
        CHECK(caps->unavailable_reason[0] != '\0');
        CHECK(tactus_set_capture(none, 1, 1) == 0);
        CHECK(tactus_drain(none, NULL, 0) == 0);
        tactus_event events[2];
        CHECK(tactus_drain(none, events, 2) == 0);
        CHECK_EQ(tactus_dropped_count(none), 0);
        tactus_destroy(none);
    }

    CHECK(tactus_create((tactus_backend)999) == NULL);
    {
        tactus *none_again = tactus_create(TACTUS_BACKEND_NONE);
        CHECK(none_again != NULL);
        tactus_destroy(none_again);
    }
#ifndef TACTUS_HAS_EVDEV
    CHECK(tactus_create(TACTUS_BACKEND_EVDEV) == NULL);
#else
    {
        tactus *evdev = tactus_create(TACTUS_BACKEND_EVDEV);
        CHECK(evdev != NULL);
        if (evdev) {
            const tactus_capabilities *caps = tactus_capabilities_get(evdev);
            CHECK(caps->backend == TACTUS_BACKEND_EVDEV ||
                  caps->backend == TACTUS_BACKEND_NONE);
            if (caps->backend == TACTUS_BACKEND_NONE) {
                CHECK(caps->unavailable_reason != NULL);
            }
            tactus_destroy(evdev);
        }
    }
#endif
#ifndef TACTUS_HAS_MACOS
    CHECK(tactus_create(TACTUS_BACKEND_MACOS_HID) == NULL);
#else
    {
        tactus *macos = tactus_create(TACTUS_BACKEND_MACOS_HID);
        CHECK(macos != NULL);
        if (macos) {
            const tactus_capabilities *caps = tactus_capabilities_get(macos);
            CHECK(caps->backend == TACTUS_BACKEND_MACOS_HID ||
                  caps->backend == TACTUS_BACKEND_NONE);
            tactus_destroy(macos);
        }
    }
#endif
#ifndef TACTUS_HAS_WAYLAND
    CHECK(tactus_create(TACTUS_BACKEND_WAYLAND) == NULL);
#else
    {
        tactus *wayland = tactus_create(TACTUS_BACKEND_WAYLAND);
        CHECK(wayland != NULL);
        if (wayland) {
            const tactus_capabilities *caps = tactus_capabilities_get(wayland);
            CHECK(caps->backend == TACTUS_BACKEND_WAYLAND ||
                  caps->backend == TACTUS_BACKEND_NONE);
            if (caps->backend == TACTUS_BACKEND_NONE) {
                CHECK(caps->unavailable_reason != NULL);
            }
            tactus_destroy(wayland);
        }
    }
#endif
#ifndef TACTUS_HAS_X11
    CHECK(tactus_create(TACTUS_BACKEND_X11_XI2) == NULL);
#else
    {
        tactus *x11 = tactus_create(TACTUS_BACKEND_X11_XI2);
        CHECK(x11 != NULL);
        if (x11) {
            const tactus_capabilities *caps = tactus_capabilities_get(x11);
            CHECK(caps->backend == TACTUS_BACKEND_X11_XI2 ||
                  caps->backend == TACTUS_BACKEND_NONE);
            if (caps->backend == TACTUS_BACKEND_NONE) {
                CHECK(caps->unavailable_reason != NULL);
            }
            tactus_destroy(x11);
        }
    }
#endif
#ifndef TACTUS_HAS_WIN32
    CHECK(tactus_create(TACTUS_BACKEND_WIN32) == NULL);
#endif

    tactus *auto_input = tactus_create(TACTUS_BACKEND_AUTO);
    CHECK(auto_input != NULL);
    if (auto_input) {
        const tactus_capabilities *caps = tactus_capabilities_get(auto_input);
        CHECK(caps != NULL);
        CHECK(caps->backend_name != NULL);
        CHECK(caps->backend != TACTUS_BACKEND_FAKE);
        if (caps->backend == TACTUS_BACKEND_NONE) {
            CHECK(caps->unavailable_reason != NULL);
            CHECK(caps->unavailable_reason[0] != '\0');
        } else {
            CHECK(caps->unavailable_reason == NULL);
        }
        tactus_destroy(auto_input);
    }

    tactus *fake = tactus_create(TACTUS_BACKEND_FAKE);
    CHECK(fake != NULL);
    if (fake) {
        const tactus_capabilities *caps = tactus_capabilities_get(fake);
        CHECK_EQ(caps->backend, TACTUS_BACKEND_FAKE);
        CHECK_EQ(caps->flags,
                 TACTUS_CAP_MOUSE | TACTUS_CAP_KEYBOARD | TACTUS_CAP_WHEEL | TACTUS_CAP_RAW_MOTION);
        CHECK(strcmp(caps->backend_name, "fake") == 0);
        CHECK(caps->unavailable_reason == NULL);
        tactus_destroy(fake);
    }

    /* Handle NULL/zero edge cases. */
    tactus_destroy(NULL);
    CHECK(tactus_capabilities_get(NULL) == NULL);
    CHECK(tactus_set_capture(NULL, 1, 1) == -1);
    CHECK_EQ(tactus_dropped_count(NULL), 0);
}

static void test_fake_events_and_timestamps(void) {
    tactus *in = tactus_create(TACTUS_BACKEND_FAKE);
    CHECK(in != NULL);
    if (!in) return;

    CHECK(tactus_fake_barrier(in, 2000) == 0);
    CHECK(tactus_set_capture(in, 1, 1) == 0);
    CHECK(tactus_fake_barrier(in, 2000) == 0);

    tactus_test_clock_set(1000);
    tactus_event event = make_event(TACTUS_EVENT_KEY, TACTUS_KEY_A, 1, 0);
    CHECK(tactus_fake_push(in, &event) == 0);
    event = make_event(TACTUS_EVENT_KEY, TACTUS_KEY_A, 0, 0);
    CHECK(tactus_fake_push(in, &event) == 0);
    event = make_event(TACTUS_EVENT_MOUSE_MOTION, 0, 12, -4);
    CHECK(tactus_fake_push(in, &event) == 0);
    event = make_event(TACTUS_EVENT_MOUSE_BUTTON, TACTUS_KEY_MOUSE_LEFT, 1, 0);
    CHECK(tactus_fake_push(in, &event) == 0);
    event = make_event(TACTUS_EVENT_WHEEL, 0, 120, 0);
    CHECK(tactus_fake_push(in, &event) == 0);
    event = make_event(TACTUS_EVENT_MOUSE_MOTION, 0, 3, 4);
    event.timestamp_ns = 4242; /* explicit timestamp preserved */
    CHECK(tactus_fake_push(in, &event) == 0);
    /* Invalid event type rejected. */
    event = make_event(0, 0, 0, 0);
    CHECK(tactus_fake_push(in, &event) == -1);

    /* Make sure everything above is processed on the test clock before
     * advancing it to timestamp the next event. */
    CHECK(tactus_fake_barrier(in, 2000) == 0);

    tactus_test_clock_set(2500);
    event = make_event(TACTUS_EVENT_KEY, TACTUS_KEY_B, 1, 0);
    CHECK(tactus_fake_push(in, &event) == 0);
    CHECK(tactus_fake_barrier(in, 2000) == 0);

    tactus_event out[16];
    size_t got = drain_all(in, out, 16);
    CHECK_EQ(got, 7);

    CHECK_EQ(out[0].type, TACTUS_EVENT_KEY);
    CHECK_EQ(out[0].code, TACTUS_KEY_A);
    CHECK_EQ(out[0].value, 1);
    CHECK_EQ(out[0].timestamp_ns, 1000);
    CHECK_EQ(out[0].flags, 0);
    CHECK_EQ(out[1].type, TACTUS_EVENT_KEY);
    CHECK_EQ(out[1].code, TACTUS_KEY_A);
    CHECK_EQ(out[1].value, 0);
    CHECK_EQ(out[1].timestamp_ns, 1000);
    CHECK_EQ(out[2].type, TACTUS_EVENT_MOUSE_MOTION);
    CHECK_EQ(out[2].value, 12);
    CHECK_EQ(out[2].value_y, -4);
    CHECK_EQ(out[2].timestamp_ns, 1000);
    CHECK_EQ(out[3].type, TACTUS_EVENT_MOUSE_BUTTON);
    CHECK_EQ(out[3].code, TACTUS_KEY_MOUSE_LEFT);
    CHECK_EQ(out[3].value, 1);
    CHECK_EQ(out[4].type, TACTUS_EVENT_WHEEL);
    CHECK_EQ(out[4].value, 120);
    CHECK_EQ(out[4].value_y, 0);
    CHECK_EQ(out[5].type, TACTUS_EVENT_MOUSE_MOTION);
    CHECK_EQ(out[5].value, 3);
    CHECK_EQ(out[5].value_y, 4);
    CHECK_EQ(out[5].timestamp_ns, 4242);
    CHECK_EQ(out[6].type, TACTUS_EVENT_KEY);
    CHECK_EQ(out[6].code, TACTUS_KEY_B);
    CHECK_EQ(out[6].value, 1);
    CHECK_EQ(out[6].timestamp_ns, 2500);

    /* Key press values normalize to 1. */
    event = make_event(TACTUS_EVENT_KEY, TACTUS_KEY_C, 99, 0);
    CHECK(tactus_fake_push(in, &event) == 0);
    CHECK(tactus_fake_barrier(in, 2000) == 0);
    got = drain_all(in, out, 16);
    CHECK_EQ(got, 1);
    CHECK_EQ(out[0].value, 1);

    /* Held keys/buttons from this test are released on capture loss. */
    tactus_test_clock_clear();
    tactus_destroy(in);
}

static void test_capture_gating_and_synthetic_releases(void) {
    tactus *in = tactus_create(TACTUS_BACKEND_FAKE);
    CHECK(in != NULL);
    if (!in) return;

    /* Initially inactive: events are dropped and not held. */
    tactus_event event = make_event(TACTUS_EVENT_KEY, TACTUS_KEY_A, 1, 0);
    CHECK(tactus_fake_push(in, &event) == 0);
    CHECK(tactus_fake_barrier(in, 2000) == 0);
    tactus_event out[16];
    CHECK_EQ(drain_all(in, out, 16), 0);

    /* Enter capture and press key, mouse button, and move. */
    CHECK(tactus_set_capture(in, 1, 1) == 0);
    CHECK(tactus_fake_barrier(in, 2000) == 0);
    event = make_event(TACTUS_EVENT_KEY, TACTUS_KEY_A, 1, 0);
    CHECK(tactus_fake_push(in, &event) == 0);
    event = make_event(TACTUS_EVENT_MOUSE_BUTTON, TACTUS_KEY_MOUSE_LEFT, 1, 0);
    CHECK(tactus_fake_push(in, &event) == 0);
    event = make_event(TACTUS_EVENT_MOUSE_MOTION, 0, 5, 6);
    CHECK(tactus_fake_push(in, &event) == 0);
    CHECK(tactus_fake_barrier(in, 2000) == 0);
    size_t got = drain_all(in, out, 16);
    CHECK_EQ(got, 3);
    CHECK_EQ(out[0].flags, 0);

    /* Capture loss emits synthetic releases for both held inputs. */
    tactus_test_clock_set(20000);
    CHECK(tactus_set_capture(in, 1, 0) == 0);
    CHECK(tactus_fake_barrier(in, 2000) == 0);
    got = drain_all(in, out, 16);
    CHECK_EQ(got, 2);
    CHECK_EQ(out[0].type, TACTUS_EVENT_KEY);
    CHECK_EQ(out[0].code, TACTUS_KEY_A);
    CHECK_EQ(out[0].value, 0);
    CHECK_EQ(out[0].timestamp_ns, 20000);
    CHECK_EQ(out[0].flags, TACTUS_EVENT_FLAG_SYNTHETIC);
    CHECK_EQ(out[1].type, TACTUS_EVENT_MOUSE_BUTTON);
    CHECK_EQ(out[1].code, TACTUS_KEY_MOUSE_LEFT);
    CHECK_EQ(out[1].value, 0);
    CHECK_EQ(out[1].flags, TACTUS_EVENT_FLAG_SYNTHETIC);

    /* No duplicate releases, and events remain gated while inactive. */
    CHECK(tactus_fake_barrier(in, 2000) == 0);
    CHECK_EQ(drain_all(in, out, 16), 0);
    event = make_event(TACTUS_EVENT_KEY, TACTUS_KEY_B, 1, 0);
    CHECK(tactus_fake_push(in, &event) == 0);
    CHECK(tactus_fake_barrier(in, 2000) == 0);
    CHECK_EQ(drain_all(in, out, 16), 0);
    CHECK(tactus_set_capture(in, 1, 0) == 0);
    CHECK(tactus_fake_barrier(in, 2000) == 0);
    CHECK_EQ(drain_all(in, out, 16), 0);

    /* Re-entering capture works and allows fresh input. */
    CHECK(tactus_set_capture(in, 1, 1) == 0);
    CHECK(tactus_fake_barrier(in, 2000) == 0);
    tactus_test_clock_set(30000);
    event = make_event(TACTUS_EVENT_KEY, TACTUS_KEY_B, 1, 0);
    CHECK(tactus_fake_push(in, &event) == 0);
    event = make_event(TACTUS_EVENT_KEY, TACTUS_KEY_B, 0, 0);
    CHECK(tactus_fake_push(in, &event) == 0);
    CHECK(tactus_fake_barrier(in, 2000) == 0);
    got = drain_all(in, out, 16);
    CHECK_EQ(got, 2);
    CHECK_EQ(out[0].value, 1);
    CHECK_EQ(out[1].value, 0);

    /* Focus loss releases held keys too. */
    event = make_event(TACTUS_EVENT_KEY, TACTUS_KEY_C, 1, 0);
    CHECK(tactus_fake_push(in, &event) == 0);
    CHECK(tactus_fake_barrier(in, 2000) == 0);
    CHECK_EQ(drain_all(in, out, 16), 1);
    tactus_test_clock_set(40000);
    CHECK(tactus_set_capture(in, 0, 1) == 0);
    CHECK(tactus_fake_barrier(in, 2000) == 0);
    got = drain_all(in, out, 16);
    CHECK_EQ(got, 1);
    CHECK_EQ(out[0].code, TACTUS_KEY_C);
    CHECK_EQ(out[0].value, 0);
    CHECK_EQ(out[0].timestamp_ns, 40000);
    CHECK_EQ(out[0].flags, TACTUS_EVENT_FLAG_SYNTHETIC);

    /* Rapid capture loss/re-entry while a key is held still releases it. */
    CHECK(tactus_set_capture(in, 1, 1) == 0);
    CHECK(tactus_fake_barrier(in, 2000) == 0);
    event = make_event(TACTUS_EVENT_KEY, TACTUS_KEY_D, 1, 0);
    CHECK(tactus_fake_push(in, &event) == 0);
    CHECK(tactus_fake_barrier(in, 2000) == 0);
    CHECK_EQ(drain_all(in, out, 16), 1);
    tactus_test_clock_set(50000);
    CHECK(tactus_set_capture(in, 0, 0) == 0);
    CHECK(tactus_set_capture(in, 1, 1) == 0);
    CHECK(tactus_fake_barrier(in, 2000) == 0);
    got = drain_all(in, out, 16);
    CHECK_EQ(got, 1);
    CHECK_EQ(out[0].code, TACTUS_KEY_D);
    CHECK_EQ(out[0].value, 0);
    CHECK_EQ(out[0].flags, TACTUS_EVENT_FLAG_SYNTHETIC);

    /* Still active and not stuck. */
    event = make_event(TACTUS_EVENT_KEY, TACTUS_KEY_D, 1, 0);
    CHECK(tactus_fake_push(in, &event) == 0);
    CHECK(tactus_fake_barrier(in, 2000) == 0);
    got = drain_all(in, out, 16);
    CHECK_EQ(got, 1);
    CHECK_EQ(out[0].value, 1);
    CHECK_EQ(out[0].flags, 0);

    tactus_test_clock_clear();
    tactus_destroy(in);
}

static void test_fake_ring_overflow_api(void) {
    tactus *in = tactus_create(TACTUS_BACKEND_FAKE);
    CHECK(in != NULL);
    if (!in) return;

    CHECK(tactus_set_capture(in, 1, 1) == 0);
    CHECK(tactus_fake_barrier(in, 2000) == 0);

    const size_t extra = 5;
    for (size_t i = 0; i < TACTUS_RING_CAPACITY + extra; ++i) {
        tactus_event event = make_event(
            TACTUS_EVENT_MOUSE_MOTION, 0, (int32_t)(i + 1), 0);
        if (tactus_fake_push(in, &event) != 0) {
            CHECK(0);
            break;
        }
    }
    CHECK(tactus_fake_barrier(in, 5000) == 0);

    tactus_event *out = (tactus_event *)malloc(TACTUS_RING_CAPACITY * sizeof(*out));
    CHECK(out != NULL);
    if (out) {
        size_t got = drain_all(in, out, TACTUS_RING_CAPACITY);
        CHECK_EQ(got, TACTUS_RING_CAPACITY);
        CHECK_EQ(out[0].value, extra + 1);
        CHECK_EQ(out[TACTUS_RING_CAPACITY - 1].value, TACTUS_RING_CAPACITY + extra);
        CHECK_EQ(tactus_dropped_count(in), extra);
        CHECK_EQ(tactus_drain(in, out, 1), 0);
        free(out);
    }
    tactus_destroy(in);
}

static void test_destroy_wakes_and_repeats(void) {
    for (int i = 0; i < 8; ++i) {
        tactus *in = tactus_create(TACTUS_BACKEND_FAKE);
        CHECK(in != NULL);
        if (!in) return;
        CHECK(tactus_set_capture(in, 1, 1) == 0);
        CHECK(tactus_fake_barrier(in, 2000) == 0);
        tactus_event event = make_event(TACTUS_EVENT_MOUSE_MOTION, 0, 1, 1);
        CHECK(tactus_fake_push(in, &event) == 0);
        tactus_destroy(in); /* must wake the blocked input thread and join */
    }
}

static void test_backend_key_mapping(void) {
#ifdef TACTUS_HAS_X11
    CHECK_EQ(tactus_x11_keysym_to_key(XK_a), TACTUS_KEY_A);
    CHECK_EQ(tactus_x11_keysym_to_key(XK_z), TACTUS_KEY_Z);
    CHECK_EQ(tactus_x11_keysym_to_key(XK_0), TACTUS_KEY_0);
    CHECK_EQ(tactus_x11_keysym_to_key(XK_9), TACTUS_KEY_9);
    CHECK_EQ(tactus_x11_keysym_to_key(XK_F12), TACTUS_KEY_F12);
    CHECK_EQ(tactus_x11_keysym_to_key(XK_Shift_L), TACTUS_KEY_LEFT_SHIFT);
    CHECK_EQ(tactus_x11_keysym_to_key(XK_Control_R), TACTUS_KEY_RIGHT_CONTROL);
    CHECK_EQ(tactus_x11_keysym_to_key(XK_Alt_L), TACTUS_KEY_LEFT_ALT);
    CHECK_EQ(tactus_x11_keysym_to_key(XK_Alt_R), TACTUS_KEY_RIGHT_ALT);
    CHECK_EQ(tactus_x11_keysym_to_key(XK_ISO_Level3_Shift), TACTUS_KEY_RIGHT_ALT);
    CHECK_EQ(tactus_x11_keysym_to_key(XK_Mode_switch), TACTUS_KEY_RIGHT_ALT);
    CHECK_EQ(tactus_x11_keysym_to_key(XK_space), TACTUS_KEY_SPACE);
    CHECK_EQ(tactus_x11_keysym_to_key(XK_Return), TACTUS_KEY_ENTER);
    CHECK_EQ(tactus_x11_keysym_to_key(XK_Escape), TACTUS_KEY_ESCAPE);
    CHECK_EQ(tactus_x11_keysym_to_key(XK_Left), TACTUS_KEY_LEFT);
    CHECK_EQ(tactus_x11_keysym_to_key(XK_KP_5), TACTUS_KEY_KP_5);
    CHECK_EQ(tactus_x11_keysym_to_key(XK_KP_Enter), TACTUS_KEY_KP_ENTER);
    CHECK_EQ(tactus_x11_keysym_to_key(XK_Print), TACTUS_KEY_PRINT_SCREEN);
    CHECK_EQ(tactus_x11_keysym_to_key(0x12345ul), TACTUS_KEY_UNKNOWN);
    CHECK_EQ(tactus_x11_button_to_key(1), TACTUS_KEY_MOUSE_LEFT);
    CHECK_EQ(tactus_x11_button_to_key(2), TACTUS_KEY_MOUSE_MIDDLE);
    CHECK_EQ(tactus_x11_button_to_key(3), TACTUS_KEY_MOUSE_RIGHT);
    CHECK_EQ(tactus_x11_button_to_key(8), TACTUS_KEY_MOUSE_BACK);
    CHECK_EQ(tactus_x11_button_to_key(9), TACTUS_KEY_MOUSE_FORWARD);
    CHECK_EQ(tactus_x11_button_to_key(42), TACTUS_KEY_UNKNOWN);

    int32_t vertical = 0;
    int32_t horizontal = 0;
    CHECK(tactus_x11_button_to_wheel(4, &vertical, &horizontal));
    CHECK_EQ(vertical, 120);
    CHECK_EQ(horizontal, 0);
    CHECK(tactus_x11_button_to_wheel(5, &vertical, &horizontal));
    CHECK_EQ(vertical, -120);
    CHECK_EQ(horizontal, 0);
    CHECK(tactus_x11_button_to_wheel(6, &vertical, &horizontal));
    CHECK_EQ(vertical, 0);
    CHECK_EQ(horizontal, -120);
    CHECK(tactus_x11_button_to_wheel(7, &vertical, &horizontal));
    CHECK_EQ(vertical, 0);
    CHECK_EQ(horizontal, 120);
    CHECK(!tactus_x11_button_to_wheel(1, &vertical, &horizontal));
#endif
#ifdef TACTUS_HAS_WIN32
    CHECK_EQ(tactus_win32_vkey_to_key('A'), TACTUS_KEY_A);
    CHECK_EQ(tactus_win32_vkey_to_key('W'), TACTUS_KEY_W);
    CHECK_EQ(tactus_win32_vkey_to_key('5'), TACTUS_KEY_5);
    CHECK_EQ(tactus_win32_vkey_to_key(VK_F12), TACTUS_KEY_F12);
    CHECK_EQ(tactus_win32_vkey_to_key(VK_ESCAPE), TACTUS_KEY_ESCAPE);
    CHECK_EQ(tactus_win32_vkey_to_key(VK_LSHIFT), TACTUS_KEY_LEFT_SHIFT);
    CHECK_EQ(tactus_win32_vkey_to_key(VK_RCONTROL), TACTUS_KEY_RIGHT_CONTROL);
    CHECK_EQ(tactus_win32_vkey_to_key(VK_SPACE), TACTUS_KEY_SPACE);
    CHECK_EQ(tactus_win32_vkey_to_key(VK_RETURN), TACTUS_KEY_ENTER);
    CHECK_EQ(tactus_win32_vkey_to_key(VK_LEFT), TACTUS_KEY_LEFT);
    CHECK_EQ(tactus_win32_vkey_to_key(VK_NUMPAD7), TACTUS_KEY_KP_7);
    CHECK_EQ(tactus_win32_vkey_to_key(0x1234), TACTUS_KEY_UNKNOWN);
    CHECK_EQ(tactus_win32_mouse_button_to_key(RI_MOUSE_LEFT_BUTTON_DOWN), TACTUS_KEY_MOUSE_LEFT);
    CHECK_EQ(tactus_win32_mouse_button_to_key(RI_MOUSE_RIGHT_BUTTON_UP), TACTUS_KEY_MOUSE_RIGHT);
    CHECK_EQ(tactus_win32_mouse_button_to_key(RI_MOUSE_MIDDLE_BUTTON_DOWN), TACTUS_KEY_MOUSE_MIDDLE);
    CHECK_EQ(tactus_win32_mouse_button_to_key(RI_MOUSE_BUTTON_4_DOWN), TACTUS_KEY_MOUSE_BACK);
    CHECK_EQ(tactus_win32_mouse_button_to_key(RI_MOUSE_BUTTON_5_UP), TACTUS_KEY_MOUSE_FORWARD);
    CHECK_EQ(tactus_win32_mouse_button_to_key(0x8000), TACTUS_KEY_UNKNOWN);

    CHECK_EQ(tactus_win32_raw_key_code(VK_RETURN, 0x1C, 0), TACTUS_KEY_ENTER);
    CHECK_EQ(tactus_win32_raw_key_code(VK_RETURN, 0x1C, RI_KEY_E0), TACTUS_KEY_KP_ENTER);
    /* Numpad navigation keys report keypad codes with Num Lock off. */
    CHECK_EQ(tactus_win32_raw_key_code(VK_END, 0x4F, 0), TACTUS_KEY_KP_1);
    CHECK_EQ(tactus_win32_raw_key_code(VK_END, 0x4F, RI_KEY_E0), TACTUS_KEY_END);
    CHECK_EQ(tactus_win32_raw_key_code(VK_CLEAR, 0x4C, 0), TACTUS_KEY_KP_5);
    CHECK_EQ(tactus_win32_raw_key_code(VK_DELETE, 0x53, 0), TACTUS_KEY_KP_DECIMAL);
    CHECK_EQ(tactus_win32_raw_key_code(VK_DELETE, 0x53, RI_KEY_E0), TACTUS_KEY_DELETE);
#endif
#ifdef TACTUS_HAS_EVDEV
    CHECK_EQ(tactus_evdev_keycode_to_key(KEY_A), TACTUS_KEY_A);
    CHECK_EQ(tactus_evdev_keycode_to_key(KEY_W), TACTUS_KEY_W);
    CHECK_EQ(tactus_evdev_keycode_to_key(KEY_5), TACTUS_KEY_5);
    CHECK_EQ(tactus_evdev_keycode_to_key(KEY_F12), TACTUS_KEY_F12);
    CHECK_EQ(tactus_evdev_keycode_to_key(KEY_ESC), TACTUS_KEY_ESCAPE);
    CHECK_EQ(tactus_evdev_keycode_to_key(KEY_LEFTSHIFT), TACTUS_KEY_LEFT_SHIFT);
    CHECK_EQ(tactus_evdev_keycode_to_key(KEY_RIGHTCTRL), TACTUS_KEY_RIGHT_CONTROL);
    CHECK_EQ(tactus_evdev_keycode_to_key(KEY_KP5), TACTUS_KEY_KP_5);
    CHECK_EQ(tactus_evdev_keycode_to_key(KEY_KPENTER), TACTUS_KEY_KP_ENTER);
    CHECK_EQ(tactus_evdev_keycode_to_key(KEY_SYSRQ), TACTUS_KEY_PRINT_SCREEN);
    CHECK_EQ(tactus_evdev_keycode_to_key(0x2ff), TACTUS_KEY_UNKNOWN);
    CHECK_EQ(tactus_evdev_button_to_key(BTN_LEFT), TACTUS_KEY_MOUSE_LEFT);
    CHECK_EQ(tactus_evdev_button_to_key(BTN_RIGHT), TACTUS_KEY_MOUSE_RIGHT);
    CHECK_EQ(tactus_evdev_button_to_key(BTN_MIDDLE), TACTUS_KEY_MOUSE_MIDDLE);
    CHECK_EQ(tactus_evdev_button_to_key(BTN_SIDE), TACTUS_KEY_MOUSE_BACK);
    CHECK_EQ(tactus_evdev_button_to_key(BTN_EXTRA), TACTUS_KEY_MOUSE_FORWARD);
    CHECK_EQ(tactus_evdev_button_to_key(0x2ff), TACTUS_KEY_UNKNOWN);
#endif
#ifdef TACTUS_HAS_WAYLAND
    CHECK_EQ(tactus_wayland_keysym_to_key(XKB_KEY_a), TACTUS_KEY_A);
    CHECK_EQ(tactus_wayland_keysym_to_key(XKB_KEY_Z), TACTUS_KEY_Z);
    CHECK_EQ(tactus_wayland_keysym_to_key(XKB_KEY_0), TACTUS_KEY_0);
    CHECK_EQ(tactus_wayland_keysym_to_key(XKB_KEY_F12), TACTUS_KEY_F12);
    CHECK_EQ(tactus_wayland_keysym_to_key(XKB_KEY_Shift_L), TACTUS_KEY_LEFT_SHIFT);
    CHECK_EQ(tactus_wayland_keysym_to_key(XKB_KEY_Alt_R), TACTUS_KEY_RIGHT_ALT);
    CHECK_EQ(tactus_wayland_keysym_to_key(XKB_KEY_KP_Enter), TACTUS_KEY_KP_ENTER);
    CHECK_EQ(tactus_wayland_keysym_to_key(XKB_KEY_Print), TACTUS_KEY_PRINT_SCREEN);
    CHECK_EQ(tactus_wayland_keysym_to_key(0x12345u), TACTUS_KEY_UNKNOWN);
#endif
#ifdef TACTUS_HAS_MACOS
    /* Letter keys depend on the active macOS layout, so test layout-independent
     * usages here. */
    CHECK_EQ(tactus_macos_hid_usage_to_key(0x28), TACTUS_KEY_ENTER);
    CHECK_EQ(tactus_macos_hid_usage_to_key(0x3A), TACTUS_KEY_F1);
    CHECK_EQ(tactus_macos_hid_usage_to_key(0xE1), TACTUS_KEY_LEFT_SHIFT);
    CHECK_EQ(tactus_macos_hid_usage_to_key(0x59), TACTUS_KEY_KP_1);
    CHECK_EQ(tactus_macos_hid_usage_to_key(0x65), TACTUS_KEY_MENU);
    CHECK_EQ(tactus_macos_hid_button_to_key(1), TACTUS_KEY_MOUSE_LEFT);
    CHECK_EQ(tactus_macos_hid_button_to_key(2), TACTUS_KEY_MOUSE_RIGHT);
    CHECK_EQ(tactus_macos_hid_button_to_key(3), TACTUS_KEY_MOUSE_MIDDLE);
    CHECK_EQ(tactus_macos_hid_button_to_key(4), TACTUS_KEY_MOUSE_BACK);
    CHECK_EQ(tactus_macos_hid_button_to_key(5), TACTUS_KEY_MOUSE_FORWARD);
    CHECK_EQ(tactus_macos_hid_button_to_key(99), TACTUS_KEY_UNKNOWN);
#endif
    CHECK(TACTUS_KEY_COUNT > TACTUS_KEY_MOUSE_FORWARD);
    CHECK(TACTUS_KEY_COUNT <= 256);
}

int main(void) {
    test_ring_order_and_wrap();
    test_ring_overflow_drops_oldest();
    test_clock_shared_and_monotonic();
    test_public_helpers();
    test_backend_selection();
    test_fake_events_and_timestamps();
    test_capture_gating_and_synthetic_releases();
    test_fake_ring_overflow_api();
    test_destroy_wakes_and_repeats();
    test_backend_key_mapping();

    printf("%d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
