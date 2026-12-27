// SPDX-License-Identifier: GPL-2.0-or-later
#include "IwmAWDLPolicy.hpp"
#include <cassert>
#include <cstdio>
using namespace ItlIwmAWDL;
int main(int argc, char **argv) {
    assert(argc == 2);
    const char *fw = "iwm-7265-17";
    auto eligible = [&](bool enable, unsigned vendor, unsigned device, bool family,
                        bool mq, bool dqa, const char *image, const char *version) {
        return rx7265Eligible(enable, vendor, device, family, mq, dqa, image, version);
    };
    assert(eligible(true,0x8086,0x095b,true,false,true,fw,argv[1]));
    for (int n=0; n<256; ++n)
        assert(eligible(n&1,n&2?0x8086:0x1234,n&4?0x095b:0x095a,n&8,!(n&16),
                        n&32,n&64?fw:"iwm-8265-36",n&128?argv[1]:"17.0.0") == (n==255));
    assert(!eligible(true,0x8086,0x095b,true,false,true,nullptr,argv[1]));
    assert(!eligible(true,0x8086,0x095b,true,false,true,fw,nullptr));
    assert(profile(false,false)==Profile::Unsupported);
    assert(!capabilitiesMatch(profile(false,false),false,false,true));
    puts("7265 opt-in, identity, firmware and capability matrix passed");
}
