/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "rsp1_driver.h"
#include <fcntl.h>
#include <time.h>

// Reuse the pinned tuner's register programming and the 252_S16 IQ converter.
#define NINEGRADIO_RSP1 1
#include "vendor/libmirisdr-5/src/libmirisdr.c"

enum { TRANSFERS = 8, FRAME_BYTES = 1024, FRAME_SAMPLES = 252, ISO_BYTES = 3072 };
enum { TRANSFER_BYTES = ISO_BYTES * DEFAULT_ISO_PACKETS };

struct rsp1_device {
    mirisdr_dev_t *tuner;
    int fd;
};

typedef struct rsp1_reader rsp1_reader;
typedef struct {
    rsp1_reader *reader;
    struct libusb_transfer *transfer;
    unsigned char input[TRANSFER_BYTES];
    int submitted;
} rsp1_slot;

struct rsp1_reader {
    rsp1_device *device;
    rsp1_sample_callback samples;
    void *context;
    int stopping;
    int in_flight;
    int error;
    int have_address;
    uint32_t next_address;
    uint32_t lost;
    int output_count;
    int16_t output[TRANSFER_BYTES / FRAME_BYTES * FRAME_SAMPLES * 2];
    rsp1_slot slots[TRANSFERS];
};

rsp1_device *rsp1_open(int fd, int generic) {
    rsp1_device *device = calloc(1, sizeof(*device));
    if (!device) return NULL;
#ifdef __ANDROID__
    device->fd = fcntl(fd, F_DUPFD_CLOEXEC, 0);
#else
    device->fd = dup(fd);
#endif
    if (device->fd < 0 || mirisdr_open_fd_profile(&device->tuner, device->fd,
            generic ? MIRISDR_HW_DEFAULT : MIRISDR_HW_SDRPLAY) < 0) {
        rsp1_close(device);
        return NULL;
    }
    mirisdr_dev_t *tuner = device->tuner;
    if (mirisdr_set_sample_format(tuner, "252_S16") < 0 ||
        mirisdr_set_bandwidth(tuner, 1536000) < 0 || tuner->android_control_error < 0) {
        rsp1_close(device);
        return NULL;
    }
    return device;
}

void rsp1_close(rsp1_device *device) {
    if (!device) return;
    if (device->tuner) mirisdr_close(device->tuner);
    if (device->fd >= 0) close(device->fd);
    free(device);
}

int rsp1_rate(rsp1_device *device, int rate) {
    if (!device->tuner || (rate != 2000000 && rate != 2400000)) return -1;
    device->tuner->android_control_error = 0;
    int result = mirisdr_set_sample_rate(device->tuner, rate);
    return result < 0 ? result : device->tuner->android_control_error;
}

int rsp1_tune(rsp1_device *device, uint32_t hz) {
    if (!device->tuner || hz < 10000 || hz > 2000000000) return -1;
    device->tuner->android_control_error = 0;
    int result = mirisdr_set_center_freq(device->tuner, hz);
    return result < 0 ? result : device->tuner->android_control_error;
}

int rsp1_gain(rsp1_device *device, int gain) {
    if (!device->tuner || gain < 0 || gain > 102) return -1;
    device->tuner->android_control_error = 0;
    int result = mirisdr_set_tuner_gain(device->tuner, gain);
    return result < 0 ? result : device->tuner->android_control_error;
}

static void publish(rsp1_reader *reader) {
    if (reader->output_count == 0) return;
    reader->samples(reader->output, reader->output_count * 2, reader->lost, reader->context);
    reader->output_count = 0;
    reader->lost = 0;
}

static void unpack(rsp1_reader *reader, unsigned char *packet, unsigned int length) {
    for (unsigned int offset = 0; offset + FRAME_BYTES <= length; offset += FRAME_BYTES) {
        unsigned char *frame = packet + offset;
        uint32_t addr = (uint32_t)frame[3] << 24 | (uint32_t)frame[2] << 16 |
                        (uint32_t)frame[1] << 8 | frame[0];
        uint32_t gap = addr - reader->next_address;
        if (reader->have_address && gap > 0 && gap < 0x80000000u) {
            publish(reader);
            reader->lost = gap;
        } else if (reader->have_address && gap >= 0x80000000u) {
            // Do not join unrelated IQ after an unexpected hardware counter reset.
            reader->error = LIBUSB_ERROR_IO;
            return;
        }
        reader->have_address = 1;
        reader->next_address = addr + FRAME_SAMPLES;
        reader->device->tuner->addr = addr;
        mirisdr_samples_convert_252_s16(reader->device->tuner, frame,
            (uint8_t *)(reader->output + reader->output_count * 2), FRAME_BYTES);
        reader->output_count += FRAME_SAMPLES;
    }
    if (length % FRAME_BYTES != 0) reader->error = LIBUSB_ERROR_IO;
}

static void LIBUSB_CALL transfer_finished(struct libusb_transfer *transfer) {
    rsp1_slot *slot = transfer->user_data;
    rsp1_reader *reader = slot->reader;
    slot->submitted = 0;
    reader->in_flight--;
    if (reader->stopping || reader->error) return;
    if (transfer->status != LIBUSB_TRANSFER_COMPLETED) {
        reader->error = transfer->status == LIBUSB_TRANSFER_NO_DEVICE ?
            LIBUSB_ERROR_NO_DEVICE : LIBUSB_ERROR_IO;
        return;
    }
    if (transfer->type == LIBUSB_TRANSFER_TYPE_ISOCHRONOUS) {
        for (int i = 0; i < transfer->num_iso_packets && !reader->error; ++i) {
            const struct libusb_iso_packet_descriptor *packet = &transfer->iso_packet_desc[i];
            if (packet->status == LIBUSB_TRANSFER_COMPLETED && packet->actual_length)
                unpack(reader, libusb_get_iso_packet_buffer_simple(transfer, i), packet->actual_length);
        }
    } else {
        unpack(reader, transfer->buffer, transfer->actual_length);
    }
    if (reader->error) return;
    publish(reader);
    reader->error = libusb_submit_transfer(transfer);
    if (!reader->error) {
        slot->submitted = 1;
        reader->in_flight++;
    }
}

static int prepare_transfers(rsp1_reader *reader, int iso) {
    libusb_device_handle *handle = reader->device->tuner->dh;
    for (int i = 0; i < TRANSFERS; ++i) {
        rsp1_slot *slot = &reader->slots[i];
        slot->reader = reader;
        slot->transfer = libusb_alloc_transfer(iso ? DEFAULT_ISO_PACKETS : 0);
        if (!slot->transfer) return LIBUSB_ERROR_NO_MEM;
        if (iso) {
            libusb_fill_iso_transfer(slot->transfer, handle, 0x81, slot->input, TRANSFER_BYTES,
                DEFAULT_ISO_PACKETS, transfer_finished, slot, DEFAULT_ISO_TIMEOUT);
            libusb_set_iso_packet_lengths(slot->transfer, ISO_BYTES);
        } else {
            libusb_fill_bulk_transfer(slot->transfer, handle, 0x81, slot->input, DEFAULT_BULK_BUFFER,
                transfer_finished, slot, DEFAULT_BULK_TIMEOUT);
        }
        int result = libusb_submit_transfer(slot->transfer);
        if (result < 0) return result;
        slot->submitted = 1;
        reader->in_flight++;
    }
    return 0;
}

static void finish_transfers(rsp1_reader *reader) {
    rsp1_device *device = reader->device;
    reader->stopping = 1;
    for (int i = 0; i < TRANSFERS; ++i)
        if (reader->slots[i].submitted) libusb_cancel_transfer(reader->slots[i].transfer);

    // Use a monotonic deadline even if the event loop repeatedly returns an error.
    struct timespec start, now;
    clock_gettime(CLOCK_MONOTONIC, &start);
    while (reader->in_flight) {
        struct timeval timeout = {0, 20000};
        libusb_handle_events_timeout(device->tuner->ctx, &timeout);
        clock_gettime(CLOCK_MONOTONIC, &now);
        if ((now.tv_sec - start.tv_sec) * 1000 +
                (now.tv_nsec - start.tv_nsec) / 1000000 >= 1500) {
            // The only retained system FD belongs to us. Closing it releases stalled URBs.
            mirisdr_close(device->tuner);
            device->tuner = NULL;
            close(device->fd);
            device->fd = -1;
            reader->error = LIBUSB_ERROR_TIMEOUT;
            break;
        }
    }
    for (int i = 0; i < TRANSFERS; ++i)
        if (reader->slots[i].transfer) libusb_free_transfer(reader->slots[i].transfer);
}

int rsp1_read(rsp1_device *device, rsp1_sample_callback samples, rsp1_poll_callback poll,
              rsp1_ready_callback ready, void *context) {
    if (!device->tuner) return LIBUSB_ERROR_NO_DEVICE;
    rsp1_reader *reader = calloc(1, sizeof(*reader));
    if (!reader) return LIBUSB_ERROR_NO_MEM;
    reader->device = device;
    reader->samples = samples;
    reader->context = context;
    int iso = libusb_set_interface_alt_setting(device->tuner->dh, 0, 1) == 0;
    int result = iso ? 0 : libusb_set_interface_alt_setting(device->tuner->dh, 0, 3);
    if (result == 0) result = prepare_transfers(reader, iso);
    if (result == 0) result = mirisdr_streaming_start(device->tuner);
    if (result == 0 && !reader->error) ready(context);
    while (!result && !reader->error && poll(context)) {
        struct timeval timeout = {0, 20000};
        result = libusb_handle_events_timeout(device->tuner->ctx, &timeout);
        if (result == LIBUSB_ERROR_INTERRUPTED) result = 0;
    }
    finish_transfers(reader);
    if (device->tuner) {
        int stop = mirisdr_streaming_stop(device->tuner);
        if (!result) result = stop;
    }
    if (reader->error) result = reader->error;
    free(reader);
    return result;
}
