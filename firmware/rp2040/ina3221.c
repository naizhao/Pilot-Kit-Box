#include "ina3221.h"
#include "pico/stdlib.h"
#include "hardware/i2c.h"
#include <string.h>
#define INA_ADDR 0x40u
#define INA_CONFIG 0x5127u /* CH1/3, no averaging, 1.1ms shunt/bus, continuous. */
#define INA_TIMEOUT_US 1000u
static bool read_reg(uint8_t reg,uint16_t *value)
{
    uint8_t bytes[2];
    if(i2c_write_timeout_us(i2c1,INA_ADDR,&reg,1,true,INA_TIMEOUT_US)!=1 ||
       i2c_read_timeout_us(i2c1,INA_ADDR,bytes,2,false,INA_TIMEOUT_US)!=2) return false;
    *value=(uint16_t)((uint16_t)bytes[0]<<8)|bytes[1];
    return true;
}
static int32_t signed_code(uint16_t raw)
{
    /* Explicit sign extension avoids implementation-defined unsigned->signed casts. */
    int32_t code=(int32_t)(raw>>3);
    return code&0x1000 ? code-0x2000 : code;
}
static ina3221_channel_t convert(uint16_t shunt,uint16_t bus)
{
    const int32_t s=signed_code(shunt),b=signed_code(bus);
    return (ina3221_channel_t){.current_ua=s*80,.bus_mv=b*8,
        .full_scale=s==4095 || s==-4096 || b==4095 || b==-4096};
}
ina3221_status_t ina3221_init(ina3221_t *d)
{
    if(!d) return INA3221_NOT_INITIALIZED;
    memset(d,0,sizeof(*d));
    i2c_init(i2c1,400000u);
    gpio_set_function(22,GPIO_FUNC_I2C);gpio_disable_pulls(22);
    gpio_set_function(23,GPIO_FUNC_I2C);gpio_disable_pulls(23);
    uint16_t manufacturer,die,config;
    if(!read_reg(0xfe,&manufacturer) || !read_reg(0xff,&die)) return INA3221_IO_ERROR;
    if(manufacturer!=0x5449 || die!=0x3220) return INA3221_ID_MISMATCH;
    const uint8_t write[]={0,(uint8_t)(INA_CONFIG>>8),(uint8_t)INA_CONFIG};
    if(i2c_write_timeout_us(i2c1,INA_ADDR,write,sizeof write,false,INA_TIMEOUT_US)!=(int)sizeof write ||
       !read_reg(0,&config) || config!=INA_CONFIG) return INA3221_IO_ERROR;
    d->initialized=true;
    return INA3221_VALID;
}
ina3221_status_t ina3221_read(ina3221_t *d,ina3221_sample_t *out)
{
    if(!out) return INA3221_NOT_INITIALIZED;
    memset(out,0,sizeof(*out));
    if(!d || !d->initialized) return INA3221_NOT_INITIALIZED;
    static const uint8_t regs[]={0x0f,1,2,5,6};
    uint16_t value;
    if(!read_reg(regs[d->phase],&value)) { d->phase=0;return INA3221_IO_ERROR; }
    if(d->phase==0) {
        if(!(value&1u)) return INA3221_NOT_READY;
        d->started_ms=(uint32_t)(time_us_64()/1000u);
    } else d->raw[d->phase-1]=value;
    if(++d->phase<5) return INA3221_PENDING;
    d->phase=0;
    out->j2=convert(d->raw[0],d->raw[1]);
    out->j6=convert(d->raw[2],d->raw[3]);
    out->sample_ms=d->started_ms;
    if(out->j2.full_scale || out->j6.full_scale) return INA3221_FULL_SCALE;
    out->valid=true;
    return INA3221_VALID;
}
