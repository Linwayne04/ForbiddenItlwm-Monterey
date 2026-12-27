// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "AWDLFrameParser.hpp"
namespace ItlMonterey {
struct Observer {
    unsigned actions = 0;
    unsigned lastPublished = 0;
    // Called after legacy RX length, CRC and overrun checks. Never owns the buffer.
    void observe(const uint8_t *p, size_t size) {
        if (!p || size < 40 || *p != 0xd0) return;
        ItlAWDL::ActionFrame decoded{};
        if (ItlAWDL::parseAction(p, ItlAWDL::trimZeroPadding(p,size), &decoded)
            == ItlAWDL::ParseResult::Valid)
            __atomic_fetch_add(&actions,1U,__ATOMIC_RELAXED);
    }
    unsigned count() const { return __atomic_load_n(&actions,__ATOMIC_RELAXED); }
};
}
