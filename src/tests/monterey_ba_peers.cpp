// SPDX-License-Identifier: GPL-2.0-or-later
#include "MontereyBaPeers.hpp"
#include <cassert>
#include <cstdio>

using namespace ItlMonterey;
static ItlAWDL::AddbaRequest request(uint8_t n, uint8_t tid = 0) {
    return {{2, 1, 2, 3, 4, n}, {}, 9, tid, true, true, 64, 123};
}

int main() {
    auto a = request(1), b = request(2), c = request(3);
    auto voice = request(1, 7);
    ItlAWDL::AddbaRequest next{};
    BaPending pending;
    assert(pending.note(a) && pending.note(b) && pending.note(voice));
    assert(!pending.note(c));
    pending.discard(a.peer, 0);
    assert(pending.take(next) && next.tid == 7 && next.peer[5] == 1);
    // Repeated requests for b belong in b's list even when slot 0 is free.
    ++b.token;
    assert(pending.note(b) && pending.note(c));
    assert(pending.take(next) && next.peer[5] == 3);
    assert(pending.take(next) && next.peer[5] == 2 && next.token == b.token);
    assert(!pending.take(next));
    assert(pending.note(a));
    pending.clear();
    assert(!pending.take(next));

    BaPeers peers;
    const int gen = 42;
    auto *phone = peers.reserve(gen, a.peer);
    assert(phone && phone->staId == 3 && !peers.find(gen, a.peer));
    assert(!peers.reserve(gen, a.peer));
    phone->publish();
    phone->start(a);
    phone->start(voice);
    auto *pad = peers.reserve(gen, b.peer);
    assert(pad && pad->staId == 4);
    pad->publish();
    pad->start(b);
    assert(peers.owns(3, gen, a.peer) && peers.owns(4, gen, b.peer));
    assert(!peers.owns(3, gen, b.peer) && !peers.owns(BaPeer::kInvalid, gen, b.peer));
    assert(!peers.owns(3, gen + 1, a.peer));
    assert(peers.count(gen) == 2 && peers.tids(gen) == 0x81);
    assert(!peers.reserve(gen, c.peer) && !peers.reserve(gen, a.peer));
    assert(phone->sameAgreement(a) && !phone->sameAgreement(b));
    auto changed = a;
    ++changed.ssn;
    assert(!phone->sameAgreement(changed));
    changed = a;
    --changed.window;
    assert(!phone->sameAgreement(changed));
    changed = a;
    ++changed.token;
    assert(!phone->sameAgreement(changed));

    assert(!phone->duplicate(0, 0, true));
    assert(!pad->duplicate(0, 0, true));
    assert(phone->duplicate(0, 0, true));
    assert(!phone->duplicate(0, 0, false));
    assert(!phone->duplicate(7, 0, true));
    assert(!phone->duplicate(8, 0, true));
    assert(!phone->duplicate(1, 0, true));
    assert(!phone->duplicate(1, 0, true));
    phone->stop(0);
    assert(!phone->active(0) && pad->active(0));
    assert(!phone->duplicate(0, 0, true) && pad->duplicate(0, 0, true));
    phone->start(changed);
    assert(!phone->duplicate(0, 0, true));
    assert(!phone->duplicate(0, 4095, true) && !phone->duplicate(0, 0, true));

    // Unknown remove disposition: quarantine both ID and address until reset.
    phone->retire(false);
    assert(!peers.reserve(gen, a.peer) && !peers.reserve(gen, c.peer));
    pad->retire(true);
    assert(!peers.reserve(gen, a.peer));
    auto *nextPad = peers.reserve(gen, c.peer);
    assert(nextPad && nextPad->staId == 4 && !nextPad->tids());
    // No publish simulates a rejected ADD_STA.
    assert(!peers.reserve(gen, c.peer) && !peers.find(gen, c.peer));
    assert(peers.count(gen) == 0 && peers.tids(gen) == 0);
    auto *fresh = peers.reserve(gen + 1, a.peer);
    assert(fresh && !fresh->tids() && !fresh->pendingDelTids);
    fresh->publish();
    assert(peers.owns(3, gen + 1, a.peer) && !peers.owns(3, gen, a.peer));
    puts("Monterey BA peer isolation, pending requests, retry filtering and quarantine passed");
}
