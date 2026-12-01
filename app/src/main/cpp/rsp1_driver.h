#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct rsp1_device rsp1_device;
typedef void (*rsp1_sample_callback)(const int16_t *iq, int count, uint32_t lost, void *context);
typedef int (*rsp1_poll_callback)(void *context);
typedef void (*rsp1_ready_callback)(void *context);

rsp1_device *rsp1_open(int fd, int generic);
void rsp1_close(rsp1_device *device);
int rsp1_rate(rsp1_device *device, int rate);
int rsp1_tune(rsp1_device *device, uint32_t hz);
int rsp1_gain(rsp1_device *device, int gain);
int rsp1_read(rsp1_device *device, rsp1_sample_callback samples, rsp1_poll_callback poll,
              rsp1_ready_callback ready, void *context);

#ifdef __cplusplus
}
#endif
