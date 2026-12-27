// SPDX-License-Identifier: GPL-2.0-or-later
#include "MontereyLinkStats.hpp"
#include <cassert>
#include <cstdio>

int main()
{
    ItlMonterey::LinkStats stats;
    const uint8_t first[] = {2, 1, 2, 3, 4, 5};
    const uint8_t second[] = {2, 1, 2, 3, 4, 6};
    const uint8_t group[] = {1, 1, 2, 3, 4, 5};
    assert(!stats.peerIndex(first, false));
    assert(!stats.peerIndex(group, true));
    const auto a = stats.peerIndex(first, true);
    const auto b = stats.peerIndex(second, true);
    assert(a && b && a != b && stats.peerIndex(first, false) == a);
    stats.tx(a, 1, false, true);
    stats.tx(a, 2, true, false);
    stats.tx(b, 1, false, false);
    stats.rx(b, 6, -48);
    assert(stats.peers[a - 1].acknowledged == 1);
    assert(stats.peers[a - 1].retryLimit == 1);
    assert(stats.peers[a - 1].lastAntenna == 2);
    assert(stats.peers[a - 1].rxFrames == 0);
    assert(stats.peers[b - 1].other == 1);
    assert(stats.peers[b - 1].rxFrames == 1);
    assert(stats.peers[b - 1].lastChannel == 6 && stats.peers[b - 1].lastRSSI == -48);
    for (unsigned a = 0; a < ItlMonterey::LinkStats::kSlots - 2; ++a) {
        const uint8_t address[] = {2, 10, 0, 0, 0, uint8_t(a)};
        assert(stats.peerIndex(address, true));
    }
    const uint8_t extra[] = {2, 11, 0, 0, 0, 1};
    assert(!stats.peerIndex(extra, true));
    assert(stats.peerIndex(first, false) == a);
    puts("Monterey per-peer link counters stay separate and table capacity is enforced");
}
