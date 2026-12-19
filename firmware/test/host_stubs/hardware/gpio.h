#pragma once
/* host_stubs/hardware/gpio.h — 见 pico/stdlib.h：只声明，测试自己实现。 */
#include <stdint.h>

#define GPIO_FUNC_PWM 4
#define GPIO_FUNC_I2C 3

void gpio_set_function(unsigned int gpio, int fn);

#include <stdbool.h>
#define GPIO_OUT true
void gpio_init(unsigned gpio);
void gpio_put(unsigned gpio, bool value);
void gpio_set_dir(unsigned gpio, bool out);
void gpio_put_masked(uint32_t mask, uint32_t value);

#define GPIO_IN false
enum gpio_drive_strength { GPIO_DRIVE_STRENGTH_2MA=0, GPIO_DRIVE_STRENGTH_4MA, GPIO_DRIVE_STRENGTH_8MA, GPIO_DRIVE_STRENGTH_12MA };
void gpio_set_drive_strength(unsigned gpio, enum gpio_drive_strength strength);
void gpio_disable_pulls(unsigned gpio);

#define GPIO_IRQ_EDGE_FALL 4u
typedef void (*gpio_irq_callback_t)(unsigned gpio,uint32_t events);
void gpio_set_irq_enabled_with_callback(unsigned gpio,uint32_t events,bool enabled,gpio_irq_callback_t callback);
void gpio_set_irq_enabled(unsigned gpio,uint32_t events,bool enabled);
int gpio_get(unsigned gpio);

void gpio_pull_down(unsigned gpio);
