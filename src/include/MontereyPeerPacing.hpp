// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "AWDLPeerSchedule.hpp"

namespace ItlMonterey {
// Keep the delay bounded even when the peer advertises a long run on another
// channel. Unknown or stale schedules leave the existing TX path alone.
inline uint64_t peerWaitUS(const ItlAWDL::PeerSchedule &schedule, uint64_t nowUS, uint8_t channel)
{
    if (!channel || schedule.ourChannel != channel || !schedule.shouldPause(nowUS))
        return 0;
    constexpr uint64_t maxWaitUS = 72000;
    const auto wait = schedule.usUntilPresentAw(nowUS);
    return wait && wait <= maxWaitUS - ItlAWDL::kPeerResumeLateUS
        ? wait + ItlAWDL::kPeerResumeLateUS : 0;
}
}
