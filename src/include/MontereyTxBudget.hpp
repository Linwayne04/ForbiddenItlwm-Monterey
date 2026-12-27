// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stdint.h>

namespace ItlMonterey {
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
