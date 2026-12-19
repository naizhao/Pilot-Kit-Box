#include "rp_self_flash.h"
#include "cc13_bsl_proto.h"
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#define RP_FLASH_PAGE 256u
#define RP_FLASH_SECTOR 4096u
#define RP_XIP_BASE UINT32_C(0x10000000)
#define RP_RAM_BASE UINT32_C(0x20000000)
#define RP_RAM_END UINT32_C(0x20042000)
static uint32_t read_le32(const uint8_t *p) {
    return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);
}
static uint32_t boot2_crc(const uint8_t *p) {
    /* SDK boot_stage2/pad_checksum: non-reflected CRC32, initial all ones. */
    uint32_t crc=UINT32_MAX;
    for(unsigned i=0;i<252;i++) {
        crc^=(uint32_t)p[i]<<24;
        for(unsigned b=0;b<8;b++) crc=(crc<<1)^((crc&UINT32_C(0x80000000))?UINT32_C(0x04c11db7):0);
    }
    return crc;
}
rp_self_flash_status_t rp_self_flash_plan(uint32_t logical_len,uint32_t flash_capacity,
    uint32_t ram_budget,uint32_t crc32,rp_self_flash_plan_t *out) {
    if(!out) return RP_SELF_FLASH_ERR_STATE;
    if(logical_len<RP_FLASH_PAGE+8u) return RP_SELF_FLASH_ERR_IMAGE;
    if(logical_len>UINT32_MAX-(RP_FLASH_SECTOR-1u)) return RP_SELF_FLASH_ERR_SIZE;
    const uint32_t program=(logical_len+RP_FLASH_PAGE-1u)&~(RP_FLASH_PAGE-1u);
    const uint32_t erase=(logical_len+RP_FLASH_SECTOR-1u)&~(RP_FLASH_SECTOR-1u);
    if(erase>flash_capacity) return RP_SELF_FLASH_ERR_SIZE;
    if(program>ram_budget || ram_budget-program<RP_FLASH_PAGE-1u) return RP_SELF_FLASH_ERR_RAM;
    *out=(rp_self_flash_plan_t){logical_len,program,erase,crc32};return RP_SELF_FLASH_OK;
}
rp_self_flash_status_t rp_self_flash_begin(rp_self_flash_t *f,uint32_t logical_len,
    uint32_t flash_capacity,uint32_t ram_budget,uint32_t crc32) {
    if(!f || f->allocation) return RP_SELF_FLASH_ERR_STATE;
    rp_self_flash_plan_t plan;
    const rp_self_flash_status_t result=rp_self_flash_plan(logical_len,flash_capacity,ram_budget,crc32,&plan);
    if(result!=RP_SELF_FLASH_OK) return result;
    void *allocation=malloc((size_t)plan.program_len+RP_FLASH_PAGE-1u);
    if(!allocation) return RP_SELF_FLASH_ERR_RAM;
    f->allocation=allocation;f->buffer=(uint8_t *)(((uintptr_t)allocation+RP_FLASH_PAGE-1u)&~(uintptr_t)(RP_FLASH_PAGE-1u));
    f->plan=plan;f->received=0;memset(f->buffer,0xff,plan.program_len);return RP_SELF_FLASH_OK;
}
rp_self_flash_status_t rp_self_flash_feed(rp_self_flash_t *f,uint32_t offset,const uint8_t *data,size_t n) {
    if(!f || !f->buffer || !data || !n) return RP_SELF_FLASH_ERR_STATE;
    if(offset>f->plan.logical_len || n>f->plan.logical_len-offset) return RP_SELF_FLASH_ERR_SIZE;
    if(offset<f->received && n<=f->received-offset)
        return memcmp(f->buffer+offset,data,n)?RP_SELF_FLASH_ERR_SEQUENCE:RP_SELF_FLASH_OK;
    if(offset!=f->received) return RP_SELF_FLASH_ERR_SEQUENCE;
    memcpy(f->buffer+offset,data,n);f->received+=(uint32_t)n;return RP_SELF_FLASH_OK;
}
rp_self_flash_status_t rp_self_flash_verify(const rp_self_flash_t *f) {
    if(!f || !f->buffer) return RP_SELF_FLASH_ERR_STATE;
    if(f->received!=f->plan.logical_len) return RP_SELF_FLASH_ERR_INCOMPLETE;
    if(cc13_bsl_crc32(f->buffer,f->plan.program_len)!=f->plan.crc32) return RP_SELF_FLASH_ERR_CRC;
    for(uint32_t i=f->plan.logical_len;i<f->plan.program_len;i++) if(f->buffer[i]!=0xff) return RP_SELF_FLASH_ERR_IMAGE;
    if(boot2_crc(f->buffer)!=read_le32(f->buffer+252)) return RP_SELF_FLASH_ERR_IMAGE;
    const uint32_t sp=read_le32(f->buffer+256),pc=read_le32(f->buffer+260);
    if(sp<=RP_RAM_BASE || sp>RP_RAM_END || (sp&7u) || !(pc&1u) ||
       pc<RP_XIP_BASE+RP_FLASH_PAGE || pc-RP_XIP_BASE>=f->plan.logical_len) return RP_SELF_FLASH_ERR_IMAGE;
    return RP_SELF_FLASH_OK;
}
void rp_self_flash_dispose(rp_self_flash_t *f) {
    if(f) {free(f->allocation);memset(f,0,sizeof(*f));}
}
#ifndef RP_SELF_FLASH_HOST_TEST
#include "pico/stdlib.h"
#include "pico/bootrom.h"
#include "pico/multicore.h"
#include "hardware/dma.h"
#include "board_pins.h"
#include "hardware/sync.h"
#include "hardware/structs/watchdog.h"
#include "hardware/structs/psm.h"
#include "hardware/regs/watchdog.h"
#include "hardware/regs/psm.h"
typedef struct {
    rom_connect_internal_flash_fn connect;
    rom_flash_exit_xip_fn exit_xip;
    rom_flash_range_erase_fn erase;
    rom_flash_range_program_fn program;
    rom_flash_flush_cache_fn flush;
    rom_flash_enter_cmd_xip_fn enter_xip;
    rom_reset_usb_boot_fn usb_boot;
} rp_self_flash_rom_t;
/* This is the complete post-erase execution closure: RAM instructions/literals,
 * SRAM buffer/stack, prevalidated ROM calls and MMIO. Never returns to the old app. */
static void __attribute__((noreturn,noinline)) __not_in_flash_func(rp_self_flash_tail)(
    const uint8_t *buffer,uint32_t program_len,uint32_t erase_len,const rp_self_flash_rom_t *rom) {
    rom->connect();rom->exit_xip();rom->erase(0,erase_len,65536u,0xd8u);
    rom->program(0,buffer,program_len);rom->flush();rom->enter_xip();
    const volatile uint8_t *written=(const volatile uint8_t *)RP_XIP_BASE;
    for(uint32_t i=0;i<program_len;i++) if(written[i]!=buffer[i]) {
        rom->usb_boot(0,0); /* Verification failure goes directly to ROM recovery. */
        for(;;) __asm volatile("wfi");
    }
    /* Same reset mask as SDK watchdog.c; do not call its flash-resident wrapper. */
    psm_hw->wdsel=PSM_WDSEL_BITS&~(PSM_WDSEL_ROSC_BITS|PSM_WDSEL_XOSC_BITS);
    watchdog_hw->scratch[4]=0;
    watchdog_hw->ctrl=WATCHDOG_CTRL_TRIGGER_BITS;
    for(;;) __asm volatile("wfi");
}
static bool rom_pointer_valid(uintptr_t p) {return (p&1u) && p>=0x11u && p<0x4000u;}
#endif
rp_self_flash_status_t rp_self_flash_prepare_execution(const rp_self_flash_t *f) {
    const rp_self_flash_status_t result=rp_self_flash_verify(f);
    if(result!=RP_SELF_FLASH_OK) return result;
#ifdef RP_SELF_FLASH_HOST_TEST
    extern void rp_self_flash_test_prepare(void);
    rp_self_flash_test_prepare();
#else
    /* No new antenna power can be enabled after this point. All app execution
     * gates must already be frozen by the transfer COMMIT state. */
    gpio_put(PIN_V5_BIAS_J2_EN,0);gpio_put(PIN_V5_BIAS_J6_EN,0);
    gpio_set_irq_enabled(PIN_V5_BIAS_J2_FAULT,GPIO_IRQ_EDGE_FALL,false);
    gpio_set_irq_enabled(PIN_V5_BIAS_J6_FAULT,GPIO_IRQ_EDGE_FALL,false);
    multicore_reset_core1();
    for(unsigned channel=0;channel<NUM_DMA_CHANNELS;channel++) dma_channel_abort(channel);
#endif
    return RP_SELF_FLASH_OK;
}
rp_self_flash_status_t rp_self_flash_execute(rp_self_flash_t *f) {
    const rp_self_flash_status_t result=rp_self_flash_verify(f);
    if(result!=RP_SELF_FLASH_OK) return result;
#ifdef RP_SELF_FLASH_HOST_TEST
    return RP_SELF_FLASH_ERR_UNSUPPORTED;
#else
    const uintptr_t data=(uintptr_t)f->buffer;
    if(f->plan.erase_len>PICO_FLASH_SIZE_BYTES || data<RP_RAM_BASE ||
       data>RP_RAM_END || f->plan.program_len>RP_RAM_END-data) return RP_SELF_FLASH_ERR_RAM;
    rp_self_flash_rom_t rom;
    rom.connect=(rom_connect_internal_flash_fn)rom_func_lookup_inline(ROM_FUNC_CONNECT_INTERNAL_FLASH);
    rom.exit_xip=(rom_flash_exit_xip_fn)rom_func_lookup_inline(ROM_FUNC_FLASH_EXIT_XIP);
    rom.erase=(rom_flash_range_erase_fn)rom_func_lookup_inline(ROM_FUNC_FLASH_RANGE_ERASE);
    rom.program=(rom_flash_range_program_fn)rom_func_lookup_inline(ROM_FUNC_FLASH_RANGE_PROGRAM);
    rom.flush=(rom_flash_flush_cache_fn)rom_func_lookup_inline(ROM_FUNC_FLASH_FLUSH_CACHE);
    rom.enter_xip=(rom_flash_enter_cmd_xip_fn)rom_func_lookup_inline(ROM_FUNC_FLASH_ENTER_CMD_XIP);
    rom.usb_boot=(rom_reset_usb_boot_fn)rom_func_lookup_inline(ROM_FUNC_RESET_USB_BOOT);
    if(!rom_pointer_valid((uintptr_t)rom.connect) || !rom_pointer_valid((uintptr_t)rom.exit_xip) ||
       !rom_pointer_valid((uintptr_t)rom.erase) || !rom_pointer_valid((uintptr_t)rom.program) ||
       !rom_pointer_valid((uintptr_t)rom.flush) || !rom_pointer_valid((uintptr_t)rom.enter_xip) ||
       !rom_pointer_valid((uintptr_t)rom.usb_boot)) return RP_SELF_FLASH_ERR_UNSUPPORTED;
    const rp_self_flash_status_t prepared=rp_self_flash_prepare_execution(f);
    if(prepared!=RP_SELF_FLASH_OK) return prepared;
    (void)save_and_disable_interrupts();
    rp_self_flash_tail(f->buffer,f->plan.program_len,f->plan.erase_len,&rom);
#endif
}
