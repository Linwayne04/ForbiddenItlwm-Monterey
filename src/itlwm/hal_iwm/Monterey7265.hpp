// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "AWDLFrameParser.hpp"
#include "AWDLDataFrame.hpp"
#include "AWDLBlockAck.hpp"
#include "MontereyLinkStats.hpp"
#include "MontereyTxBudget.hpp"
#include "MontereyTxAmsdu.hpp"
namespace ItlMonterey {
struct Observer {
    LinkStats linkStats{};
    unsigned antennaOverride = 0;
    bool shortUnicastBudget = false;
    unsigned unicastCompletions = 0;
    unsigned unicastAckMisses = 0;
    unsigned unicastBtKills = 0;
    unsigned unicastAirUS = 0;
    unsigned publishedUnicastCompletions = 0;
    unsigned publishedUnicastAckMisses = 0;
    unsigned publishedUnicastBtKills = 0;
    unsigned publishedUnicastAirUS = 0;
    unsigned linkStatsPublishedTotal = 0;
    unsigned rxFrames = 0;
    unsigned rxMgmt = 0;
    unsigned rxAction = 0;
    unsigned actions = 0;
    unsigned rxAwdlFwd = 0;
    unsigned rxDataFwd = 0;
    unsigned rxMcastData = 0;
    unsigned rxUcastData = 0;
    unsigned txSub = 0;
    unsigned txOk = 0;
    unsigned txFail = 0;
    unsigned txDataSub = 0;
    unsigned txDataOk = 0;
    unsigned txDataFail = 0;
    unsigned txDataRetryLimit = 0;
    unsigned lastPublishedTxDataRetryLimit = 0;
    unsigned txCompSkip = 0;
    unsigned lastPublishedTxCompSkip = 0;
    unsigned txStallCount = 0;
    unsigned lastPublishedTxStallCount = 0;
    unsigned txEnobufs = 0;
    unsigned lastPublishedTxEnobufs = 0;
    bool awdlTxBackpressured = false;
    unsigned lastPublishedTxRingQueued = 0xffffffffU;
    unsigned watchdogTicks = 0;
    unsigned txLastProgressTicks = 0;
    unsigned txStallSinceTick = 0;
    unsigned unicastRateMbps = 36;
    uint32_t unicastTxMode = 6; // 0=legacy, 1=HT-MCS7-20M, 2=HT-MCS15-20M-2x2, 3=HT-MCS15-40M-2x2, 4=VHT-MCS8-20M-2x2, 5=VHT-MCS9-80M-2x2, 6=auto-adaptive
    uint32_t autoRateStep = 3; // 0=36M legacy, 1=HT-MCS15-20M(144M), 2=HT-MCS15-40M(300M), 3=VHT-MCS7-80M(650M), 4=VHT-MCS9-80M(867M)
    uint32_t lastPublishedAutoRateStep = 0xffffffffU;
    unsigned autoRateCleanStreak = 0;
    unsigned autoRateFailStreak = 0;
    uint32_t standalonePhyBw = 80; // 20, 40, or 80 MHz on 5 GHz standalone AWDL
    uint32_t actualPhyBw = 20;
    uint32_t lastPublishedActualPhyBw = 0;
    uint32_t rxLastRateFlags = 0;
    uint32_t lastPublishedRxLastRateFlags = 0;
    uint32_t txLastRateFlags = 0;
    uint32_t lastPublishedTxLastRateFlags = 0;
    uint16_t edcaTxopUS = 3008; // 3 ms EDCA BE TXOP burst (ctl=103 on, ctl=104 off)
    bool rxBaEnabled = true;    // RX Block Ack (A-MPDU receive) enabled (ctl=105 on, ctl=106 off)
    bool rxBaFaulted = false;
    bool rxBaPeerStaAdded = false;
    int rxBaPeerGen = -1;
    uint8_t rxBaPeerAddr[6] = {};
    uint8_t rxBaActiveTids = 0;
    uint8_t rxBaPendingDelTids = 0;
    uint16_t rxBaSeq = 1;
    ItlAWDL::PendingAddbaRequests rxBaPending{};
    ItlAWDL::RxSequenceTracker rxSeqTracker{};
    unsigned rxAddbaReq = 0;
    unsigned lastPublishedRxAddbaReq = 0;
    unsigned rxBaSessions = 0;
    unsigned lastPublishedRxBaSessions = 0;
    unsigned rxBaAnswers = 0;
    unsigned lastPublishedRxBaAnswers = 0;
    unsigned rxDelba = 0;
    unsigned lastPublishedRxDelba = 0;
    unsigned rxAmpduFrames = 0;
    unsigned lastPublishedRxAmpduFrames = 0;
    unsigned rxDupDropped = 0;
    unsigned lastPublishedRxDupDropped = 0;
    static constexpr uint8_t kPeerStaId = 3;
    static constexpr int kTxAggQid = 10; // IWM_FIRST_AGG_TX_QUEUE + 0 (TID 0)
    static constexpr uint8_t kTxAggTid = 0;
    static constexpr int kTxAggWindow = 62; // strictly < 64 BA window

    uint32_t rxBaLastAddPeerStatus = 0;
    uint32_t rxBaLastStatus = 0;
    bool txBaEnabled = true;        // TX Block Ack (A-MPDU upload) enabled (ctl=107 on, ctl=108 off)
    bool txBaUseLqTable = true;     // Use IWM_LQ_CMD + IWM_TX_CMD_FLG_STA_RATE on agg queue (ctl=109 on, ctl=110 off)
    bool txBaFaulted = false;
    bool txBaActive = false;        // Bulk unicast data (>400B) routes to qid=10, sta_id=3, QoS TID 0
    bool txBaQueueEnabled = false;  // SCD qid=10 enabled in firmware
    bool txBaWantRequest = false;   // Set by TX path to ask txBaTask7265 to send ADDBA Request
    bool txBaAnswerReady = false;   // Set by rx.cpp when ADDBA Response arrives
    enum : uint8_t { kBaKeep = 0, kBaClose = 1, kBaIdle = 2 };
    uint8_t txBaPendingDel = kBaKeep;
    uint8_t txBaPeerAddr[6] = {};
    uint8_t txBaRequestPeer[6] = {};
    ItlAWDL::AddbaAnswer txBaAnswer{};
    TxAmsduSession txAmsdu{};
    unsigned txBaWindow = kTxAggWindow;
    unsigned txAmsduPairs = 0;
    unsigned txAmsduFallback = 0;
    unsigned lastPublishedTxAmsduPairs = 0;
    unsigned lastPublishedTxAmsduFallback = 0;
    unsigned lastPublishedTxAmsduAgreed = 0;
    uint16_t txAggSeq = 0;
    uint16_t txBaMgmtSeq = 1;
    TxBulkBurst txBurst{};
    unsigned txBaWarmupFrames = 0;
    unsigned lastPublishedTxBaWarmupFrames = 0;
    unsigned txBaIdleCloses = 0;
    unsigned lastPublishedTxBaIdleCloses = 0;
    uint8_t txBulkPeerAddr[6] = {};
    unsigned txBaAttempts = 0;
    unsigned txBaLastTryTick = 0;
    unsigned txBaReqsSent = 0;
    unsigned lastPublishedTxBaReqsSent = 0;
    unsigned txBaAnswersRx = 0;
    unsigned lastPublishedTxBaAnswersRx = 0;
    unsigned txAggSub = 0;
    unsigned lastPublishedTxAggSub = 0;
    unsigned txAggRuns = 0;
    unsigned lastPublishedTxAggRuns = 0;
    unsigned txAggFrames = 0;
    unsigned lastPublishedTxAggFrames = 0;
    unsigned txAggMax = 0;
    unsigned lastPublishedTxAggMax = 0;
    unsigned txAggBaRuns = 0;
    unsigned lastPublishedTxAggBaRuns = 0;
    unsigned txAggBaTxed = 0;
    unsigned lastPublishedTxAggBaTxed = 0;
    unsigned txAggBaAcked = 0;
    unsigned lastPublishedTxAggBaAcked = 0;
    unsigned txAggBaMax = 0;
    unsigned lastPublishedTxAggBaMax = 0;
    unsigned txAggSingleOk = 0;
    unsigned lastPublishedTxAggSingleOk = 0;
    unsigned txAggSingleFail = 0;
    unsigned lastPublishedTxAggSingleFail = 0;
    unsigned txAggBarsSent = 0;
    unsigned lastPublishedTxAggBarsSent = 0;
    unsigned txAggLastProgressTicks = 0;
    unsigned txAggStallSinceTick = 0;
    unsigned txAggStalls = 0;
    unsigned lastPublishedTxAggStalls = 0;
    unsigned lastPublishedTxAggRingQueued = 0xffffffffU;
    uint16_t rxLastSeq[8] = {};
    uint8_t rxLastSeqValid = 0;
    uint32_t txBaLastDelbaReason = 0;
    uint32_t lastPublishedTxBaLastDelbaReason = 0xffffffffU;
    uint32_t txBaQueueErr = 0;
    uint32_t txBaStaStatus = 0;
    uint32_t txBaLqErr = 0;
    unsigned swErrCount = 0;
    unsigned initTaskCount = 0;
    uint32_t fwErrId = 0;
    uint32_t fwErrBlink2 = 0;
    uint32_t fwErrIlink1 = 0;
    uint32_t fwErrData1 = 0;
    uint32_t fwErrData2 = 0;
    uint32_t fwErrData3 = 0;
    uint32_t fwErrIlink2 = 0;
    uint32_t fwErrLogPc = 0;
    uint32_t fwErrHcmd = 0;
    uint32_t fwErrLastCmd = 0;
    char fwErrCtx[64] = {};
    bool faultPublished = false;
    uint32_t txLastStatus = 0;
    uint32_t lastChannel = 0;
    uint32_t lastActionHdr = 0;
    uint32_t lastAwdlChannel = 0;

    unsigned lastPublishedFrames = 0;
    unsigned lastPublishedMgmt = 0;
    unsigned lastPublishedAction = 0;
    unsigned lastPublished = 0;
    unsigned lastPublishedAwdlFwd = 0;
    unsigned lastPublishedDataFwd = 0;
    unsigned lastPublishedMcastData = 0;
    unsigned lastPublishedUcastData = 0;
    unsigned lastPublishedActualPhyChan = 0;
    unsigned lastPublishedPeerChanActions = 0;
    struct PeerChanInfo {
        uint8_t valid = 0;
        uint8_t rxCh = 0;
        uint8_t masterCh = 0;
        uint8_t nextCh = 0;
        uint16_t awPeriod = 0;
        uint8_t slots[16] = {};
        uint8_t hasSlots = 0;
        unsigned actions = 0;
    } peerChan[LinkStats::kSlots] = {};
    unsigned lastPublishedTxSub = 0;
    unsigned lastPublishedTxOk = 0;
    unsigned lastPublishedTxFail = 0;
    unsigned lastPublishedTxDataSub = 0;
    unsigned lastPublishedTxDataOk = 0;
    unsigned lastPublishedTxDataFail = 0;
    unsigned lastPublishedSwErr = 0;
    unsigned lastPublishedInitTask = 0;
    uint32_t lastPublishedTxLastStatus = 0xffffffffU;
    uint32_t lastPublishedChannel = 0;
    uint32_t lastPublishedActionHdr = 0;
    uint32_t lastPublishedAwdlChannel = 0;

    unsigned listenAttempted = 0;
    unsigned runTicks = 0;
    uint32_t listenMode = 0; // 0 = dual-MAC LISTENER, 1 = single-MAC STA filter
    uint32_t lastPublishedListenMode = 0xffffffffU;
    int pendingCtl = 0;
    int lastAppliedCtl = 0;
    uint32_t singleMacErr = 0;
    // Unassociated standalone AWDL context (default: BSS_STA + explicit AWDL MCAST filter on 5 GHz Ch 149).
    uint32_t standaloneMacMode = 4; // 0=LISTENER+promisc, 1=LISTENER+bssid, 2=IBSS, 3=IBSS+promisc, 4=BSS_STA
    uint8_t standaloneStaId = 0; // IWM_STATION_ID (0) for BSS_STA or IWM_MONITOR_STA_ID (1) for LISTENER
    bool standaloneEnabled = true;
    bool standaloneActive = false;
    bool standaloneLatched = false;
    bool standaloneLatchPublished = false;
    bool standaloneStaOk = false;
    unsigned standaloneAttempted = 0;
    unsigned standaloneTicks = 0;
    unsigned standaloneFaults = 0;
    int standaloneGen = -1;
    uint8_t standaloneChan = 149;
    uint8_t standaloneBoundChan = 0;
    uint32_t standalonePhy = 0;
    int txQid = 5; // 5 = BSS_STA BE queue (IWM_DQA_MIN_MGMT_QUEUE + EDCA_AC_BE), 2 = MONITOR_QUEUE
    unsigned lastPublishedErrSeq = 0;
    bool listenDisabled = false;
    bool txDisabled = false;
    bool promiscEnabled = false;
    bool listenActive = false;
    bool singleMacActive = false;
    bool dualMacFailed = false;
    bool singleMacFailed = false;
    bool fallbackAnnounced = false;
    bool txReady = false;
    bool faultLatched = false;
    int listenGen = -1;
    int txGen = -1;
    uint32_t boundPhy = 0;
    uint32_t boundStaMac = 0;
    bool boundIs2GHz = false;
    uint8_t listenBssid[6] = {};
    uint8_t awdlAddr[6] = {};
    uint16_t dataSeq = 0;
    const char *lastResetReason = "none";
    const char *lastPublishedResetReason = nullptr;

    // Called after legacy RX length, CRC and overrun checks. Never owns the buffer.
    // Returns true if frame is a valid AWDL Action frame.
    bool observe(const uint8_t *p, size_t size, uint32_t channel = 0) {
        if (!p || size < 10) return false;
        __atomic_fetch_add(&rxFrames, 1U, __ATOMIC_RELAXED);
        if (channel)
            __atomic_store_n(&lastChannel, channel, __ATOMIC_RELAXED);
        if ((p[0] & 0x0c) != 0x00) return false;
        __atomic_fetch_add(&rxMgmt, 1U, __ATOMIC_RELAXED);
        if (p[0] != 0xd0) return false;
        __atomic_fetch_add(&rxAction, 1U, __ATOMIC_RELAXED);
        if (size >= 28) {
            const uint32_t hdr = ((uint32_t)p[24] << 24) | ((uint32_t)p[25] << 16) |
                                 ((uint32_t)p[26] << 8) | (uint32_t)p[27];
            __atomic_store_n(&lastActionHdr, hdr, __ATOMIC_RELAXED);
        }
        if (size < 40) return false;
        const size_t trimmed = ItlAWDL::trimZeroPadding(p, size);
        ItlAWDL::ActionFrame decoded{};
        if (ItlAWDL::parseAction(p, trimmed, &decoded)
            == ItlAWDL::ParseResult::Valid) {
            __atomic_fetch_add(&actions, 1U, __ATOMIC_RELAXED);
            if (channel)
                __atomic_store_n(&lastAwdlChannel, channel, __ATOMIC_RELAXED);
            const unsigned peerIdx = linkStats.peerIndex(p + 10, true);
            if (peerIdx >= 1 && peerIdx <= LinkStats::kSlots) {
                auto &ci = peerChan[peerIdx - 1];
                ci.valid = 1;
                if (channel)
                    ci.rxCh = (uint8_t)channel;
                if (decoded.hasSync) {
                    ci.masterCh = decoded.masterChannel;
                    ci.nextCh = decoded.nextChannel;
                    ci.awPeriod = decoded.awPeriod;
                }
                __atomic_fetch_add(&ci.actions, 1U, __ATOMIC_RELAXED);
                for (size_t off = 40; off + 3 <= trimmed;) {
                    const uint8_t ttype = p[off];
                    const size_t tlen = ItlAWDL::read16(p + off + 1);
                    off += 3;
                    if (tlen > trimmed - off)
                        break;
                    if (ttype == 18 && tlen >= 6) {
                        const uint8_t *tp = p + off;
                        const unsigned cnt = (unsigned)tp[0] + 1;
                        const uint8_t enc = tp[1];
                        const unsigned n = cnt < 16 ? cnt : 16;
                        if (enc == 0 && tlen >= 6 + n) {
                            for (unsigned i = 0; i < 16; ++i)
                                ci.slots[i] = i < n ? tp[6 + i] : 0;
                            ci.hasSlots = 1;
                        } else if ((enc == 1 || enc == 3) && tlen >= 6 + 2 * n) {
                            for (unsigned i = 0; i < 16; ++i)
                                ci.slots[i] = i < n ? tp[6 + 2 * i] : 0;
                            ci.hasSlots = 1;
                        }
                    }
                    off += tlen;
                }
            }
            return true;
        }
        return false;
    }

    static bool isAwdlData(const uint8_t *p, size_t size) {
        if (!p || size < 32) return false;
        if (p[0] != 0x08 && p[0] != 0x88) return false;
        return p[16] == 0x00 && p[17] == 0x25 && p[18] == 0x00 &&
               p[19] == 0xff && p[20] == 0x94 && p[21] == 0x73;
    }

    unsigned count() const { return __atomic_load_n(&actions, __ATOMIC_RELAXED); }
    unsigned countFrames() const { return __atomic_load_n(&rxFrames, __ATOMIC_RELAXED); }
    unsigned countMgmt() const { return __atomic_load_n(&rxMgmt, __ATOMIC_RELAXED); }
    unsigned countAction() const { return __atomic_load_n(&rxAction, __ATOMIC_RELAXED); }
    uint32_t channel() const { return __atomic_load_n(&lastChannel, __ATOMIC_RELAXED); }
    uint32_t actionHdr() const { return __atomic_load_n(&lastActionHdr, __ATOMIC_RELAXED); }
    uint32_t awdlChannel() const { return __atomic_load_n(&lastAwdlChannel, __ATOMIC_RELAXED); }
};
}
