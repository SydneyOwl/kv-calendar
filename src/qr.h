#ifndef KV_QR_H
#define KV_QR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* QR Code version 10, medium error correction, in byte mode. */
enum { KV_QR_SIZE = 57, KV_QR_CAPACITY = 213 };

struct kv_qr {
    uint8_t dark[KV_QR_SIZE][KV_QR_SIZE];
};

bool kv_qr_encode(struct kv_qr *qr, const char *data, size_t length);

#endif
