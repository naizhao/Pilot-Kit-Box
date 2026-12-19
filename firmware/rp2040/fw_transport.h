#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "rp_cc13xx_codec.h"
bool fw_transport_start(void);
void fw_transport_poll(void);
void fw_transport_peer(const rp_cc13xx_hello_t *hello,bool linked,uint32_t hello_generation);
