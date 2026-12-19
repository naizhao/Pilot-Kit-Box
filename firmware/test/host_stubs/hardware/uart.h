#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#define uart0 ((void *)1)
#define GPIO_FUNC_UART 2
void uart_init(void *uart, unsigned baud);
bool uart_is_readable(void *uart);
int uart_getc(void *uart);
void uart_write_blocking(void *uart,const uint8_t *data,size_t length);

void uart_tx_wait_blocking(void *uart);
