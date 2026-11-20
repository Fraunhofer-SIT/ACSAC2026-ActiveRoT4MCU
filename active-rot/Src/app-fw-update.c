//
// Created by lorych on 18.03.26.
//

#include "../Inc/app-fw-update.h"
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include "cobs.h"
#include "flash-driver.h"
#include "uart_handler.h"
#include "hmac_sha256.h"
#include "stm32l476xx.h"
#include "core_cm4.h"
#include "cycle-measurements.h"
#include "main.h"
#include "transition_handler.h"
#include "config/addresses/conf-addr.h"
#include "config/eval-config.h"

// -----------------------------------------------------------------------------
// Protocol constants (must match Python side)
// -----------------------------------------------------------------------------

#define MSG_CMD_UPDATE   0x01
#define MSG_CMD_ACCEPT   0x02
#define MSG_CMD_REJECT   0x03
#define MSG_CMD_SEND_CYLCLES 0x04
#define MSG_DATA         0x10
#define MSG_DATA_ACK     0x11
#define MSG_DATA_NACK    0x12
#define MSG_DATA_FINISH  0x13
#define MSG_DATA_DEBUG   0x20

#define HMAC_LEN         32
#define MAX_CHUNK_SIZE   256
#define MAX_MESSAGE_LEN  (1 + 4 + 2 + MAX_CHUNK_SIZE + HMAC_LEN) // type + seq + len + data + hmac (only used for MSG_DATA packets, layout is specific to type)

// Adjust to your flash size
#define MAX_FIRMWARE_SIZE  (100 * 1024UL)

// Shared secret must match the PC-side script
static const uint8_t SHARED_KEY[] = "replace-with-your-32-byte-secret-key";

// -----------------------------------------------------------------------------
// Update state
// -----------------------------------------------------------------------------

typedef struct {
    bool     in_progress;
    uint32_t expected_seq;
    uint32_t firmware_size;
    uint32_t received_bytes;
    uint8_t  cmd_nonce[8];
} update_state_t;

static update_state_t g_update_state;

bool get_update_in_progress() {
    return g_update_state.in_progress;
}

// -----------------------------------------------------------------------------
// HMAC verification & message helpers
// -----------------------------------------------------------------------------

// Verify HMAC and return pointers into 'msg' on success
static bool verify_message(const uint8_t *msg, size_t len,
                           uint8_t *out_type,
                           const uint8_t **out_payload,
                           size_t *out_payload_len)
{
    if (len < 1 + HMAC_LEN) {
        return false;
    }

    size_t mac_offset = len - HMAC_LEN;
    const uint8_t *mac = msg + mac_offset;

    uint8_t calc_mac[HMAC_LEN];
    hmac_sha256(SHARED_KEY, sizeof(SHARED_KEY) - 1,
                msg, mac_offset, calc_mac, 32);

    if (memcmp(calc_mac, mac, HMAC_LEN) != 0) {
        return false;
    }

    *out_type       = msg[0];
    *out_payload    = msg + 1;
    *out_payload_len = mac_offset - 1;
    return true;
}

static void send_signed_packet(uint8_t msg_type,
                               const uint8_t *payload,
                               size_t payload_len)
{
    uint8_t msg[MAX_CHUNK_SIZE + HMAC_LEN + 16]; // +margin
    uint8_t encoded[MAX_MESSAGE_LEN + 16];
    size_t msg_len, encoded_len;

    if (payload_len > MAX_CHUNK_SIZE + 16) {
        return; // defensive, should not happen
    }

    msg[0] = msg_type;
    encoded[0] = msg_type;
    if (payload_len > 0 && payload != NULL) {
        memcpy(&msg[1], payload, payload_len);
    }

    // HMAC over [msg_type || payload]
    hmac_sha256(SHARED_KEY, sizeof(SHARED_KEY) - 1,
                msg, 1 + payload_len,
                &msg[1 + payload_len], 32);
    msg_len = 1 + payload_len + HMAC_LEN;

    if (cobs_encode(msg+1, msg_len-1,
                        encoded+1, &encoded_len, sizeof(encoded)) != COBS_OK) {
        return;
    }
    encoded_len++;

    // Append 0x00 delimiter as done on PC side
    if (encoded_len < sizeof(encoded)) {
        encoded[encoded_len++] = 0x00;
    }

    uart_transmit_data(encoded, encoded_len);
}

// -----------------------------------------------------------------------------
// Little-endian helpers
// -----------------------------------------------------------------------------

static uint32_t read_u32_le(const uint8_t *p)
{
    return ((uint32_t)p[0]) |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint16_t read_u16_le(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static void write_u32_le(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

// -----------------------------------------------------------------------------
// Message handlers
// -----------------------------------------------------------------------------

extern uint16_t full_frame_size;

static void handle_cmd_update(const uint8_t *payload, size_t payload_len)
{
    if (payload_len != 8 + 4) {
        // invalid payload size, ignore
        return;
    }

    const uint8_t *nonce = payload;
    uint32_t fw_size = read_u32_le(payload + 8);

    // Simple checks: size and current state
    if (fw_size == 0 || fw_size > MAX_FIRMWARE_SIZE || g_update_state.in_progress) {
        // Reject
        send_signed_packet(MSG_CMD_REJECT, nonce, 8);
        return;
    }

    // Initialize update state
    memset(&g_update_state, 0, sizeof(g_update_state));
    g_update_state.in_progress    = true;
    g_update_state.expected_seq   = 0;
    g_update_state.firmware_size  = fw_size;
    g_update_state.received_bytes = 0;
    memcpy(g_update_state.cmd_nonce, nonce, 8);

    // Accept, echo nonce back
    send_signed_packet(MSG_CMD_ACCEPT, nonce, 8);

    //enter_update_mode();
    //full_frame_size = 0;
    //eraseFlashSections((uint8_t*) APP_CODE_START, APP_CODE_SIZE);
    //update_idle_loop();
}

static void handle_data(const uint8_t *payload, size_t payload_len)
{
    if (payload_len < 4 + 2) {
        return; // invalid
    }

    uint32_t seq = read_u32_le(payload);
    uint16_t data_len = read_u16_le(payload + 4);

    if (payload_len != (size_t)(4 + 2 + data_len)) {
        return; // invalid packet length
    }

    const uint8_t *data = payload + 6;

    uint8_t ack_payload[4];
    write_u32_le(ack_payload, seq);

    // Basic state checks
    if (!g_update_state.in_progress ||
        seq != g_update_state.expected_seq ||
        data_len == 0 ||
        (g_update_state.received_bytes + data_len) > g_update_state.firmware_size) {

        // NACK with seq
        send_signed_packet(MSG_DATA_NACK, ack_payload, sizeof(ack_payload));
        return;
    }

    // Write to flash at offset = received_bytes
    uint32_t offset = g_update_state.received_bytes;

    if (offset == 0)
        eraseFlashSections((uint8_t*) APP_CODE_START, APP_CODE_SIZE);

    if (writeArrayIntoFlash(data, data_len, (uint8_t*) APP_CODE_START + offset) != 0) {
        // Flash error
        send_signed_packet(MSG_DATA_NACK, ack_payload, sizeof(ack_payload));
        return;
    }

    // Update state
    g_update_state.received_bytes += data_len;
    g_update_state.expected_seq++;

    // ACK
    send_signed_packet(MSG_DATA_ACK, ack_payload, sizeof(ack_payload));

    // If we have received all bytes, finalize
    if (g_update_state.received_bytes >= g_update_state.firmware_size) {
        g_update_state.in_progress = false;
#ifndef MEASURE_UART_SCREENING_CYCLES // Do not reboot if evaluation is performed, as rebooting would erase measured cycles.
        NVIC_SystemReset();
#endif

    }
}

// -----------------------------------------------------------------------------
// UART packet callback (entry point)
// -----------------------------------------------------------------------------

// This is called by your UART layer when a full COBS-encoded frame (without the
// trailing 0x00) has been received.
void on_uart_packet_received(const uint8_t *encoded, size_t encoded_len)
{
    uint8_t decoded[MAX_MESSAGE_LEN];
    size_t decoded_len = 0;

    // COBS decode
    if (cobs_decode(encoded, encoded_len,
                     decoded, &decoded_len,
                     sizeof(decoded)) != COBS_OK) {
        return; // invalid COBS, ignore
    }

    // Verify HMAC and parse message
    uint8_t msg_type = decoded[0];
    const uint8_t *payload;
    size_t payload_len;

#if defined(MEASURE_UART_SCREENING_CYCLES)
    uint32_t start;
    uint32_t end;
#endif

    switch (msg_type) {
        case MSG_CMD_UPDATE:
            if (!verify_message(decoded, decoded_len,
                        &msg_type, &payload, &payload_len)) {
                // invalid HMAC or format, ignore
                return;
            }
#if defined(MEASURE_UART_SCREENING_CYCLES)
            start = DWT->CYCCNT;
#endif
            handle_cmd_update(payload, payload_len);
#if defined(MEASURE_UART_SCREENING_CYCLES)
            end = DWT->CYCCNT;
            isr_cycles_start += (end - start);
            isr_cycles_task_start += (end - start);
#endif
            break;

        case MSG_DATA:
            if (!verify_message(decoded, decoded_len,
                        &msg_type, &payload, &payload_len)) {
                // invalid HMAC or format, ignore
                return;
            }
#if defined(MEASURE_UART_SCREENING_CYCLES)
            start = DWT->CYCCNT;
#endif
            handle_data(payload, payload_len);
#if defined(MEASURE_UART_SCREENING_CYCLES)
            end = DWT->CYCCNT;
            isr_cycles_start += (end - start);
            isr_cycles_task_start += (end - start);
#endif
            break;

#if defined(MEASURE_INTERRUPT_DELEGATION_CYCLES) || defined(MEASURE_SERVICE_CALL_CYCLES) || defined(MEASURE_UART_SCREENING_CYCLES) || defined(MEASURE_TICK_CYCLES)
        case MSG_CMD_SEND_CYLCLES:
            send_cycles();
            send_signed_packet(MSG_DATA_FINISH, "Finish", 7);
            break;
#endif

        default:
            // Unknown / unhandled message type
            break;
    }
}