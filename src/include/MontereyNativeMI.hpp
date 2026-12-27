// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "AWDLPeerProbe.hpp"
#include <string.h>

namespace ItlMonterey {
// IO80211FamilyLegacy on 21H1320 passes a kernel request with this prefix.
// Validate the claimed source against the peer manager's inline buffer before
// reading template bytes. A kernel-range pointer alone is insufficient.
constexpr size_t kMIMaxBytes = 0x4b0;
constexpr size_t kMIRequestBytes = 0x38;

inline size_t nativeMILength(const uint8_t *request, size_t requestSize,
                             uintptr_t trustedSource, size_t trustedLength)
{
    if (!request || requestSize < kMIRequestBytes || !trustedSource ||
        !trustedLength || trustedLength > kMIMaxBytes)
        return 0;
    const size_t length = ItlAWDL::read16(request + 0x28);
    uintptr_t source = 0;
    memcpy(&source, request + 0x30, sizeof(source));
    return source == trustedSource && length == trustedLength ? length : 0;
}

inline bool individualMIPeer(const uint8_t *peer)
{
    return peer && !(peer[0] & 1) && (peer[0] | peer[1] | peer[2] | peer[3] | peer[4] | peer[5]);
}
}
