// SPDX-License-Identifier: BSD-2-Clause
#include <assert.h>
#include <stdio.h>
#include "tools/panel60/repaint/exit.h"
int main(void) {
    XeExit s={0};
    XeView desk={.pid=31}, player={.pid=31}, other={.pid=41};
    xeObserve(&desk,31,0,1,418,30,1334,921);
    xeObserve(&player,31,0,1,0,0,1920,1080);
    xeObserve(&other,41,0,1,100,120,990,700);
    assert(desk.regular&&!desk.full&&!desk.toolbar);
    assert(player.full&&!player.regular&&!player.toolbar);
    assert(!xeReturned(&s,desk,0));
    assert(!xeReturned(&s,desk,204));
    assert(!xeReturned(&s,player,301));
    XeView overlap=desk;
    xeObserve(&overlap,31,0,1,0,0,1920,1080);
    xeObserve(&overlap,31,0,1,0,29,1920,32);
    assert(overlap.full && overlap.regular && overlap.toolbar);
    assert(!xeReturned(&s,overlap,400));
    assert(!xeReturned(&s,desk,530));
    XeView strip=desk;
    xeObserve(&strip,31,0,1,0,30,1920,32);
    assert(!xeReturned(&s,strip,670));
    assert(!xeReturned(&s,desk,740));
    assert(!xeReturned(&s,desk,849));
    assert(xeReturned(&s,desk,850));
    assert(!xeReturned(&s,desk,1180));
    assert(!xeReturned(&s,desk,1340));

    assert(!xeReturned(&s,player,2000));
    assert(!xeReturned(&s,desk,2100));
    assert(!xeReturned(&s,player,2300));
    assert(!xeReturned(&s,player,2600));
    assert(!xeReturned(&s,other,2750));
    assert(!xeReturned(&s,other,2950));
    assert(!xeReturned(&s,desk,3350));
    assert(!xeReturned(&s,desk,4000));
    assert(!xeReturned(&s,player,4300));
    assert(!xeReturned(&s,desk,4500));
    xeReset(&s);
    assert(!xeReturned(&s,desk,5100));
    assert(!xeReturned(&s,player,5200));
    assert(!xeReturned(&s,desk,5300));
    assert(!xeReturned(&s,desk,4500));
    assert(xeReturned(&s,desk,4900));
    XeView no={.pid=31};
    xeObserve(&no,31,0,0,0,0,1920,1080);
    xeObserve(&no,31,3,1,0,0,1920,1080);
    xeObserve(&no,0,0,1,0,0,1920,1080);
    xeObserve(&no,42,0,1,0,0,1920,1080);
    xeObserve(&no,31,0,1,0,-32,1920,32);
    xeObserve(&no,31,0,1,NAN,0,1920,1080);
    xeObserve(&no,31,0,1,0,0,INFINITY,1080);
    xeObserve(&no,31,0,1,0,0,1920,-1);
    xeObserve(&no,31,0,1,1920,0,1920,1080);
    assert(!no.full&&!no.regular&&!no.toolbar);
    assert(!xeReturned(&s,player,6000));
    assert(!xeReturned(&s,no,6150));
    assert(!xeReturned(&s,desk,6310));
    assert(!xeReturned(&s,no,6500));
    assert(!xeReturned(&s,(XeView){0},7000));
    assert(!xeReturned(&s,desk,7100));
    assert(!xeReturned(&s,desk,7300));
    for(unsigned i=0;i<1000;i++){
        uint64_t t=8000+2000*i;
        assert(!xeReturned(&s,player,t));
        assert(!xeReturned(&s,overlap,t+300));
        assert(!xeReturned(&s,desk,t+500));
        assert(xeReturned(&s,desk,t+640));
        assert(!xeReturned(&s,desk,t+920));
    }
    puts("panel exit: 1000 cycles, focus, cancellation, off-screen and title bar checks OK");
}
