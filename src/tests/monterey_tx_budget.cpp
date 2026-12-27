// SPDX-License-Identifier: GPL-2.0-or-later
#include "MontereyTxBudget.hpp"
#include <cassert>
#include <cstdio>

int main()
{
    using ItlMonterey::standaloneTxBudget;
    for (unsigned n = 0; n < 7; ++n) {
        const auto unchanged = standaloneTxBudget(n & 1, n & 2, n & 4);
        assert(unchanged.retries == 0 && unchanged.lifetimeUS == 0);
    }
    const auto shortBudget = standaloneTxBudget(true, true, true);
    assert(shortBudget.retries == 4 && shortBudget.lifetimeUS == 8000);
    using ItlMonterey::TxBulkBurst;
    TxBulkBurst burst;
    assert(!burst.ready(0));
    // A slow series of retries never becomes a file upload.
    for (unsigned i = 0; i < 10000; ++i)
        assert(!burst.note(i * 50000ULL, 1500));
    burst.reset();
    assert(!burst.note(0, 87463));
    assert(!burst.note(10000, 611915));
    assert(burst.note(15000, 100000));
    assert(burst.ready(20000));
    assert(!burst.ready(15000 + TxBulkBurst::kGapUS));
    assert(!burst.note(15000 + TxBulkBurst::kGapUS, 1500));
    assert(!burst.note(0, 1500)); // decreasing clock time cannot revive a burst
    assert(burst.note(1, ~0U) && burst.bytes == TxBulkBurst::kBytes);
    assert(!burst.ready(0));
    puts("Monterey TX budget and bounded per-peer burst tests passed");
}
