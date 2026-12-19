#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

bool pk_airband_remote_start(void);
void pk_airband_remote_reset(void);
bool pk_airband_remote_request(const uint8_t *bytes, size_t length, uint16_t mtu);
size_t pk_airband_remote_response(uint8_t out[245]);
