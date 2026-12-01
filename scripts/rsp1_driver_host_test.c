/* SPDX-License-Identifier: GPL-2.0-or-later */
// Exercise the production driver with a scripted libusb endpoint.
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "libusb.h"
#include "rsp1_driver.h"

static libusb_context *const context = (void *)1;
static libusb_device_handle *const handle = (void *)2;
static struct libusb_transfer *pending[8];
static int open_handles, active, submissions, callbacks, cancelled, fail_submit;
static int fail_register, force_bulk, unplug;
static uint16_t gpio;
static uint32_t losses[2];

static void reset(void) {
    assert(!active && !open_handles);
    submissions = callbacks = cancelled = fail_submit = 0;
    fail_register = force_bulk = unplug = 0;
}

// The upstream translation unit also has desktop entry points. Any invocation
// of USB discovery, reset or synchronous streaming from this adapter is a bug.
int LIBUSB_CALL libusb_init(libusb_context **ctx) { abort(); }
ssize_t LIBUSB_CALL libusb_get_device_list(libusb_context *ctx, libusb_device ***list) { abort(); }
void LIBUSB_CALL libusb_free_device_list(libusb_device **list, int unref) { abort(); }
int LIBUSB_CALL libusb_get_device_descriptor(libusb_device *d, struct libusb_device_descriptor *desc) { abort(); }
uint8_t LIBUSB_CALL libusb_get_bus_number(libusb_device *d) { abort(); }
int LIBUSB_CALL libusb_get_port_numbers(libusb_device *d, uint8_t *ports, int count) { abort(); }
int LIBUSB_CALL libusb_open(libusb_device *d, libusb_device_handle **out) { abort(); }
int LIBUSB_CALL libusb_reset_device(libusb_device_handle *h) { abort(); }
int LIBUSB_CALL libusb_bulk_transfer(libusb_device_handle *h, unsigned char endpoint,
        unsigned char *data, int length, int *transferred, unsigned int timeout) { abort(); }

int LIBUSB_CALL libusb_init_context(libusb_context **out, const struct libusb_init_option options[], int count) {
    assert(count == 1 && options[0].option == LIBUSB_OPTION_NO_DEVICE_DISCOVERY);
    *out = context;
    return 0;
}
void LIBUSB_CALL libusb_exit(libusb_context *value) { assert(value == context); }
int LIBUSB_CALL libusb_wrap_sys_device(libusb_context *value, intptr_t fd, libusb_device_handle **out) {
    assert(value == context && fd >= 0);
    *out = handle;
    open_handles++;
    return 0;
}
int LIBUSB_CALL libusb_kernel_driver_active(libusb_device_handle *h, int iface) { return 0; }
int LIBUSB_CALL libusb_claim_interface(libusb_device_handle *h, int iface) { return 0; }
int LIBUSB_CALL libusb_release_interface(libusb_device_handle *h, int iface) { return 0; }
void LIBUSB_CALL libusb_close(libusb_device_handle *h) {
    assert(h == handle && active == 0);
    open_handles--;
}
const char * LIBUSB_CALL libusb_error_name(int code) { return "scripted USB error"; }
int LIBUSB_CALL libusb_set_interface_alt_setting(libusb_device_handle *h, int iface, int alt) {
    return force_bulk && alt == 1 ? LIBUSB_ERROR_NOT_FOUND : 0;
}
int LIBUSB_CALL libusb_control_transfer(libusb_device_handle *h, uint8_t type, uint8_t request,
        uint16_t value, uint16_t index, unsigned char *data, uint16_t length, unsigned int timeout) {
    assert(h == handle && type == 0x42 && length == 0 && timeout == 300);
    if (request == 0x41 && (value & 0xff) == 8) gpio = index;
    return request == 0x41 && fail_register ? LIBUSB_ERROR_IO : 0;
}
struct libusb_transfer * LIBUSB_CALL libusb_alloc_transfer(int packets) {
    return calloc(1, sizeof(struct libusb_transfer) + packets * sizeof(struct libusb_iso_packet_descriptor));
}
void LIBUSB_CALL libusb_free_transfer(struct libusb_transfer *t) {
    for (int i = 0; i < 8; ++i) assert(pending[i] != t);
    free(t);
}
int LIBUSB_CALL libusb_submit_transfer(struct libusb_transfer *t) {
    if (++submissions == fail_submit) return LIBUSB_ERROR_IO;
    for (int i = 0; i < 8; ++i) {
        if (pending[i]) continue;
        pending[i] = t;
        active++;
        return 0;
    }
    assert(0);
    return LIBUSB_ERROR_NO_MEM;
}
int LIBUSB_CALL libusb_cancel_transfer(struct libusb_transfer *t) {
    t->status = LIBUSB_TRANSFER_CANCELLED;
    cancelled++;
    return 0;
}

static void frame(unsigned char *out, uint32_t address) {
    for (int i = 0; i < 4; ++i) out[i] = address >> (i * 8);
    out[16] = 0xff; out[17] = 0x1f; // I = +8191 (14 bit)
    out[18] = 0x00; out[19] = 0x20; // Q = -8192
}
int LIBUSB_CALL libusb_handle_events_timeout(libusb_context *value, struct timeval *timeout) {
    assert(value == context);
    for (int i = 0; i < 8; ++i) {
        struct libusb_transfer *t = pending[i];
        if (!t) continue;
        pending[i] = NULL;
        active--;
        if (t->status != LIBUSB_TRANSFER_CANCELLED) {
            t->status = unplug ? LIBUSB_TRANSFER_NO_DEVICE : LIBUSB_TRANSFER_COMPLETED;
            frame(t->buffer, UINT32_MAX - 251);
            frame(t->buffer + 1024, 0);
            frame(t->buffer + 2048, 504);
            if (t->type == LIBUSB_TRANSFER_TYPE_ISOCHRONOUS)
                t->iso_packet_desc[0].actual_length = 3072;
            else
                t->actual_length = 3072;
        }
        t->callback(t);
        break;
    }
    return 0;
}

static void iq(const int16_t *values, int count, uint32_t lost, void *unused) {
    assert(callbacks < 2 && count == (callbacks == 0 ? 1008 : 504));
    assert(values[0] == 32764 && values[1] == -32768);
    losses[callbacks++] = lost;
}
static int poll(void *unused) { return callbacks == 0; }
static void ready(void *unused) { assert(active == 8); }

int main(void) {
    FILE *file = tmpfile();
    assert(file);
    int fd = fileno(file);
    uint16_t profiles[2];
    for (int generic = 0; generic <= 1; generic++) {
        reset();
        rsp1_device *device = rsp1_open(fd, generic);
        assert(device);
        assert(rsp1_rate(device, 1920000) < 0);
        assert(rsp1_rate(device, generic ? 2400000 : 2000000) == 0);
        assert(rsp1_tune(device, 9999) < 0);
        assert(rsp1_tune(device, 2000000001) < 0);
        assert(rsp1_tune(device, 10000) == 0);
        assert(rsp1_tune(device, 2000000000) == 0);
        assert(rsp1_tune(device, 10000000) == 0);
        profiles[generic] = gpio;
        assert(rsp1_gain(device, 43) == 0);
        fail_register = 1;
        assert(rsp1_gain(device, 44) == LIBUSB_ERROR_IO);
        fail_register = 0;
        force_bulk = generic;
        assert(rsp1_read(device, iq, poll, ready, NULL) == 0);
        assert(callbacks == 2 && losses[0] == 0 && losses[1] == 252 && cancelled == 8);
        rsp1_close(device);
    }
    assert(profiles[0] != profiles[1]);
    reset();
    rsp1_device *device = rsp1_open(fd, 0);
    assert(device);
    fail_submit = 3;
    assert(rsp1_read(device, iq, poll, ready, NULL) == LIBUSB_ERROR_IO);
    assert(cancelled == 2 && callbacks == 0);
    fail_submit = 0;
    unplug = 1;
    assert(rsp1_read(device, iq, poll, ready, NULL) == LIBUSB_ERROR_NO_DEVICE);
    assert(cancelled == 9 && callbacks == 0);
    rsp1_close(device);
    reset();
    fail_register = 1;
    assert(!rsp1_open(fd, 0));
    reset();
    fclose(file);
    puts("RSP1 mock USB passed: both profiles and rates, signed IQ, counter wrap and loss, ISO and bulk, partial submit, unplug, control failure");
    return 0;
}
