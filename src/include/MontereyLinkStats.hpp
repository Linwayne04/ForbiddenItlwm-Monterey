// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stdint.h>

namespace ItlMonterey {
// Allocate a slot only for an outbound peer. The peer address stays internal;
// the registry exposes a slot number and counters, without packet content.
struct LinkStats {
    static constexpr unsigned kSlots = 16;
    struct Peer {
        uint64_t key = 0;
        unsigned acknowledged = 0;
        unsigned retryLimit = 0;
        unsigned other = 0;
        unsigned rxFrames = 0;
        int lastRSSI = 0;
        unsigned lastChannel = 0;
        unsigned lastAntenna = 0;
    } peers[kSlots]{};

    unsigned peerIndex(const uint8_t *address, bool allocate)
    {
        if (!address || (address[0] & 1))
            return 0;
        uint64_t key = 0;
        for (unsigned i = 0; i < 6; ++i)
            key |= uint64_t(address[i]) << (8 * i);
        if (!key)
            return 0;
        for (unsigned i = 0; i < kSlots; ++i) {
            auto &slot = peers[i].key;
            uint64_t found = __atomic_load_n(&slot, __ATOMIC_RELAXED);
            if (found == key)
                return i + 1;
            if (!found && allocate &&
                (__atomic_compare_exchange_n(&slot, &found, key, false, __ATOMIC_RELAXED,
                                             __ATOMIC_RELAXED) || found == key))
                return i + 1;
        }
        return 0;
    }

    void rx(unsigned index, unsigned channel, int rssi)
    {
        if (!index || index > kSlots)
            return;
        auto &peer = peers[index - 1];
        __atomic_store_n(&peer.lastRSSI, rssi, __ATOMIC_RELAXED);
        __atomic_store_n(&peer.lastChannel, channel, __ATOMIC_RELAXED);
        __atomic_fetch_add(&peer.rxFrames, 1U, __ATOMIC_RELAXED);
    }

    void tx(unsigned index, unsigned antenna, bool acknowledged, bool retryLimit)
    {
        if (!index || index > kSlots)
            return;
        auto &peer = peers[index - 1];
        __atomic_store_n(&peer.lastAntenna, antenna, __ATOMIC_RELAXED);
        auto &counter = acknowledged ? peer.acknowledged : retryLimit ? peer.retryLimit : peer.other;
        __atomic_fetch_add(&counter, 1U, __ATOMIC_RELAXED);
    }
};
}
