// SPDX-License-Identifier: GPL-2.0-or-later
#include "MontereyNativeMI.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>

int main()
{
    using namespace ItlMonterey;
    using namespace ItlAWDL;
    uint8_t request[kMIRequestBytes]{};
    uint8_t native[47] = {24, 40, 0};
    const uint8_t own[6] = {2, 1, 2, 3, 4, 5};
    const uint8_t peer[6] = {2, 6, 7, 8, 9, 10};
    const uint8_t emptyPeer[6]{};
    const uint8_t multicast[6] = {1};
    memcpy(request + 4, peer, 6);
    memcpy(native + 3, peer, 6);
    write32(native + 3 + 24, 85);
    write32(native + 3 + 36, 11);
    // Preserve a synthetic service TLV while replacing the election and schedule.
    native[43] = 16;
    native[44] = 1;
    native[46] = 0x6a;
    write16(request + 0x28, sizeof(native));
    const auto source = reinterpret_cast<uintptr_t>(native);
    memcpy(request + 0x30, &source, sizeof(source));
    assert(nativeMILength(request, sizeof(request), source, sizeof(native)) == sizeof(native));
    assert(!nativeMILength(request, sizeof(request) - 1, source, sizeof(native)));
    assert(!nativeMILength(request, sizeof(request), source + 1, sizeof(native)));
    assert(!nativeMILength(request, sizeof(request), source, sizeof(native) + 1));
    assert(!nativeMILength(request, sizeof(request), source, kMIMaxBytes + 1));
    assert(individualMIPeer(request + 4));
    assert(!individualMIPeer(emptyPeer) && !individualMIPeer(multicast));

    uint8_t tlvs[256]{};
    size_t length = 0;
    assert(masterIndicationWellFormed(native, sizeof(native)));
    assert(buildMontereyMasterTLVs(native, sizeof(native), own, 6, tlvs, sizeof(tlvs), &length));
    assert(length == sizeof(native) + peerTLVPrefixBytes + peerTLVSuffixBytes);
    assert(memcmp(tlvs + peerTLVPrefixBytes + 43, native + 43, 4) == 0);
    assert(memcmp(tlvs + 8, own, 6) == 0);
    assert(memcmp(tlvs + peerTLVPrefixBytes + 3, own, 6) == 0);
    native[44] = 4;
    assert(!masterIndicationWellFormed(native, sizeof(native)));
    puts("Monterey MI source and length guards, peer checks and service TLV preservation passed");
}
