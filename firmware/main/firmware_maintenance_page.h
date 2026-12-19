#pragma once
#include <stdbool.h>
#include <stdint.h>

/* V5-only entry from the existing advanced settings page. */
void pk_firmware_maintenance_page_open(void);
void pk_firmware_maintenance_page_render(uint16_t *framebuffer);
bool pk_firmware_maintenance_page_touch(int x, int y);
