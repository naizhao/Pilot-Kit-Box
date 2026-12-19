#pragma once
#include "esp_attr.h"

/* LCD 帧缓冲独立分配。LVGL 软件对象池只在任务上下文使用。 */
#define LV_ATTRIBUTE_LARGE_RAM_ARRAY EXT_RAM_BSS_ATTR
