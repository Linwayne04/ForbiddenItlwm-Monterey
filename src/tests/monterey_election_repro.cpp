// SPDX-License-Identifier: GPL-2.0-or-later
#include "AWDLPeerProbe.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>
using namespace ItlAWDL;

int main()
{
    const uint8_t local[6] = {2, 1, 2, 3, 4, 5};
    const uint8_t peer[6] = {2, 6, 7, 8, 9, 10};
    uint8_t native[86] = {24, 40, 0};
    memcpy(native + 3, peer, 6);
    memcpy(native + 9, peer, 6);
    write32(native + 3 + 16, 3);
    write32(native + 3 + 20, 100);
    write32(native + 3 + 24, 65);
    write32(native + 3 + 28, 17);
    write32(native + 3 + 36, 9);
    memcpy(native + 43, native, 43);

    uint8_t out[400]{};
    size_t length = 0;
    assert(buildMontereyMasterTLVs(native, 43, local, 149, out, sizeof(out), &length));
    assert(length == 43 + peerTLVPrefixBytes + peerTLVSuffixBytes);
    const uint8_t *v1 = out + 3;
    const uint8_t *v2 = out + peerTLVPrefixBytes + 3;
    assert(out[0] == 5 && out[peerTLVPrefixBytes] == 24);
    assert(memcmp(v1 + 5, local, 6) == 0 && memcmp(v2, local, 6) == 0);
    assert(memcmp(v2 + 6, local, 6) == 0);
    assert(v1[3] == 0 && read32(v2 + 16) == 0);
    assert(read32(v1 + 11) == 65 && read32(v2 + 20) == 65);
    assert(read32(v2 + 12) == 9 && read32(v2 + 28) == 17 && read32(v2 + 36) == 9);
    assert(memcmp(native + 3, peer, 6) == 0);

    const uint8_t noElection[] = {21, 1, 0, 0};
    size_t rejectedLength = 0;
    assert(!buildMontereyMasterTLVs(noElection, sizeof(noElection), local, 149, out, sizeof(out), &rejectedLength));
    assert(!buildMontereyMasterTLVs(native, sizeof(native), local, 149, out, sizeof(out), &rejectedLength));
    assert(!buildMontereyMasterTLVs(native, 42, local, 149, out, sizeof(out), &rejectedLength));
    assert(!buildMontereyMasterTLVs(native, 43, local, 149, out, length - 1, &rejectedLength));
    assert(rejectedLength == 0);
    puts("Monterey election v1/v2 agree and invalid templates are rejected");
}
