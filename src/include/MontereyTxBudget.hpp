// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stdint.h>

namespace ItlMonterey {
// An AirDrop invitation can include a large preview. Do not negotiate
// Block Ack on a lifetime packet count, or hold packets to test the rate.
struct TxBulkBurst {
    static constexpr unsigned kBytes = 768U * 1024U;
    static constexpr uint64_t kWindowUS = 750000;
    static constexpr uint64_t kGapUS = 250000;
    uint64_t startUS = 0;
    uint64_t lastUS = 0;
    unsigned bytes = 0;

    void reset() { bytes = 0; }

    bool ready(uint64_t nowUS) const {
        return bytes == kBytes && nowUS - lastUS < kGapUS;
    }

    bool note(uint64_t nowUS, unsigned length) {
        if (!bytes || nowUS - lastUS >= kGapUS ||
            (bytes < kBytes && nowUS - startUS >= kWindowUS)) {
            startUS = nowUS;
            bytes = 0;
        }
        lastUS = nowUS;
        bytes += length < kBytes - bytes ? length : kBytes - bytes;
        return bytes == kBytes;
    }
};

struct TxBudget {
    uint8_t retries;
    uint32_t lifetimeUS;
};

// The optional short budget is only for standalone AWDL unicast data.
constexpr TxBudget standaloneTxBudget(bool enabled, bool standalone, bool unicastData)
{
    return enabled && standalone && unicastData ? TxBudget{4, 8000} : TxBudget{0, 0};
}
}
