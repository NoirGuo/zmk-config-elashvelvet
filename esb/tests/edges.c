#include "../edges.h"
#include <assert.h>
#include <stdio.h>
int main(void) {
    struct edge_history h={0};
    struct edge_cursor rx={0};
    uint8_t p[EDGE_BYTES],old[EDGE_BYTES];
    uint32_t now=UINT32_MAX-4;
    edge_pack(&h,p,now,33,0,-1);
    assert(edge_take(&rx,p,false)==0);
    for (unsigned i=0;i<10000;i++) {
        for (unsigned n=0;n<10;n++) {
            edge_pack(&h,p,++now,33,0,(n/2) | (n%2 ? 0 : 128));
            if (!n) memcpy(old,p,sizeof(old));
        }
        edge_pack(&h,p,now,33,0,-1);
        assert(edge_take(&rx,p,false)==10);
        for(unsigned n=0;n<10;n++) assert(p[15-n]==((n/2)|(n%2?0:128)));
        assert(edge_take(&rx,p,false)==0);
        assert(edge_take(&rx,old,true)<0);
    }
    edge_pack(&h,p,++now,33,0,129);
    edge_pack(&h,p,++now,33,0,1);
    now+=EDGE_MS+1;
    edge_pack(&h,p,now,33,0,-1);
    assert(!p[5] && edge_take(&rx,p,false)==0);
    edge_pack(&h,p,++now,33,0,130);
    edge_pack(&h,p,++now,33,1,131);
    assert(p[5]==1 && edge_take(&rx,p,true)==1);
    p[5]=11; assert(edge_take(&rx,p,true)<0);
    p[5]=1;p[6]=61;assert(edge_take(&rx,p,true)<0);
    puts("edge loss, duplicates, wrap, expiry, retarget, invalid frames passed");
}
