//
// Created by lorych on 17.03.26.
//

#ifndef ACTIVE_ROT_COBS_H
#define ACTIVE_ROT_COBS_H
#include <stddef.h>
#include <stdint.h>

typedef enum {
    COBS_OK = 0,
    COBS_ERR_OVERFLOW,
    COBS_ERR_BAD_INPUT
} cobs_status_t;

cobs_status_t cobs_decode(const uint8_t *input, size_t input_len,
                          uint8_t *output, size_t *output_len,
                          size_t output_max);

cobs_status_t cobs_encode(const uint8_t *input,
                              size_t length, uint8_t *output,
                              size_t *out_len, size_t output_max);

#endif //ACTIVE_ROT_COBS_H