/* Real old/new codec plus both actual SPI endpoint dispatchers.
 * cc -std=c11 -Wall -Wextra -Werror -O2 -DSPI_MASTER_HOST_TEST -DPK_RF_FRONTEND_V5=1 -DPK_FW_BUILD_NUMBER=1 \
 *   -I firmware/rp2040 -I firmware/cc1312r -I firmware/components/rp_cc13xx_codec \
 *   -I firmware/components/adsb_link_codec -o /tmp/test_rp_cc13xx_hello_v2 \
 *   firmware/test/test_rp_cc13xx_hello_v2.c firmware/rp2040/spi_master.c \
 *   firmware/cc1312r/spi_slave.c firmware/components/rp_cc13xx_codec/rp_cc13xx_codec.c \
 *   firmware/components/adsb_link_codec/adsb_link_codec.c && /tmp/test_rp_cc13xx_hello_v2
 */
#include "rp_cc13xx_codec.h"
#include "spi_master.h"
#include "spi_slave.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
int main(void) {
    uint8_t frame[512]={0},reply[512];rp_cc13xx_msg_t msg;rp_cc13xx_hello_t decoded;
    rp_cc13xx_hello_t h={.fw_ver_major=1234,.fw_ver_minor=4321,.fw_ver_patch=65535,.fw_build=0x12345678,.reset_reason=3};
    size_t n=rp_cc13xx_encode_hello_v2(frame,sizeof frame,9,&h);assert(n && frame[2]==1);
    assert(rp_cc13xx_decode_frame(frame,n,&msg)==RP_CC13XX_OK && msg.payload_len==14);
    assert(rp_cc13xx_decode_hello(&msg,&decoded)==RP_CC13XX_OK && decoded.has_build && decoded.fw_build==0x12345678 && decoded.fw_ver_patch==65535 && decoded.fw_ver_major==1234 && decoded.fw_ver_minor==4321);
    msg.payload_len=13;assert(rp_cc13xx_decode_hello(&msg,&decoded)==RP_CC13XX_ERR_LEN);
    n=rp_cc13xx_encode_hello(frame,sizeof frame,10,&h);assert(n && rp_cc13xx_decode_frame(frame,n,&msg)==RP_CC13XX_OK && msg.payload_len==8);
    assert(rp_cc13xx_decode_hello(&msg,&decoded)==RP_CC13XX_OK && !decoded.has_build && decoded.fw_build==0 && decoded.fw_ver_patch==0);
    cc13s_slave_t slave;cc13s_init(&slave,0,2);
    memset(frame,0,sizeof frame);n=rp_cc13xx_encode_hello_v2(frame,sizeof frame,11,&h);assert(n);
    cc13s_txn_done(&slave,frame);cc13s_pending(&slave,reply);
    assert(rp_cc13xx_decode_frame(reply,sizeof reply,&msg)==RP_CC13XX_OK && msg.payload_len==14);
    assert(rp_cc13xx_decode_hello(&msg,&decoded)==RP_CC13XX_OK && decoded.fw_build==1 && decoded.fw_ver_minor==2);
    memset(frame,0,sizeof frame);n=rp_cc13xx_encode_hello(frame,sizeof frame,12,&h);assert(n);
    cc13s_txn_done(&slave,frame);cc13s_pending(&slave,reply);
    assert(rp_cc13xx_decode_frame(reply,sizeof reply,&msg)==RP_CC13XX_OK && msg.payload_len==8);
    assert(rp_cc13xx_decode_hello(&msg,&decoded)==RP_CC13XX_OK && !decoded.has_build);
    /* Full delayed-response lockstep handshake (§2.2):
     * Txn 1 (master sends HELLO_V2, slave MISO=0) -> slave loads HELLO_V2;
     * Txn 2 (master still sends HELLO_V2, slave MISO=HELLO_V2) -> master LINKED;
     * Txn 3 (master sends RF_CONFIG, slave MISO=HELLO_V2 echo) -> build identity
     * must stay intact (previously try 1 downgraded to old8 and its echo wiped
     * peer_hello.has_build on Txn 3). */
    spi_master_t master;spi_master_init(&master,NULL,NULL);
    cc13s_init(&slave,0,2);
    uint8_t mosi[512],miso[512];
    memset(mosi,0,sizeof mosi);
    assert(spi_master_next_txn(&master,1000000,mosi,false));
    assert(rp_cc13xx_decode_frame(mosi,sizeof mosi,&msg)==RP_CC13XX_OK && msg.payload_len==14);
    cc13s_pending(&slave,miso);cc13s_txn_done(&slave,mosi);
    spi_master_digest(&master,10,miso);
    assert(master.state==SPIM_WAIT_HELLO);

    memset(mosi,0,sizeof mosi);
    assert(spi_master_next_txn(&master,2000000,mosi,false));
    assert(rp_cc13xx_decode_frame(mosi,sizeof mosi,&msg)==RP_CC13XX_OK && msg.payload_len==14);
    cc13s_pending(&slave,miso);cc13s_txn_done(&slave,mosi);
    spi_master_digest(&master,10,miso);
    assert(master.state==SPIM_LINKED && master.peer_hello.has_build && master.peer_hello.fw_build==1);

    memset(mosi,0,sizeof mosi);
    assert(spi_master_next_txn(&master,2005000,mosi,false));
    cc13s_pending(&slave,miso);cc13s_txn_done(&slave,mosi);
    spi_master_digest(&master,10,miso);
    assert(master.state==SPIM_LINKED && master.peer_hello.has_build && master.peer_hello.fw_build==1);

    /* Delayed old8 echo in LINKED must never downgrade an established HELLO_V2 identity. */
    spi_master_digest(&master,10,reply);
    assert(master.state==SPIM_LINKED && master.peer_hello.has_build && master.peer_hello.fw_build==1);

    /* Legacy old8-only peer fallback: first 4 attempts send 14B HELLO_V2, 5th sends 8B HELLO. */
    spi_master_init(&master,NULL,NULL);
    for(unsigned attempt=0;attempt<4;attempt++) {
        memset(mosi,0,sizeof mosi);
        assert(spi_master_next_txn(&master,1000000u*(attempt+1u),mosi,false));
        assert(rp_cc13xx_decode_frame(mosi,sizeof mosi,&msg)==RP_CC13XX_OK && msg.payload_len==14);
    }
    memset(mosi,0,sizeof mosi);
    assert(spi_master_next_txn(&master,5000000u,mosi,false));
    assert(rp_cc13xx_decode_frame(mosi,sizeof mosi,&msg)==RP_CC13XX_OK && msg.payload_len==8);
    spi_master_digest(&master,10,reply);assert(master.state==SPIM_LINKED && !master.peer_hello.has_build);
    puts("SPI HELLO old/new actual endpoints: PASS");return 0;
}
