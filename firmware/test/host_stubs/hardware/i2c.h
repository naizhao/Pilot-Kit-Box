#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
typedef struct i2c_inst i2c_inst_t;
#define i2c1 ((i2c_inst_t *)1)
unsigned i2c_init(i2c_inst_t *bus,unsigned hz);
int i2c_write_timeout_us(i2c_inst_t *bus,uint8_t addr,const uint8_t *src,size_t n,bool nostop,unsigned timeout);
int i2c_read_timeout_us(i2c_inst_t *bus,uint8_t addr,uint8_t *dst,size_t n,bool nostop,unsigned timeout);
