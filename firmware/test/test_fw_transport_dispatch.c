/* Actual UART RX dispatcher -> registered transport -> transfer/RAM/real CC adapter.
 * Physical reset/flash execution and ROM I/O alone are injected, never run on a board.
 * cc -std=c11 -Wall -Wextra -Werror -O2 -DPK_RF_FRONTEND_V5=1 -DPK_FW_BUILD_NUMBER=1 \
 *   -DFW_TRANSPORT_HOST_TEST -DRP_SELF_FLASH_HOST_TEST -DCC13_BSL_HOST_TEST -DSPI_MASTER_HOST_TEST \
 *   -I firmware/test/host_stubs -I firmware/rp2040 -I firmware/cc1312r \
 *   -I firmware/components/adsb_link_codec -I firmware/components/rp_cc13xx_codec \
 *   -o /tmp/test_fw_transport_dispatch firmware/test/test_fw_transport_dispatch.c \
 *   firmware/rp2040/p4_link.c firmware/rp2040/rf_v5.c firmware/rp2040/rf_safety.c firmware/rp2040/gnss_front.c \
 *   firmware/rp2040/fw_transport.c firmware/rp2040/fw_transfer.c firmware/rp2040/rp_self_flash.c \
 *   firmware/rp2040/cc13_bsl.c firmware/rp2040/cc13_bsl_safe.c firmware/rp2040/cc13_ccfg.c firmware/rp2040/cc13_bsl_proto.c \
 *   firmware/rp2040/spi_master.c firmware/cc1312r/spi_slave.c \
 *   firmware/components/adsb_link_codec/adsb_link_codec.c firmware/components/rp_cc13xx_codec/rp_cc13xx_codec.c \
 *   && /tmp/test_fw_transport_dispatch
 */
#include "fw_transport.h"
#include "fw_transfer.h"
#include "spi_master.h"
#include "spi_slave.h"
#define main old_gnss_main
#include "test_gnss_front_link.c"
#undef main
#define main old_cc_adapter_main
#define gpio_set_dir adapter_only_gpio_set_dir
#define gpio_put adapter_only_gpio_put
#define time_us_64 adapter_only_time_us_64
#include "test_cc13_bsl_adapter.c"
#undef time_us_64
#undef gpio_put
#undef gpio_set_dir
#undef main
static pk_fw_cap_t fw_cap;
static pk_fw_status_t fw_status;
static pk_fw_service_state_t service_state;
static bool rp_ack_after_prepare;
static unsigned fw_acks,fw_statuses,bootrom_calls,debug_calls,execute_calls,prepare_calls,flush_at_prepare;
uint32_t fw_transport_test_ram_budget(void) {return 180000;}
void rp_self_flash_test_prepare(void) {
    assert(!(pins&((1u<<2)|(1u<<8))));prepare_calls++;flush_at_prepare=fw_uart_flushes;rp_ack_after_prepare=false;
}
rp_self_flash_status_t fw_transport_test_execute(rp_self_flash_t *f) {
    assert(prepare_calls && rp_ack_after_prepare && fw_uart_flushes>flush_at_prepare && rp_self_flash_verify(f)==RP_SELF_FLASH_OK);
    execute_calls++;return RP_SELF_FLASH_ERR_UNSUPPORTED;
}
void fw_transport_test_bootrom(void) {assert(fw_uart_flushes && !(pins&((1u<<2)|(1u<<8))));bootrom_calls++;}
void fw_transport_test_debug_release(void) {assert(fw_uart_flushes && !(pins&((1u<<2)|(1u<<8))));debug_calls++;}
static void capture_fw(const adsb_link_msg_t *m) {
    if(m->type==ADSB_LINK_MSG_FW_CAP) assert(pk_fw_cap_decode(&fw_cap,m->payload,m->payload_len));
    if(m->type==ADSB_LINK_MSG_FW_ACK || m->type==ADSB_LINK_MSG_FW_STATUS) {
        assert(pk_fw_status_decode(&fw_status,m->payload,m->payload_len));
        if(m->type==ADSB_LINK_MSG_FW_ACK) {
            fw_acks++;
            if(fw_status.target==PK_FW_TARGET_RP && fw_status.stage==PK_FW_STAGE_VERIFYING && prepare_calls) rp_ack_after_prepare=true;
        } else fw_statuses++;
    }
    if(m->type==ADSB_LINK_MSG_SERVICE_STATE) assert(pk_fw_service_state_decode(&service_state,m->payload,m->payload_len));
}
static void begin_fw(const pk_fw_begin_t *b) {uint8_t p[PK_FW_BEGIN_LEN];assert(pk_fw_begin_encode(p,sizeof p,b));send(ADSB_LINK_MSG_FW_BEGIN,p,sizeof p);}
static void command(uint8_t type,uint32_t transfer) {uint8_t p[8];pk_fw_command_t c={fw_cap.boot,transfer};assert(pk_fw_command_encode(p,sizeof p,&c));send(type,p,sizeof p);}
static void send_image(const pk_fw_begin_t *b,const uint8_t *bytes) {
    for(uint32_t offset=0;offset<b->logical;offset+=128) {
        uint8_t p[140];pk_fw_chunk_t c={b->boot,b->transfer,offset,bytes+offset,b->logical-offset<128?b->logical-offset:128};
        size_t n=pk_fw_chunk_encode(p,sizeof p,&c);assert(n);now_us+=1000;send(ADSB_LINK_MSG_FW_CHUNK,p,n);
    }
}
static uint32_t boot_crc(const uint8_t *p) {uint32_t c=0xffffffff;for(unsigned i=0;i<252;i++){c^=(uint32_t)p[i]<<24;for(unsigned b=0;b<8;b++)c=(c<<1)^((c&0x80000000)?0x04c11db7:0);}return c;}
static void service(uint32_t id,uint8_t action) {uint8_t p[PK_FW_SERVICE_REQ_LEN];pk_fw_service_request_t r={fw_cap.boot,id,action};assert(pk_fw_service_request_encode(p,sizeof p,&r));send(ADSB_LINK_MSG_SERVICE_REQ,p,sizeof p);}
int main(void) {
    test_extra_capture=capture_fw;pins=(1u<<9)|(1u<<29);rf_safety_apply_boot_state();p4_link_init();
    const rf_v5_policy_t policy={100,{120000,120000}};p4_link_rf_v5_start(&policy);assert(fw_transport_start());
    assert(fw_cap.boot && fw_cap.rp.build==1 && fw_cap.chunk_max==128 && fw_cap.known_bits==1);
    spi_master_t master;spi_master_init(&master,NULL,NULL);cc13s_slave_t slave;cc13s_init(&slave,0,2);
    uint8_t hello[512]={0},reply[512];rp_cc13xx_hello_t h={.fw_ver_major=0,.fw_ver_minor=1,.fw_build=1};
    assert(rp_cc13xx_encode_hello_v2(hello,sizeof hello,1,&h));cc13s_txn_done(&slave,hello);cc13s_pending(&slave,reply);
    spi_master_digest(&master,1,reply);assert(master.hello_generation==1 && master.peer_hello.has_build);
    fw_transport_peer(&master.peer_hello,true,master.hello_generation);
    memset(image,0xa5,sizeof image);le32(image+0x57fd8,0xc5ff0dc5);le32(image+0x57fec,0);
    const char cc_identity[]="PK_FW_IDENTITY_V1|cc1312r|v5|0.2.0|1|5.0.0";memcpy(image+300,cc_identity,sizeof cc_identity);
    pk_fw_begin_t b={.boot=fw_cap.boot,.transfer=7,.p4={5,0,0,1},.target=PK_FW_TARGET_CC13,
        .logical=sizeof image,.physical=sizeof image,.physical_crc=cc13_bsl_crc32(image,sizeof image),
        .firmware={0,2,0,1},.min_p4={5,0,0},.expected_bl=0xc5ff0dc5,.expected_image=0,
        .expected_ccfg_crc=cc13_bsl_crc32(image+CC13_CCFG_BASE,CC13_CCFG_BYTES)};
    begin_fw(&b);assert(fw_status.stage==PK_FW_STAGE_RECEIVING && takes==1 && resets==1);
    service(45,PK_FW_SERVICE_ENTER_BOOTROM);assert(!bootrom_calls);
    uint8_t first[140];pk_fw_chunk_t first_chunk={b.boot,b.transfer,0,image,128};
    size_t first_n=pk_fw_chunk_encode(first,sizeof first,&first_chunk);assert(first_n);
    send(ADSB_LINK_MSG_FW_CHUNK,first,first_n);unsigned programmed_once=address;
    send(ADSB_LINK_MSG_FW_CHUNK,first,first_n);assert(address==programmed_once);
    send_image(&b,image);assert(fw_status.stage==PK_FW_STAGE_READY && fw_status.received==sizeof image && fw_status.programmed==CC13_CCFG_BASE && !cfg_writes);
    command(ADSB_LINK_MSG_FW_COMMIT,b.transfer);
    assert(fw_status.stage==PK_FW_STAGE_VERIFYING && fw_status.programmed==sizeof image && app_resets==1); /* Not runtime-confirmed yet. */
    command(ADSB_LINK_MSG_FW_COMMIT,b.transfer);assert(fw_status.stage==PK_FW_STAGE_VERIFYING && app_resets==1);
    fw_transport_peer(&master.peer_hello,true,master.hello_generation);now_us+=1000000;fw_transport_poll();
    assert(fw_status.stage==PK_FW_STAGE_VERIFYING && !(fw_cap.known_bits&2)); /* Cached same-version HELLO cannot confirm. */
    cc13s_init(&slave,0,2);memset(hello,0,sizeof hello);assert(rp_cc13xx_encode_hello_v2(hello,sizeof hello,2,&h));
    cc13s_txn_done(&slave,hello);cc13s_pending(&slave,reply);spi_master_digest(&master,1,reply);
    assert(master.hello_generation==2);fw_transport_peer(&master.peer_hello,true,master.hello_generation);
    assert(fw_status.stage==PK_FW_STAGE_COMPLETE);now_us+=1000000;fw_transport_poll();assert((fw_cap.known_bits&2) && fw_cap.cc13.build==1);
    uint8_t rp_image[768];memset(rp_image,255,sizeof rp_image);memset(rp_image,0,252);le32(rp_image+252,boot_crc(rp_image));
    le32(rp_image+256,0x20042000);le32(rp_image+260,0x10000121);
    const char rp_identity[]="PK_FW_IDENTITY_V1|rp2040|v5|0.1.0|1|5.0.0";memcpy(rp_image+300,rp_identity,sizeof rp_identity);
    b=(pk_fw_begin_t){.boot=fw_cap.boot,.transfer=8,.p4={5,0,0,1},.target=PK_FW_TARGET_RP,
        .logical=513,.physical=768,.physical_crc=cc13_bsl_crc32(rp_image,sizeof rp_image),.firmware={0,1,0,1},.min_p4={5,0,0}};
    begin_fw(&b);command(ADSB_LINK_MSG_FW_COMMIT,b.transfer);assert(!prepare_calls && !execute_calls);
    command(ADSB_LINK_MSG_FW_ABORT,b.transfer);assert(fw_status.stage==PK_FW_STAGE_ABORTED);
    b.transfer=9;b.physical_crc^=1;begin_fw(&b);send_image(&b,rp_image);assert(fw_status.stage==PK_FW_STAGE_ERROR && !execute_calls);
    b.transfer=90;b.physical_crc^=1;b.firmware.build=2;
    begin_fw(&b);send_image(&b,rp_image);assert(fw_status.stage==PK_FW_STAGE_ERROR && !prepare_calls && !execute_calls);
    b.transfer=91;b.firmware.build=1;b.p4.minor=1;b.min_p4.minor=1;
    begin_fw(&b);send_image(&b,rp_image);assert(fw_status.stage==PK_FW_STAGE_ERROR && !prepare_calls);
    b.transfer=92;b.p4.minor=0;b.min_p4.minor=0;rp_image[0]^=1;b.physical_crc=cc13_bsl_crc32(rp_image,sizeof rp_image);
    begin_fw(&b);send_image(&b,rp_image);assert(fw_status.stage==PK_FW_STAGE_ERROR && !prepare_calls);
    rp_image[0]^=1;b.physical_crc=cc13_bsl_crc32(rp_image,sizeof rp_image);
    b.transfer=10;begin_fw(&b);send_image(&b,rp_image);assert(fw_status.stage==PK_FW_STAGE_READY && !prepare_calls);
    uint8_t bad[8];pk_fw_command_t wrong={b.boot+1,b.transfer};assert(pk_fw_command_encode(bad,sizeof bad,&wrong));send(ADSB_LINK_MSG_FW_COMMIT,bad,sizeof bad);
    assert(!prepare_calls && !execute_calls);
    command(ADSB_LINK_MSG_FW_COMMIT,b.transfer);
    assert(prepare_calls==1 && execute_calls==1 && fw_status.stage==PK_FW_STAGE_ERROR); /* Host never claims a successful reboot. */
    command(ADSB_LINK_MSG_FW_COMMIT,b.transfer);assert(execute_calls==1);
    service(50,PK_FW_SERVICE_QUERY);assert(service_state.state==PK_FW_SERVICE_COMPLETE);
    service(51,PK_FW_SERVICE_RELEASE_DEBUG);assert(debug_calls==1 && service_state.state==PK_FW_SERVICE_COMPLETE);
    service(51,PK_FW_SERVICE_RELEASE_DEBUG);assert(debug_calls==1);
    service(52,PK_FW_SERVICE_ENTER_BOOTROM);assert(bootrom_calls==1 && service_state.state==PK_FW_SERVICE_ERROR);
    service(52,PK_FW_SERVICE_ENTER_BOOTROM);assert(bootrom_calls==1);
    assert(fw_acks && fw_statuses);puts("Actual UART firmware/service dispatch: PASS");return 0;
}
