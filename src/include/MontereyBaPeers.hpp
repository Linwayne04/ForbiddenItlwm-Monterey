// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "AWDLBlockAck.hpp"

namespace ItlMonterey {

// The serial iwmns worker owns reservation and firmware commands. Only a
// successful ADD_STA publishes a station for use by the interrupt/TX paths.
struct BaPeer {
    static constexpr uint8_t kInvalid = 0xff;
    uint8_t addr[6] = {};
    int generation = -1;
    uint8_t staId = kInvalid;
    bool online = false;
    uint8_t activeTids = 0;
    uint8_t pendingDelTids = 0;
    uint8_t token[8] = {};
    uint16_t ssn[8] = {};
    uint16_t window[8] = {};
    uint16_t lastSeq[8] = {}; // bit 15 indicates validity

    bool live(int gen) const {
        return __atomic_load_n(&online, __ATOMIC_ACQUIRE) && generation == gen;
    }
    void publish() { __atomic_store_n(&online, true, __ATOMIC_RELEASE); }
    void retire(bool removed) {
        __atomic_store_n(&online, false, __ATOMIC_RELEASE);
        if (removed)
            generation = -1;
    }
    uint8_t tids() const { return __atomic_load_n(&activeTids, __ATOMIC_ACQUIRE); }
    bool active(unsigned tid) const { return tid < 8 && (tids() & (1U << tid)); }

    bool sameAgreement(const ItlAWDL::AddbaRequest &req) const {
        return active(req.tid) && req.token == token[req.tid] &&
            req.ssn == ssn[req.tid] && req.window == window[req.tid] &&
            !memcmp(addr, req.peer, 6);
    }
    void start(const ItlAWDL::AddbaRequest &req) {
        const uint8_t tid = req.tid;
        if (tid >= 8)
            return;
        token[tid] = req.token;
        ssn[tid] = req.ssn;
        window[tid] = req.window;
        __atomic_store_n(&lastSeq[tid], uint16_t(0), __ATOMIC_RELEASE);
        __atomic_fetch_or(&activeTids, uint8_t(1U << tid), __ATOMIC_RELEASE);
    }
    void stop(unsigned tid) {
        if (tid < 8)
            __atomic_fetch_and(&activeTids, uint8_t(~(1U << tid)), __ATOMIC_RELEASE);
    }
    // Only suppress a consecutive retry on this peer and this negotiated
    // TID. A fresh frame with a reused sequence may contain a TCP ACK.
    bool duplicate(unsigned tid, uint16_t seq, bool retry) {
        if (!active(tid))
            return false;
        const uint16_t tagged = uint16_t(0x8000U | (seq & 0xfffU));
        const uint16_t previous = __atomic_exchange_n(&lastSeq[tid], tagged, __ATOMIC_ACQ_REL);
        return retry && previous == tagged;
    }
};

struct BaPeers {
    static constexpr unsigned kFirst = 3;
    static constexpr unsigned kSlots = 2;
    BaPeer slots[kSlots]{};

    static bool validId(unsigned id) { return id >= kFirst && id < kFirst + kSlots; }
    BaPeer *find(int gen, const uint8_t *addr) {
        for (auto &entry : slots)
            if (entry.live(gen) && !memcmp(entry.addr, addr, 6))
                return &entry;
        return nullptr;
    }
    bool owns(uint8_t id, int gen, const uint8_t *addr) const {
        if (!validId(id))
            return false;
        const auto &entry = slots[id - kFirst];
        return entry.live(gen) && !memcmp(entry.addr, addr, 6);
    }
    // Never evict a live station on a peer change. A failed/ambiguous add
    // occupies its ID and address until the next firmware generation.
    BaPeer *reserve(int gen, const uint8_t *addr) {
        if (gen < 0)
            return nullptr;
        for (const auto &entry : slots)
            if (entry.generation == gen && !memcmp(entry.addr, addr, 6))
                return nullptr;
        for (unsigned i = 0; i < kSlots; ++i) {
            auto &entry = slots[i];
            if (entry.generation == gen)
                continue;
            entry.retire(true);
            entry.generation = gen;
            entry.staId = uint8_t(kFirst + i);
            memcpy(entry.addr, addr, 6);
            __atomic_store_n(&entry.activeTids, uint8_t(0), __ATOMIC_RELEASE);
            __atomic_store_n(&entry.pendingDelTids, uint8_t(0), __ATOMIC_RELEASE);
            return &entry;
        }
        return nullptr;
    }
    unsigned count(int gen) const {
        unsigned n = 0;
        for (const auto &entry : slots)
            n += entry.live(gen);
        return n;
    }
    uint8_t tids(int gen) const {
        uint8_t mask = 0;
        for (const auto &entry : slots)
            if (entry.live(gen))
                mask |= entry.tids();
        return mask;
    }
};

// All accesses to this queue run on the main workloop gate. A DELBA
// invalidates only earlier queued requests for that sender and TID.
struct BaPending {
    ItlAWDL::PendingAddbaRequests lists[BaPeers::kSlots]{};
    void clear() {
        for (auto &list : lists)
            list.clear();
    }
    bool note(const ItlAWDL::AddbaRequest &req) {
        for (auto &list : lists)
            if (list.peer() && !memcmp(list.peer(), req.peer, 6))
                return list.note(req);
        for (auto &list : lists)
            if (list.empty())
                return list.note(req);
        return false;
    }
    void discard(const uint8_t *peer, unsigned tid) {
        for (auto &list : lists)
            if (list.peer() && !memcmp(list.peer(), peer, 6))
                list.discard(tid);
    }
    bool take(ItlAWDL::AddbaRequest &req) {
        for (auto &list : lists)
            if (list.take(0, req))
                return true;
        return false;
    }
};

} // namespace ItlMonterey
