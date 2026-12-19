#pragma once
#include "fw_update_protocol.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef void (*bundle_reply_fn)(uint8_t, const uint8_t *, size_t);
void bundle_peer_init(bundle_reply_fn reply);
void bundle_peer_cap(void);
bool bundle_peer_send(uint8_t type, const uint8_t *payload, size_t n);
void bundle_peer_drop_chunk_ack(void);
void bundle_peer_corrupt_crc(void);
void bundle_peer_assert_image(uint8_t target, const uint8_t *data, size_t n);
unsigned bundle_peer_duplicate_chunks(void);
unsigned bundle_peer_commits(void);
unsigned bundle_peer_begins(void);
void bundle_peer_tick(uint32_t now_ms);
