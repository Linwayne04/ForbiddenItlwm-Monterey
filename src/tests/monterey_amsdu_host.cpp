// SPDX-License-Identifier: GPL-2.0-or-later
// Compiled by monterey_amsdu.py with the actual TX methods from this tree.
#include "hal_iwm/Monterey7265.hpp"
#include "AWDLIwmTx.hpp"
#include <cassert>
#include <cerrno>
#include <cstdio>
#include <vector>

using Bytes = std::vector<uint8_t>;
static const uint8_t local[6] = {2, 1, 2, 3, 4, 5}, peer[6] = {2, 6, 7, 8, 9, 10};
static const uint8_t other[6] = {2, 6, 7, 8, 9, 11}, group[6] = {0x33, 0x33, 0, 0, 0, 0xfb};
static bool failLarge, failSubmit, pacing;
static unsigned live, pairCalls;
static uint64_t nowUS = 1000000;
static uint64_t iwmAwdlTxUptimeUS() { return nowUS; }
static std::vector<Bytes> sent;

struct Packet {
    Bytes bytes;
    size_t len;
    Packet *next = nullptr;
    explicit Packet(size_t size) : bytes(size), len(size) { ++live; }
    ~Packet() { --live; }
};
using mbuf_t = Packet *;
using UInt = unsigned;
using OSObject = void;
using IOReturn = int;
enum {
    MBUF_DONTWAIT,
    kIOReturnError,
    kIOReturnNotReady,
    APPLE80211_VIF_AWDL,
    kIOReturnSuccess = 0,
    MCLBYTES = 2048,
    IEEE80211_QOS_AMSDU = 128,
    IEEE80211_SEQ_SEQ_SHIFT = 4,
    IWM_FLAG_SHUTDOWN = 1,
    IEEE80211_S_RUN,
    IWM_RATE_MCS_ANT_POS = 14,
    IWM_ANT_AB = 3,
    EDCA_AC_BE,
    IWL_RATE_54M_INDEX,
    IWL_RATE_36M_INDEX,
    IWL_RATE_24M_INDEX,
    IWL_RATE_12M_INDEX,
    IWL_RATE_6M_INDEX,
    RATE_MCS_HT_MSK,
    RATE_MCS_SGI_MSK,
    RATE_MCS_CHAN_WIDTH_20,
    RATE_MCS_CHAN_WIDTH_40,
    RATE_MCS_CHAN_WIDTH_80,
    RATE_MCS_VHT_MSK,
    RATE_VHT_MCS_NSS_POS = 4
};
#define IEEE80211_CHAN_ANYC nullptr
#define IEEE80211_IS_CHAN_2GHZ(c) false
#define OSDynamicCast(T, p) static_cast<T *>(p)
#define nitems(x) (sizeof(x) / sizeof((x)[0]))

int mbuf_allocpacket(int, size_t len, unsigned *chunks, mbuf_t *out) {
    assert(*chunks == 1);
    if (failLarge && len > MCLBYTES)
        return ENOBUFS;
    *out = new Packet(len);
    return 0;
}
void mbuf_freem(mbuf_t m) {
    assert(!m->next);
    delete m;
}
void *mbuf_data(mbuf_t m) { return m->bytes.data(); }
size_t mbuf_maxlen(mbuf_t m) { return m->bytes.size(); }
size_t mbuf_len(mbuf_t m) { return m->len; }
size_t mbuf_pkthdr_len(mbuf_t m) { return m->len; }
size_t mbuf_trailingspace(mbuf_t m) { return m->bytes.size() - m->len; }
void mbuf_setlen(mbuf_t m, size_t len) {
    assert(len <= m->bytes.size());
    m->len = len;
}
void mbuf_pkthdr_setlen(mbuf_t m, size_t len) { assert(len == m->len); }
mbuf_t mbuf_next(mbuf_t) { return nullptr; }
mbuf_t mbuf_nextpkt(mbuf_t m) { return m->next; }
void mbuf_setnextpkt(mbuf_t m, mbuf_t next) { m->next = next; }
int mbuf_copydata(mbuf_t m, size_t pos, size_t len, void *out) {
    assert(pos + len <= m->len);
    memcpy(out, m->bytes.data() + pos, len);
    return 0;
}

struct ieee80211_channel {
} channel;
struct Node {
    ieee80211_channel *ni_chan = &channel;
} node;
struct iwm_softc {
    struct {
        Node *ic_bss = &node;
        int ic_state = 0;
    } sc_ic;
    struct {
        ieee80211_channel *channel;
    } sc_phyctxt[1] = {{&::channel}};
    struct {
        int queued = 0, cur = 0;
    } txq[16];
    int sc_generation = 12, sc_flags = 0, sc_nswq = 0, non_shared_ant = 1;
};
Node *ieee80211_ref_node(Node *n) { return n; }
void ieee80211_release_node(void *, Node *) {}
bool iwm_coex_is_shared_ant_avail(iwm_softc *) { return true; }
unsigned iwm_fw_valid_tx_ant(iwm_softc *) { return 3; }
bool iwm_mimo_enabled(iwm_softc *) { return true; }
unsigned iwl_mvm_mac80211_idx_to_hwrate(int) { return 1; }
void iwm_add_task(iwm_softc *, int, int *) {}
struct ItlIwm {
    ItlMonterey::Observer observer7265{};
    iwm_softc com;
    int txBaTask7265 = 0;
    bool gated = false;
    bool inGate() { return gated; }
    ItlIwm *getMainCommandGate() { return this; }
    ItlIwm *getMainWorkLoop() { return this; }
    template <class F> int runAction(F f, void *a, void *b, void *c) {
        assert(!gated);
        gated = true;
        int status = f(nullptr, a, b, c, nullptr);
        gated = false;
        return status;
    }
    bool montereyAwdlTryPair(mbuf_t, mbuf_t);
    int montereyAwdlTxSubmit(mbuf_t);
    unsigned montereyAwdlTxFreeDataSlots(bool *allowPair = nullptr);
    int iwm_tx(iwm_softc *, mbuf_t m, Node *, int, int, int, int, bool agg, bool, uint32_t, int qid = 5,
               int sta = 0, bool = false) {
        assert(gated);
        if (agg) {
            assert(qid == 10 && sta == observer7265.txBaStaId && m->bytes[0] == 0x88);
            assert(observer7265.peers.owns(sta, com.sc_generation, m->bytes.data() + 4));
            assert((ItlAWDL::read16(m->bytes.data() + 22) >> 4) % 256 == com.txq[qid].cur);
        } else {
            assert(m->bytes[0] == 0x08);
        }
        if (agg && m->bytes[24] == 0x80 && failSubmit) {
            mbuf_freem(m);
            return ENOMEM;
        }
        sent.emplace_back(m->bytes.begin(), m->bytes.begin() + m->len);
        com.txq[qid].cur = (com.txq[qid].cur + 1) % 256;
        mbuf_freem(m);
        return 0;
    }
};
bool itlMontereyPeerPacingEnabled() { return pacing; }
unsigned itlMontereyAwdlTxFreeDataSlots(ItlIwm *d, bool *allowPair = nullptr) {
    return d->montereyAwdlTxFreeDataSlots(allowPair);
}
bool itlMontereyTryAwdlPair(ItlIwm *d, mbuf_t a, mbuf_t b) {
    ++pairCalls;
    return d->montereyAwdlTryPair(a, b);
}
void itlMontereyAwdlSetBackpressured(ItlIwm *, bool) {}
struct TxPacketRequest {
    unsigned t, mU, mM, pkt_cnt, unk2, unk3, unk4;
    mbuf_t bufs[8];
};
struct IO80211VirtualInterface {
    mbuf_t queues[8]{};
    std::vector<int> results;
    int getInterfaceRole() { return APPLE80211_VIF_AWDL; }
    void dequeueTxPackets(TxPacketRequest *r) {
        unsigned left = r->t;
        for (int i = 0; i < 8; ++i) {
            mbuf_t *tail = &r->bufs[i];
            while (left && queues[i]) {
                *tail = queues[i];
                queues[i] = queues[i]->next;
                tail = &(*tail)->next;
                --left;
            }
            *tail = nullptr;
        }
    }
    void reportTransmitStatus(mbuf_t m, int status, void *) {
        results.push_back(status);
        mbuf_freem(m);
    }
};
struct AirportItlwm {
    ItlIwm *fHalService;
    uint16_t awdlDataSeq = 0;
    unsigned awdlReqTxCalls = 0, awdlReqTxBackpressure = 0, awdlReqTxDrop = 0, awdlReqTxDeq = 0,
             awdlReqTxSnap = 0, awdlReqTxEth = 0;
    bool awdlTxNeedDrain = false;
    AirportItlwm *awdlPaceTimer = nullptr;
    void setTimeoutUS(unsigned) {}
    void setProperty(const char *, uint32_t, unsigned) {}
    bool copyAwdlAddress(uint8_t *out) {
        memcpy(out, local, 6);
        return true;
    }
    void requestPacketTx(void *, UInt);
    mbuf_t prepareAwdlData(mbuf_t, const uint8_t *);
    int transmitAwdlData(mbuf_t m) { return fHalService->montereyAwdlTxSubmit(m); }
};
#define ITL_MONTEREY_PASSIVE 1
#include "monterey_tx.inc"

static mbuf_t source(const uint8_t *dst, size_t len, uint8_t id, bool snap = false) {
    Bytes ip(len, id);
    ip[0] = 0x60;
    ip[4] = uint8_t((len - 40) >> 8);
    ip[5] = uint8_t(len - 40);
    auto *m = new Packet(14 + (snap ? 16 : 0) + len);
    auto *f = m->bytes.data();
    memcpy(f, dst, 6);
    memcpy(f + 6, local, 6);
    if (snap) {
        size_t written = 0;
        assert(ItlAWDL::buildIPv6DataPayload(ip.data(), len, id, f + 14, len + 16, &written) ==
               ItlAWDL::BuildResult::Ready);
    } else {
        f[12] = 0x86;
        f[13] = 0xdd;
        memcpy(f + 14, ip.data(), len);
    }
    return m;
}

int main() {
    ItlIwm driver;
    AirportItlwm airport{&driver};
    auto &obs = driver.observer7265;
    obs.txReady = obs.standaloneActive = obs.standaloneStaOk = true;
    obs.txGen = driver.com.sc_generation;
    auto *first = obs.peers.reserve(obs.txGen, other);
    first->publish();
    auto *active = obs.peers.reserve(obs.txGen, peer);
    active->publish();
    obs.txBaStaId = active->staId;
    assert(obs.txBaStaId == 4);
    memcpy(obs.txBaPeerAddr, peer, 6);
    memcpy(obs.awdlAddr, local, 6);
    obs.txBaActive = obs.txBaQueueEnabled = true;
    auto &session = obs.txAmsdu;
    assert(!session.isEnabled());
    session.setEnabled(true); // old control 111 must not bypass the 7265D restriction
    session.begin(obs.txGen, 0);
    assert(!session.isEnabled() && !session.offered);
    ItlAWDL::AddbaAnswer unsolicited{session.token, 0, 0, 64, true, true};
    assert(session.takeAnswer(unsolicited, obs.txGen, peer, peer) && !session.canSend(obs.txGen));
    session.enabled = true; // exercise the builder exclusively on the mock radio
    session.begin(obs.txGen, 0);
    assert(session.offered && !session.canSend(obs.txGen));
    ItlAWDL::AddbaAnswer answer{session.token, 0, 0, 64, true, true};
    assert(!session.takeAnswer(answer, obs.txGen + 1, peer, peer));
    assert(!session.takeAnswer(answer, obs.txGen, other, peer));
    ++answer.tid;
    assert(!session.takeAnswer(answer, obs.txGen, peer, peer));
    --answer.tid;
    session.begin(obs.txGen, 1);
    assert(!session.offered && !session.takeAnswer(answer, obs.txGen, peer, peer));
    answer.token = session.token;
    assert(session.takeAnswer(answer, obs.txGen, peer, peer));
    assert(!session.canSend(obs.txGen)); // no offer on ordinary BA retry
    for (int scenario = 0; scenario < 5; ++scenario) {
        session.begin(obs.txGen, 0);
        answer = {session.token, 0, 0, 64, true, true};
        if (scenario == 0)
            answer.amsdu = false;
        if (scenario == 1)
            answer.immediate = false;
        if (scenario == 2)
            answer.status = 37;
        if (scenario == 3)
            answer.window = 0;
        assert(session.takeAnswer(answer, obs.txGen, peer, peer));
        assert(!session.takeAnswer(answer, obs.txGen, peer, peer));
        assert(session.canSend(obs.txGen) == (scenario == 4));
        assert(!session.canSend(obs.txGen + 1));
    }
    auto run = [&](mbuf_t a, mbuf_t b, bool separate = false) {
        IO80211VirtualInterface iface;
        iface.queues[0] = a;
        if (separate)
            iface.queues[1] = b;
        else
            a->next = b;
        sent.clear();
        airport.requestPacketTx(&iface, 0);
        assert(!live);
        return iface.results;
    };
    // A stale active agreement must not turn the next invitation into
    // A-MPDU traffic. Use the same packet sizes as the real radio.
    session.setEnabled(false);
    const unsigned previewPairs = 440; // 1.34 MB before retries
    const unsigned bulkPairs = ItlMonterey::TxBulkBurst::kBytes / (2 * 1484) + 2;
    for (unsigned n = 0; n < previewPairs; ++n) {
        run(source(peer, 1484, 1), source(peer, 1484, 2));
        assert(sent.size() == 2 && sent.front()[0] == 0x08 && sent.back()[0] == 0x08);
        nowUS += 250;
    }
    assert(pairCalls == 0 && obs.txBaWarmupFrames == 2 * previewPairs && !obs.txBaWantRequest);
    for (unsigned n = previewPairs; n < bulkPairs; ++n)
        run(source(peer, 1484, 1), source(peer, 1484, 2));
    assert(sent.size() == 2 && sent.front()[0] == 0x88 && sent.front()[24] == 0 && pairCalls == 0);
    nowUS += ItlMonterey::TxBulkBurst::kGapUS;
    run(source(peer, 1484, 1), source(peer, 1484, 2));
    assert(sent.front()[0] == 0x08 && !obs.txBurst.ready(nowUS));
    obs.txBaActive = obs.txBaQueueEnabled = false;
    obs.watchdogTicks = 42;
    for (unsigned n = 0; n < bulkPairs; ++n)
        run(source(peer, 1484, 1), source(peer, 1484, 2));
    assert(obs.txBaWantRequest && !memcmp(obs.txBaRequestPeer, peer, 6));
    obs.txBaActive = obs.txBaQueueEnabled = true;
    obs.txBaWantRequest = false;
    session.enabled = true;
    driver.com.txq[10].cur = 255;
    obs.txAggSeq = 4095;
    for (unsigned i = 0; i < 16; ++i) {
        auto results = run(source(peer, 1484 - i, 1, i & 1), source(peer, 1500, 2, i & 2));
        assert(results == std::vector<int>({0, 0}) && sent.size() == 1);
        auto &f = sent.front();
        assert(f.size() > 2048 && ItlAWDL::amsduWellFormed(f.data(), f.size(), 2));
        assert(f[24] == 0x80 && f[25] == 0 && obs.txAggSeq == i);
        size_t at = 26;
        for (unsigned j = 0; j < 2; ++j) {
            size_t body = size_t(f[at + 12]) * 256 + f[at + 13];
            ItlAWDL::IPv6PayloadView view{};
            assert(ItlAWDL::parseIPv6DataPayload(f.data() + at + 14, body, &view) ==
                   ItlAWDL::ParseResult::Valid);
            assert(view.length == (j ? 1500 : 1484 - i) && view.bytes[view.length - 1] == j + 1);
            at += body + 14;
            if (!j)
                for (size_t k = 0; k < ItlAWDL::amsduPad(body + 14); ++k)
                    assert(f[at++] == 0);
        }
        assert(at == f.size());
    }
    assert(obs.txAmsduPairs == 16);
    for (auto *flag : {&failLarge, &failSubmit, &pacing}) {
        *flag = true;
        assert(run(source(peer, 1484, 1), source(peer, 1484, 2)) == std::vector<int>({0, 0}));
        assert(sent.size() == 2 && sent[0].back() == 1 && sent[1].back() == 2);
        *flag = false;
    }
    assert(obs.txAmsduFallback == 2);
    for (auto *flag :
         {&session.enabled, &session.agreed, &obs.txBaActive, &obs.txBaQueueEnabled, &active->online}) {
        *flag = false;
        run(source(peer, 1484, 1), source(peer, 1484, 2));
        assert(sent.size() == 2);
        *flag = true;
    }
    run(source(peer, 1484, 1), source(other, 1484, 2));
    assert(sent.size() == 2 && !memcmp(sent[1].data() + 4, other, 6));
    assert(sent[0][0] == 0x88 && sent[1][0] == 0x08);
    assert(obs.txBurst.ready(nowUS));
    // A different receiver cannot steal q10 even with an empty ring.
    obs.watchdogTicks += 5;
    for (unsigned i = 0; i < bulkPairs; ++i) {
        run(source(other, 1484, 1), source(other, 1484, 2));
        assert(sent.size() == 2 && sent[0][0] == 0x08 && sent[1][0] == 0x08);
    }
    assert(!obs.txBaWantRequest && !memcmp(obs.txBulkPeerAddr, peer, 6));
    assert(obs.txBurst.ready(nowUS));
    // The same queue is eligible again after a short AWDL absence.
    nowUS += 350000;
    run(source(peer, 1484, 1), source(group, 1484, 2));
    assert(sent[0][0] == 0x88);
    obs.txBaStaId = first->staId;
    run(source(peer, 1484, 1), source(peer, 1484, 2));
    assert(sent.size() == 2 && sent[0][0] == 0x08 && sent[1][0] == 0x08);
    obs.txBaStaId = active->staId;
    run(source(peer, 1484, 1), source(group, 1484, 2));
    obs.txBurst.note(nowUS, ItlMonterey::TxBulkBurst::kBytes);
    assert(sent.size() == 2 && sent[1][0] == 0x08);
    run(source(peer, 1484, 1), source(peer, 60, 2));
    assert(sent.size() == 2 && sent[1][0] == 0x08);
    run(source(peer, 1484, 1), source(peer, 1484, 2), true);
    assert(sent.size() == 2);
    auto *tail = source(peer, 1484, 2);
    tail->next = source(peer, 1484, 3);
    assert(run(source(peer, 1484, 1), tail).size() == 3 && sent.size() == 2 && sent[1].back() == 3);
    assert(run(source(peer, 1484, 1), new Packet(6)) == std::vector<int>({0, kIOReturnError}));
    assert(sent.size() == 1 && sent[0].back() == 1);
    obs.txBaWindow = 8;
    driver.com.txq[10].queued = 8;
    assert(driver.montereyAwdlTxFreeDataSlots() == 0);
    driver.com.txq[10].queued = 7;
    assert(driver.montereyAwdlTxFreeDataSlots() == 1);
    driver.com.txq[10].queued = 0;
    auto *large = source(peer, 1484, 1);
    auto *next = large;
    for (unsigned i = 2; i <= 18; ++i) {
        next->next = source(peer, 1484, i);
        next = next->next;
    }
    assert(run(source(peer, 1484, 0), large).size() == 19);
    assert(sent.size() == 10 && sent.back().back() == 18);
    session.clear();
    run(source(peer, 1484, 1), source(peer, 1484, 2));
    assert(sent.size() == 2);
    puts("Monterey TX burst, 7265D gate, pair, padding, sequence wrap, ownership and fallback tests passed");
}
