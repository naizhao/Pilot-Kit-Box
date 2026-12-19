/* Actual INA3221 register transactions and V5.3 scaling, no physical bus claim.
 * cc -std=c11 -Wall -Wextra -Werror -O2 \
 *   -I firmware/test/host_stubs -I firmware/rp2040 \
 *   -o /tmp/test_ina3221 firmware/test/test_ina3221.c \
 *   firmware/rp2040/ina3221.c && /tmp/test_ina3221
 */
#include "ina3221.h"
#include "hardware/i2c.h"
#include "pico/stdlib.h"
#include <assert.h>
#include <stdio.h>
static uint16_t regs[256];
static uint8_t pointer;
static int io_calls, fail_call, reg_reads[256];
static unsigned gpio_function_mask, gpio_pull_mask;
static uint64_t now=120000;
uint64_t time_us_64(void) { return now; }
unsigned i2c_init(i2c_inst_t *bus,unsigned hz) { assert(bus==i2c1 && hz==400000);return hz; }
void gpio_set_function(unsigned p,int f) { assert(f==GPIO_FUNC_I2C);gpio_function_mask|=1u<<p; }
void gpio_disable_pulls(unsigned p) { gpio_pull_mask|=1u<<p; }
int i2c_write_timeout_us(i2c_inst_t *bus,uint8_t addr,const uint8_t *p,size_t n,bool nostop,unsigned timeout) {
    assert(bus==i2c1 && addr==0x40 && timeout==1000);io_calls++;
    if(io_calls==fail_call) return -1;
    pointer=p[0];
    assert((n==1 && nostop) || (n==3 && !nostop));
    if(n==3) regs[pointer]=(uint16_t)((uint16_t)p[1]<<8)|p[2];
    return (int)n;
}
int i2c_read_timeout_us(i2c_inst_t *bus,uint8_t addr,uint8_t *p,size_t n,bool nostop,unsigned timeout) {
    assert(bus==i2c1 && addr==0x40 && n==2 && !nostop && timeout==1000);io_calls++;
    if(io_calls==fail_call) return 1; /* Short transfers are failures too. */
    p[0]=(uint8_t)(regs[pointer]>>8);p[1]=(uint8_t)regs[pointer];reg_reads[pointer]++;
    if(pointer==0x0f) regs[pointer]&=(uint16_t)~1u;
    return 2;
}
static ina3221_status_t cycle(ina3221_t *d,ina3221_sample_t *s) {
    ina3221_status_t status=INA3221_PENDING;
    for(int i=0;i<5 && status==INA3221_PENDING;i++) {
        int before=io_calls;status=ina3221_read(d,s);assert(io_calls-before<=2);now+=1000;
    }
    return status;
}
int main(void) {
    ina3221_t d={0};ina3221_sample_t s;
    assert(ina3221_read(&d,&s)==INA3221_NOT_INITIALIZED && !s.valid);
    regs[0xfe]=0x5449;regs[0xff]=0x3220;
    assert(ina3221_init(&d)==INA3221_VALID);
    assert(regs[0]==0x5127 && gpio_function_mask==((1u<<22)|(1u<<23)) && gpio_pull_mask==gpio_function_mask);
    assert(ina3221_read(&d,&s)==INA3221_NOT_READY && !s.valid);
    regs[0x0f]=1;regs[1]=0x2710;regs[2]=0x0ce0;regs[5]=0xc180;regs[6]=0x0c80;
    uint32_t expected_ms=(uint32_t)(now/1000);
    assert(cycle(&d,&s)==INA3221_VALID && s.valid);
    assert(s.j2.current_ua==100000 && s.j2.bus_mv==3296);
    assert(s.j6.current_ua==-160000 && s.j6.bus_mv==3200);
    assert(s.sample_ms==expected_ms && !reg_reads[3] && !reg_reads[4]);
    assert(ina3221_read(&d,&s)==INA3221_NOT_READY && !s.valid);
    regs[0x0f]=1;regs[1]=0x7ff8;
    assert(cycle(&d,&s)==INA3221_FULL_SCALE && !s.valid && s.j2.full_scale);
    regs[0x0f]=1;regs[1]=0;regs[5]=0x8000;
    assert(cycle(&d,&s)==INA3221_FULL_SCALE && !s.valid && s.j6.full_scale);
    regs[0x0f]=1;regs[5]=0;regs[6]=0xfff8;
    assert(cycle(&d,&s)==INA3221_VALID && s.valid && s.j6.bus_mv==-8);
    regs[0x0f]=1;fail_call=io_calls+4;
    assert(cycle(&d,&s)==INA3221_IO_ERROR && !s.valid);
    fail_call=0;
    assert(ina3221_read(&d,&s)==INA3221_NOT_READY && !s.valid);
    for(int transfer=1;transfer<=10;transfer++) {
        regs[0x0f]=1;fail_call=io_calls+transfer;
        assert(cycle(&d,&s)==INA3221_IO_ERROR && !s.valid);
        fail_call=0;
    }
    for(int transfer=1;transfer<=7;transfer++) {
        fail_call=io_calls+transfer;
        assert(ina3221_init(&d)==INA3221_IO_ERROR);
        assert(ina3221_read(&d,&s)==INA3221_NOT_INITIALIZED && !s.valid);
        fail_call=0;
    }
    regs[0xfe]=0;
    assert(ina3221_init(&d)==INA3221_ID_MISMATCH);
    assert(ina3221_read(&d,&s)==INA3221_NOT_INITIALIZED && !s.valid);
    puts("INA3221 transactions: PASS");return 0;
}
