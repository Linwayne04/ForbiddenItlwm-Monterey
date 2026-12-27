// SPDX-License-Identifier: GPL-2.0-or-later
#include "MontereyPeerPacing.hpp"
#include <cassert>
#include <cstdio>

int main()
{
    using ItlMonterey::peerWaitUS;
    ItlAWDL::PeerSchedule schedule{};
    constexpr uint64_t now = 1000000;
    assert(peerWaitUS(schedule, now, 6) == 0);

    ItlAWDL::PeerSyncInfo sync{};
    sync.awPeriodTU = 16;
    sync.downCounterTU = 64;
    sync.channels[0] = 6;
    sync.channels[1] = 149;
    sync.channels[2] = 6;
    schedule.assumeZero = true;
    schedule.note(sync, now, 6);

    constexpr uint64_t window = 65536;
    assert(peerWaitUS(schedule, now + 2000, 6) == 0);
    assert(peerWaitUS(schedule, now + window + 4000, 6) == window - 3000);
    assert(peerWaitUS(schedule, now + window + 4000, 149) == 0);
    assert(peerWaitUS(schedule, now + 3 * window, 6) == 0);
    assert(peerWaitUS(schedule, now + ItlAWDL::kPeerScheduleStaleUS + window, 6) == 0);
    puts("Monterey pacing waits only for a known nearby window on the active channel");
}
