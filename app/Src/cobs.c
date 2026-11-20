//
// Created by lorych on 17.03.26.
//

#include "../Inc/cobs.h"

#include <stdbool.h>

/**
 * Decode one COBS frame (without trailing 0x00).
 * input_len = number of encoded bytes (EXCLUDING the delimiter 0x00).

 */
cobs_status_t cobs_decode(const uint8_t *input, size_t input_len,
                          uint8_t *output, size_t *output_len,
                          size_t output_max)
{
    size_t in_index = 0;
    size_t out_index = 0;

    while (in_index < input_len) {
        uint8_t code = input[in_index++];

        if (code == 0 || in_index + code - 1 > input_len) {
            return COBS_ERR_BAD_INPUT;
        }

        // copy (code-1) bytes
        for (uint8_t i = 1; i < code; i++) {
            if (out_index >= output_max) {
                return COBS_ERR_OVERFLOW;
            }
            output[out_index++] = input[in_index++];
        }

        // insert zero if code != 0xFF and not at end
        if (code != 0xFF && in_index < input_len) {
            if (out_index >= output_max) {
                return COBS_ERR_OVERFLOW;
            }
            output[out_index++] = 0x00;
        }
    }

    *output_len = out_index;
    return COBS_OK;
}

cobs_status_t cobs_encode(const uint8_t *input, size_t length,
                        uint8_t *output, size_t *out_len,
                        size_t output_max)
{
    size_t read_index = 0;
    size_t write_index = 0;
    size_t code_index = 0;
    uint8_t code = 1;

    if (output_max == 0) {
        return COBS_ERR_BAD_INPUT;
    }

    output[write_index++] = 0; // placeholder for first code

    while (read_index < length) {
        if (input[read_index] == 0) {
            output[code_index] = code;
            code_index = write_index;
            if (write_index >= output_max) {
                return COBS_ERR_OVERFLOW;
            }
            output[write_index++] = 0; // placeholder for next code
            code = 1;
            read_index++;
        } else {
            if (write_index >= output_max) {
                return COBS_ERR_OVERFLOW;
            }
            output[write_index++] = input[read_index++];
            code++;
            if (code == 0xFF) {
                output[code_index] = code;
                code_index = write_index;
                if (write_index >= output_max) {
                    return COBS_ERR_OVERFLOW;
                }
                output[write_index++] = 0; // placeholder
                code = 1;
            }
        }
    }

    output[code_index] = code;
    *out_len = write_index;
    return COBS_OK;
}