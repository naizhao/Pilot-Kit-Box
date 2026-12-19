#pragma once
#include "freertos/FreeRTOS.h"

/* The capture harness invokes page callbacks serially. */
typedef struct { int unused; } StaticSemaphore_t;

static inline SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t *storage)
{
    return storage;
}

static inline BaseType_t xSemaphoreTake(SemaphoreHandle_t handle, TickType_t wait)
{
    (void)wait;
    return handle != 0 ? pdTRUE : pdFALSE;
}

static inline BaseType_t xSemaphoreGive(SemaphoreHandle_t handle)
{
    return handle != 0 ? pdTRUE : pdFALSE;
}
