#ifndef KIRA_VIRTIO_GPU_H
#define KIRA_VIRTIO_GPU_H
#include <stdint.h>
/* Экран virtio-gpu (2D) по PCI. 0 - экран поднят и подключён к fb (fb_attach_linear); <0 - устройства нет/отказ. */
int virtio_gpu_probe(void);
/* Active built-in VirtIO GPU only; firmware modes are not changed. */
int virtio_gpu_mode_available(void);
/* On success the matching buffer is already on scanout; caller must switch
   its CPU framebuffer atomically with the UI on the display thread.
   -1: old state known, -2: device state uncertain, submissions stopped. */
int virtio_gpu_set_mode(unsigned w, unsigned h, uint64_t* phys, void** pixels);
#endif
