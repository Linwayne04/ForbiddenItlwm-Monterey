// SPDX-License-Identifier: GPL-2.0-or-later
// Compiled with production methods by monterey_ba_firmware.py.
#include "hal_iwm/Monterey7265.hpp"
#include <cassert>
#include <cerrno>
#include <cstdio>
#include <vector>

using OSObject = void;
using IOReturn = int;
using mbuf_t = uint8_t *;
using IOEthernetController = struct Controller;
enum {
    kIOReturnSuccess, kIOReturnNotReady, kIOReturnNoMemory, kIOReturnBadArgument, kIOReturnError,
    IWM_ADD_STA = 0x18, IWM_ADD_STA_SUCCESS = 1, IWM_ADD_STA_STATUS_MASK = 0xff,
    IWM_SCD_QUEUE_CFG = 0x1d, IWM_SCD_CFG_DISABLE_QUEUE = 0, IWM_FLAG_SHUTDOWN = 1,
    IWM_STA_MODE_MODIFY = 1, IWM_STA_MODIFY_QUEUES = 1, IWM_STA_MODIFY_TID_DISABLE_TX = 2,
    IWM_STA_MODIFY_ADD_BA_TID = 8, IWM_STA_MODIFY_REMOVE_BA_TID = 16,
    IWM_STA_LINK = 1, IWM_TX_RING_COUNT = 8, IWM_TX_FIFO_BE = 1,
    IWM_STA_FLG_FAT_EN_80MHZ = 1, IWM_STA_FLG_FAT_EN_40MHZ, IWM_STA_FLG_FAT_EN_20MHZ,
    IWM_STA_FLG_MIMO_EN_MIMO2, IWM_STA_FLG_MIMO_EN_SISO, IWM_STA_FLG_MAX_AGG_SIZE_128K,
    IWM_STA_FLG_AGG_MPDU_DENS_4US, IWM_STA_FLG_FAT_EN_MSK, IWM_STA_FLG_MIMO_EN_MSK,
    IWM_STA_FLG_MAX_AGG_SIZE_MSK, IWM_STA_FLG_AGG_MPDU_DENS_MSK,
    IWM_ANT_AB = 3, MBUF_DONTWAIT = 0
};
#define IWM_FW_CMD_ID_AND_COLOR(a,b) 0
#define IEEE80211_ADDR_COPY(dst,src) memcpy(dst,src,6)
#define MIN(a,b) ((a)<(b)?(a):(b))
#ifndef isset
#define isset(a,b) false
#endif
#ifndef htole32
#define htole32(x) (x)
#define htole16(x) (x)
#endif

struct iwm_add_sta_cmd {
    uint8_t sta_id, addr[6], station_type, add_modify, modify_mask;
    uint8_t remove_immediate_ba_tid, add_immediate_ba_tid;
    uint16_t tid_disable_tx, add_immediate_ba_ssn, rx_ba_window;
    uint32_t mac_id_n_color, tfd_queue_msk, station_flags, station_flags_msk;
};
struct iwm_add_sta_cmd_v7 : iwm_add_sta_cmd {};
struct iwm_scd_txq_cfg_cmd { int scd_queue, enable, sta_id, tid; };
struct iwm_error_event_table {
    uint32_t valid, error_id, blink2, ilink1, ilink2, data1, data2, data3, log_pc, hcmd, last_cmd_id;
};
struct Ring {
    int cur, queued, tail, read;
    struct Item { mbuf_t m; } data[IWM_TX_RING_COUNT];
};
struct iwm_softc {
    int sc_generation = 5, sc_flags = 0;
    struct { uint32_t uc_error_event_table = 0x800000; } sc_uc;
    Ring txq[16]{};
};
struct Controller {
    template<class... A> void setProperty(A...) {}
};
void itlMontereyWakeAwdlTx(IOEthernetController *) {}
int splnet() { return 0; }
void splx(int) {}
static uint64_t nowUS = 5000000;
void clock_get_uptime(uint64_t *t) { *t = nowUS * 1000; }
void absolutetime_to_nanoseconds(uint64_t t, uint64_t *ns) { *ns = t; }
bool iwm_mimo_enabled(iwm_softc *) { return true; }
unsigned iwm_fw_valid_tx_ant(iwm_softc *) { return 3; }
int mbuf_allocpacket(int, size_t n, unsigned *, mbuf_t *out) { *out = new uint8_t[n]{}; return 0; }
void mbuf_freem(mbuf_t m) { delete[] m; }
void *mbuf_data(mbuf_t m) { return m; }
void mbuf_setlen(mbuf_t, size_t) {}
void mbuf_pkthdr_setlen(mbuf_t, size_t) {}
struct ItlIwm {
    void iwm_txd_done(iwm_softc *, Ring::Item *item) { mbuf_freem(item->m); item->m = nullptr; }
    void iwm_reset_tx_ring(iwm_softc *, Ring *ring) { assert(!ring->queued); *ring = {}; }
    ItlMonterey::Observer observer7265{};
    iwm_softc com;
    Controller ctl;
    std::vector<iwm_add_sta_cmd> cmds;
    std::vector<int> events;
    iwm_error_event_table fault{};
    int transport = 0, disableError = 0, reply = 1;
    bool restart = false, gated = false;
    unsigned accepted = 0, declined = 0, requests = 0;
    ItlIwm() {
        auto &o = observer7265;
        o.standaloneGen = o.txGen = com.sc_generation;
        o.txReady = o.standaloneActive = o.standaloneStaOk = true;
        o.awdlAddr[0] = 2;
    }
    Controller *getController() { return &ctl; }
    ItlIwm *getMainCommandGate() { return this; }
    ItlIwm *getMainWorkLoop() { return this; }
    bool inGate() { return gated; }
    template<class F> int runAction(F f, void *a, void *b = nullptr) {
        assert(!gated);
        gated = true;
        int status = f(nullptr, a, b, nullptr, nullptr);
        gated = false;
        return status;
    }
    int iwm_read_mem(iwm_softc *, uint32_t, iwm_error_event_table *out, size_t) {
        *out = fault;
        return 0;
    }
    bool iwm_nic_lock(iwm_softc *) { return true; }
    void iwm_nic_unlock(iwm_softc *) {}
    int iwm_enable_txq(iwm_softc *, int sta, int q, int, int, int tid, int agg) {
        assert(q == 10 && agg && tid == 0);
        events.push_back(100 + sta);
        return 0;
    }
    int iwm_monterey_send_peer_lq(iwm_softc *) {
        events.push_back(200 + observer7265.txBaStaId);
        return 0;
    }
    int iwm_flush_tx_path(iwm_softc *, int mask) {
        assert(mask == 1 << 10);
        events.push_back(300);
        return 0;
    }
    int iwm_send_cmd_pdu(iwm_softc *, int op, int, size_t, iwm_scd_txq_cfg_cmd *cmd) {
        assert(op == IWM_SCD_QUEUE_CFG && cmd->scd_queue == 10 && cmd->enable == 0);
        events.push_back(400 + cmd->sta_id);
        return disableError;
    }
    int iwm_send_cmd_pdu_status(iwm_softc *sc, int op, size_t, iwm_add_sta_cmd *cmd, uint32_t *status) {
        assert(!gated && op == IWM_ADD_STA && ItlMonterey::BaPeers::validId(cmd->sta_id));
        cmds.push_back(*cmd);
        events.push_back(cmd->modify_mask);
        if (restart)
            ++sc->sc_generation;
        *status = reply;
        return transport;
    }
    int montereyAwdlTxSubmit(mbuf_t m) {
        assert(m[24] == 3);
        if (m[25] == 1)
            m[27] ? ++declined : ++accepted;
        if (m[25] == 0)
            ++requests;
        mbuf_freem(m);
        return 0;
    }
    void iwm_monterey_publish_ba(iwm_softc *);
    int iwm_monterey_ba_sta_cmd(iwm_softc *, iwm_add_sta_cmd &, int, uint32_t &);
    int iwm_monterey_remove_rx_tid(iwm_softc *, ItlMonterey::BaPeer &, uint8_t, int);
    int iwm_monterey_ensure_peer_sta(iwm_softc *, const uint8_t *, int, uint32_t *);
    void iwm_monterey_tx_ba_teardown(iwm_softc *, bool = false, bool = false);
    static void iwm_monterey_tx_ba_task(void *);
    static void iwm_monterey_rx_ba_task(void *);
    void iwm_monterey_fault(iwm_softc *, const char *, bool);
    void receive(const ItlAWDL::AddbaRequest &req) {
        assert(observer7265.rxBaPending.note(req));
        iwm_monterey_rx_ba_task(this);
    }
    void transmit(const ItlAWDL::AddbaRequest &req) {
        auto &o = observer7265;
        memcpy(o.txBulkPeerAddr, req.peer, 6);
        memcpy(o.txBaRequestPeer, req.peer, 6);
        o.txBurst.note(nowUS, ItlMonterey::TxBulkBurst::kBytes);
        o.txBaWantRequest = true;
        iwm_monterey_tx_ba_task(this);
    }
    void answer() {
        auto &o = observer7265;
        o.txBaAnswer = {o.txAmsdu.token, 0, 0, 64, true, false};
        assert(o.txAmsdu.takeAnswer(o.txBaAnswer, com.sc_generation, o.txBaPeerAddr, o.txBaPeerAddr));
        o.txBaAnswerReady = true;
        iwm_monterey_tx_ba_task(this);
    }
};

#include "monterey_ba.inc"

int main() {
    ItlAWDL::AddbaRequest a{{2, 1, 2, 3, 4, 5}, {}, 9, 0, true, true, 64, 123};
    auto b = a, c = a;
    b.peer[5] = 6;
    c.peer[5] = 7;
    ItlIwm d;
    auto &o = d.observer7265;
    const int gen = d.com.sc_generation;
    d.receive(a);
    assert(d.accepted == 1 && d.cmds.size() == 2 && d.cmds[0].sta_id == 3);
    d.receive(a);
    assert(d.accepted == 2 && d.cmds.size() == 2 && o.rxBaSessions == 1);
    d.transmit(b);
    assert(d.requests == 1 && o.txBaStaId == 4 && d.cmds.size() == 3);
    d.answer();
    assert(o.txBaActive && o.txBaQueueEnabled && d.cmds.back().sta_id == 4);
    assert(d.events == std::vector<int>({0, 8, 0, 104, 3, 204}));
    d.receive(b);
    assert(d.cmds.back().sta_id == 4 && o.peers.find(gen, b.peer)->active(0));
    ++a.ssn;
    d.receive(a);
    assert(d.cmds.size() == 7 && d.cmds[5].sta_id == 3 && d.cmds[5].modify_mask == 16);
    assert(d.cmds[6].sta_id == 3 && d.cmds[6].add_immediate_ba_ssn == a.ssn);
    d.receive(c);
    d.transmit(c);
    assert(d.declined == 1 && d.cmds.size() == 7 && d.requests == 1);
    assert(o.txBaActive && o.txBaStaId == 4 && !o.txBaFaulted && !o.rxBaFaulted);
    o.peers.find(gen, a.peer)->pendingDelTids = 1;
    d.iwm_monterey_rx_ba_task(&d);
    assert(d.cmds.size() == 8 && d.cmds.back().sta_id == 3 && d.cmds.back().modify_mask == 16);
    assert(o.peers.find(gen, b.peer)->active(0) && !o.peers.find(gen, a.peer)->active(0));
    d.events.clear();
    o.txBaPendingDel = o.kBaIdle;
    d.iwm_monterey_tx_ba_task(&d);
    assert(d.events == std::vector<int>({2, 300, 404, 1}));
    assert(!o.txBaActive && !o.txBaQueueEnabled && o.txBaIdleCloses == 1);
    assert(o.peers.count(gen) == 2 && o.peers.find(gen, b.peer)->active(0));
    d.transmit(c);
    assert(!o.txBaFaulted && d.requests == 1);
    d.transmit(a);
    d.answer();
    assert(o.txBaStaId == 3 && o.txBaActive && d.requests == 2);
    // Failed SCD stop must not clear the firmware queue mask or free DMA.
    d.events.clear();
    d.disableError = EWOULDBLOCK;
    d.com.txq[10].queued = 1;
    d.com.txq[10].data[0].m = new uint8_t[1];
    d.iwm_monterey_tx_ba_teardown(&d.com);
    assert(d.events == std::vector<int>({2, 300, 403}));
    assert(o.txBaQueueEnabled && !o.txBaActive && o.baCommandFailedGen == gen);
    assert(d.com.txq[10].queued == 1 && d.com.txq[10].data[0].m);
    mbuf_freem(d.com.txq[10].data[0].m);
    d.com.txq[10].data[0].m = nullptr;
    // A late transport timeout may leave a live station in firmware. Neither
    // worker may submit another ADD_STA or reallocate that ID.
    ItlIwm timeout;
    timeout.transport = EWOULDBLOCK;
    timeout.receive(a);
    timeout.transport = 0;
    timeout.transmit(a);
    timeout.receive(b);
    assert(timeout.declined == 2 && timeout.cmds.size() == 1 && !timeout.requests);
    assert(timeout.observer7265.rxBaLastAddPeerStatus == (0x80000000U | EWOULDBLOCK));
    assert(!timeout.observer7265.peers.count(gen));
    ++timeout.com.sc_generation;
    ++timeout.observer7265.standaloneGen;
    timeout.receive(b);
    assert(timeout.accepted == 1 && timeout.cmds.size() == 3);
    // A delayed positive reply after the peer or flow changed cannot pin q10.
    ItlIwm late;
    late.transmit(a);
    nowUS += ItlMonterey::TxBulkBurst::kGapUS;
    late.answer();
    assert(!late.observer7265.txBaQueueEnabled && late.cmds.size() == 1);
    late.transmit(a);
    memcpy(late.observer7265.txBulkPeerAddr, b.peer, 6);
    late.answer();
    assert(!late.observer7265.txBaQueueEnabled && late.cmds.size() == 1);
    ItlIwm rejected;
    rejected.reply = 4;
    rejected.receive(a);
    rejected.reply = 1;
    rejected.receive(a);
    rejected.receive(b);
    assert(rejected.declined == 2 && rejected.accepted == 1 && rejected.cmds.size() == 3);
    assert(rejected.cmds.back().sta_id == 4);
    rejected.reply = 4;
    ++b.ssn;
    rejected.receive(b);
    assert(rejected.declined == 3 && rejected.cmds.back().modify_mask == 16);
    assert(rejected.observer7265.peers.find(gen, b.peer)->active(0));
    ItlIwm reset;
    reset.restart = true;
    reset.receive(a);
    assert(reset.cmds.size() == 1 && !reset.accepted && !reset.declined);
    assert(!reset.observer7265.peers.count(gen));
    for (unsigned id : {0U, 3U, 4U, 5U}) {
        ItlIwm crash;
        crash.fault.valid = 1;
        crash.fault.error_id = 0x2073;
        crash.fault.data1 = id;
        crash.fault.hcmd = 0x930018;
        crash.iwm_monterey_fault(&crash.com, "fw-sw-err-legacy", true);
        auto &state = crash.observer7265;
        const bool match = (id == 3 || id == 4);
        assert(state.baQuarantined == match && state.txDisabled != match);
        assert(state.rxBaEnabled != match && state.txBaEnabled != match);
        assert(!state.txReady && !state.standaloneActive && !state.standaloneLatched);
        state.standaloneActive = true;
        crash.iwm_monterey_fault(&crash.com, "fw-sw-err-legacy", true);
        assert(state.standaloneLatched);
    }
    puts("Monterey BA workers: two peers, q10 stop order, timeout, firmware reset and fallback passed");
}
