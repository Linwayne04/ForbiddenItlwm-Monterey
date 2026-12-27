// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "AWDLAmsdu.hpp"
#include "AWDLBlockAck.hpp"
#include "AWDLDataFrame.hpp"

namespace ItlMonterey {

// The 7265D uses host rate control, not the iwx TLC notification API.
// Limit TID 0 to two subframes and the smaller HT A-MSDU body limit.
// iwm-7265D-29 asserted 0xEDC with a two-MSDU TX command. Linux
// cfb21b11b891 disables TX A-MSDU on pre-9000 devices for the same fault.
// Keep the builder available for host tests. A-MPDU and RX are independent.
constexpr bool kTxAmsduSupported = false;
constexpr size_t kTxAmsduBody = 3839;
constexpr size_t kTxAmsduBytes = ItlAWDL::kAmsduQosHeader + kTxAmsduBody;
constexpr size_t kTxBulkThreshold = 400;
static_assert(kTxAmsduBytes + ItlAWDL::kAmsduFcs <= ItlAWDL::kAmsduBaselineMpdu,
              "A-MSDU must fit the baseline VHT MPDU");
static_assert(kTxAmsduBytes + 8 < 4096, "SCD length includes CRC and delimiter");

// Bound the agreement to one outstanding request. A peer declining bit 0
// can still establish ordinary Block Ack. A retry omits the optional bit.
struct TxAmsduSession {
    bool enabled = false;

    void setEnabled(bool request) {
        __atomic_store_n(&enabled, request && kTxAmsduSupported, __ATOMIC_RELEASE);
    }

    bool isEnabled() const {
        return __atomic_load_n(&enabled, __ATOMIC_ACQUIRE);
    }

    bool offered = false;
    bool agreed = false;
    bool waiting = false;
    uint8_t token = 0;
    int generation = -1;

    void clear() {
        offered = agreed = waiting = false;
        generation = -1;
    }

    void begin(int gen, unsigned attempts) {
        clear();
        if (++token == 0)
            ++token;
        generation = gen;
        offered = isEnabled() && attempts == 0;
        waiting = true;
    }

    bool takeAnswer(const ItlAWDL::AddbaAnswer &answer, int gen,
                    const uint8_t *sender, const uint8_t *peer) {
        if (!waiting || generation != gen || answer.token != token ||
            answer.tid != 0 || memcmp(sender, peer, 6))
            return false;
        waiting = false;
        agreed = offered && answer.amsdu && !answer.status && answer.immediate && answer.window;
        return true;
    }

    bool canSend(int gen) const {
        return isEnabled() && agreed && generation == gen;
    }
};

// The caller supplies the negotiated peer and local AWDL address. Never
// consume the next frame on a mismatch, including a different BSSID.
inline size_t txPairSize(const uint8_t *const frames[2], const size_t lengths[2],
                         const uint8_t *peer, const uint8_t *local) {
    for (unsigned i = 0; i < 2; ++i) {
        if (lengths[i] <= kTxBulkThreshold || lengths[i] > 24 + 16 + 1500 ||
            !ItlAWDL::amsduCandidate(frames[i], lengths[i]))
            return 0;
        ItlAWDL::DataFrameView data{};
        if (ItlAWDL::parseDataFrame(frames[i], lengths[i], false, &data) != ItlAWDL::ParseResult::Valid ||
            data.ip.lowLatency || memcmp(data.destination, peer, 6) || memcmp(data.source, local, 6))
            return 0;
    }
    const size_t body = ItlAWDL::amsduBodyLength(lengths, 2);
    return body && body <= kTxAmsduBody ? ItlAWDL::kAmsduQosHeader + body : 0;
}

} // namespace ItlMonterey
