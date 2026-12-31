// SPDX-License-Identifier: GPL-3.0-or-later
#include "dect2/xband/xband_gen.h"
#include "dect2/xband/xband_rx.h"
#include <cstdio>
#include <cmath>
#include <random>
#include <vector>
using namespace dect2;
int main(){
    int failures=0;
    std::mt19937 random(123);
    std::vector<cf32> sparse(size_t(1)<<22);
    for(auto& v:sparse){if(random()%1000==0)v=cf32((random()&1?1.f:-1.f)/128,0);else if(random()%1000==0)v=cf32(0,(random()&1?1.f:-1.f)/128);}
    for(int p:{kXbMetopSg,kXbGcomC1,kXbOceansat3X,kXbKanopus}){
        XbandReceiver rx(p);rx.configure(125e6);
        for(size_t i=0;i<sparse.size();i+=65536)rx.feed(sparse.data()+i,65536);
        rx.finish();XbTelemetry t;rx.telemetry(t,0);
        printf("sparse profile %d: skipped=%llu frames=%llu peak=%.5f\n",p,(unsigned long long)t.idleSkipped,(unsigned long long)t.blocksOk,t.acqPeak);
        if(t.blocksOk || t.idleSkipped<sparse.size()*3/4)failures++;
    }
    XbandGenConfig cfg;cfg.profile=kXbGcomC1;cfg.rate=125e6;cfg.snrDb=30;cfg.seed=7;
    XbandGenerator gen(cfg);XbandReceiver rx(kXbGcomC1);rx.configure(cfg.rate);
    std::vector<cf32> x(65536);
    for(int block=0;block<64;block++){
        gen.generate(x.data(),x.size());
        for(auto& v:x)v=cf32(std::nearbyint(v.real()*0.05f*128)/128,std::nearbyint(v.imag()*0.05f*128)/128);
        rx.feed(x.data(),x.size());
    }
    rx.finish();XbTelemetry t;rx.telemetry(t,0);
    printf("8-bit GCOM-C1 signal: frames=%llu bad=%llu skipped=%llu\n",(unsigned long long)t.blocksOk,(unsigned long long)t.blocksBad,(unsigned long long)t.idleSkipped);
    if(t.blocksOk<3)failures++;
    printf("%s\n",failures?"FAIL":"PASS");return failures?1:0;
}
