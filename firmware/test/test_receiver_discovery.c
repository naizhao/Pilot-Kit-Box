#include <assert.h>
#include <string.h>
#include "receiver_discovery.h"

int main(void)
{
    pk_discovery_t d = {0};
    char reply[100];
    const char *id = "001122aabbcc";
    const char *find = "PKD1 FIND 0123456789abcdef";
    const char *sub = "PKD1 SUB 001122aabbcc 0000000000000001";
    gdl90_udp_target_t a = {1,4000}, b = {2,4000};
    assert(!pk_discovery_reply(&d,id,1,4007,a,find,strlen(find),false,1,reply,sizeof reply));
    assert(pk_discovery_reply(&d,id,1,4007,a,find,strlen(find),true,1,reply,sizeof reply));
    assert(!strcmp(reply,"PKD1 OFFER 0123456789abcdef 001122aabbcc 4007 0000000000000001"));
    assert(!pk_discovery_live(&d.peers[0],2));
    assert(!pk_discovery_reply(&d,id,2,4007,b,sub,strlen(sub),true,0,reply,sizeof reply));
    assert(pk_discovery_reply(&d,id,2,4007,a,sub,strlen(sub),false,0,reply,sizeof reply));
    assert(!strcmp(reply,"PKD1 DENY 001122aabbcc 0000000000000001"));
    assert(!pk_discovery_live(&d.peers[0],2));
    assert(pk_discovery_reply(&d,id,3,4007,a,sub,strlen(sub),true,0,reply,sizeof reply));
    assert(!strcmp(reply,"PKD1 OK 001122aabbcc 0000000000000001 4007"));
    assert(pk_discovery_live(&d.peers[0],35000002));
    assert(!pk_discovery_live(&d.peers[0],35000003));
    assert(!pk_discovery_reply(&d,id,35000003,4007,a,sub,strlen(sub),true,0,reply,sizeof reply));
    assert(!pk_discovery_reply(&d,id,4,4007,a,find,strlen(find)+1,true,1,reply,sizeof reply));
    assert(!pk_discovery_reply(&d,id,4,4007,a,"PKD1 FIND 0123456789abcde!",26,true,1,reply,sizeof reply));

    /* PKD2: carries unified display name (default P4-MAC name or user custom name) */
    pk_discovery_t d2 = {0};
    char r2[128];
    const char *find2 = "PKD2 FIND 0123456789abcdef";
    const char *sub2  = "PKD2 SUB 001122aabbcc 0000000000000007";
    assert(pk_discovery_reply_named(&d2,id,"Pilot Kit Box-AABBCC",10,4007,a,find2,strlen(find2),true,7,r2,sizeof r2));
    assert(!strcmp(r2,"PKD2 OFFER 0123456789abcdef 001122aabbcc 4007 0000000000000007 Pilot Kit Box-AABBCC"));
    /* Custom user name replaces default name cleanly */
    assert(pk_discovery_reply_named(&d2,id,"N123AB",11,4007,a,find2,strlen(find2),true,7,r2,sizeof r2));
    assert(!strcmp(r2,"PKD2 OFFER 0123456789abcdef 001122aabbcc 4007 0000000000000007 N123AB"));
    assert(pk_discovery_reply_named(&d2,id,"N123AB",12,4007,a,sub2,strlen(sub2),true,0,r2,sizeof r2));
    assert(!strcmp(r2,"PKD2 OK 001122aabbcc 0000000000000007 4007"));
    /* PKD1 remains byte-identical even when device_name is passed */
    assert(pk_discovery_reply_named(&d2,id,"N123AB",13,4007,a,find,strlen(find),true,9,r2,sizeof r2));
    assert(!strcmp(r2,"PKD1 OFFER 0123456789abcdef 001122aabbcc 4007 0000000000000009"));
}
