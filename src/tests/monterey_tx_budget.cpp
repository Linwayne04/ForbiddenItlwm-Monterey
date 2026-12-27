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
    puts("Monterey short TX budget is opt-in and scoped to standalone unicast data");
}
