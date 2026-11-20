//
// Created by lorych on 18.03.26.
//

#ifndef APP_APP_FW_UPDATE_H
#define APP_APP_FW_UPDATE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool get_update_in_progress();

void on_uart_packet_received(const uint8_t *encoded, size_t encoded_len);

#endif //APP_APP_FW_UPDATE_H