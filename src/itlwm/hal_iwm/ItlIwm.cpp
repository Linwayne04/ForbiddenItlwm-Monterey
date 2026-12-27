/*
* Copyright (C) 2020  钟先耀
*
* This program is free software; you can redistribute it and/or modify
* it under the terms of the GNU General Public License as published by
* the Free Software Foundation; either version 2 of the License, or
* (at your option) any later version.
*
* This program is distributed in the hope that it will be useful,
* but WITHOUT ANY WARRANTY; without even the implied warranty of
* MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
* GNU General Public License for more details.
*/

#include "ItlIwm.hpp"
#include <AWDLIwmTx.hpp>
#ifdef ITL_MONTEREY_PASSIVE
#include <sys/sysctl.h>
static int gItl7265Ctl = 0;
static bool gItl7265CtlRegistered = false;
static bool gItl7265PeerPacing = false;

bool itlMontereyPeerPacingEnabled()
{
    return __atomic_load_n(&gItl7265PeerPacing, __ATOMIC_RELAXED);
}
SYSCTL_INT(_debug, OID_AUTO, itl7265_ctl, CTLFLAG_RW | CTLFLAG_LOCKED,
           &gItl7265Ctl, 0, "Monterey 7265 AWDL runtime control");
int itlMontereyTakeCtl()
{
    return __atomic_exchange_n(&gItl7265Ctl, 0, __ATOMIC_ACQ_REL);
}
#endif
#if defined(ITL_AWDL_NATIVE) && defined(AIRPORT_VTD)
#include "IwmAWDLBeacon.hpp"
extern bool itlAWDLFlag(const char *);
#endif
#include "IwmAWDLPolicy.hpp"

// The AW start/end event builders defined below run from AirportItlwmV2's -itlawstart
// timer and need this device's peer schedule; there is one AWDL radio, so one pointer.
static ItlIwm *g_iwmAwdl;
#if defined(ITL_AWDL_NATIVE) && defined(AIRPORT_VTD)
void itlAWDLBuildersUseIwm(bool);
#endif

// WCL.cpp: true only on an iwm-attached card started with -itlawdlunassoc (standalone listener
// with no network joined). iwx cards and default iwm builds return false.
#if defined(ITL_AWDL_NATIVE) && defined(AIRPORT_VTD)
bool itlAWDLIwmUnassocEnabled(void)
{
    return g_iwmAwdl && g_iwmAwdl->iwmAwdlStandaloneActive();
}
#else
bool itlAWDLIwmUnassocEnabled(void)
{
    return false;
}
#endif

#define super ItlHalService
OSDefineMetaClassAndStructors(ItlIwm, ItlHalService)

void ItlIwm::
detach(IOPCIDevice *device)
{
    if (g_iwmAwdl == this)
        g_iwmAwdl = nullptr;
#ifdef ITL_MONTEREY_PASSIVE
    if (gItl7265CtlRegistered) {
        sysctl_unregister_oid(&sysctl__debug_itl7265_ctl);
        gItl7265CtlRegistered = false;
    }
#endif
#ifdef AIRPORT_VTD
    getMainCommandGate()->runAction(
        [](OSObject *, void *arg0, void *arg1, void *, void *) -> IOReturn {
            auto that = static_cast<ItlIwm *>(arg0);
            auto pci = static_cast<IOPCIDevice *>(arg1);
            that->dmaDetaching = true;
            that->dmaEpoch++;
            that->com.sc_ic.ic_ac.ac_if.if_flags &= ~(IFF_UP | IFF_RUNNING);
            that->com.sc_ic.ic_state = IEEE80211_S_INIT;
            timeout_del(&that->com.sc_ic.ic_bgscan_timeout);
            that->com.sc_flags |= IWM_FLAG_SHUTDOWN;
            that->com.sc_generation++;
#if defined(ITL_AWDL_NATIVE)
            that->iwm_awdl_reset();
#endif
            pci->setBusMasterEnable(false);
            auto intr = that->com.ih;
            if (intr && intr->intr)
                intr->intr->disable();
            for (unsigned int i = 0; i < nitems(that->com.txq); i++)
                that->iwm_reset_tx_ring(&that->com, &that->com.txq[i]);
            return kIOReturnSuccess;
        }, this, device);
#endif
    struct _ifnet *ifp = &com.sc_ic.ic_ac.ac_if;
    struct iwm_softc *sc = &com;
#ifdef AIRPORT_VTD
    releaseAll();
    taskq_destroy(systq);
    taskq_destroy(com.sc_nswq);
#endif
    
    for (int txq_i = 0; txq_i < nitems(sc->txq); txq_i++)
        iwm_free_tx_ring(sc, &sc->txq[txq_i]);
    iwm_rs_free(sc);
    iwm_free_rx_ring(sc, &sc->rxq);
    iwm_dma_contig_free(&sc->ict_dma);
    iwm_dma_contig_free(&sc->kw_dma);
    iwm_dma_contig_free(&sc->sched_dma);
    iwm_dma_contig_free(&sc->fw_dma);
#ifdef AIRPORT_VTD
    iwm_free_fw_paging(sc);
#endif
    ieee80211_ifdetach(ifp);
#ifndef AIRPORT_VTD
    taskq_destroy(systq);
    taskq_destroy(com.sc_nswq);
#endif
    releaseAll();
}

bool ItlIwm::
attach(IOPCIDevice *device)
{
    g_iwmAwdl = this;
#if defined(ITL_AWDL_NATIVE) && defined(AIRPORT_VTD)
    // The -itlawstart timer in AirportItlwmV2.cpp builds AW start/end payloads here.
    itlAWDLBuildersUseIwm(true);
    // D7: the iPad's sync cadence is several seconds; 8 s keeps fresh() true at arrival so the
    // phase follows smoothly instead of re-anchoring on every frame (iwx keeps 2 s).
    ItlAWDL::peerScheduleStaleUS() = 8000000;
#endif
#if defined(ITL_AWDL_NATIVE) && defined(AIRPORT_VTD)
    awdlRxSampleEnabled = false;
    awdlFaultReason = "none";
    awdlDataRxPromiscEnabled = false;
    awdlRocPlanEnabled = awdlRocPlanReady = false;
    awdlRocHostListenMask = 0;
    awdlRocListenMask = awdlRocPlanRequestedMask = 0;
    awdlRocPlanFirst = awdlRocPlanSecond = awdlRocTxFirst = awdlRocTxSecond = 0;
    memset(awdlRocTxPlan, 0, sizeof(awdlRocTxPlan));
    awdlRocTxPlanSlots = 0;
    awdlRocPlanVersion = 0;
    awdlRocWindowMpdu = awdlRocWindowOtherChannelMpdu = awdlRocWindowBadStatus = 0;
    awdlRocWindowLastChannel = awdlRocWindowLastStatus = 0;
#endif
    pci.pa_tag = device;
    pci.workloop = getMainWorkLoop();
#ifdef AIRPORT_VTD
    if (!prepareDma(device, 36))
        return false;
    pci.pa_dmat = dmaArena;
#endif
#ifdef ITL_MONTEREY_PASSIVE
    if (auto *ctl = getController()) {
        ctl->setProperty("ITL7265ProbeVersion", (uint32_t)38, 32);
        ctl->setProperty("ITL7265ListenMode", (uint32_t)0, 32);
        ctl->setProperty("ITL7265DualMacFailed", (uint32_t)0, 32);
        ctl->setProperty("ITL7265SingleMacErr", (uint32_t)0, 32);
        ctl->setProperty("ITL7265Promisc", (uint32_t)0, 32);
        ctl->setProperty("ITL7265LastCtl", (uint32_t)0, 32);
        ctl->setProperty("ITL7265StandaloneState", "pending");
        ctl->setProperty("ITL7265StandaloneMacMode", (uint32_t)4, 32);
        ctl->setProperty("ITL7265StandaloneChan", (uint32_t)149, 32);
        ctl->setProperty("ITL7265StandalonePhyErr", (uint32_t)0, 32);
        ctl->setProperty("ITL7265StandaloneMacErr", (uint32_t)0, 32);
        ctl->setProperty("ITL7265StandaloneBindErr", (uint32_t)0, 32);
        ctl->setProperty("ITL7265StandaloneQuotaErr", (uint32_t)0, 32);
        ctl->setProperty("ITL7265StandaloneStaErr", (uint32_t)0, 32);
        ctl->setProperty("ITL7265PassiveActions", (uint32_t)0, 32);
        ctl->setProperty("ITL7265RxFrames", (uint32_t)0, 32);
        ctl->setProperty("ITL7265RxMgmt", (uint32_t)0, 32);
        ctl->setProperty("ITL7265RxAction", (uint32_t)0, 32);
        ctl->setProperty("ITL7265RxAwdlFwd", (uint32_t)0, 32);
        ctl->setProperty("ITL7265RxDataFwd", (uint32_t)0, 32);
        ctl->setProperty("ITL7265TxSub", (uint32_t)0, 32);
        ctl->setProperty("ITL7265TxOk", (uint32_t)0, 32);
        ctl->setProperty("ITL7265TxFail", (uint32_t)0, 32);
        ctl->setProperty("ITL7265TxDataSub", (uint32_t)0, 32);
        ctl->setProperty("ITL7265TxDataOk", (uint32_t)0, 32);
        ctl->setProperty("ITL7265TxDataFail", (uint32_t)0, 32);
        ctl->setProperty("ITL7265TxDataRetryLimit", (uint32_t)0, 32);
        ctl->setProperty("ITL7265UnicastRateMbps", (uint32_t)36, 32);
        ctl->setProperty("ITL7265TxMode", (uint32_t)6, 32);
        ctl->setProperty("ITL7265AutoRateStep", (uint32_t)3, 32);
        ctl->setProperty("ITL7265EdcaTxopUS", (uint32_t)3008, 32);
        ctl->setProperty("ITL7265RxBaEnabled", (uint32_t)1, 32);
        ctl->setProperty("ITL7265TxBaEnabled", (uint32_t)1, 32);
        ctl->setProperty("ITL7265TxBaUseLq", (uint32_t)1, 32);
        ctl->setProperty("ITL7265TxBaState", "idle");
        ctl->setProperty("ITL7265TxBaWarmupFrames", (uint32_t)0, 32);
        ctl->setProperty("ITL7265TxBaIdleCloses", (uint32_t)0, 32);
        ctl->setProperty("ITL7265TxAmsduSupported", (uint32_t)ItlMonterey::kTxAmsduSupported, 32);
        ctl->setProperty("ITL7265TxAmsduEnabled", (uint32_t)observer7265.txAmsdu.isEnabled(), 32);
        ctl->setProperty("ITL7265TxAmsduAgreed", (uint32_t)0, 32);
        ctl->setProperty("ITL7265TxAmsduPairs", (uint32_t)0, 32);
        ctl->setProperty("ITL7265TxAmsduFallback", (uint32_t)0, 32);
        ctl->setProperty("ITL7265PhyBw", (uint32_t)80, 32);
        ctl->setProperty("ITL7265RxLastRateFlags", (uint32_t)0, 32);
        ctl->setProperty("ITL7265TxLastRateFlags", (uint32_t)0, 32);
        ctl->setProperty("ITL7265SwErrCount", (uint32_t)0, 32);
        ctl->setProperty("ITL7265InitTaskCount", (uint32_t)0, 32);
        ctl->setProperty("ITL7265LastResetReason", "none");
        ctl->setProperty("ITL7265TxQid", (uint32_t)(IWM_DQA_MIN_MGMT_QUEUE + EDCA_AC_BE), 32);
        ctl->setProperty("ITL7265TxState", "pending");
        ctl->setProperty("ITL7265LastChannel", (uint32_t)0, 32);
        ctl->setProperty("ITL7265LastActionHdr", (uint32_t)0, 32);
        ctl->setProperty("ITL7265LastAwdlChannel", (uint32_t)0, 32);
    }
#endif
    if (!iwm_attach(&com, &pci)) {
        detach(device);
        releaseAll();
        return false;
    }
#ifdef ITL_MONTEREY_PASSIVE
    {
        int noListenArg = 0;
        observer7265.standaloneEnabled =
            PE_parse_boot_argn("-itl7265nostandalone", &noListenArg, sizeof(noListenArg)) == 0;
        // Associated dual/single-MAC modes are disabled by default when standalone is enabled
        // so normal Wi-Fi stays rock-solid; use debug.itl7265_ctl=11/12/21/22 to test them.
        observer7265.listenDisabled = observer7265.standaloneEnabled ||
            PE_parse_boot_argn("-itl7265nolisten", &noListenArg, sizeof(noListenArg)) != 0;
        observer7265.txDisabled =
            PE_parse_boot_argn("-itl7265notx", &noListenArg, sizeof(noListenArg)) != 0;
        observer7265.promiscEnabled =
            PE_parse_boot_argn("-itl7265promisc", &noListenArg, sizeof(noListenArg)) != 0;
        if (PE_parse_boot_argn("-itl7265single", &noListenArg, sizeof(noListenArg)))
            observer7265.listenMode = 1;
        if (!gItl7265CtlRegistered) {
            sysctl_register_oid(&sysctl__debug_itl7265_ctl);
            gItl7265CtlRegistered = true;
        }
        task_set(&listenTask7265, iwm_monterey_listen_task, this, "iwm_7265_listen");
        task_set(&standaloneTask7265, iwm_monterey_standalone_task, this, "iwm_7265_standalone");
        task_set(&rxBaTask7265, iwm_monterey_rx_ba_task, this, "iwm_7265_rxba");
        task_set(&txBaTask7265, iwm_monterey_tx_ba_task, this, "iwm_7265_txba");
        if (auto *ctl = getController()) {
            ctl->setProperty("ITL7265HwRev", (uint32_t)com.sc_hw_rev, 32);
            ctl->setProperty("ITL7265FwName", com.sc_fwname ? com.sc_fwname : "unknown");
            ctl->setProperty("ITL7265FwVer", com.sc_fwver);
            ctl->setProperty("ITL7265Dqa", (uint32_t)(isset(com.sc_enabled_capa, IWM_UCODE_TLV_CAPA_DQA_SUPPORT) ? 1 : 0), 32);
            ctl->setProperty("ITL7265Mqrx", (uint32_t)(com.sc_mqrx_supported ? 1 : 0), 32);
            ctl->setProperty("ITL7265Cdb", (uint32_t)(isset(com.sc_enabled_capa, IWM_UCODE_TLV_CAPA_CDB_SUPPORT) ? 1 : 0), 32);
            ctl->setProperty("ITL7265BindCdb", (uint32_t)(isset(com.sc_enabled_capa, IWM_UCODE_TLV_CAPA_BINDING_CDB_SUPPORT) ? 1 : 0), 32);
            ctl->setProperty("ITL7265ListenState", observer7265.listenDisabled ? "disabled" : "pending");
            if (observer7265.txDisabled)
                ctl->setProperty("ITL7265TxState", "disabled");
        }
    }
#endif
#if defined(ITL_AWDL_NATIVE) && defined(AIRPORT_VTD)
    int argument = 0;
    {
        if (PE_parse_boot_argn("-itlawdlapgo", &argument, sizeof(argument)))
            apMacType = IWM_FW_MAC_TYPE_GO;
        else if (PE_parse_boot_argn("-itlawdlappibss", &argument, sizeof(argument)))
            apMacType = IWM_FW_MAC_TYPE_PIBSS;
        else if (PE_parse_boot_argn("-itlawdlapibss", &argument, sizeof(argument)))
            apMacType = IWM_FW_MAC_TYPE_IBSS;
        if (apMacType)
            XYLog("AP mac_type probe armed: type=%d\n", apMacType);
    }
    const bool is7265 = device->configRead16(kIOPCIConfigDeviceID) == 0x095b;
    const bool rx7265 = ItlIwmAWDL::rx7265Eligible(
        PE_parse_boot_argn("-itl7265rx", &argument, sizeof(argument)),
        device->configRead16(kIOPCIConfigVendorID), device->configRead16(kIOPCIConfigDeviceID),
        com.sc_device_family == IWM_DEVICE_FAMILY_7000, com.sc_mqrx_supported,
        isset(com.sc_enabled_capa, IWM_UCODE_TLV_CAPA_DQA_SUPPORT),
        com.sc_fwname, com.sc_fwver);
    // Do not allow the generic force path on this experimental target.
    const bool awdlForceRequested = !is7265 && PE_parse_boot_argn("-itlawdliwmforce", &argument, sizeof(argument));
    if (rx7265 || awdlForceRequested || PE_parse_boot_argn("-itlawdliwm", &argument, sizeof(argument))) {
        const auto profile = ItlIwmAWDL::profile(
            com.sc_device_family == IWM_DEVICE_FAMILY_8000,
            com.sc_device_family == IWM_DEVICE_FAMILY_9000);
        const bool targetMatch = profile != ItlIwmAWDL::Profile::Unsupported;
        const bool firmwareMatch = ItlIwmAWDL::firmwareMatches(profile, com.sc_fwname, com.sc_fwver);
        const bool requiredFirmwareCaps = ItlIwmAWDL::capabilitiesMatch(profile,
            com.sc_device_family == IWM_DEVICE_FAMILY_8000, com.sc_mqrx_supported,
            isset(com.sc_enabled_capa, IWM_UCODE_TLV_CAPA_DQA_SUPPORT));
        awdlForceMode = awdlForceRequested;
        awdlDeviceMatch = targetMatch;
        awdlFirmwareMatch = firmwareMatch;
        // Force mode bypasses the hardware-family and firmware compatibility policy,
        // including the RX path/DQA capability gate. This is intentionally unsafe:
        // incompatible firmware may reject a command or restart. The iwm backend
        // and its software queue remain required because the implementation uses them.
        if (!rx7265 && !awdlForceRequested && (!targetMatch || !firmwareMatch || !requiredFirmwareCaps)) {
            auto *controller = getController();
            controller->setProperty("ITLAWDLCoexStage", !requiredFirmwareCaps ?
                "unsupported-iwm-firmware-prerequisite" : "unsupported-iwm-device");
            controller->setProperty("ITLAWDLCoexForceMode", awdlForceMode);
            controller->setProperty("ITLAWDLCoexDeviceMatch", awdlDeviceMatch);
            controller->setProperty("ITLAWDLCoexFirmwareMatch", awdlFirmwareMatch);
        } else if (com.sc_nswq) {
            task_set(&awdlTask, iwm_awdl_task, this, "iwm_awdl");
            timeout_set(&awdlTimer, iwm_awdl_timeout, this);
            awdlEnabled = awdlTimer != nullptr;
            if (rx7265) {
                awdlDeviceMatch = awdlFirmwareMatch = true;
                awdlTxEnabled = awdlRocEnabled = awdlRocTxEnabled = false;
                awdlRocRate24 = awdlRate54 = awdlBaEnabled = awdlHtEnabled = false;
                awdlMimo2x2 = awdlTxVo = false;
                awdlTxopUS = 0;
                awdlStandaloneEnabled = awdlAwSyncEnabled = false;
                awdlStallRecoverEnabled = apGoProbe2 = apGoProbe3 = false;
                apMacType = 0;
                getController()->setProperty("ITL7265SharedRxOnly", true);
            } else {
                awdlTxEnabled = awdlEnabled && PE_parse_boot_argn("-itlawdliwmtx", &argument, sizeof(argument));
                // Promiscuous RX is a separate iwm-only experiment. The tested-set
                // flag -itlawdlcoexdata defaults on globally, but enabling this
                // firmware filter by default faulted the AC 9461 during testing.
                const bool explicitDataRx = PE_parse_boot_argn("-itlawdliwmrxdata", &argument, sizeof(argument)) ||
                    PE_parse_boot_argn("-itlawdldatarx", &argument, sizeof(argument));
                awdlDataRxPromiscEnabled = ItlIwmAWDL::promiscuousDataRx(awdlEnabled, explicitDataRx);
                awdlRocEnabled = awdlEnabled && PE_parse_boot_argn("-itlawdliwmroc", &argument, sizeof(argument));
                awdlRocTxEnabled = awdlRocEnabled && PE_parse_boot_argn("-itlawdliwmroctx", &argument, sizeof(argument));
                awdlRocPlanEnabled = awdlRocEnabled &&
                    PE_parse_boot_argn("-itlawdliwmrocplan", &argument, sizeof(argument));
                awdlRocRate24 = awdlRocTxEnabled &&
                    PE_parse_boot_argn("-itlawdliwmrocrate24", &argument, sizeof(argument));
                awdlRxSampleEnabled = PE_parse_boot_argn("-itlawdliwmrxsample", &argument, sizeof(argument));
                awdlRate54 = awdlTxEnabled &&
                    PE_parse_boot_argn("-itlawdliwmrate54", &argument, sizeof(argument));
                awdlBaEnabled = awdlTxEnabled &&
                    PE_parse_boot_argn("-itlawdliwmba", &argument, sizeof(argument));
                awdlHtEnabled = awdlTxEnabled &&
                    PE_parse_boot_argn("-itlawdliwmht", &argument, sizeof(argument));
                /* S2: 2x2 MIMO HT (MCS15) for AWDL unicast data. */
                awdlMimo2x2 = awdlHtEnabled &&
                    PE_parse_boot_argn("-itlawdliwm2x2", &argument, sizeof(argument));
                awdlAwSyncEnabled = awdlEnabled &&
                    PE_parse_boot_argn("-itlawdliwmawsync", &argument, sizeof(argument));
                /* Stall recovery: off by default. l3qua confirmed on the AC 9461 that it breaks
                 * AirDrop and that removing it restores transfers, so it is now opt-in via
                 * -itlawdliwmstallrec instead of opt-out. */
                awdlStallRecoverEnabled =
                    PE_parse_boot_argn("-itlawdliwmstallrec", &argument, sizeof(argument));
                /* No-association listener: with Wi-Fi on but no network joined, bind the
                 * AWDL LISTENER MAC alone to the idle station PHY on an allowed AWDL
                 * channel. Same flag name as iwx's unassociated mode (#186). */
                awdlStandaloneEnabled = awdlEnabled &&
                    PE_parse_boot_argn("-itlawdlunassoc", &argument, sizeof(argument));
                /* TXOP 突发：-itlwtxop=<微秒> 给 EDCA 填 txop，-itlawdliwmvo 把数据放 VO。
                 * PE_parse_boot_argn 对 -itlawdliwm* 这串名字会做前缀吞并，实测
                 * 用 -itlawdliwmtxop / -itlawdliwmxtxop 都只能拿回布尔 1；改成
                 * 无关前缀 -itlwtxop 并用字符串解析取值。 */
                awdlTxVo = awdlTxEnabled &&
                    PE_parse_boot_argn("-itlawdliwmvo", &argument, sizeof(argument));
                char txopArg[32] = {};
                if (PE_parse_boot_argn("-itlwtxop", txopArg, sizeof(txopArg))) {
                    const char *val = strchr(txopArg, '=');
                    const unsigned long v = strtoul(val ? val + 1 : txopArg, nullptr, 10);
                    if (v > 0 && v <= 8160)
                        awdlTxopUS = (unsigned)v;
                }
                /* 兜底：开了 VO 但没给 txop 值也走 3008，免得只测到一半变量。 */
                if (awdlTxVo && !awdlTxopUS)
                    awdlTxopUS = 3008;
                /* GO 隔离探针：在 LISTENER 上下文上只换 mac_type。 */
                apGoProbe2 = PE_parse_boot_argn("-itlawdlapgo2", &argument, sizeof(argument));
                /* GO 决定性实验：GO 保持 + beacon 模板。 */
                apGoProbe3 = PE_parse_boot_argn("-itlawdlapgo3", &argument, sizeof(argument));
            }
            awdlAwSyncSched = {};
            // Entry 0 = extended AW 0, as the wire format defines and as iwx's
            // iface161 policy assumes until 300 frames calibrate it. A refutation
            // turns the assumption off and the gate falls back to blind sending.
            awdlAwSyncSched.assumeZero = true;
            awdlAwSyncSched.reset();
            memset(awdlAwSyncAddr, 0, sizeof(awdlAwSyncAddr));
            awdlAwSyncHeardUS = 0;
            awdlAwSyncSent = awdlAwSyncDefer = awdlAwSyncUnknown = 0;
            awdlAwSyncLate = awdlAwSyncReset = 0;
            if (awdlRocEnabled) {
                if (!awdlTxEnabled && !awdlRocTxEnabled) {
                    // A leading 's' makes the boot argument unambiguously a string.
                    char selector[19] = {};
                    if (PE_parse_boot_argn("itlawdlbeacon", selector, sizeof(selector)) &&
                        selector[0] == 's' && !selector[17] && !selector[18])
                        awdlRocBeaconFingerprint = ItlIwmAWDL::beaconFingerprint(selector + 1);
                }
                awdlRocBlocked = !awdlForceMode &&
                    (!isset(com.sc_enabled_capa, IWM_UCODE_TLV_CAPA_HOTSPOT_SUPPORT) ||
                    !isset(com.sc_enabled_capa, IWM_UCODE_TLV_CAPA_ULTRA_HB_CHANNELS) ||
                    !isset(com.sc_ucode_api, IWM_UCODE_TLV_API_WIFI_MCC_UPDATE));
                awdlRoc = {};
                awdlRocStage = awdlRocBlocked ? "unsupported-firmware" : "waiting-for-link";
            }
            awdlStage = awdlEnabled ? "waiting-for-link" : "no-timer";
            getController()->setProperty("ITLAWDLCoexBackend", "iwm");
            /* 固件能力位：AP/热点是否在固件声明支持范围内 */
            getController()->setProperty("ITLAWDLAPCapHotspot",
                (uint32_t)(isset(com.sc_enabled_capa, IWM_UCODE_TLV_CAPA_HOTSPOT_SUPPORT) ? 1 : 0), 32);
            getController()->setProperty("ITLAWDLAPCapUltraHB",
                (uint32_t)(isset(com.sc_enabled_capa, IWM_UCODE_TLV_CAPA_ULTRA_HB_CHANNELS) ? 1 : 0), 32);
            getController()->setProperty("ITLAWDLAPCapBoundCDB",
                (uint32_t)(isset(com.sc_enabled_capa, IWM_UCODE_TLV_CAPA_BINDING_CDB_SUPPORT) ? 1 : 0), 32);
            iwm_awdl_publish();
            // Standalone mode must start ticking at attach time: when the interface
            // comes up without a network there is no newstate transition to arm it,
            // and the listener otherwise sat in "waiting-for-link" forever.
            if (awdlStandaloneEnabled)
                iwm_awdl_arm(1000);
        } else {
            auto *controller = getController();
            controller->setProperty("ITLAWDLCoexStage", "missing-iwm-software-queue");
            controller->setProperty("ITLAWDLCoexForceMode", awdlForceMode);
            controller->setProperty("ITLAWDLCoexDeviceMatch", awdlDeviceMatch);
            controller->setProperty("ITLAWDLCoexFirmwareMatch", awdlFirmwareMatch);
        }
    }
#endif
    return true;
}

#if defined(ITL_AWDL_NATIVE) && defined(AIRPORT_VTD)
extern bool itlAWDLBuildVerified();
extern bool itlAWDLIwmAddress(IOEthernetController *, uint8_t *);
extern bool itlAWDLIwmChannelPlan(uint8_t *, uint32_t *);

namespace {
constexpr uint32_t listenerMac = IWM_FW_CMD_ID_AND_COLOR(1, 0);
// M1: aim this far into the peer's availability window, and never hold a frame
// longer than one AW period waiting for the next one.
constexpr uint64_t kAwSyncWindowUS = 2000;
constexpr uint64_t kAwSyncMaxWaitUS = 8000;

uint64_t iwm_awdl_now_us()
{
    uint64_t absolute, ns;
    clock_get_uptime(&absolute);
    absolutetime_to_nanoseconds(absolute, &ns);
    return ns / 1000;
}
}

#if defined(ITL_AWDL_NATIVE) && defined(AIRPORT_VTD)
// ---- AW start / end event builders, driven by AirportItlwmV2's -itlawstart timer ----
// The glue posts APPLE80211_M_AWDL_AVAILABILITY_WINDOW_START (41) / END (43) on the AWDL
// interface; IO80211AWDLPeerManager::monitorAWEvents reads them as the AW start event that
// stops its per-second "checking election" warnings. iwx builds these from its scheduler;
// iwm builds them from the peer's schedule (PeerSchedule clock) and macOS's own channel
// plan, so the kernel finally sees the AW that the force mode has been driving all along.
// The glue picks these via itlAWDLBuildersUseIwm(true) at attach; the iwx functions keep
// their names and stay the default.
extern volatile uint32_t itlAWDLSyncOn;
extern volatile uint32_t itlAWDLAwStartFollowing;
void itlAWDLBuildersUseIwm(bool);
static uint32_t g_iwmAwStartLastEaw;
static bool g_iwmAwStartHaveLast = false, g_iwmAwOpen = false;
static uint64_t g_iwmAwOpenStartUS = 0;

bool itlAWDLAwStartIwm(uint8_t *out, uint64_t *nextInUS)
{
    if (nextInUS)
        *nextInUS = 100000;
    if (!out || !nextInUS || !g_iwmAwdl || !itlAWDLSyncOn)
        return false;
    ItlAWDL::PeerSchedule &s = g_iwmAwdl->iwmAwSyncSched();
    const uint64_t now = iwm_awdl_now_us();
    // D7: the AW window is the listener's own AF clock, not the peer's. Real chips keep
    // reporting AW starts every EAW while sync is enabled even when the peer has nothing to
    // say; the peer's sync frames only phase-align the anchor. Gating on s.fresh() stalled
    // the events for 20+ s stretches (kPeerScheduleStaleUS=2 s < the iPad's sync cadence)
    // and IO80211AWDLPeerManager went straight back to its per-second "Did not get AW start
    // event ... checking election" storm. Gate on calibration only: eawUS known means the
    // period is learned; the anchor free-runs between frames.
    if (!s.eawUS)
        return false;
    uint64_t into = 0;
    const uint32_t eaw = s.eawAt(now, &into);
    if (g_iwmAwStartHaveLast && eaw == g_iwmAwStartLastEaw) {
        // The glue clamps the timer to 200 ms, which fires early on long extended AWs:
        // nothing new to post, come back at the boundary.
        *nextInUS = s.eawUS - into;
        return false;
    }
    g_iwmAwStartHaveLast = true;
    g_iwmAwStartLastEaw = eaw;
    const uint64_t start = now - into;
    *nextInUS = s.eawUS - into;
    // macOS's own entry for this slot, as sanityCheckAWStart compares it; 0 stays 0.
    uint8_t plan[16] = {};
    uint32_t planVersion = 0;
    itlAWDLIwmChannelPlan(plan, &planVersion);
    const uint32_t ch = plan[eaw & 15];
    memset(out, 0, 36);
    const uint16_t seq = uint16_t(eaw * 4);
    out[0] = uint8_t(seq);
    out[1] = uint8_t(seq >> 8);
    itlAWDLAwStartFollowing = 1;                          // we always follow the peer
    memcpy(out + 0x08, g_iwmAwdl->iwmAwSyncAddr(), 6);    // Master
    memcpy(out + 0x0e, g_iwmAwdl->iwmAwSyncAddr(), 6);    // TopMaster
    const uint32_t ts = uint32_t(start);
    out[0x14] = uint8_t(ts >> 24);
    out[0x15] = uint8_t(ts >> 16);
    out[0x16] = uint8_t(ts >> 8);
    out[0x17] = uint8_t(ts);
    const uint32_t version = 1;
    memcpy(out + 0x18, &version, 4);
    memcpy(out + 0x1c, &ch, 4);
    const uint32_t flags = !ch ? 0 : 0x2 /* 20 MHz */ | (ch <= 14 ? 0x8u /* 2.4 GHz */ : 0x10u /* 5 GHz */);
    memcpy(out + 0x20, &flags, 4);
    g_iwmAwOpen = true;
    g_iwmAwOpenStartUS = start;
    return true;
}

bool itlAWDLAwEndIwm(uint8_t *out, size_t length)
{
    if (!out || length < 40 || !g_iwmAwdl || !g_iwmAwOpen)
        return false;
    ItlAWDL::PeerSchedule &s = g_iwmAwdl->iwmAwSyncSched();
    if (!s.eawUS)
        return false;
    const uint64_t end = g_iwmAwOpenStartUS + s.eawUS;
    const uint64_t now = iwm_awdl_now_us();
    if (now < end)
        return false;
    memset(out, 0, length);
    const uint32_t ts = uint32_t(end);
    out[0x04] = uint8_t(ts >> 24);
    out[0x05] = uint8_t(ts >> 16);
    out[0x06] = uint8_t(ts >> 8);
    out[0x07] = uint8_t(ts);
    // Intel firmware keeps beacon tracking to itself: one per 102.4 ms while the
    // station has a channel, as the iwx estimate does.
    const uint32_t beacons = uint32_t((now - g_iwmAwOpenStartUS) / 102400);
    memcpy(out + 0x0c, &beacons, 4);
    g_iwmAwOpen = false;
    return true;
}
#endif

void ItlIwm::iwm_awdl_publish()
{
    auto *controller = getController();
    controller->setProperty("ITLAWDLCoexAdded", awdlBound && !awdlBlocked && !awdlBusy);
    controller->setProperty("ITLAWDLCoexStandalone", awdlStandaloneEnabled);
    controller->setProperty("ITLAWDLCoexStandaloneBound", awdlStandaloneBound);
    controller->setProperty("ITLAWDLCoexStandaloneChannel", uint32_t(awdlStandaloneChannel), 32);
    controller->setProperty("ITLAWDLCoexStandalonePhyResult", uint32_t(awdlStandalonePhyResult), 32);
    controller->setProperty("ITLAWDLCoexForceMode", awdlForceMode);
    controller->setProperty("ITLAWDLCoexDeviceMatch", awdlDeviceMatch);
    controller->setProperty("ITLAWDLCoexFirmwareMatch", awdlFirmwareMatch);
    controller->setProperty("ITLAWDLCoexChannel", uint32_t(com.sc_awdl_channel), 32);
    controller->setProperty("ITLAWDLCoexStage", awdlStage);
    {
        const uint64_t dbgNow = iwm_awdl_now_us();
        char dbg[160];
        snprintf(dbg, sizeof(dbg), "flags=0x%x state=%u ready_ms=%lld cand=%u chan=%u blocked_ms=%lld stale_clears=%u lastscan_ms=%lld trig=%d",
                 (unsigned)com.sc_flags, (unsigned)com.sc_ic.ic_state,
                 awdlReadyAt ? (long long)((int64_t)(awdlReadyAt - dbgNow) / 1000) : -1LL,
                 awdlCandidateChannel, iwm_awdl_station_channel(),
                 awdlScanBlockedSince ? (long long)((dbgNow - awdlScanBlockedSince) / 1000) : -1LL,
                 awdlStaleScanClears,
                 awdlLastScanEndUS ? (long long)((int64_t)(dbgNow - awdlLastScanEndUS) / 1000) : -1LL,
                 awdlScanTriggerPending ? 1 : 0);
        controller->setProperty("ITLAWDLCoexStandaloneDbg", dbg);
    }
    controller->setProperty("ITLAWDLCoexFaultReason", awdlFaultReason);
    controller->setProperty("ITLAWDLCoexTxRequested", awdlTxEnabled);
    controller->setProperty("ITLAWDLCoexMacResult", uint32_t(awdlMacResult), 32);
    controller->setProperty("ITLAWDLCoexBindResult", uint32_t(awdlBindResult), 32);
    controller->setProperty("ITLAWDLCoexBindStatus", awdlBindingStatus, 32);
    controller->setProperty("ITLAWDLCoexTxSetupResult", uint32_t(awdlTxResult), 32);
    controller->setProperty("ITLAWDLCoexLastError", uint32_t(awdlLastError), 32);
    iwm_aw_sync_publish();
    controller->setProperty("ITLAWDLCoexAdds", awdlAdds, 32);
    controller->setProperty("ITLAWDLCoexRecovers", awdlRecovers, 32);
    controller->setProperty("ITLAWDLCoexTxopUS", awdlTxopUS, 32);
    controller->setProperty("ITLAWDLCoexDataSeq", awdlDataSeq, 32);
    controller->setProperty("ITLAWDLCoexTxOnVo", (uint32_t)(awdlTxVo ? 1 : 0), 32);
    controller->setProperty("ITLAWDLIwmHt", awdlHtEnabled);
    controller->setProperty("ITLAWDLCoexRemoves", awdlRemoves, 32);
    controller->setProperty("ITLAWDLCoexFaults", awdlFaults, 32);
    controller->setProperty("ITLAWDLCoexRxDataPromisc", awdlDataRxPromiscEnabled);
    if (awdlRocEnabled) {
        controller->setProperty("ITLAWDLCoexHomeChannel", uint32_t(iwm_awdl_associated_channel()), 32);
        controller->setProperty("ITLAWDLCoexStationChannel", uint32_t(iwm_awdl_station_channel()), 32);
        controller->setProperty("ITLAWDLCoexRocStage", awdlRocStage);
        controller->setProperty("ITLAWDLCoexRocChannel", uint32_t(awdlRocChannel), 32);
        controller->setProperty("ITLAWDLCoexRocAllowedMask", uint32_t(awdlRocMask), 32);
        controller->setProperty("ITLAWDLCoexRocMccMask", uint32_t(awdlRocMcc.mask), 32);
        controller->setProperty("ITLAWDLCoexRocHostMask", uint32_t(awdlRocHostMask), 32);
        controller->setProperty("ITLAWDLCoexRocMccListenMask", uint32_t(awdlRocMcc.listenMask), 32);
        controller->setProperty("ITLAWDLCoexRocHostListenMask", uint32_t(awdlRocHostListenMask), 32);
        controller->setProperty("ITLAWDLCoexRocListenMask", uint32_t(awdlRocListenMask), 32);
        controller->setProperty("ITLAWDLCoexRocPlanEnabled", awdlRocPlanEnabled);
        controller->setProperty("ITLAWDLCoexRocPlanReady", awdlRocPlanReady);
        controller->setProperty("ITLAWDLCoexRocPlanVersion", awdlRocPlanVersion, 32);
        controller->setProperty("ITLAWDLCoexRocPlanRequestedMask", uint32_t(awdlRocPlanRequestedMask), 32);
        controller->setProperty("ITLAWDLCoexRocPlanFirst", uint32_t(awdlRocPlanFirst), 32);
        controller->setProperty("ITLAWDLCoexRocPlanSecond", uint32_t(awdlRocPlanSecond), 32);
        controller->setProperty("ITLAWDLCoexRocTxFirst", uint32_t(awdlRocTxFirst), 32);
        controller->setProperty("ITLAWDLCoexRocTxSecond", uint32_t(awdlRocTxSecond), 32);
        controller->setProperty("ITLAWDLCoexRocTxPlanSlotMask", uint32_t(awdlRocTxPlanSlots), 32);
        if (awdlRocPlanEnabled && awdlRocTxEnabled) {
            char plan[64] = {};
            size_t used = 0;
            for (unsigned i = 0; i < nitems(awdlRocTxPlan) && used < sizeof(plan); ++i) {
                const int written = snprintf(plan + used, sizeof(plan) - used, "%s%u",
                    i ? "," : "", unsigned(awdlRocTxPlan[i]));
                if (written < 0 || size_t(written) >= sizeof(plan) - used)
                    break;
                used += size_t(written);
            }
            controller->setProperty("ITLAWDLCoexRocEffectivePlan", plan);
        }
        char profile[160];
        const auto &mcc = awdlRocMcc;
        const auto &nvm = com.sc_awdl_nvm_flags;
        snprintf(profile, sizeof(profile),
            "mcc=%04x source=%u count=%u status=%u mccFlags(6/40/44/149)=%04x/%04x/%04x/%04x nvmFlags=%04x/%04x/%04x/%04x",
            unsigned(mcc.country), unsigned(mcc.source), mcc.count, mcc.status,
            mcc.flags[0], mcc.flags[1], mcc.flags[2], mcc.flags[3],
            unsigned(nvm[6]), unsigned(nvm[40]), unsigned(nvm[44]), unsigned(nvm[149]));
        controller->setProperty("ITLAWDLCoexRocProfile", profile);
        controller->setProperty("ITLAWDLCoexRocDwellMinUS", awdlRocDwellMin, 32);
        controller->setProperty("ITLAWDLCoexRocDwellMaxUS", awdlRocDwellMax, 32);
        controller->setProperty("ITLAWDLCoexRocMPDU", awdlRocMpdu, 32);
        controller->setProperty("ITLAWDLCoexRocMPDUBad", awdlRocMpduBad, 32);
        controller->setProperty("ITLAWDLCoexRocRxWindowMPDU", awdlRocWindowMpdu, 32);
        controller->setProperty("ITLAWDLCoexRocRxWindowOtherChannelMPDU", awdlRocWindowOtherChannelMpdu, 32);
        controller->setProperty("ITLAWDLCoexRocRxWindowBadStatus", awdlRocWindowBadStatus, 32);
        controller->setProperty("ITLAWDLCoexRocRxWindowLastChannel", awdlRocWindowLastChannel, 32);
        controller->setProperty("ITLAWDLCoexRocRxWindowLastStatus", awdlRocWindowLastStatus, 32);
        controller->setProperty("ITLAWDLCoexRocBeacons", awdlRocBeacons, 32);
        if (awdlRocBeaconFingerprint) {
            controller->setProperty("ITLAWDLCoexRocTargetBeacons", awdlRocTargetBeacons, 32);
            controller->setProperty("ITLAWDLCoexRocTargetOutsideWindow", awdlRocTargetOutsideWindow, 32);
            controller->setProperty("ITLAWDLCoexRocTargetScanBeacons", awdlRocTargetScanBeacons, 32);
        }
        controller->setProperty("ITLAWDLCoexRocActionCandidates", awdlRocActionCandidates, 32);
        controller->setProperty("ITLAWDLCoexRocUnconfirmedMPDU", awdlRocUnconfirmedMpdu, 32);
        controller->setProperty("ITLAWDLCoexRocVisits", awdlRocVisits, 32);
        controller->setProperty("ITLAWDLCoexRocStarts", awdlRocStarts + awdlRoc.starts, 32);
        controller->setProperty("ITLAWDLCoexRocEnds", awdlRocEnds + awdlRoc.ends, 32);
        controller->setProperty("ITLAWDLCoexRocObserved", awdlRocObserved, 32);
        controller->setProperty("ITLAWDLCoexRocForwarded", awdlRocForwarded, 32);
        controller->setProperty("ITLAWDLCoexRocResult", uint32_t(awdlRocResult), 32);
        if (awdlRocTxEnabled) {
            controller->setProperty("ITLAWDLCoexRocTxChannel", uint32_t(awdlRocTxChannel), 32);
            controller->setProperty("ITLAWDLCoexRocTxRateMbps", awdlRocTx.rateMbps, 32);
            controller->setProperty("ITLAWDLCoexRocTxRate24Enabled", awdlRocRate24);
            controller->setProperty("ITLAWDLCoexRocTxSubmitted", awdlRocTx.submitted, 32);
            controller->setProperty("ITLAWDLCoexRocTxDataSubmitted", awdlRocTx.dataSubmitted, 32);
            controller->setProperty("ITLAWDLCoexRocTxAcked", awdlRocTx.acked, 32);
            controller->setProperty("ITLAWDLCoexRocTxDataAcked", awdlRocTx.dataAcked, 32);
            controller->setProperty("ITLAWDLCoexRocTxSubmittedPlanSlots", uint32_t(awdlRocTx.submittedPlanSlots), 32);
            controller->setProperty("ITLAWDLCoexRocTxDataSubmittedPlanSlots", uint32_t(awdlRocTx.dataSubmittedPlanSlots), 32);
            controller->setProperty("ITLAWDLCoexRocTxAckedPlanSlots", uint32_t(awdlRocTx.ackedPlanSlots), 32);
            controller->setProperty("ITLAWDLCoexRocTxFailedPlanSlots", uint32_t(awdlRocTx.failedPlanSlots), 32);
            controller->setProperty("ITLAWDLCoexRocTxLastSubmittedPlanSlot", uint32_t(awdlRocTx.lastSubmittedPlanSlot), 32);
            controller->setProperty("ITLAWDLCoexRocTxLastSubmittedChannel", uint32_t(awdlRocTx.lastSubmittedChannel), 32);
            controller->setProperty("ITLAWDLCoexRocTxLastSubmittedKind", uint32_t(awdlRocTx.lastSubmittedKind), 32);
            controller->setProperty("ITLAWDLCoexRocTxLastSubmittedExpectsAck", awdlRocTx.lastSubmittedExpectsAck);
            controller->setProperty("ITLAWDLCoexRocTxDone", awdlRocTx.done, 32);
            controller->setProperty("ITLAWDLCoexRocTxFailed", awdlRocTx.failed, 32);
            controller->setProperty("ITLAWDLCoexRocTxMissedSlots", awdlRocTx.missed, 32);
            controller->setProperty("ITLAWDLCoexRocTxMissedLateSlots", awdlRocTx.missedLate, 32);
            controller->setProperty("ITLAWDLCoexRocTxMissedNoSyncSlots", awdlRocTx.missedNoSync, 32);
            controller->setProperty("ITLAWDLCoexRocTxMissedNoStartSlots", awdlRocTx.missedNoStart, 32);
            controller->setProperty("ITLAWDLCoexRocTxMissedNoSyncGateMask", awdlRocTx.missedNoSyncGateMask, 32);
            controller->setProperty("ITLAWDLCoexRocTxMissedLatePlanSlots", uint32_t(awdlRocTx.missedLatePlanSlots), 32);
            controller->setProperty("ITLAWDLCoexRocTxMissedNoSyncPlanSlots", uint32_t(awdlRocTx.missedNoSyncPlanSlots), 32);
            controller->setProperty("ITLAWDLCoexRocTxMissedLastEarlyUS", awdlRocTx.missedLastEarlyUS, 32);
            controller->setProperty("ITLAWDLCoexRocTxMissedLastLateUS", awdlRocTx.missedLastLateUS, 32);
            controller->setProperty("ITLAWDLCoexRocTxMissedMaxLateUS", awdlRocTx.missedMaxLateUS, 32);
            controller->setProperty("ITLAWDLCoexRocTxFlushes", awdlRocTx.flushes, 32);
            controller->setProperty("ITLAWDLCoexRocTxLost", awdlRocTx.lost, 32);
            controller->setProperty("ITLAWDLCoexRocTxLastStatus", awdlRocTx.lastStatus, 32);
            controller->setProperty("ITLAWDLCoexRocTxLastRawStatus", uint32_t(awdlRocTx.lastRawStatus), 32);
            controller->setProperty("ITLAWDLCoexRocTxLastTryCount", uint32_t(awdlRocTx.lastTryCount), 32);
            controller->setProperty("ITLAWDLCoexRocTxGateMask", awdlRocTx.gateMask, 32);
            controller->setProperty("ITLAWDLCoexRocTxPlanSlot", uint32_t(awdlRocTx.planSlot), 32);
            controller->setProperty("ITLAWDLCoexRocTxPlanSlotAllowed", awdlRocTx.planSlotTxAllowed);
            controller->setProperty("ITLAWDLCoexRocTxPlanClockEpochUS", awdlRocTx.epoch, 64);
            controller->setProperty("ITLAWDLCoexRocTxLastGateMask", awdlRocTx.lastGateMask, 32);
            controller->setProperty("ITLAWDLCoexRocTxLastPlanSlot", uint32_t(awdlRocTx.lastPlanSlot), 32);
            controller->setProperty("ITLAWDLCoexRocTxLastPlanSlotAllowed", awdlRocTx.lastPlanSlotTxAllowed);
            controller->setProperty("ITLAWDLCoexRocTxLastWindowStarts", awdlRocTx.lastWindowStarts, 32);
            controller->setProperty("ITLAWDLCoexRocTxLastWindowEnds", awdlRocTx.lastWindowEnds, 32);
            controller->setProperty("ITLAWDLCoexRocTxLastWindowDwellUS", awdlRocTx.lastWindowDwellUS, 32);
            controller->setProperty("ITLAWDLCoexRocTxUnicastRetryLimit", ItlAWDL::iwmRocUnicastRetryLimit, 32);
            controller->setProperty("ITLAWDLCoexRocTxUnicastLifetimeUS", ItlAWDL::iwmRocUnicastLifetimeUS, 32);
        }
    }
    iwm_awdl_publish_rx(&com);
    if (awdlTxEnabled)
        iwm_awdl_tx_publish();
}

// M1: learn the peer's own availability windows from its sync frames. The
// listener has no timeline of its own today, so transmissions are blind; this
// feeds the shared PeerSchedule from the same parser iwx uses.
void ItlIwm::iwm_aw_sync_note(const uint8_t *frame, size_t length, unsigned channel, uint64_t nowUS)
{
    if (!awdlAwSyncEnabled || !frame || length < 24)
        return;
    ItlAWDL::PeerSyncInfo info = {};
    const bool sync = ItlAWDL::peerSyncFromAction(frame, length, &info);
    const uint8_t *source = frame + 10; // addr2: the station that sent this frame
    if (!sync) {
        // Data from the known peer still says which entries it is awake in; that
        // is what calibrates the offset instead of trusting entry 0.
        if (memcmp(source, awdlAwSyncAddr, sizeof(awdlAwSyncAddr)) == 0)
            awdlAwSyncSched.notePeerFrame(nowUS, uint8_t(channel));
        return;
    }
    if (memcmp(source, awdlAwSyncAddr, sizeof(awdlAwSyncAddr)) != 0) {
        memcpy(awdlAwSyncAddr, source, sizeof(awdlAwSyncAddr));
        awdlAwSyncSched.reset();
        ++awdlAwSyncReset;
        // D7: the EAW counter restarts at 0 after a reset; drop the old dedup state
        // so the first boundary of the new anchor posts immediately.
        g_iwmAwStartHaveLast = false;
    }
    awdlAwSyncSched.note(info, nowUS, uint8_t(channel));
    awdlAwSyncSched.notePeerFrame(nowUS, uint8_t(channel));
    awdlAwSyncHeardUS = nowUS;
}

// Returns true when the caller should hold the frame: the peer is known, its
// schedule is fresh, and we are outside its window. Anything unknown lets the
// frame go out exactly as it does today, so this can never be worse than blind.
bool ItlIwm::iwm_aw_sync_wait(uint64_t nowUS, uint64_t *waitUS, bool dozing)
{
    if (!awdlAwSyncEnabled || !waitUS)
        return false;
    // Same gate iwx uses: away entries and "on our channel but past the first
    // window" are both worth waiting for, within the cap below.
    // D9: dozing is only true when the peer is idle. During bulk data the peer
    // is receiving continuously and is awake across its whole on-channel AW, so
    // the 2 ms awake-start window must not be applied (it held ~55% of ticks).
    const auto gate = awdlAwSyncSched.sendGate(nowUS, dozing, kAwSyncWindowUS);
    if (gate == ItlAWDL::PeerSchedule::SendGate::Open)
        return false;
    const uint64_t wait = awdlAwSyncSched.usUntilPresentAw(nowUS, false);
    if (wait == 0 || wait > kAwSyncMaxWaitUS) {
        ++awdlAwSyncLate;
        return false;
    }
    *waitUS = wait;
    ++awdlAwSyncDefer;
    return true;
}

void ItlIwm::iwm_aw_sync_publish()
{
    auto *controller = getController();
    const uint64_t now = awdlAwSyncHeardUS ? iwm_awdl_now_us() : 0;
    controller->setProperty("ITLAWDLIwmAwSyncEnabled", awdlAwSyncEnabled);
    controller->setProperty("ITLAWDLIwmAwSyncKnown", awdlAwSyncSched.known());
    controller->setProperty("ITLAWDLIwmAwSyncAwUS", uint64_t(awdlAwSyncSched.awUS()), 64);
    controller->setProperty("ITLAWDLIwmAwSyncEntryOffset", uint32_t(awdlAwSyncSched.entryOffset()), 32);
    controller->setProperty("ITLAWDLIwmAwSyncPresent", uint32_t(awdlAwSyncSched.presentEntries()), 32);
    char sequence[64] = {};
    size_t used = 0;
    for (unsigned k = 0; k < 16 && used + 4 < sizeof(sequence); ++k)
        used += size_t(snprintf(sequence + used, sizeof(sequence) - used, k ? " %u" : "%u",
                                unsigned(awdlAwSyncSched.channels[k])));
    controller->setProperty("ITLAWDLIwmAwSyncSeq", sequence);
    controller->setProperty("ITLAWDLIwmAwSyncStaleUS",
        uint32_t(now > awdlAwSyncHeardUS ? now - awdlAwSyncHeardUS : 0), 32);
    controller->setProperty("ITLAWDLIwmAwSyncSent", awdlAwSyncSent, 32);
    controller->setProperty("ITLAWDLIwmAwSyncDefer", awdlAwSyncDefer, 32);
    controller->setProperty("ITLAWDLIwmAwSyncUnknown", awdlAwSyncUnknown, 32);
    controller->setProperty("ITLAWDLIwmAwSyncLate", awdlAwSyncLate, 32);
    controller->setProperty("ITLAWDLIwmAwSyncResets", awdlAwSyncReset, 32);
}

void ItlIwm::iwm_awdl_timeout(void *arg)
{
    auto *that = static_cast<ItlIwm *>(arg);
    if (!that->dmaDetaching && !that->awdlBlocked && !(that->com.sc_flags & IWM_FLAG_SHUTDOWN))
        task_add(that->com.sc_nswq, &that->awdlTask);
}

void ItlIwm::iwm_awdl_task(void *arg)
{
    auto *that = static_cast<ItlIwm *>(arg);
    that->getMainCommandGate()->runAction(
        [](OSObject *, void *owner, void *, void *, void *) -> IOReturn {
            static_cast<ItlIwm *>(owner)->iwm_awdl_tick();
            return kIOReturnSuccess;
        }, that);
}

void ItlIwm::iwm_awdl_arm(unsigned milliseconds)
{
    if (!awdlEnabled)
        return;
    getMainCommandGate()->runAction(
        [](OSObject *, void *owner, void *delay, void *, void *) -> IOReturn {
            auto *that = static_cast<ItlIwm *>(owner);
            if (that->awdlTimer && !that->dmaDetaching && !that->awdlBlocked &&
                !(that->com.sc_flags & IWM_FLAG_SHUTDOWN))
                timeout_add_msec(&that->awdlTimer, *static_cast<unsigned *>(delay));
            return kIOReturnSuccess;
        }, this, &milliseconds);
}

unsigned ItlIwm::iwm_awdl_associated_channel()
{
    auto *ic = &com.sc_ic;
    const auto *bss = reinterpret_cast<const iwm_node *>(ic->ic_bss);
    if (dmaDetaching || (com.sc_flags & (IWM_FLAG_SHUTDOWN | IWM_FLAG_HW_ERR | IWM_FLAG_RFKILL)) ||
        (IC2IFP(ic)->if_flags & (IFF_UP | IFF_RUNNING)) != (IFF_UP | IFF_RUNNING) ||
        ic->ic_state != IEEE80211_S_RUN || com.ns_nstate != IEEE80211_S_RUN ||
        ic->ic_opmode != IEEE80211_M_STA || !(com.sc_flags & IWM_FLAG_BINDING_ACTIVE) ||
        !(com.sc_flags & IWM_FLAG_STA_ACTIVE) ||
        !bss || !bss->in_ni.ni_associd || ((ic->ic_flags & IEEE80211_F_RSNON) && !bss->in_ni.ni_port_valid) ||
        bss->in_phyctxt != &com.sc_phyctxt[0] || !bss->in_phyctxt->channel ||
        !bss->in_ni.ni_chan || bss->in_ni.ni_chan == IEEE80211_CHAN_ANYC)
        return 0;

    const unsigned station = ieee80211_chan2ieee(ic, bss->in_ni.ni_chan);
    const unsigned phy = ieee80211_chan2ieee(ic, bss->in_phyctxt->channel);
    return station < nitems(com.sc_awdl_nvm_flags) && station == phy ? station : 0;
}

// -itlawdlunassoc: the channel the AWDL listener uses when no network is joined.
// macOS's own 16-entry AWDL sequence is preferred (it already names 149 or 44
// where the country allows it); a short fixed list is the fallback.
unsigned ItlIwm::iwm_awdl_standalone_channel()
{
    if (!awdlStandaloneEnabled || dmaDetaching ||
        (com.sc_flags & (IWM_FLAG_SHUTDOWN | IWM_FLAG_HW_ERR | IWM_FLAG_RFKILL)))
        return 0;
    auto *ic = &com.sc_ic;
    // No link means no IFF_RUNNING; the interface being UP with the radio
    // initialised is enough for the standalone listener (that is its whole point).
    if (!(IC2IFP(ic)->if_flags & IFF_UP) || ic->ic_opmode != IEEE80211_M_STA)
        return 0;
    // A join in progress owns phyctxt[0]; only stand alone while no link is up.
    if (ic->ic_state == IEEE80211_S_AUTH || ic->ic_state == IEEE80211_S_ASSOC ||
        ic->ic_state == IEEE80211_S_RUN)
        return 0;
    auto permitted = [this](unsigned ch) {
        return ch && ch < nitems(com.sc_awdl_nvm_flags) && iwm_awdl_channel_permitted(ch);
    };
    // Fixed preference: pinning one channel is what makes the listener predictable
    // for the peer's 149 slots (the associated path is pinned to the AP channel the
    // same way). 149 first where the country allows it, then 44, then 2.4 GHz.
    static const unsigned candidates[] = {149, 44, 6, 1, 11, 36, 40, 48, 153, 157, 161, 165};
    for (unsigned i = 0; i < nitems(candidates); ++i)
        if (permitted(candidates[i])) {
            awdlStandaloneChannel = candidates[i];
            return candidates[i];
        }
    awdlStandaloneChannel = 0;
    return 0;
}

bool ItlIwm::iwm_awdl_channel_permitted(unsigned channel)
{
    const auto &ic = com.sc_ic;
    if (!channel || channel >= nitems(com.sc_awdl_nvm_flags) || !isset(ic.ic_chan_active, channel))
        return false;
    const auto flags = com.sc_awdl_nvm_flags[channel];
    const auto hostFlags = ic.ic_channels[channel].ic_flags;
    return ItlIwmAWDL::channelPermitted(
        channel, iwm_awdl_associated_channel(), (flags & IWM_NVM_CHANNEL_VALID) != 0,
        (flags & IWM_NVM_CHANNEL_ACTIVE) != 0, (flags & IWM_NVM_CHANNEL_RADAR) != 0,
        true, (hostFlags & IEEE80211_CHAN_PASSIVE) != 0,
        (hostFlags & IEEE80211_CHAN_NOADHOC) != 0);
}

bool ItlIwm::iwm_awdl_channel_listen_permitted(unsigned channel)
{
    const auto &ic = com.sc_ic;
    if (!channel || channel >= nitems(com.sc_awdl_nvm_flags) || !isset(ic.ic_chan_active, channel))
        return false;
    const auto nvmFlags = com.sc_awdl_nvm_flags[channel];
    const auto hostFlags = ic.ic_channels[channel].ic_flags;
    return ic.ic_channels[channel].ic_freq && (nvmFlags & IWM_NVM_CHANNEL_VALID) &&
        !(nvmFlags & (IWM_NVM_CHANNEL_RADAR | IWM_NVM_CHANNEL_DFS)) &&
        !(hostFlags & IEEE80211_CHAN_DFS);
}

unsigned ItlIwm::iwm_awdl_station_channel()
{
    const unsigned station = iwm_awdl_associated_channel();
    if (station) {
        const bool permitted = iwm_awdl_channel_permitted(station);
        return ItlIwmAWDL::sharedChannel(station, station, permitted) ? station : 0;
    }
    return iwm_awdl_standalone_channel();
}

unsigned ItlIwm::iwm_awdl_rx_channel()
{
    if (awdlRocEnabled && !awdlRocBlocked && awdlRoc.phase == ItlIwmAWDL::RocWindow::Running &&
        awdlRocHome && iwm_awdl_associated_channel() == awdlRocHome &&
        !(com.sc_flags & (IWM_FLAG_SCANNING | IWM_FLAG_BGSCAN)) &&
        iwm_awdl_now_us() < awdlRocDeadline)
        return awdlRocChannel;
    if (iwm_awdl_active(&com))
        return com.sc_awdl_channel;
    return 0;
}

void ItlIwm::iwm_awdl_roc_notify(const struct iwm_time_event_notif &event)
{
    if (!awdlRocEnabled || awdlRocBlocked || le32toh(event.id_and_color) != ItlIwmAWDL::rocAuxMac)
        return;
    awdlRoc.notify({le32toh(event.unique_id), le32toh(event.action), le32toh(event.status),
                    le32toh(event.timestamp)});
    if (awdlRocTxEnabled && (awdlRoc.phase == ItlIwmAWDL::RocWindow::Done ||
        awdlRoc.phase == ItlIwmAWDL::RocWindow::Running)) {
        getMainCommandGate()->commandWakeup(&awdlRoc);
        iwm_awdl_arm(1);
    }
}

bool ItlIwm::iwm_awdl_roc_gp2(uint32_t &gp2)
{
    if (!iwm_nic_lock(&com))
        return false;
    // 9000 uses the peripheral system clock rather than CSR_GP2.
    gp2 = iwm_read_prph(&com, IWM_DEVICE_SYSTEM_TIME_REG);
    iwm_nic_unlock(&com);
    return gp2 != UINT32_MAX;
}

bool ItlIwm::iwm_awdl_roc_may_tx(uint32_t lifetime)
{
    using namespace ItlIwmAWDL;
    const uint64_t now = iwm_awdl_now_us();
    RocTxPreflight preflight{};
    preflight.enabled = awdlRocTxEnabled && !awdlRocBlocked;
    preflight.running = awdlRoc.phase == RocWindow::Running;
    preflight.channelMatches = awdlRocTxChannel && awdlRocTxChannel == awdlRocChannel;
    preflight.channelMapKnown = awdlRocMapKnown;
    preflight.planSlotAllowed = awdlRocTx.planSlotTxAllowed;
    preflight.homeMatches = awdlRocHome && awdlRocHome == iwm_awdl_associated_channel();
    preflight.quiet = !awdlRocTx.scans && !awdlRocTx.draining &&
        !(com.sc_flags & (IWM_FLAG_SCANNING | IWM_FLAG_BGSCAN | IWM_FLAG_TE_ACTIVE));
    preflight.testWindowOpen = rocTxWindowOpen(now, awdlRocTx.stopAt);
    preflight.slotDue = now >= awdlRocTx.slot;
    preflight.scanGuardClear = now >= awdlRocTx.scanGuard;
    const uint32_t gates = rocTxPreflightGateMask(preflight);
    if (gates) {
        awdlRocTx.gateMask |= gates;
        return false;
    }
    if (!rocTxAligned(awdlRocTx.sampleUS, awdlRocTx.requestGp2, awdlRoc.startGp2, awdlRocTx.slot)) {
        awdlRocTx.gateMask |= rocTxGateStartAlignment;
        return false;
    }
    uint32_t gp2;
    if (!iwm_awdl_roc_gp2(gp2)) {
        awdlRocTx.gateMask |= rocTxGateClockRead;
        return false;
    }
    if (!rocTxCanPost(iwm_awdl_now_us(), awdlRocTx.slot, gp2, awdlRoc.startGp2, lifetime)) {
        awdlRocTx.gateMask |= rocTxGateDwell;
        return false;
    }
    return true;
}

void ItlIwm::iwm_awdl_roc_tx_stop()
{
    awdlRocTx.planSlot = 15;
    awdlRocTx.epoch = awdlRocTx.slot = 0;
    awdlRocTx.planInitialized = false;
    awdlRocMapKnown = false;
    awdlRocTxChannel = 0;
    awdlRocTxFirst = awdlRocTxSecond = 0;
    awdlRocTx.planSlotTxAllowed = false;
    awdlRocRxPeers = {};
}

int ItlIwm::iwm_awdl_roc_drain()
{
    if (!awdlRocTx.owned)
        return 0;
    const unsigned epoch = awdlEpoch;
    uint64_t deadline;
    clock_interval_to_deadline(150, kMillisecondScale, &deadline);
    if (awdlRocTx.draining) {
        while (epoch == awdlEpoch && awdlRocTx.owned && awdlRocTx.draining) {
            if (getMainCommandGate()->commandSleep(&awdlRocTx, deadline, THREAD_UNINT) != THREAD_AWAKENED)
                break;
        }
        return epoch != awdlEpoch ? ECANCELED : awdlRocTx.owned ? EBUSY : 0;
    }
    awdlRocTx.draining = true;
    ++awdlRocTx.flushes;
    int error = iwm_flush_tx_path(&com, 1U << IWM_DQA_AUX_QUEUE);
    clock_interval_to_deadline(150, kMillisecondScale, &deadline);
    while (!error && epoch == awdlEpoch && awdlRocTx.owned) {
        if (getMainCommandGate()->commandSleep(&awdlRocTx, deadline, THREAD_UNINT) != THREAD_AWAKENED)
            error = ETIMEDOUT;
    }
    if (epoch != awdlEpoch)
        return ECANCELED;
    awdlRocTx.draining = false;
    getMainCommandGate()->commandWakeup(&awdlRocTx);
    if (error && awdlRocTx.owned) {
        // A flush reply does not return DMA ownership. Only TX completion or
        // the normal hardware reset can release the buffer.
        ++awdlRocTx.lost;
        awdlRocBlocked = true;
        awdlRocResult = error;
        awdlRocStage = "tx-drain-failed-disabled";
        if (!(com.sc_flags & IWM_FLAG_SHUTDOWN))
            task_add(systq, &com.init_task);
        return error;
    }
    return 0;
}

int ItlIwm::iwm_awdl_roc_scan_barrier()
{
    using namespace ItlIwmAWDL;
    awdlRocHome = 0;
    ++awdlRocRevision;
    const unsigned epoch = awdlEpoch;
    uint64_t deadline;
    clock_interval_to_deadline(250, kMillisecondScale, &deadline);
    while (!awdlRocBlocked && awdlRoc.phase != RocWindow::Idle && awdlRoc.phase != RocWindow::Done) {
        const int result = getMainCommandGate()->commandSleep(&awdlRoc, deadline, THREAD_UNINT);
        if (epoch != awdlEpoch || dmaDetaching || (com.sc_flags & IWM_FLAG_SHUTDOWN))
            return ECANCELED;
        if (result != THREAD_AWAKENED) {
            awdlRocBlocked = true;
            awdlRocResult = ETIMEDOUT;
            awdlRocStage = "scan-window-timeout-disabled";
        }
    }
    return iwm_awdl_roc_drain();
}

void ItlIwm::iwm_awdl_roc_tick(unsigned home, const uint8_t *address, uint64_t now)
{
    using namespace ItlIwmAWDL;
    if (!awdlRocEnabled || awdlRocBlocked)
        return;
    if (awdlRoc.phase == RocWindow::Done) {
        if (awdlRocTxEnabled && iwm_awdl_roc_drain())
            return;
        awdlRocStarts += awdlRoc.starts;
        awdlRocEnds += awdlRoc.ends;
        const uint32_t dwell = awdlRoc.dwellUS;
        if (dwell && dwell <= rocNotifyTimeoutUS) {
            if (!awdlRocDwellMin || dwell < awdlRocDwellMin)
                awdlRocDwellMin = dwell;
            if (dwell > awdlRocDwellMax)
                awdlRocDwellMax = dwell;
        }
        if (awdlRocTxEnabled && !awdlRocTx.syncSubmitted && awdlRocTx.planSlotTxAllowed) {
            ++awdlRocTx.missed;
            ++awdlRocTx.missedNoSync;
            awdlRocTx.missedNoSyncPlanSlots |= rocTxPlanSlotBit(awdlRocTx.planSlot);
            awdlRocTx.missedNoSyncGateMask |= awdlRocTx.gateMask;
            awdlRocTx.gateMask |= rocTxGateWindowNoSync;
            if (!awdlRoc.starts) {
                ++awdlRocTx.missedNoStart;
                awdlRocTx.gateMask |= rocTxGateNoStartEvent;
            }
        }
        awdlRocTx.lastGateMask = awdlRocTx.gateMask;
        awdlRocTx.lastPlanSlot = awdlRocTx.planSlot;
        awdlRocTx.lastPlanSlotTxAllowed = awdlRocTx.planSlotTxAllowed;
        awdlRocTx.lastWindowStarts = awdlRoc.starts;
        awdlRocTx.lastWindowEnds = awdlRoc.ends;
        awdlRocTx.lastWindowDwellUS = awdlRoc.dwellUS;
        awdlRoc = {};
        awdlRocHome = 0;
        awdlRocStage = "window-finished";
    }
    if (awdlRoc.phase != RocWindow::Idle) {
        if (awdlRoc.phase == RocWindow::Uncertain || now >= awdlRocDeadline) {
            if (awdlRocTxEnabled && !awdlRocTx.syncSubmitted && awdlRocTx.planSlotTxAllowed) {
                awdlRocTx.gateMask |= rocTxGateWindowNoSync;
                if (!awdlRoc.starts)
                    awdlRocTx.gateMask |= rocTxGateNoStartEvent;
            }
            awdlRocTx.lastGateMask = awdlRocTx.gateMask;
            awdlRocTx.lastPlanSlot = awdlRocTx.planSlot;
            awdlRocTx.lastPlanSlotTxAllowed = awdlRocTx.planSlotTxAllowed;
            awdlRocTx.lastWindowStarts = awdlRoc.starts;
            awdlRocTx.lastWindowEnds = awdlRoc.ends;
            awdlRocTx.lastWindowDwellUS = awdlRoc.dwellUS;
            awdlRocBlocked = true;
            awdlRocStage = "window-unconfirmed-disabled";
            if (!awdlRocResult)
                awdlRocResult = ETIMEDOUT;
            if (awdlRocTxEnabled)
                iwm_awdl_roc_drain();
        } else if (awdlRocTxEnabled && awdlRoc.phase == RocWindow::Running) {
            const bool homeMatches = home && home == awdlRocHome;
            const bool addressMatches = address &&
                !memcmp(com.sc_awdl_addr, address, IEEE80211_ADDR_LEN);
            if (address && homeMatches && addressMatches)
                iwm_awdl_roc_tx_tick(now);
            else {
                awdlRocTx.gateMask |= rocTxContextGateMask(
                    {address != nullptr, homeMatches, addressMatches});
                awdlRocHome = 0;
            }
        }
        return;
    }
    if ((!awdlRocTxEnabled && awdlRocVisits >= rocMaxVisits) ||
        rocTxWindowExpired(now, awdlRocTx.stopAt)) {
        awdlRocStage = "probe-complete";
        if (awdlRocTxEnabled)
            iwm_awdl_roc_tx_stop();
        return;
    }
    if (!home || !address) {
        awdlRocReadyAt = 0;
        return;
    }
    if (!awdlRocReadyAt)
        awdlRocReadyAt = now + settleUS;
    if (now < awdlRocReadyAt || now < awdlRocNext || (awdlBound && !awdlRocPlanEnabled) || awdlBusy ||
        (awdlRocTxEnabled && (awdlRocTx.scans || awdlRocTx.owned || now < awdlRocTx.scanGuard)) ||
        (com.sc_flags & (IWM_FLAG_SCANNING | IWM_FLAG_BGSCAN | IWM_FLAG_TE_ACTIVE)))
        return;
    const auto *node = com.sc_ic.ic_bss;
    const unsigned duration = awdlRocTxEnabled
        ? (rocTxDtim(node->ni_intval, node->ni_dtimperiod) ? rocTxDurationTU : 0)
        : rocDurationTU(node->ni_intval, node->ni_dtimperiod);
    if (!duration) {
        awdlRocStage = "waiting-for-dtim";
        awdlRocNext = now + rocRestUS;
        return;
    }
    const unsigned epoch = awdlEpoch;
    const unsigned revision = awdlRocRevision;
    if (!awdlRocMapKnown) {
        RocMccProfile profile;
        // Linux iwlwifi mvm's read of the current domain. Do not set a country.
        const int error = iwm_send_update_mcc_cmd(&com, "ZZ", &profile);
        if (epoch != awdlEpoch || revision != awdlRocRevision || iwm_awdl_associated_channel() != home ||
            node != com.sc_ic.ic_bss ||
            (com.sc_flags & (IWM_FLAG_SCANNING | IWM_FLAG_BGSCAN | IWM_FLAG_TE_ACTIVE)))
            return;
        if (error) {
            awdlRocResult = error;
            awdlRocStage = "firmware-channel-map-unavailable";
            awdlRocNext = UINT64_MAX; // Retry after a firmware country notice or association.
            return;
        }
        awdlRocMcc = profile;
        awdlRocMapKnown = true;
    }
    awdlRocHostMask = 0;
    awdlRocHostListenMask = 0;
    for (unsigned i = 0; i < nitems(socialChannels); ++i) {
        if (iwm_awdl_channel_permitted(socialChannels[i]))
            awdlRocHostMask |= 1U << i;
        if (iwm_awdl_channel_listen_permitted(socialChannels[i]))
            awdlRocHostListenMask |= 1U << i;
    }
    const uint8_t txMask = awdlRocMcc.mask & awdlRocHostMask;
    awdlRocListenMask = awdlRocMcc.listenMask & awdlRocHostListenMask;
    const uint8_t usableMask = awdlRocPlanEnabled && !awdlRocTxEnabled ? awdlRocListenMask : txMask;
    awdlRocMask = usableMask;
    uint8_t requestedPlan[16] = {};
    uint32_t planVersion = 0;
    awdlRocPlanReady = awdlRocPlanEnabled && itlAWDLIwmChannelPlan(requestedPlan, &planVersion);
    if (awdlRocPlanEnabled && !awdlRocPlanReady) {
        // In plan mode, never roam or transmit on a guessed channel.
        // Keep Wi-Fi associated and retry until macOS supplies a stable plan.
        awdlRocStage = "waiting-for-channel-plan";
        awdlRocNext = now + rocRestUS;
        return;
    }
    ItlIwmAWDL::RocChannelPlan channelPlan;
    if (awdlRocPlanEnabled && awdlRocPlanReady) {
        channelPlan = rocChannelPlan(requestedPlan, nitems(requestedPlan), home, usableMask,
                                     awdlRocTxEnabled ? 0 : awdlRocVisits);
        awdlRocPlanVersion = planVersion;
    } else {
        awdlRocPlanVersion = 0;
        channelPlan.first = rocNextChannel(home, awdlRocTxEnabled ? 0 : awdlRocVisits, usableMask);
    }
    ItlIwmAWDL::RocSyncPlan syncPlan{};
    if (awdlRocPlanEnabled && awdlRocPlanReady && awdlRocTxEnabled)
        syncPlan = rocSyncPlan(requestedPlan, nitems(requestedPlan), home, txMask, awdlRocListenMask);
    awdlRocPlanRequestedMask = channelPlan.requestedMask;
    awdlRocPlanFirst = channelPlan.first;
    awdlRocPlanSecond = channelPlan.second;
    uint8_t channel = awdlRocPlanEnabled && !awdlRocTxEnabled
        ? rocChannelForCycle(channelPlan, awdlRocVisits) : channelPlan.first;
    if (!channel) {
        awdlRocResult = 0;
        awdlRocStage = awdlRocPlanEnabled && !awdlRocTxEnabled
            ? "no-permitted-plan-channel" : "no-permitted-awdl-channel";
        awdlRocNext = UINT64_MAX;
        return;
    }
    uint8_t current[IEEE80211_ADDR_LEN] = {};
    if (!itlAWDLIwmAddress(getController(), current) || memcmp(current, address, sizeof(current)))
        return;
    uint32_t gp2;
    if (!iwm_awdl_roc_gp2(gp2)) {
        awdlRocNext = now + rocRestUS;
        return;
    }
    const uint64_t sample = iwm_awdl_now_us();
    if (awdlRocTxEnabled) {
        const uint8_t txFirst = channelPlan.first;
        const uint8_t txSecond = awdlRocPlanEnabled ? channelPlan.second : 0;
        const bool planChanged = txFirst != awdlRocTxFirst || txSecond != awdlRocTxSecond ||
            (awdlRocPlanEnabled && (memcmp(syncPlan.channels, awdlRocTxPlan, sizeof(awdlRocTxPlan)) ||
                                    syncPlan.txSlots != awdlRocTxPlanSlots));
        if (!awdlRocTx.planInitialized || planChanged ||
            memcmp(com.sc_awdl_addr, current, sizeof(current))) {
            awdlRocRxPeers = {};
            awdlRocTxFirst = txFirst;
            awdlRocTxSecond = txSecond;
            if (awdlRocPlanEnabled) {
                memcpy(awdlRocTxPlan, syncPlan.channels, sizeof(awdlRocTxPlan));
                awdlRocTxPlanSlots = syncPlan.txSlots;
            }
            awdlRocTxChannel = txFirst;
            IEEE80211_ADDR_COPY(com.sc_awdl_addr, current);
            // The macOS native sequence is indexed from its uptime AWDL clock
            // epoch (zero). Reuse that clock for both the advertised sync
            // frame and the ROC slot picker instead of creating a new phase
            // whenever this test starts or its plan changes.
            awdlRocTx.epoch = 0;
            awdlRocTx.planInitialized = true;
            awdlRocTx.planSlot = 15;
            awdlRocTx.planSlotTxAllowed = false;
            const unsigned currentSlot = ItlIwmAWDL::rocTxPlanSlotAt(sample);
            unsigned firstSlot = 16;
            if (awdlRocPlanEnabled) {
                firstSlot = rocSyncNextSlot(syncPlan, home, currentSlot, false, 2);
            } else {
                ItlIwmAWDL::RocSyncPlan legacyPlan{};
                ItlIwmAWDL::rocTxSchedule(txFirst, txSecond, legacyPlan.channels);
                firstSlot = rocSyncNextSlot(legacyPlan, home, currentSlot, false, 2);
            }
            if (firstSlot >= 16) {
                awdlRocTx.planInitialized = false;
                awdlRocResult = 0;
                awdlRocStage = "no-permitted-plan-channel";
                awdlRocNext = UINT64_MAX;
                return;
            }
            const uint64_t firstSlotStart = ItlIwmAWDL::rocTxPlanSlotStartAfter(sample, firstSlot, 2);
            if (!firstSlotStart || firstSlotStart < rocTxLeadUS) {
                awdlRocTx.planInitialized = false;
                awdlRocResult = 0;
                awdlRocStage = "native-plan-slot-unrepresentable";
                awdlRocNext = UINT64_MAX;
                return;
            }
            awdlRocNext = firstSlotStart - rocTxLeadUS;
            if (!awdlRocTx.stopAt)
                awdlRocTx.stopAt = sample + rocTxTestUS;
            awdlRocStage = awdlRocPlanEnabled ? "waiting-for-native-plan-slot" : "waiting-for-slot";
            return;
        }
        // Timer-based requests are best effort. Plan mode selects the next
        // off-home slot in macOS's actual 16-entry sequence and never sends on
        // passive-only entries. Legacy mode retains its two-channel cadence.
        const uint64_t slot = awdlRocNext + rocTxLeadUS;
        unsigned cycle = 0;
        if (awdlRocPlanEnabled) {
            if (slot < awdlRocTx.epoch) {
                awdlRocStage = "native-plan-slot-before-epoch";
                return;
            }
            const unsigned slotIndex = rocTxPlanSlotAt(slot);
            channel = syncPlan.channels[slotIndex];
            awdlRocTx.planSlot = slotIndex;
            awdlRocTx.planSlotTxAllowed = (syncPlan.txSlots & (1U << slotIndex)) != 0;
            const unsigned nextIndex = rocSyncNextSlot(syncPlan, home, slotIndex, false, 2);
            if (nextIndex >= 16) {
                awdlRocResult = 0;
                awdlRocStage = "no-permitted-plan-channel";
                awdlRocNext = UINT64_MAX;
                return;
            }
            uint64_t nextSlot = awdlRocTx.epoch + uint64_t(nextIndex) * rocTxSlotUS;
            while (nextSlot <= slot + uint64_t(rocTxDurationTU) * 1024 + rocTxGuardUS)
                nextSlot += rocTxPlanCycleUS;
            awdlRocNext = nextSlot - rocTxLeadUS;
        } else {
            awdlRocNext += (1 + (sample - awdlRocNext) / rocTxCycleUS) * rocTxCycleUS;
            cycle = slot >= awdlRocTx.epoch
                ? unsigned((slot - awdlRocTx.epoch) / rocTxCycleUS) : 0;
            awdlRocTx.planSlot = rocTxPlanSlotAt(slot);
            ItlIwmAWDL::RocChannelPlan txPlan;
            txPlan.first = awdlRocTxFirst;
            txPlan.second = awdlRocTxSecond;
            channel = rocChannelForCycle(txPlan, cycle);
            awdlRocTx.planSlotTxAllowed = true;
        }
        if (!channel) {
            awdlRocResult = 0;
            awdlRocStage = "no-permitted-plan-channel";
            awdlRocNext = UINT64_MAX;
            return;
        }
        if (channel != awdlRocTxChannel) {
            // The peer cache is channel-scoped: require a fresh action before
            // admitting data after each scheduled channel change.
            awdlRocRxPeers = {};
            awdlRocTxChannel = channel;
        }
        if (sample + rocTxGuardUS >= slot) {
            if (awdlRocTx.planSlotTxAllowed) {
                ++awdlRocTx.missed;
                ++awdlRocTx.missedLate;
                awdlRocTx.missedLatePlanSlots |= rocTxPlanSlotBit(awdlRocTx.planSlot);
                awdlRocTx.missedLastEarlyUS = ItlIwmAWDL::rocTxEarlyUS(sample, slot);
                awdlRocTx.missedLastLateUS = ItlIwmAWDL::rocTxLatenessUS(sample, slot);
                if (awdlRocTx.missedLastLateUS > awdlRocTx.missedMaxLateUS)
                    awdlRocTx.missedMaxLateUS = awdlRocTx.missedLastLateUS;
                awdlRocTx.gateMask |= rocTxGateScheduleLate;
                awdlRocTx.lastGateMask = awdlRocTx.gateMask;
                awdlRocTx.lastPlanSlot = awdlRocTx.planSlot;
                awdlRocTx.lastPlanSlotTxAllowed = true;
                awdlRocTx.lastWindowStarts = awdlRocTx.lastWindowEnds = awdlRocTx.lastWindowDwellUS = 0;
            }
            return;
        }
        awdlRocTx.slot = slot;
        awdlRocTx.requestGp2 = gp2;
        awdlRocTx.sampleUS = sample;
        awdlRocTx.inWindow = 0;
        awdlRocTx.syncSubmitted = false;
        awdlRocTx.gateMask = 0;
    } else {
        awdlRocNext = sample + rocProbePeriodUS;
    }
    IEEE80211_ADDR_COPY(com.sc_awdl_addr, current);
    awdlRocChannel = channel;
    awdlRocHome = home;
    ++awdlRocVisits;
    awdlRocDeadline = iwm_awdl_now_us() + rocNotifyTimeoutUS;
    awdlRocStage = "waiting-for-window";
    awdlRoc.phase = RocWindow::Submitted;
    const auto cmd = rocCommand(channel, IWM_AUX_STA_ID, current, gp2, duration,
                                awdlRocTxEnabled ? rocTxDelayTU : 20);
    struct iwm_host_cmd request = {};
    request.id = IWM_HOT_SPOT_CMD;
    request.flags = IWM_CMD_WANT_RESP;
    request.len[0] = sizeof(cmd);
    request.data[0] = &cmd;
    request.resp_pkt_len = sizeof(struct iwm_rx_packet) + 2 * sizeof(uint32_t);
    const int error = iwm_send_cmd(&com, &request);
    if (epoch == awdlEpoch) {
        const auto *packet = request.resp_pkt;
        if (error || !packet || (packet->hdr.flags & IWM_CMD_FAILED_MSK) ||
            iwm_rx_packet_payload_len(request.resp_pkt) != 2 * sizeof(uint32_t)) {
            awdlRocResult = error ? error : EIO;
            awdlRoc.phase = RocWindow::Uncertain;
        } else {
            uint32_t reply[2];
            memcpy(reply, packet->data, sizeof(reply));
            awdlRocResult = le32toh(reply[1]);
            awdlRoc.reply(le32toh(reply[0]), le32toh(reply[1]));
        }
    }
    iwm_free_resp(&com, &request);
    if (awdlRocTxEnabled)
        getMainCommandGate()->commandWakeup(&awdlRoc);
}

bool ItlIwm::iwm_awdl_active(struct iwm_softc *sc)
{
    return awdlEnabled && awdlBound && !awdlBusy && !awdlBlocked &&
        iwm_awdl_station_channel() == sc->sc_awdl_channel &&
        !(sc->sc_flags & (IWM_FLAG_SCANNING | IWM_FLAG_BGSCAN));
}

int ItlIwm::iwm_awdl_mac(uint32_t action)
{
    struct iwm_mac_ctx_cmd cmd = {};
    cmd.id_and_color = htole32(listenerMac);
    cmd.action = htole32(action);
    if (action == IWM_FW_CTXT_ACTION_ADD) {
        cmd.mac_type = htole32(IWM_FW_MAC_TYPE_LISTENER);
        cmd.tsf_id = htole32(IWM_TSF_ID_B);
        IEEE80211_ADDR_COPY(cmd.node_addr, com.sc_awdl_addr);
        static constexpr uint8_t awdlBssid[] = {0x00, 0x25, 0x00, 0xff, 0x94, 0x73};
        IEEE80211_ADDR_COPY(cmd.bssid_addr, awdlBssid);
        cmd.cck_rates = htole32(com.sc_awdl_channel == 6 ? 0x0f : 0);
        cmd.ofdm_rates = htole32(0x15);
        cmd.short_slot = htole32(IWM_MAC_FLG_SHORT_SLOT);
        // PROMISC is a separate opt-in for AWDL unicast receive. Keep it off
        // by default; the AC 9461 reported a firmware software error with this
        // filter in use. Listener-only infrastructure copies are context-filtered.
        cmd.filter_flags = htole32(IWM_MAC_FILTER_IN_CONTROL_AND_MGMT |
            (awdlDataRxPromiscEnabled ? IWM_MAC_FILTER_IN_PROMISC : IWM_MAC_FILTER_ACCEPT_GRP));

        // The EDCA/FIFO mapping follows the GPL iwm port by watson-a (#37 follow-up).
        constexpr struct { uint8_t ac, fifo, aifsn; uint16_t min, max; } edca[] = {
            {IWM_AC_BE, IWM_TX_FIFO_BE, 3, 15, 1023}, {IWM_AC_BK, IWM_TX_FIFO_BK, 7, 15, 1023},
            {IWM_AC_VI, IWM_TX_FIFO_VI, 2, 7, 15}, {IWM_AC_VO, IWM_TX_FIFO_VO, 2, 3, 7},
        };
        for (const auto &entry : edca) {
            auto &ac = cmd.ac[entry.ac];
            ac.cw_min = htole16(entry.min);
            ac.cw_max = htole16(entry.max);
            ac.aifsn = entry.aifsn;
            ac.fifos_mask = 1U << entry.fifo;
            /* txop 为 0 时行为与原来等价：每帧重新竞争介质。 */
            ac.edca_txop = htole16((uint16_t)awdlTxopUS);
        }
        cmd.qos_flags = htole32(IWM_MAC_QOS_FLG_UPDATE_EDCA);

        // 隔离实验：其余字段与 LISTENER 完全相同，唯一改动是 mac_type 这一个字。
        if (apGoProbe2 && !apGo2Done) {
            cmd.mac_type = htole32(IWM_FW_MAC_TYPE_GO);
            const uint64_t epoch = dmaEpoch;
            const int generation = com.sc_generation;
            apGo2Err = iwm_send_cmd_pdu(&com, IWM_MAC_CONTEXT_CMD, 0, sizeof(cmd), &cmd);
            apGo2Reset = (dmaEpoch != epoch || generation != com.sc_generation) ? 1 : 0;
            if (!apGo2Err && !apGo2Reset) {
                struct iwm_mac_ctx_cmd rm = {};
                rm.id_and_color = htole32(listenerMac);
                rm.action = htole32(IWM_FW_CTXT_ACTION_REMOVE);
                iwm_send_cmd_pdu(&com, IWM_MAC_CONTEXT_CMD, 0, sizeof(rm), &rm);
            }
            apGo2Done = true;
            if (auto *c = getController()) {
                c->setProperty("ITLAWDLAPGo2Err", (uint32_t)apGo2Err, 32);
                c->setProperty("ITLAWDLAPGo2Reset", (uint32_t)apGo2Reset, 32);
                c->setProperty("ITLAWDLAPGo2Done", (uint32_t)1, 32);
            }
            cmd.mac_type = htole32(IWM_FW_MAC_TYPE_LISTENER);
        }
        // v9 决定性实验：GO 保持 + 下发最小 beacon 模板（-itlawdlapgo3）
        if (apGoProbe3 && !apGo3Done) {
            apGo3BcnVer = iwm_lookup_cmd_ver(&com, IWM_LEGACY_GROUP, IWM_BEACON_TEMPLATE_CMD);
            apGo3TxVer = iwm_lookup_cmd_ver(&com, IWM_LEGACY_GROUP, IWM_TX_CMD);
            if (apGo3BcnVer != IWM_FW_CMD_VER_UNKNOWN && apGo3BcnVer < 10) {
                // 固件自报 v6/v7 老布局：本探针只带 v10 布局，宁可不发也不塞错结构。
                apGo3BeaconErr = 1;
            } else {
                const uint32_t bi = 100;
                auto &go = cmd.go;
                go.ap.beacon_time = htole32(iwm_read_prph(&com, IWM_DEVICE_SYSTEM_TIME_REG));
                go.ap.beacon_tsf = 0;
                go.ap.bi = htole32(bi);
                go.ap.bi_reciprocal = htole32(iwm_reciprocal(bi));
                go.ap.dtim_interval = htole32(bi * 2);
                go.ap.dtim_reciprocal = htole32(iwm_reciprocal(bi * 2));
                go.ap.mcast_qid = 0;               /* VER2 起已废弃 */
                go.ap.beacon_template = htole32(listenerMac & IWM_FW_CTXT_ID_MSK);
                go.ctwin = 0;
                go.opp_ps_enabled = 0;
                /* AP 模式组播 FIFO 借用 VO 的 EDCA 参数，与 iwlwifi 一致。 */
                cmd.ac[IWM_AC_VO].fifos_mask |= (uint8_t)(1U << IWM_TX_FIFO_MCAST);
                cmd.filter_flags = htole32(IWM_MAC_FILTER_IN_CONTROL_AND_MGMT |
                    IWM_MAC_FILTER_IN_PROBE_REQUEST | IWM_MAC_FILTER_IN_BEACON |
                    IWM_MAC_FILTER_ACCEPT_GRP);
                cmd.mac_type = htole32(IWM_FW_MAC_TYPE_GO);
                const uint64_t epoch = dmaEpoch;
                const int generation = com.sc_generation;
                apGo3Err = iwm_send_cmd_pdu(&com, IWM_MAC_CONTEXT_CMD, 0, sizeof(cmd), &cmd);
                apGo3Reset = (dmaEpoch != epoch || generation != com.sc_generation) ? 1 : 0;
                if (!apGo3Err && !apGo3Reset)
                    apGo3BeaconErr = iwm_awdl_go_beacon(listenerMac & IWM_FW_CTXT_ID_MSK);
                else
                    apGo3BeaconErr = 2;        /* 上下文没立起来，beacon 未尝试 */
            }
            apGo3Done = true;
            if (auto *c = getController()) {
                c->setProperty("ITLAWDLAPGo3GoErr", (uint32_t)apGo3Err, 32);
                c->setProperty("ITLAWDLAPGo3Reset", (uint32_t)apGo3Reset, 32);
                c->setProperty("ITLAWDLAPGo3BcnErr", (uint32_t)apGo3BeaconErr, 32);
                c->setProperty("ITLAWDLAPGo3BcnVer", (uint32_t)apGo3BcnVer, 32);
                c->setProperty("ITLAWDLAPGo3TxVer", (uint32_t)apGo3TxVer, 32);
                c->setProperty("ITLAWDLAPGo3Done", (uint32_t)1, 32);
            }
            // 与 v8 的关键差异：不 REMOVE、不退回 LISTENER，让 GO 留在固件里，
            // 随后 iwm_awdl_binding() 绑定的就是这个 GO 上下文。
            return apGo3Err;
        }
    }
    return iwm_send_cmd_pdu(&com, IWM_MAC_CONTEXT_CMD, 0, sizeof(cmd), &cmd);
}

int ItlIwm::iwm_awdl_go_beacon(uint32_t macCtx)
{
    // 5 GHz ch149 的最小开放 ESS beacon：header + fixed + SSID/rates/DS/TIM。
    static const char ssid[] = "iwm-go-test";
    static const uint8_t rates[] = {0x8c, 0x12, 0x98, 0x24, 0xb0, 0x48, 0x60, 0x6c};
    uint8_t frame[192] = {};
    size_t n = 0;

    frame[n++] = 0x80;                          /* beacon */
    frame[n++] = 0x00;
    frame[n++] = 0x00;                          /* duration */
    frame[n++] = 0x00;
    for (int i = 0; i < IEEE80211_ADDR_LEN; i++)
        frame[n++] = 0xff;                      /* DA = broadcast */
    memcpy(&frame[n], com.sc_awdl_addr, IEEE80211_ADDR_LEN); n += IEEE80211_ADDR_LEN;
    memcpy(&frame[n], com.sc_awdl_addr, IEEE80211_ADDR_LEN); n += IEEE80211_ADDR_LEN;  /* SA = BSSID */
    frame[n++] = 0x00;                          /* seq ctl */
    frame[n++] = 0x00;
    for (int i = 0; i < 8; i++)                 /* timestamp：由固件按 TSF 填写 */
        frame[n++] = 0x00;
    frame[n++] = 100;                           /* beacon interval = 100 TU */
    frame[n++] = 0x00;
    frame[n++] = 0x01;                          /* capability: ESS */
    frame[n++] = 0x04;                          /*            + short slot */
    frame[n++] = 0;                             /* SSID IE */
    frame[n++] = (uint8_t)(sizeof(ssid) - 1);
    memcpy(&frame[n], ssid, sizeof(ssid) - 1); n += sizeof(ssid) - 1;
    frame[n++] = 1;                             /* supported rates */
    frame[n++] = (uint8_t)sizeof(rates);
    memcpy(&frame[n], rates, sizeof(rates)); n += sizeof(rates);
    frame[n++] = 3;                             /* DS parameter: ch149 */
    frame[n++] = 1;
    frame[n++] = 149;
    const size_t timIdx = n;
    frame[n++] = 5;                             /* TIM IE */
    frame[n++] = 4;
    frame[n++] = 0;                             /* dtim count */
    frame[n++] = 2;                             /* dtim period */
    frame[n++] = 0;                             /* bitmap ctl */
    frame[n++] = 0;                             /* partial virtual bitmap */

    struct iwm_mac_beacon_cmd_v10 beacon = {};
    beacon.byte_cnt = htole16((uint16_t)n);
    beacon.flags = htole16(13);                 /* IWL_RATE_6M_PLCP */
    beacon.link_id = htole32(macCtx);
    beacon.tim_idx = htole32((uint32_t)timIdx);
    beacon.tim_size = htole32(4);

    struct iwm_host_cmd request = {};
    request.id = IWM_BEACON_TEMPLATE_CMD;
    request.len[0] = sizeof(beacon);
    request.data[0] = &beacon;
    request.len[1] = (uint16_t)n;
    request.data[1] = frame;
    const int error = iwm_send_cmd(&com, &request);
    // 固件对这个命令也会回一帧；没有 WANT_RESP 时由 iwm_cmd_done 丢弃。
    // 跑到这里 error 非 0 只有 DMA/超时两类，超时需要和真失败分开记。
    if (error == EWOULDBLOCK)
        return 1000;
    return error;
}

int ItlIwm::iwm_awdl_binding(bool add)
{
    uint32_t status = 0;
    uint32_t action = IWM_FW_CTXT_ACTION_MODIFY;
    uint32_t primary = awdlStationMac;
    uint32_t second = add ? listenerMac : IWM_FW_CTXT_INVALID;
    if (awdlStandaloneBound) {
        // No station MAC exists: bind (or unbind) the listener as the only
        // MAC on the PHY. A normal join later rebuilds the two-MAC binding.
        primary = listenerMac;
        second = IWM_FW_CTXT_INVALID;
        action = add ? IWM_FW_CTXT_ACTION_ADD : IWM_FW_CTXT_ACTION_REMOVE;
    }
    const int result = iwm_send_binding(&com, awdlPhy, com.sc_awdl_channel == 6,
        action, primary, second, &status);
    awdlBindingStatus = status;
    return !result && status ? EIO : result;
}

void ItlIwm::iwm_awdl_fault(int error, bool firmwareInterrupt, const char *reason)
{
    if (firmwareInterrupt && awdlRocEnabled && !awdlRocBlocked &&
        awdlRoc.phase != ItlIwmAWDL::RocWindow::Idle) {
        awdlRocBlocked = true;
        awdlRocResult = error;
        awdlRocStage = "firmware-fault-disabled";
    }
    if (!awdlEnabled || awdlBlocked || dmaDetaching ||
        (firmwareInterrupt && !awdlBusy && !awdlMacAdded && !awdlBound))
        return;
    awdlBlocked = true;
    awdlStandaloneBound = false;
    ++awdlFaults;
    awdlLastError = error;
    awdlFaultReason = reason ? reason : (firmwareInterrupt ? "firmware-error" : "command-error");
    awdlStage = firmwareInterrupt ? "firmware-fault-disabled" : "command-fault-disabled";
    timeout_del(&awdlTimer);
    iwm_awdl_publish();
    // A timed-out command may have reached firmware. Reset the normal Wi-Fi driver
    // once and keep AWDL disabled for this boot; don't guess at partial rollback.
    if (!firmwareInterrupt && !(com.sc_flags & IWM_FLAG_SHUTDOWN))
        task_add(systq, &com.init_task);
}

void ItlIwm::iwm_awdl_reset()
{
    if (!awdlEnabled)
        return;
    ++awdlEpoch;
    timeout_del(&awdlTimer);
    task_del(com.sc_nswq, &awdlTask);
    awdlBusy = awdlBound = awdlMacAdded = false;
    awdlStandaloneBound = false;
    awdlStandalonePhyDirty = false;
    awdlStandaloneChannel = 0;
    awdlReadyAt = awdlPublishAt = 0;
    awdlScanBlockedSince = 0;
    // Keep awdlLastScanEndUS across a reset: iwm_init() begins a scan right
    // after iwm_init_hw()'s stop_device reset, and with the timestamp gone that
    // scan is a real firmware scan, which is exactly the one that can wedge with
    // a lost scan-complete while the standalone listener is being torn down.
    // Preserving the last end time makes iwm_scan() hold that init scan back and
    // report a synthetic SCAN_DONE instead.
    awdlScanHeldUS = 0;
    awdlScanTriggerPending = false;
    awdlScanTriggerAtUS = 0;
    awdlRealScanRequested = false;
    awdlBigTxUS = awdlBigRxUS = 0;
    if (awdlRocEnabled) {
        awdlRocStarts += awdlRoc.starts;
        awdlRocEnds += awdlRoc.ends;
        awdlRoc = {};
        awdlRocMask = awdlRocChannel = 0;
        awdlRocHostMask = awdlRocHostListenMask = awdlRocListenMask = 0;
        awdlRocPlanReady = false;
        awdlRocPlanFirst = awdlRocPlanSecond = awdlRocPlanRequestedMask = 0;
        memset(awdlRocTxPlan, 0, sizeof(awdlRocTxPlan));
        awdlRocTxPlanSlots = 0;
        awdlRocPlanVersion = 0;
        awdlRocHome = 0;
        awdlRocNext = awdlRocReadyAt = 0;
        iwm_awdl_roc_tx_stop();
        awdlRocTx.stopAt = 0;
        awdlRocTx.owned = awdlRocTx.draining = false;
        awdlRocTx.generation = -1;
        getMainCommandGate()->commandWakeup(&awdlRocTx);
        getMainCommandGate()->commandWakeup(&awdlRoc);
        if (!awdlRocBlocked)
            awdlRocStage = "waiting-for-link";
    }
    com.sc_awdl_channel = 0;
    com.sc_awdl_rx.peers = {};
    iwm_awdl_tx_reset();
    if (!awdlBlocked)
        awdlStage = "waiting-for-link";
    iwm_awdl_publish();
}

int ItlIwm::iwm_awdl_remove()
{
    if (!awdlMacAdded)
        return 0;
    if (awdlBlocked || awdlBusy)
        return EBUSY;
    const unsigned epoch = awdlEpoch;
    awdlBusy = true;
    int result = awdlTxEnabled ? iwm_awdl_tx_teardown(&com) : 0;
    if (!result && epoch == awdlEpoch && !awdlBlocked && awdlBound)
        result = awdlBindResult = iwm_awdl_binding(false);
    if (!result && epoch == awdlEpoch && !awdlBlocked)
        result = awdlMacResult = iwm_awdl_mac(IWM_FW_CTXT_ACTION_REMOVE);
    if (epoch != awdlEpoch)
        return ENXIO;
    if (awdlBlocked)
        return EBUSY;
    awdlBusy = false;
    if (result) {
        iwm_awdl_fault(result);
        return result;
    }
    ++awdlRemoves;
    awdlMacAdded = awdlBound = false;
    awdlStandaloneBound = false;
    awdlStandalonePhyDirty = false;
    com.sc_awdl_channel = 0;
    com.sc_awdl_rx.peers = {};
    iwm_awdl_tx_reset();
    return 0;
}

int ItlIwm::iwm_awdl_leave()
{
    if (!awdlEnabled)
        return 0;
    return getMainCommandGate()->runAction(
        [](OSObject *, void *owner, void *, void *, void *) -> IOReturn {
            auto *that = static_cast<ItlIwm *>(owner);
            that->awdlReadyAt = 0;
            if (that->awdlRocEnabled) {
                ++that->awdlRocRevision;
                that->awdlRocHome = 0;
                that->awdlRocReadyAt = 0;
                if (that->awdlRocNext == UINT64_MAX)
                    that->awdlRocNext = 0;
                that->iwm_awdl_roc_tx_stop();
                that->awdlRocTx.stopAt = 0;
                if (that->awdlRocTxEnabled) {
                    const int drain = that->iwm_awdl_roc_drain();
                    if (drain)
                        return drain;
                }
            }
            timeout_del(&that->awdlTimer);
            const int result = that->iwm_awdl_remove();
            if (!result && !that->awdlBlocked) {
                that->awdlStage = "waiting-for-link";
                that->iwm_awdl_publish();
                // With -itlawdlunassoc the listener must come straight back on the
                // standalone channel after a disconnect (newstate SCAN/INIT).
                if (that->awdlStandaloneEnabled)
                    that->iwm_awdl_arm(250);
            }
            return result;
        }, this);
}

void ItlIwm::iwm_awdl_tick()
{
    if (!awdlEnabled || dmaDetaching || awdlBlocked ||
        (com.sc_flags & (IWM_FLAG_SHUTDOWN | IWM_FLAG_HW_ERR | IWM_FLAG_RFKILL)))
        return;
    const uint64_t now = iwm_awdl_now_us();
    const unsigned associated = iwm_awdl_associated_channel();
#if defined(ITL_AWDL_NATIVE) && defined(AIRPORT_VTD)
    // -itlawdlunassoc: keep Wi-Fi usable with no network joined. While the
    // standalone listener is idle, tear it down and let one real firmware scan
    // run every 20 s so the Mac can discover/join networks; skip the scan while
    // AirDrop data is moving so transfers are not cut off. While a scan is being
    // held back, complete pending WCL scan requests right away so macOS does not
    // sit in "scanning" state for 20 s (that blocks AirDrop).
    if (awdlStandaloneEnabled && !associated) {
        const bool holding = awdlLastScanEndUS && now - awdlLastScanEndUS < 20000000ULL;
        // A scan that never completes (lost SCAN_COMPLETE or iwm_umac_scan()
        // failing before SCANNING is set) must not wedge the trigger flag: once
        // held the trigger drops it regardless of `holding`, otherwise `due`
        // stays blocked by a stale pending flag forever and Wi-Fi never scans.
        if (awdlScanTriggerPending && now - awdlScanTriggerAtUS > 8000000ULL)
            awdlScanTriggerPending = false;
        if (holding && !(com.sc_flags & (IWM_FLAG_SCANNING | IWM_FLAG_BGSCAN)) &&
            com.sc_ic.ic_wcl_scan_requested && com.sc_ic.ic_state == IEEE80211_S_SCAN &&
            com.sc_ic.ic_event_handler)
            (*com.sc_ic.ic_event_handler)(&com.sc_ic, IEEE80211_EVT_SCAN_DONE, NULL);
        const bool due = !awdlLastScanEndUS || now - awdlLastScanEndUS >= 20000000ULL;
        if (due && !awdlScanTriggerPending &&
            !(com.sc_flags & (IWM_FLAG_SCANNING | IWM_FLAG_BGSCAN)) &&
            (com.sc_ic.ic_state == IEEE80211_S_SCAN || com.sc_ic.ic_state == IEEE80211_S_INIT)) {
            const bool txActive = awdlBigTxUS && now - awdlBigTxUS < 3000000ULL;
            const bool rxActive = awdlBigRxUS && now - awdlBigRxUS < 3000000ULL;
            if (!txActive && !rxActive) {
                if (awdlBound && awdlStandaloneBound) {
                    if (!awdlBusy && !awdlBlocked && iwm_awdl_remove() == 0) {
                        awdlReadyAt = 0;
                        iwm_awdl_arm(1);
                    } else {
                        // teardown is busy/failed: keep the tick alive so the
                        // next pass can retry instead of silently stopping.
                        iwm_awdl_arm(250);
                    }
                    return;
                }
                awdlRealScanRequested = true;
                awdlScanTriggerPending = true;
                awdlScanTriggerAtUS = now;
                // Drivers override ic->ic_newstate with iwm_newstate(), which
                // schedules newstate_task -> iwm_scan() and starts the real
                // firmware scan. sc_newstate is net80211's bookkeeping only and
                // never starts a scan (SCAN->SCAN just sends a probe request).
                com.sc_ic.ic_newstate(&com.sc_ic, IEEE80211_S_SCAN, -1);
                // The ~3 s firmware scan runs asynchronously. Keep ticking so the
                // listener is rebuilt (and debug state keeps publishing) when the
                // scan completes; without this the tick dies here forever and the
                // standalone listener never comes back after its first scan.
                iwm_awdl_arm(250);
                return;
            }
        }
    }
#endif
    const unsigned channel = iwm_awdl_station_channel();
    const unsigned home = awdlRocEnabled ? associated : channel;
    uint8_t address[IEEE80211_ADDR_LEN] = {};
    const bool addressReady = home && itlAWDLIwmAddress(getController(), address) &&
        memcmp(address, etheranyaddr, sizeof(address)) && !IEEE80211_IS_MULTICAST(address) &&
        memcmp(address, com.sc_ic.ic_myaddr, sizeof(address));
    // A real association came up while the standalone listener was bound.
    // iwm_auth() added the station MAC and rebound phyctxt[0] to it, which
    // replaced our listener-only mac list, so drop the listener context only
    // (never send a binding remove that would unbind the station) and rebuild
    // the normal station+listener binding on a later tick.
    if (awdlBound && awdlStandaloneBound && associated) {
        if (awdlBlocked || awdlBusy)
            return;
        awdlBusy = true;
        const unsigned epoch = awdlEpoch;
        int result = awdlTxEnabled ? iwm_awdl_tx_teardown(&com) : 0;
        if (!result && epoch == awdlEpoch && !awdlBlocked)
            result = awdlMacResult = iwm_awdl_mac(IWM_FW_CTXT_ACTION_REMOVE);
        if (epoch != awdlEpoch)
            return;
        awdlBusy = false;
        if (result) {
            iwm_awdl_fault(result);
            return;
        }
        awdlStandaloneBound = false;
        awdlStandalonePhyDirty = false;
        awdlMacAdded = awdlBound = false;
        awdlReadyAt = 0;
        com.sc_awdl_channel = 0;
        com.sc_awdl_rx.peers = {};
        iwm_awdl_tx_reset();
        ++awdlRemoves;
        iwm_awdl_arm(1);
        return;
    }
    if (awdlBound && (!addressReady || channel != com.sc_awdl_channel ||
                      memcmp(address, com.sc_awdl_addr, sizeof(address)))) {
        if (iwm_awdl_remove())
            return;
        awdlReadyAt = 0;
    }
    // A scan moves the radio off the standalone channel. Re-assert phyctxt[0]
    // on the AWDL channel once the scan is over so the listener is back on it.
    if (awdlBound && awdlStandaloneBound && !awdlBlocked) {
        if (com.sc_flags & (IWM_FLAG_SCANNING | IWM_FLAG_BGSCAN)) {
            awdlStandalonePhyDirty = true;
        } else if (awdlStandalonePhyDirty) {
            struct ieee80211_channel *chan = &com.sc_ic.ic_channels[com.sc_awdl_channel];
            if (chan->ic_freq) {
                awdlStandalonePhyResult = iwm_phy_ctxt_update(&com,
                    &com.sc_phyctxt[0], chan, 1, 1, 0);
                if (awdlStandalonePhyResult) {
                    iwm_awdl_fault(awdlStandalonePhyResult);
                    return;
                }
            }
            awdlStandalonePhyDirty = false;
        }
    }
    // Plan mode keeps the listener bound to the station PHY while the AUX
    // station visits off-channel entries from macOS's sequence.
    if (awdlRocEnabled) {
        const bool rocReady = addressReady && itlAWDLBuildVerified();
        const bool planDrivenRoc = awdlRocPlanEnabled;
        if (!planDrivenRoc || awdlBound)
            iwm_awdl_roc_tick(channel && !planDrivenRoc ? 0 : home, rocReady ? address : nullptr, now);
        else if (awdlRocTxEnabled && awdlRoc.phase == ItlIwmAWDL::RocWindow::Running)
            awdlRocTx.gateMask |= ItlIwmAWDL::rocTxGateListenerUnbound;
        if (!planDrivenRoc && awdlRoc.phase != ItlIwmAWDL::RocWindow::Idle && !awdlRocBlocked) {
            if (now >= awdlPublishAt) {
                awdlPublishAt = now + 1000000;
                iwm_awdl_publish();
            }
            iwm_awdl_arm(awdlRocTxEnabled ? 3 : 75);
            return;
        }
    }
    // M5: a transfer can freeze with the peer's feedback gone. Nothing on our
    // side is dropped (every RX counter stays at zero) and the station link is
    // healthy, but completions stop while frames are still being submitted.
    // Tearing the context down makes the next tick rebuild it, which is exactly
    // what toggling AirDrop by hand does.
    if (awdlStallRecoverEnabled && awdlBound && awdlTxEnabled && !awdlBusy && !awdlBlocked && !dmaDetaching &&
        awdlTx.lastData && now - awdlTx.lastData < 10000000 &&
        awdlLastCompleteUS && now - awdlLastCompleteUS > 3000000 &&
        awdlRecovers < 20) {
        ++awdlRecovers;
        awdlStage = "stall-recover";
        iwm_awdl_remove();
        iwm_awdl_arm(1);
        return;
    }
    if (!channel) {
        awdlReadyAt = 0;
        awdlStage = "waiting-for-eligible-link";
    } else if (!addressReady) {
        awdlReadyAt = 0;
        awdlStage = "waiting-for-awdl-address";
    } else if (!itlAWDLBuildVerified()) {
        awdlStage = "unverified-build";
    } else if (!awdlBound) {
        if (!awdlReadyAt || awdlCandidateChannel != channel ||
            memcmp(address, awdlCandidateAddr, sizeof(address))) {
            awdlReadyAt = now + ItlIwmAWDL::settleUS;
            awdlCandidateChannel = channel;
            IEEE80211_ADDR_COPY(awdlCandidateAddr, address);
        }
        awdlStage = "settling";
        const bool standalone = associated == 0;
        // A lost scan-complete notification leaves IWM_FLAG_SCANNING set and the
        // station parked in S_SCAN forever when it is unassociated (normal scans
        // finish in ~3 s). That kept the standalone listener in "settling" until
        // the next reboot. Drop the stale flag after 8 s so the listener binds;
        // the scan state machine recovers on its own timeout if it ever wakes.
        if (standalone && (com.sc_flags & (IWM_FLAG_SCANNING | IWM_FLAG_BGSCAN))) {
            if (!awdlScanBlockedSince)
                awdlScanBlockedSince = now;
            else if (now - awdlScanBlockedSince > 8000000ULL) {
                com.sc_flags &= ~(IWM_FLAG_SCANNING | IWM_FLAG_BGSCAN);
                if (com.sc_ic.ic_state == IEEE80211_S_SCAN)
                    com.sc_ic.ic_state = IEEE80211_S_INIT;
                awdlScanBlockedSince = 0;
                ++awdlStaleScanClears;
            }
        } else {
            awdlScanBlockedSince = 0;
        }
        const bool canBind = now >= awdlReadyAt &&
            !(com.sc_flags & (IWM_FLAG_SCANNING | IWM_FLAG_BGSCAN));
        struct ieee80211_channel *standaloneChan = nullptr;
        if (canBind && standalone) {
            standaloneChan = &com.sc_ic.ic_channels[channel];
            if (!standaloneChan->ic_freq) {
                awdlReadyAt = 0;
                awdlStage = "waiting-for-eligible-link";
                standaloneChan = nullptr;
            }
        }
        if (canBind && (!standalone || standaloneChan)) {
            if (standalone) {
                // No station MAC exists: put the idle station PHY on the AWDL
                // channel and bind only the listener MAC to it.
                if (com.sc_phyctxt[0].channel != standaloneChan) {
                    awdlStandalonePhyResult = iwm_phy_ctxt_update(&com,
                        &com.sc_phyctxt[0], standaloneChan, 1, 1, 0);
                    if (awdlStandalonePhyResult) {
                        iwm_awdl_fault(awdlStandalonePhyResult);
                        return;
                    }
                } else {
                    awdlStandalonePhyResult = 0;
                }
                if (com.sc_ic.ic_bss)
                    com.sc_ic.ic_bss->ni_chan = standaloneChan;
                awdlStationMac = IWM_FW_CTXT_INVALID;
                awdlPhy = IWM_FW_CMD_ID_AND_COLOR(com.sc_phyctxt[0].id, com.sc_phyctxt[0].color);
                awdlStandaloneBound = true;
            } else {
                const auto *bss = reinterpret_cast<const iwm_node *>(com.sc_ic.ic_bss);
                awdlStationMac = IWM_FW_CMD_ID_AND_COLOR(bss->in_id, bss->in_color);
                if (awdlStationMac == listenerMac) {
                    iwm_awdl_fault(EINVAL);
                    return;
                }
                awdlPhy = IWM_FW_CMD_ID_AND_COLOR(bss->in_phyctxt->id, bss->in_phyctxt->color);
                awdlStandaloneBound = false;
            }
            IEEE80211_ADDR_COPY(com.sc_awdl_addr, address);
            com.sc_awdl_channel = channel;
            awdlBusy = true;
            const unsigned epoch = awdlEpoch;
            auto live = [&] { return epoch == awdlEpoch && !awdlBlocked && !dmaDetaching; };
            int result = awdlMacResult = iwm_awdl_mac(IWM_FW_CTXT_ACTION_ADD);
            if (!live())
                return;
            if (!result) {
                awdlMacAdded = true;
                result = awdlBindResult = iwm_awdl_binding(true);
            }
            if (!live())
                return;
            if (!result && awdlTxEnabled)
                result = awdlTxResult = iwm_awdl_tx_setup(&com, listenerMac);
            if (!live())
                return;
            awdlBusy = false;
            if (result) {
                iwm_awdl_fault(result);
                return;
            }
            awdlBound = true;
            ++awdlAdds;
            awdlStage = standalone
                ? (awdlTxEnabled ? "standalone-tx-rx" : "standalone-rx")
                : (awdlTxEnabled ? "shared-phy-tx-rx" : "shared-phy-rx");
        }
    }
    if (awdlTxEnabled && iwm_awdl_active(&com)) {
        const int baResult = awdlBaEnabled ? iwm_awdl_ba_request(&com) : 0;
        (void)baResult;
        if (awdlBaEnabled && awdlBaAccepted && !awdlBaStaApplied)
            iwm_awdl_ba_apply(&com);
        const int result = iwm_awdl_tx_tick(&com, com.sc_awdl_channel, com.sc_awdl_addr);
        if (result) {
            iwm_awdl_fault(result);
            return;
        }
    }
    if (awdlRocPlanEnabled && awdlBound && !awdlRocBlocked) {
        awdlStage = awdlRocTxEnabled && ItlIwmAWDL::rocTxWindowExpired(now, awdlRocTx.stopAt)
            ? "roc-plan-probe-complete-shared-listener" :
            awdlRocTxEnabled ? "roc-plan-tx-rx-shared-listener" :
            "roc-plan-rx-only-shared-listener";
    }
    if (now >= awdlPublishAt) {
        awdlPublishAt = now + 1000000;
        iwm_awdl_publish();
    }
    unsigned delay = awdlRocTxEnabled && awdlRoc.phase != ItlIwmAWDL::RocWindow::Idle ? 3 :
        awdlBound && awdlTxEnabled ? 20 : 250;
    // A 20 ms tick with four frames per tick caps the listener near 300 KB/s.
    // While AirDrop is actually moving data, tick at 2 ms so the queue drains at
    // the rate the peer's windows allow; fall back to 20 ms when it goes quiet.
    if (awdlBound && awdlTxEnabled) {
        const uint64_t lastData = awdlTx.lastData;
        // Holding the fast cadence for 10 s keeps an AirDrop pause from dropping
        // the tick back to the 20 ms / 4 frame crawl, which a pause-then-resume
        // pattern would otherwise pay for on every cycle.
        // 2 ms and 32 frames per tick (D8) is the first point past 8 where the
        // firmware can batch real A-MPDUs; a 1 ms / 48 frame burst starves the
        // peer's feedback and the transfer stalls around 30 MB with both
        // directions idle, so keep the cadence at 2 ms.
        if (lastData && iwm_awdl_now_us() - lastData < 10000000)
            delay = 2;
    }
    const bool waitingForVisit = awdlRocTxEnabled ? awdlRocTx.planInitialized && awdlRocNext != UINT64_MAX :
        awdlRocEnabled && awdlRocVisits < ItlIwmAWDL::rocMaxVisits && awdlRocNext != 0;
    if ((awdlRocPlanEnabled || !channel) && waitingForVisit && !awdlRocBlocked &&
        !awdlRocTx.scans && !(com.sc_flags & (IWM_FLAG_SCANNING | IWM_FLAG_BGSCAN | IWM_FLAG_TE_ACTIVE))) {
        const uint64_t after = iwm_awdl_now_us();
        const uint64_t wait = awdlRocNext > after ? (awdlRocNext - after) / 1000 : 1;
        if (wait < delay)
            delay = wait ? unsigned(wait) : 1;
    }
    iwm_awdl_arm(delay);
}
#endif

void ItlIwm::
free()
{
    XYLog("%s\n", __FUNCTION__);
    super::free();
}

void ItlIwm::
releaseAll()
{
    XYLog("%s\n", __FUNCTION__);
    pci_intr_handle *intrHandler = com.ih;
#if defined(ITL_AWDL_NATIVE) && defined(AIRPORT_VTD)
    if (awdlTimer)
        timeout_free(&awdlTimer);
#endif
    if (com.sc_calib_to) {
        timeout_del(&com.sc_calib_to);
        timeout_free(&com.sc_calib_to);
    }
    if (com.sc_led_blink_to) {
        timeout_del(&com.sc_led_blink_to);
        timeout_free(&com.sc_led_blink_to);
    }
    if (intrHandler) {
        if (intrHandler->intr && intrHandler->workloop) {
//            intrHandler->intr->disable();
            intrHandler->workloop->removeEventSource(intrHandler->intr);
            intrHandler->intr->release();
        }
        intrHandler->intr = NULL;
        intrHandler->workloop = NULL;
        intrHandler->arg = NULL;
        intrHandler->dev = NULL;
        intrHandler->func = NULL;
        intrHandler->release();
        com.ih = NULL;
    }
    pci.pa_tag = NULL;
    pci.workloop = NULL;
}

IOReturn ItlIwm::
enable(IONetworkInterface *netif)
{
    XYLog("%s\n", __PRETTY_FUNCTION__);
    struct _ifnet *ifp = &com.sc_ic.ic_ac.ac_if;
    if (ifp->if_flags & IFF_UP) {
        XYLog("%s already in activating state\n", __FUNCTION__);
        return kIOReturnSuccess;
    }
    ifp->if_flags |= IFF_UP;
    iwm_activate(&com, DVACT_RESUME);
    iwm_activate(&com, DVACT_WAKEUP);
    return kIOReturnSuccess;
}

IOReturn ItlIwm::
disable(IONetworkInterface *netif)
{
    struct _ifnet *ifp = &com.sc_ic.ic_ac.ac_if;
    if (!(ifp->if_flags & IFF_UP)) {
        XYLog("%s already in diactivating state\n", __FUNCTION__);
        return kIOReturnSuccess;
    }
    ifp->if_flags &= ~IFF_UP;
    iwm_activate(&com, DVACT_QUIESCE);
    return kIOReturnSuccess;
}

struct ieee80211com *ItlIwm::
get80211Controller()
{
    return &com.sc_ic;
}

ItlDriverInfo *ItlIwm::
getDriverInfo()
{
    return this;
}

ItlDriverController *ItlIwm::
getDriverController()
{
    return this;
}

void ItlIwm::
clearScanningFlags()
{
    com.sc_flags &= ~(IWM_FLAG_SCANNING | IWM_FLAG_BGSCAN);
}

IOReturn ItlIwm::
setMulticastList(IOEthernetAddress *addr, int count)
{
    struct ieee80211com *ic = &com.sc_ic;
    struct iwm_mcast_filter_cmd *cmd;
    int len;
    uint8_t addr_count;
    int err;
    
#ifdef ITL_MONTEREY_PASSIVE
    if (observer7265.standaloneActive)
        return kIOReturnSuccess;
#endif
    if (ic->ic_state != IEEE80211_S_RUN || ic->ic_bss == NULL)
        return kIOReturnError;
    addr_count = count;
    if (count > IWM_MAX_MCAST_FILTERING_ADDRESSES)
        addr_count = 0;
    if (addr == NULL)
        addr_count = 0;
    len = roundup(sizeof(struct iwm_mcast_filter_cmd) + addr_count * ETHER_ADDR_LEN, 4);
    XYLog("%s multicast count=%d bssid=%s\n", __FUNCTION__, count, ether_sprintf(ic->ic_bss->ni_bssid));
    cmd = (struct iwm_mcast_filter_cmd *)malloc(len, 0, 0);
    if (!cmd)
        return kIOReturnError;
    cmd->pass_all = addr_count == 0;
    cmd->count = addr_count;
    cmd->port_id = 0;
    IEEE80211_ADDR_COPY(cmd->bssid, ic->ic_bss->ni_bssid);
    if (addr_count > 0)
        memcpy(cmd->addr_list,
               addr->bytes, ETHER_ADDR_LEN * cmd->count);
    err = iwm_send_cmd_pdu(&com, IWM_MCAST_FILTER_CMD, IWM_CMD_ASYNC, len,
                     cmd);
    ::free(cmd);
    return err ? kIOReturnError : kIOReturnSuccess;
}

const char *ItlIwm::
getFirmwareVersion()
{
    return com.sc_fwver;
}

const char *ItlIwm::
getFirmwareName()
{
    return com.sc_fwname;
}

UInt32 ItlIwm::
supportedFeatures()
{
    return kIONetworkFeatureMultiPages;
}

const char *ItlIwm::
getFirmwareCountryCode()
{
    return com.sc_fw_mcc;
}

uint32_t ItlIwm::
getTxQueueSize()
{
    return IWM_TX_RING_COUNT;
}

int16_t ItlIwm::
getBSSNoise()
{
    return com.sc_noise;
}

bool ItlIwm::
is5GBandSupport()
{
    return com.sc_nvm.sku_cap_band_52GHz_enable;
}

int ItlIwm::
getTxNSS()
{
    return iwm_mimo_enabled(&com) &&
    (com.sc_ic.ic_bss != NULL && com.sc_ic.ic_bss->ni_rx_nss > 1) ?
    2 : 1;
}

#ifdef ITL_MONTEREY_PASSIVE
extern bool itlMontereyCopyAwdlAddress(IOEthernetController *owner, uint8_t out[6]);
extern void itlMontereyWakeAwdlTx(IOEthernetController *owner);

int itlMontereyTransmitAwdlFrame(ItlHalService *hal, mbuf_t packet)
{
    ItlIwm *iwm = OSDynamicCast(ItlIwm, hal);
    if (!iwm || !packet) {
        if (packet) mbuf_freem(packet);
        return EINVAL;
    }
    return iwm->montereyAwdlTxSubmit(packet);
}

bool itlMontereyTryAwdlPair(ItlHalService *hal, mbuf_t first, mbuf_t second)
{
    auto *iwm = OSDynamicCast(ItlIwm, hal);
    return iwm && iwm->montereyAwdlTryPair(first, second);
}

unsigned itlMontereyAwdlTxFreeDataSlots(ItlHalService *hal, bool *allowPair)
{
    ItlIwm *iwm = OSDynamicCast(ItlIwm, hal);
    return iwm ? iwm->montereyAwdlTxFreeDataSlots(allowPair) : 0U;
}

void itlMontereyAwdlSetBackpressured(ItlHalService *hal, bool backpressured)
{
    ItlIwm *iwm = OSDynamicCast(ItlIwm, hal);
    if (iwm)
        iwm->montereyAwdlSetBackpressured(backpressured);
}

uint8_t itlMontereyAwdlChannel(ItlHalService *hal)
{
    ItlIwm *iwm = OSDynamicCast(ItlIwm, hal);
    return iwm ? iwm->montereyAwdlChannel() : 0;
}

uint8_t ItlIwm::montereyAwdlChannel()
{
    if (observer7265.standaloneActive && observer7265.standaloneBoundChan)
        return observer7265.standaloneBoundChan;
    struct ieee80211com *ic = &com.sc_ic;
    if (ic->ic_state == IEEE80211_S_RUN && ic->ic_bss &&
        ic->ic_bss->ni_chan && ic->ic_bss->ni_chan != IEEE80211_CHAN_ANYC)
        return (uint8_t)ieee80211_chan2ieee(ic, ic->ic_bss->ni_chan);
    return 0;
}

static_assert(ItlMonterey::BaPeers::kFirst > IWM_MONITOR_STA_ID &&
              ItlMonterey::BaPeers::kFirst > IWM_STATION_ID &&
              ItlMonterey::BaPeers::kFirst > IWM_AUX_STA_ID &&
              ItlMonterey::BaPeers::kFirst + ItlMonterey::BaPeers::kSlots <= IWM_STATION_COUNT,
              "AWDL peer station range overlaps reserved firmware IDs");

void ItlIwm::iwm_monterey_publish_ba(struct iwm_softc *sc)
{
    auto &obs = observer7265;
    const int gen = sc->sc_generation;
    if (auto *ctl = getController()) {
        ctl->setProperty("ITL7265BaPeerCount", obs.peers.count(gen), 32);
        ctl->setProperty("ITL7265RxBaActiveTids", (uint32_t)obs.peers.tids(gen), 32);
        const auto &a = obs.peers.slots[0];
        const auto &b = obs.peers.slots[1];
        ctl->setProperty("ITL7265RxBaTidsSta3", (uint32_t)(a.live(gen) ? a.tids() : 0), 32);
        ctl->setProperty("ITL7265RxBaTidsSta4", (uint32_t)(b.live(gen) ? b.tids() : 0), 32);
        ctl->setProperty("ITL7265TxBaStaId", (uint32_t)obs.txBaStaId, 32);
        ctl->setProperty("ITL7265BaQuarantined", (uint32_t)obs.baQuarantined, 32);
        ctl->setProperty("ITL7265BaCmdBlocked", (uint32_t)(obs.baCommandFailedGen == gen), 32);
        ctl->setProperty("ITL7265RxBaEnabled", (uint32_t)obs.rxBaEnabled, 32);
        ctl->setProperty("ITL7265TxBaEnabled", (uint32_t)obs.txBaEnabled, 32);
    }
}

// Return a transport failure separately from a firmware rejection. After
// a timeout neither RX nor TX can assume that the station command failed.
int ItlIwm::iwm_monterey_ba_sta_cmd(struct iwm_softc *sc, struct iwm_add_sta_cmd &cmd,
                                    int gen, uint32_t &status)
{
    auto &obs = observer7265;
    if (sc->sc_generation != gen || obs.standaloneGen != gen || obs.baQuarantined ||
        obs.baCommandFailedGen == gen || (sc->sc_flags & IWM_FLAG_SHUTDOWN)) {
        status = 0x80000000U | ENXIO;
        return ENXIO;
    }
    const bool haveStaType = isset(sc->sc_ucode_api, IWM_UCODE_TLV_API_STA_TYPE);
    const size_t len = haveStaType ? sizeof(cmd) : sizeof(struct iwm_add_sta_cmd_v7);
    status = IWM_ADD_STA_SUCCESS;
    int err = iwm_send_cmd_pdu_status(sc, IWM_ADD_STA, len, &cmd, &status);
    if (sc->sc_generation != gen || (sc->sc_flags & IWM_FLAG_SHUTDOWN)) {
        err = ENXIO;
    } else if (err) {
        obs.baCommandFailedGen = gen;
        iwm_monterey_publish_ba(sc);
    }
    if (err)
        status = 0x80000000U | (uint32_t)err;
    return err ? err : ((status & IWM_ADD_STA_STATUS_MASK) == IWM_ADD_STA_SUCCESS ? 0 : EIO);
}

int ItlIwm::iwm_monterey_remove_rx_tid(struct iwm_softc *sc, ItlMonterey::BaPeer &entry,
                                       uint8_t tid, int gen)
{
    if (!entry.live(gen) || !entry.active(tid))
        return 0;
    struct iwm_add_sta_cmd cmd = {};
    cmd.sta_id = entry.staId;
    cmd.mac_id_n_color = htole32(IWM_FW_CMD_ID_AND_COLOR(0, 0));
    cmd.add_modify = IWM_STA_MODE_MODIFY;
    cmd.remove_immediate_ba_tid = tid;
    cmd.modify_mask = IWM_STA_MODIFY_REMOVE_BA_TID;
    uint32_t status = 0;
    const int err = iwm_monterey_ba_sta_cmd(sc, cmd, gen, status);
    if (!err)
        entry.stop(tid);
    else if (auto *ctl = getController()) {
        ctl->setProperty("ITL7265RxBaStatus", status, 32);
        ctl->setProperty("ITL7265RxBaState", "remove-ba-failed");
    }
    return err;
}

void ItlIwm::iwm_monterey_standalone_leave(struct iwm_softc *sc)
{
    if (!observer7265.standaloneActive && !observer7265.standaloneStaOk)
        return;
    const int genBefore = sc->sc_generation;
    constexpr uint32_t listenMac = IWM_FW_CMD_ID_AND_COLOR(0, 0);
    // Stop q10 before removing its owner (firmware 0x219F/0x21A0).
    iwm_monterey_tx_ba_teardown(sc, false, true);
    observer7265.txBaWantRequest = false;
    observer7265.txBaAnswerReady = false;
    observer7265.txBaPendingDel = ItlMonterey::Observer::kBaKeep;
    observer7265.txBaAttempts = 0;
    observer7265.txBurst.reset();
    const bool wasActive = observer7265.standaloneActive;
    const bool wasSta = observer7265.standaloneStaOk;
    observer7265.txReady = false;
    observer7265.txGen = -1;
    observer7265.standaloneActive = false;
    observer7265.standaloneStaOk = false;
    observer7265.standaloneBoundChan = 0;
    auto clearPending = [](OSObject *, void *arg0, void *, void *, void *) -> IOReturn {
        static_cast<ItlIwm *>(arg0)->observer7265.rxBaPending.clear();
        return kIOReturnSuccess;
    };
    if (getMainWorkLoop()->inGate())
        clearPending(nullptr, this, nullptr, nullptr, nullptr);
    else
        getMainCommandGate()->runAction(clearPending, this);
    if (observer7265.standaloneGen == genBefore && !(sc->sc_flags & IWM_FLAG_SHUTDOWN)) {
        for (auto &entry : observer7265.peers.slots) {
            if (!entry.live(genBefore))
                continue;
            bool clean = !observer7265.txBaQueueEnabled;
            for (uint8_t tid = 0; clean && tid < 8; ++tid)
                clean = !iwm_monterey_remove_rx_tid(sc, entry, tid, genBefore);
            bool removed = false;
            if (clean && sc->sc_generation == genBefore &&
                observer7265.baCommandFailedGen != genBefore && !observer7265.baQuarantined &&
                !(sc->sc_flags & IWM_FLAG_SHUTDOWN)) {
                struct iwm_rm_sta_cmd rmPeer = {};
                rmPeer.sta_id = entry.staId;
                const int err = iwm_send_cmd_pdu(sc, IWM_REMOVE_STA, 0, sizeof(rmPeer), &rmPeer);
                removed = !err && sc->sc_generation == genBefore;
                if (err && sc->sc_generation == genBefore)
                    observer7265.baCommandFailedGen = genBefore;
            }
            entry.retire(removed);
        }
        iwm_monterey_publish_ba(sc);
        const uint8_t staId = observer7265.standaloneStaId;
        const bool wasBssSta = (staId == IWM_STATION_ID);
        if (wasActive && sc->sc_generation == genBefore) {
            iwm_update_quotas(sc, NULL, 0);
        }
        if (wasBssSta && wasActive && sc->sc_generation == genBefore) {
            // Disassociate BSS_STA before REMOVE_STA (matches OpenBSD iwm_deauth order).
            static constexpr uint8_t kAwdlBssid[6] = {0x00, 0x25, 0x00, 0xff, 0x94, 0x73};
            struct iwm_mac_ctx_cmd dis = {};
            dis.id_and_color = htole32(listenMac);
            dis.action = htole32(IWM_FW_CTXT_ACTION_MODIFY);
            dis.mac_type = htole32(IWM_FW_MAC_TYPE_BSS_STA);
            dis.tsf_id = htole32(IWM_TSF_ID_A);
            IEEE80211_ADDR_COPY(dis.node_addr, observer7265.awdlAddr);
            IEEE80211_ADDR_COPY(dis.bssid_addr, kAwdlBssid);
            dis.filter_flags = htole32(IWM_MAC_FILTER_IN_BEACON | IWM_MAC_FILTER_ACCEPT_GRP);
            dis.sta.is_assoc = htole32(0);
            iwm_send_cmd_pdu(sc, IWM_MAC_CONTEXT_CMD, 0, sizeof(dis), &dis);
        }
        if (wasSta) {
            const int qid = observer7265.txQid;
            iwm_flush_tx_path(sc, 1U << qid);
            if (!wasBssSta && sc->sc_generation == genBefore) {
                struct iwm_scd_txq_cfg_cmd queue = {};
                queue.scd_queue = qid;
                queue.enable = IWM_SCD_CFG_DISABLE_QUEUE;
                queue.sta_id = staId;
                queue.tid = IWM_MAX_TID_COUNT;
                iwm_send_cmd_pdu(sc, IWM_SCD_QUEUE_CFG, 0, sizeof(queue), &queue);
            }
            if (sc->sc_generation == genBefore) {
                struct iwm_rm_sta_cmd rm = {};
                rm.sta_id = staId;
                iwm_send_cmd_pdu(sc, IWM_REMOVE_STA, 0, sizeof(rm), &rm);
            }
            if (!wasBssSta) {
                iwm_reset_tx_ring(sc, &sc->txq[qid]);
            } else {
                // Firmware SCD queue 5 stays enabled across BSS_STA teardown; keep ring cur/tail in sync
                // under the main workloop gate so tx_complete cannot race with drain.
                auto drainRing = [](OSObject *, void *arg0, void *arg1, void *, void *) -> IOReturn {
                    auto *self = static_cast<ItlIwm *>(arg0);
                    const int q = (int)(intptr_t)arg1;
                    auto &ring = self->com.txq[q];
                    while (ring.tail != ring.cur) {
                        auto &entry = ring.data[ring.tail];
                        ring.tail = (ring.tail + 1) % IWM_TX_RING_COUNT;
                        if (entry.m) {
                            if (ring.queued > 0)
                                --ring.queued;
                            self->iwm_txd_done(&self->com, &entry);
                        }
                    }
                    ring.queued = 0;
                    return kIOReturnSuccess;
                };
                if (getMainWorkLoop()->inGate())
                    drainRing(nullptr, this, (void *)(intptr_t)qid, nullptr, nullptr);
                else
                    getMainCommandGate()->runAction(drainRing, this, (void *)(intptr_t)qid);
            }
        }
        if (wasActive && sc->sc_generation == genBefore) {
            uint32_t status = 0;
            iwm_send_binding(sc, observer7265.standalonePhy,
                observer7265.boundIs2GHz, IWM_FW_CTXT_ACTION_REMOVE,
                listenMac, IWM_FW_CTXT_INVALID, &status);
        }
        if (wasActive && sc->sc_generation == genBefore) {
            struct iwm_mac_ctx_cmd rm = {};
            rm.id_and_color = htole32(listenMac);
            rm.action = htole32(IWM_FW_CTXT_ACTION_REMOVE);
            iwm_send_cmd_pdu(sc, IWM_MAC_CONTEXT_CMD, 0, sizeof(rm), &rm);
        }
    }
    observer7265.standaloneAttempted = 0;
    observer7265.standaloneTicks = 0;
    if (auto *ctl = getController()) {
        if (!observer7265.standaloneLatched)
            ctl->setProperty("ITL7265StandaloneState", "idle");
    }
}

void ItlIwm::iwm_monterey_standalone_task(void *arg)
{
    ItlIwm *that = static_cast<ItlIwm *>(arg);
    if (!that)
        return;
    struct iwm_softc *sc = &that->com;
    auto *ctl = that->getController();
    struct ieee80211com *ic = &sc->sc_ic;
    struct _ifnet *ifp = IC2IFP(ic);
    int s = splnet();

    if (!that->observer7265.standaloneEnabled || that->observer7265.standaloneLatched) {
        if (ctl && that->observer7265.standaloneLatched) {
            ctl->setProperty("ITL7265StandaloneState", "fault-latched");
            ctl->setProperty("ITL7265TxState", "fault-latched");
        }
        splx(s);
        return;
    }
    if ((sc->sc_flags & (IWM_FLAG_SHUTDOWN | IWM_FLAG_MAC_ACTIVE |
                         IWM_FLAG_BINDING_ACTIVE | IWM_FLAG_STA_ACTIVE)) ||
        (ifp->if_flags & (IFF_UP | IFF_RUNNING)) != (IFF_UP | IFF_RUNNING) ||
        ic->ic_state == IEEE80211_S_RUN || ic->ic_state == IEEE80211_S_AUTH ||
        ic->ic_state == IEEE80211_S_ASSOC) {
        that->observer7265.standaloneAttempted = 0;
        if (ctl) {
            char msg[48];
            snprintf(msg, sizeof(msg), "skip-st%d-f%x-if%x", (int)ic->ic_state,
                     (unsigned)sc->sc_flags, (unsigned)ifp->if_flags);
            ctl->setProperty("ITL7265StandaloneState", msg);
        }
        splx(s);
        return;
    }
    if (sc->sc_flags & (IWM_FLAG_SCANNING | IWM_FLAG_BGSCAN)) {
        that->iwm_scan_abort(sc);
        sc->sc_flags &= ~(IWM_FLAG_SCANNING | IWM_FLAG_BGSCAN);
        ic->ic_flags &= ~(IEEE80211_F_BGSCAN | IEEE80211_F_ASCAN);
    }

    uint8_t ch = that->observer7265.standaloneChan ? that->observer7265.standaloneChan : 149;
    struct ieee80211_channel *chan = (ch < IEEE80211_CHAN_MAX && isset(ic->ic_chan_active, ch))
        ? &ic->ic_channels[ch] : nullptr;
    if (!chan || chan->ic_freq == 0) {
        ch = 6;
        chan = isset(ic->ic_chan_active, 6) ? &ic->ic_channels[6] : nullptr;
    }
    if (!chan || chan->ic_freq == 0) {
        that->observer7265.standaloneAttempted = 0;
        if (ctl)
            ctl->setProperty("ITL7265StandaloneState", "no-channel");
        splx(s);
        return;
    }

    if (that->observer7265.standaloneActive || that->observer7265.standaloneStaOk)
        that->iwm_monterey_standalone_leave(sc);

    const int genBefore = sc->sc_generation;
    const bool is2GHz = IEEE80211_IS_CHAN_2GHZ(chan);
    // Match OpenBSD iwm IEEE80211_M_MONITOR byte-for-byte:
    // MAC id=0/color=0, broadcast BSSID, zeroed rates/EDCA/qos_flags, full monitor filter,
    // and strict order: PHY -> MAC(ADD) -> BINDING(ADD) -> enable_txq + ADD_STA(MONITOR_STA_ID) -> TIME_QUOTA.
    constexpr uint32_t listenMac = IWM_FW_CMD_ID_AND_COLOR(0, 0);
    struct iwm_phy_ctxt *phyctxt = &sc->sc_phyctxt[0];
    const uint32_t phy = IWM_FW_CMD_ID_AND_COLOR(phyctxt->id, phyctxt->color);

    uint8_t awdlAddr[6];
    if (!ctl || !itlMontereyCopyAwdlAddress(ctl, awdlAddr)) {
        IEEE80211_ADDR_COPY(awdlAddr, ic->ic_myaddr);
        awdlAddr[0] |= 0x02;
    }
    IEEE80211_ADDR_COPY(that->observer7265.awdlAddr, awdlAddr);
    that->observer7265.standaloneGen = genBefore;
    that->observer7265.standalonePhy = phy;
    that->observer7265.boundIs2GHz = is2GHz;
    that->observer7265.standaloneActive = false;
    that->observer7265.standaloneStaOk = false;
    that->observer7265.txReady = false;
    that->observer7265.txGen = -1;

    const int sfErr = 0;
    const int pwrErr = 0;

    const int phyErr = (sc->sc_generation == genBefore)
        ? that->iwm_phy_ctxt_update(sc, phyctxt, chan, 1, 1, 0)
        : -1;

    const uint32_t macMode = that->observer7265.standaloneMacMode;
    const bool isBssSta = (macMode == 4 || macMode == 5);
    const bool isGo = (macMode == 6);
    static constexpr uint8_t kAwdlBssid[6] = {0x00, 0x25, 0x00, 0xff, 0x94, 0x73};
    struct iwm_mac_ctx_cmd cmd = {};
    cmd.id_and_color = htole32(listenMac);
    cmd.action = htole32(IWM_FW_CTXT_ACTION_ADD);
    if (macMode == 2 || macMode == 3)
        cmd.mac_type = htole32(IWM_FW_MAC_TYPE_IBSS);
    else if (isBssSta)
        cmd.mac_type = htole32(IWM_FW_MAC_TYPE_BSS_STA);
    else if (isGo)
        cmd.mac_type = htole32(IWM_FW_MAC_TYPE_GO);
    else
        cmd.mac_type = htole32(IWM_FW_MAC_TYPE_LISTENER);
    cmd.tsf_id = htole32(IWM_TSF_ID_A);
    // Peer unicast is addressed to awdl0, which can differ from the STA MAC.
    // Keep the standalone firmware context on the advertised AWDL address.
    IEEE80211_ADDR_COPY(cmd.node_addr, awdlAddr);
    IEEE80211_ADDR_COPY(cmd.bssid_addr, macMode == 0 ? etherbroadcastaddr : kAwdlBssid);
    uint32_t filterFlags = isBssSta
        ? (IWM_MAC_FILTER_IN_BEACON | IWM_MAC_FILTER_ACCEPT_GRP |
           (macMode == 5 ? IWM_MAC_FILTER_IN_PROBE_REQUEST : 0))
        : (IWM_MAC_FILTER_IN_CONTROL_AND_MGMT |
           IWM_MAC_FILTER_ACCEPT_GRP |
           IWM_MAC_FILTER_IN_BEACON |
           IWM_MAC_FILTER_IN_PROBE_REQUEST |
           IWM_MAC_FILTER_IN_CRC32);
    if (macMode == 0 || macMode == 3)
        filterFlags |= IWM_MAC_FILTER_IN_PROMISC;
    cmd.filter_flags = htole32(filterFlags);
    if (macMode == 2 || macMode == 3) {
        cmd.ibss.bi = htole32(100);
        cmd.ibss.bi_reciprocal = htole32(iwm_reciprocal(100));
    } else if (isGo) {
        const uint32_t bi = 100;
        uint32_t bcnTime = 0;
        if (that->iwm_nic_lock(sc)) {
            bcnTime = that->iwm_read_prph(sc, IWM_DEVICE_SYSTEM_TIME_REG);
            that->iwm_nic_unlock(sc);
        }
        cmd.go.ap.beacon_time = htole32(bcnTime);
        cmd.go.ap.beacon_tsf = 0;
        cmd.go.ap.bi = htole32(bi);
        cmd.go.ap.bi_reciprocal = htole32(iwm_reciprocal(bi));
        cmd.go.ap.dtim_interval = htole32(bi * 2);
        cmd.go.ap.dtim_reciprocal = htole32(iwm_reciprocal(bi * 2));
        cmd.go.ap.mcast_qid = 0;
        cmd.go.ap.beacon_template = htole32(listenMac & IWM_FW_CTXT_ID_MSK);
        cmd.go.ctwin = 0;
        cmd.go.opp_ps_enabled = 0;
    }
    if (!that->observer7265.txDisabled) {
        // Populate TX FIFOs and basic rates on ADD (before BINDING/ADD_STA) so firmware
        // allocates TX FIFO BE for the LISTENER MAC (matches AC 3168 iwm-3168-29).
        cmd.cck_rates = htole32(is2GHz ? 0x0f : 0);
        cmd.ofdm_rates = htole32(0x15);
        cmd.short_slot = htole32(IWM_MAC_FLG_SHORT_SLOT);
        constexpr struct { uint8_t ac, fifo, aifsn; uint16_t min, max; } edca[] = {
            {IWM_AC_BE, IWM_TX_FIFO_BE, 2, 7, 15}, {IWM_AC_BK, IWM_TX_FIFO_BK, 7, 15, 1023},
            {IWM_AC_VI, IWM_TX_FIFO_VI, 2, 7, 15}, {IWM_AC_VO, IWM_TX_FIFO_VO, 2, 3, 7},
        };
        const uint16_t beTxop = __atomic_load_n(&that->observer7265.edcaTxopUS, __ATOMIC_RELAXED);
        for (const auto &entry : edca) {
            auto &ac = cmd.ac[entry.ac];
            ac.cw_min = htole16(entry.min);
            ac.cw_max = htole16(entry.max);
            ac.aifsn = entry.aifsn;
            ac.fifos_mask = 1U << entry.fifo;
            if (entry.ac == IWM_AC_BE)
                ac.edca_txop = htole16(beTxop);
        }
        cmd.qos_flags = htole32(IWM_MAC_QOS_FLG_UPDATE_EDCA);
    }

    const int macErr = (phyErr == 0 && sc->sc_generation == genBefore)
        ? that->iwm_send_cmd_pdu(sc, IWM_MAC_CONTEXT_CMD, 0, sizeof(cmd), &cmd)
        : -1;

    int bindErr = -1;
    uint32_t bindStatus = 0;
    if (macErr == 0 && sc->sc_generation == genBefore) {
        bindErr = that->iwm_send_binding(sc, phy, is2GHz,
            IWM_FW_CTXT_ACTION_ADD, listenMac, IWM_FW_CTXT_INVALID, &bindStatus);
        if ((bindErr != 0 || bindStatus != 0) && sc->sc_generation == genBefore) {
            struct iwm_mac_ctx_cmd rm = {};
            rm.id_and_color = htole32(listenMac);
            rm.action = htole32(IWM_FW_CTXT_ACTION_REMOVE);
            that->iwm_send_cmd_pdu(sc, IWM_MAC_CONTEXT_CMD, 0, sizeof(rm), &rm);
        }
    }

    int txQueueErr = -1;
    int staErr = -1;
    int mcastErr = -1;
    uint32_t staStatus = 0;
    const uint8_t staId = isBssSta ? IWM_STATION_ID : IWM_MONITOR_STA_ID;
    const uint8_t staTid = isBssSta ? IWM_TID_NON_QOS : IWM_MAX_TID_COUNT;
    that->observer7265.standaloneStaId = staId;
    if (isBssSta)
        that->observer7265.txQid = IWM_DQA_MIN_MGMT_QUEUE + EDCA_AC_BE;
    else if (that->observer7265.txQid == IWM_DQA_MIN_MGMT_QUEUE + EDCA_AC_BE)
        that->observer7265.txQid = IWM_DQA_INJECT_MONITOR_QUEUE;
    const int activeQid = isset(sc->sc_enabled_capa, IWM_UCODE_TLV_CAPA_DQA_SUPPORT)
        ? that->observer7265.txQid : IWM_AUX_QUEUE;
    if (bindErr == 0 && bindStatus == 0 && sc->sc_generation == genBefore) {
        if (isBssSta) {
            // BSS_STA queues 5..8 are already enabled at boot by iwm_enable_ac_txq;
            // re-enabling qid 5 triggers FW assert 0x21A0 (data1=0x20).
            txQueueErr = 0;
        } else if (isset(sc->sc_enabled_capa, IWM_UCODE_TLV_CAPA_DQA_SUPPORT)) {
            if (that->iwm_nic_lock(sc)) {
                txQueueErr = that->iwm_enable_txq(sc, staId,
                    activeQid, IWM_TX_FIFO_BE, 0, staTid, 0);
                if (sc->sc_generation == genBefore)
                    that->iwm_nic_unlock(sc);
            }
        } else {
            txQueueErr = 0;
        }
        if (txQueueErr == 0 && sc->sc_generation == genBefore) {
            struct iwm_add_sta_cmd scmd = {};
            scmd.sta_id = staId;
            scmd.mac_id_n_color = htole32(listenMac);
            IEEE80211_ADDR_COPY(scmd.addr, isBssSta ? kAwdlBssid : etheranyaddr);
            uint32_t qmask = 1U << activeQid;
            if (isBssSta) {
                qmask = 0;
                for (int ac = 0; ac < EDCA_NUM_AC; ac++)
                    qmask |= 1U << (IWM_DQA_MIN_MGMT_QUEUE + ac);
            }
            scmd.tfd_queue_msk = htole32(qmask);
            scmd.tid_disable_tx = htole16(0xffff);
            const uint32_t effBw = is2GHz ? 20U
                : __atomic_load_n(&that->observer7265.standalonePhyBw, __ATOMIC_RELAXED);
            const uint32_t fatFlag = effBw >= 80U ? IWM_STA_FLG_FAT_EN_80MHZ
                : (effBw >= 40U ? IWM_STA_FLG_FAT_EN_40MHZ : IWM_STA_FLG_FAT_EN_20MHZ);
            const bool canMimo = that->iwm_mimo_enabled(sc) &&
                ((that->iwm_fw_valid_tx_ant(sc) & IWM_ANT_AB) == IWM_ANT_AB);
            const uint32_t mimoFlag = canMimo ? IWM_STA_FLG_MIMO_EN_MIMO2 : IWM_STA_FLG_MIMO_EN_SISO;
            scmd.station_flags = htole32(fatFlag | mimoFlag);
            scmd.station_flags_msk = htole32(IWM_STA_FLG_FAT_EN_MSK | IWM_STA_FLG_MIMO_EN_MSK);
            const bool haveStaType = isset(sc->sc_ucode_api, IWM_UCODE_TLV_API_STA_TYPE);
            if (haveStaType)
                scmd.station_type = isBssSta ? IWM_STA_LINK : IWM_STA_GENERAL_PURPOSE;
            staStatus = IWM_ADD_STA_SUCCESS;
            staErr = that->iwm_send_cmd_pdu_status(sc, IWM_ADD_STA,
                haveStaType ? sizeof(scmd) : sizeof(struct iwm_add_sta_cmd_v7), &scmd, &staStatus);
            if (staErr == 0 && (staStatus & IWM_ADD_STA_STATUS_MASK) == IWM_ADD_STA_SUCCESS &&
                sc->sc_generation == genBefore) {
                that->observer7265.standaloneStaOk = true;
            }
        }
    }

    int quotaErr = -1;
    if (that->observer7265.standaloneStaOk && sc->sc_generation == genBefore) {
        // Complete the remaining OpenBSD iwm_run() MONITOR activation steps:
        // 1) MIMO RX chains on PHY, 2) MAC MODIFY, 3) Smart FIFO, 4) MCAST pass_all,
        // 5) Device + MAC power table (PS off), 6) TIME_QUOTA_CMD.
        const uint8_t chains = that->iwm_mimo_enabled(sc) ? 2 : 1;
        that->iwm_phy_ctxt_update(sc, phyctxt, chan, chains, chains, 0);

        cmd.action = htole32(IWM_FW_CTXT_ACTION_MODIFY);
        if (isBssSta) {
            cmd.sta.is_assoc = htole32(1);
            cmd.sta.bi = htole32(100);
            cmd.sta.bi_reciprocal = htole32(iwm_reciprocal(100));
            cmd.sta.dtim_interval = htole32(100);
            cmd.sta.dtim_reciprocal = htole32(iwm_reciprocal(100));
            cmd.sta.listen_interval = htole32(10);
            cmd.sta.assoc_id = htole32(1);
        }
        if (!that->observer7265.txDisabled) {
            // Map TX FIFOs (BE/BK/VI/VO) on the LISTENER MAC so qid=2 (IWM_TX_FIFO_BE) drains over the air.
            cmd.cck_rates = htole32(is2GHz ? 0x0f : 0);
            cmd.ofdm_rates = htole32(0x15);
            cmd.short_slot = htole32(IWM_MAC_FLG_SHORT_SLOT);
            constexpr struct { uint8_t ac, fifo, aifsn; uint16_t min, max; } edca[] = {
                {IWM_AC_BE, IWM_TX_FIFO_BE, 2, 7, 15}, {IWM_AC_BK, IWM_TX_FIFO_BK, 7, 15, 1023},
                {IWM_AC_VI, IWM_TX_FIFO_VI, 2, 7, 15}, {IWM_AC_VO, IWM_TX_FIFO_VO, 2, 3, 7},
            };
            const uint16_t beTxop = __atomic_load_n(&that->observer7265.edcaTxopUS, __ATOMIC_RELAXED);
            for (const auto &entry : edca) {
                auto &ac = cmd.ac[entry.ac];
                ac.cw_min = htole16(entry.min);
                ac.cw_max = htole16(entry.max);
                ac.aifsn = entry.aifsn;
                ac.fifos_mask = 1U << entry.fifo;
                if (entry.ac == IWM_AC_BE)
                    ac.edca_txop = htole16(beTxop);
            }
            cmd.qos_flags = htole32(IWM_MAC_QOS_FLG_UPDATE_EDCA);
        }
        that->iwm_send_cmd_pdu(sc, IWM_MAC_CONTEXT_CMD, 0, sizeof(cmd), &cmd);

        that->iwm_sf_config(sc, IWM_SF_FULL_ON);
        {
            // Explicit MCAST_FILTER_CMD bound to AWDL BSSID (00:25:00:ff:94:73):
            // upstream iwm_allow_mcast() copies ic_bss->in_macaddr which is 00:00:00:00:00:00
            // when unassociated, causing BSS_STA (no PROMISC) to drop mDNS multicast frames!
            struct iwm_mcast_filter_cmd mcmd = {};
            mcmd.filter_own = 1;
            mcmd.port_id = 0;
            mcmd.count = 0;
            mcmd.pass_all = 1;
            IEEE80211_ADDR_COPY(mcmd.bssid, kAwdlBssid);
            mcastErr = that->iwm_send_cmd_pdu(sc, IWM_MCAST_FILTER_CMD, 0, sizeof(mcmd), &mcmd);
        }

        struct iwm_device_power_cmd devPwr = {};
        that->iwm_send_cmd_pdu(sc, IWM_POWER_TABLE_CMD, 0, sizeof(devPwr), &devPwr);

        struct iwm_mac_power_cmd macPwr = {};
        macPwr.id_and_color = htole32(listenMac);
        that->iwm_send_cmd_pdu(sc, IWM_MAC_PM_POWER_TABLE, 0, sizeof(macPwr), &macPwr);

        struct iwm_time_quota_cmd_v1 qcmd = {};
        for (int i = 0; i < IWM_MAX_BINDINGS; i++)
            qcmd.quotas[i].id_and_color = htole32(IWM_FW_CTXT_INVALID);
        qcmd.quotas[0].id_and_color = htole32(phy);
        qcmd.quotas[0].quota = htole32(IWM_MAX_QUOTA);
        qcmd.quotas[0].max_duration = htole32(0);
        if (isset(sc->sc_ucode_api, IWM_UCODE_TLV_API_QUOTA_LOW_LATENCY)) {
            struct iwm_time_quota_cmd qv2 = {};
            for (int i = 0; i < IWM_MAX_BINDINGS; i++) {
                qv2.quotas[i].id_and_color = qcmd.quotas[i].id_and_color;
                qv2.quotas[i].quota = qcmd.quotas[i].quota;
                qv2.quotas[i].max_duration = qcmd.quotas[i].max_duration;
            }
            quotaErr = that->iwm_send_cmd_pdu(sc, IWM_TIME_QUOTA_CMD, 0, sizeof(qv2), &qv2);
        } else {
            quotaErr = that->iwm_send_cmd_pdu(sc, IWM_TIME_QUOTA_CMD, 0, sizeof(qcmd), &qcmd);
        }
        if (quotaErr == 0 && sc->sc_generation == genBefore) {
            that->observer7265.standaloneActive = true;
            that->observer7265.standaloneBoundChan = ch;
            if (!that->observer7265.txDisabled) {
                that->observer7265.txGen = genBefore;
                that->observer7265.txReady = true;
            }
        }
    }

    const uint32_t reset = (sc->sc_generation != genBefore) ? 1 : 0;
    if (reset)
        that->iwm_monterey_fault(sc, "standalone-task-reset", false);
    if (ctl) {
        char macStr[24];
        snprintf(macStr, sizeof(macStr), "%02x:%02x:%02x:%02x:%02x:%02x",
                 awdlAddr[0], awdlAddr[1], awdlAddr[2], awdlAddr[3], awdlAddr[4], awdlAddr[5]);
        ctl->setProperty("ITL7265AwdlMac", macStr);
        ctl->setProperty("ITL7265StandaloneChan", (uint32_t)ch, 32);
        ctl->setProperty("ITL7265PhyBw", __atomic_load_n(&that->observer7265.actualPhyBw, __ATOMIC_RELAXED), 32);
        ctl->setProperty("ITL7265SfErr", (uint32_t)sfErr, 32);
        ctl->setProperty("ITL7265PwrErr", (uint32_t)pwrErr, 32);
        that->iwm_monterey_publish_ba(sc);
        ctl->setProperty("ITL7265StandalonePhyErr", (uint32_t)phyErr, 32);
        ctl->setProperty("ITL7265StandaloneMacErr", (uint32_t)macErr, 32);
        ctl->setProperty("ITL7265StandaloneBindErr", (uint32_t)bindErr, 32);
        ctl->setProperty("ITL7265ListenBindStatus", bindStatus, 32);
        ctl->setProperty("ITL7265StandaloneQuotaErr", (uint32_t)quotaErr, 32);
        ctl->setProperty("ITL7265TxQueueErr", (uint32_t)txQueueErr, 32);
        ctl->setProperty("ITL7265TxQid", (uint32_t)activeQid, 32);
        ctl->setProperty("ITL7265StandaloneStaErr", (uint32_t)staErr, 32);
        ctl->setProperty("ITL7265StandaloneMcastErr", (uint32_t)mcastErr, 32);
        ctl->setProperty("ITL7265TxStaStatus", staStatus, 32);
        ctl->setProperty("ITL7265Promisc", (uint32_t)(that->observer7265.promiscEnabled ? 1 : 0), 32);
        if (reset) {
            ctl->setProperty("ITL7265StandaloneState",
                that->observer7265.standaloneLatched ? "fault-latched" : "tx-reset-fallback-rx");
            ctl->setProperty("ITL7265TxState", "disabled");
        } else if (quotaErr != 0) {
            ctl->setProperty("ITL7265StandaloneState", "setup-failed");
            ctl->setProperty("ITL7265TxState", "skipped");
        } else {
            ctl->setProperty("ITL7265StandaloneState",
                that->observer7265.promiscEnabled ? "standalone-promisc" : "standalone-active");
            if (that->observer7265.txDisabled)
                ctl->setProperty("ITL7265TxState", "disabled-rx-only");
            else if (that->observer7265.txReady)
                ctl->setProperty("ITL7265TxState", "standalone-tx-ready");
            else if (txQueueErr != 0)
                ctl->setProperty("ITL7265TxState", "standalone-queue-failed");
            else
                ctl->setProperty("ITL7265TxState", "standalone-sta-failed");
        }
    }
    splx(s);
}

void ItlIwm::iwm_monterey_tx_ba_teardown(struct iwm_softc *sc, bool sendDelba, bool willRemoveSta)
{
    auto &obs = observer7265;
    const int genBefore = sc->sc_generation;
    constexpr uint32_t listenMac = IWM_FW_CMD_ID_AND_COLOR(0, 0);
    const uint8_t peerStaId = obs.txBaStaId;
    constexpr int kAggQid = ItlMonterey::Observer::kTxAggQid;
    constexpr uint8_t kAggTid = ItlMonterey::Observer::kTxAggTid;
    // 1) Stop admitting new frames into qid=10 under the main workloop gate.
    auto stopActive = [](OSObject *, void *arg0, void *, void *, void *) -> IOReturn {
        auto *self = static_cast<ItlIwm *>(arg0);
        self->observer7265.txBaActive = false;
        self->observer7265.txAmsdu.clear();
        __atomic_store_n(&self->observer7265.txBaAnswerReady, false, __ATOMIC_RELEASE);
        return kIOReturnSuccess;
    };
    if (getMainWorkLoop()->inGate())
        stopActive(nullptr, this, nullptr, nullptr, nullptr);
    else
        getMainCommandGate()->runAction(stopActive, this);

    const bool wasQueueEnabled = obs.txBaQueueEnabled;
    if (wasQueueEnabled) {
        if (obs.standaloneGen != genBefore || (sc->sc_flags & IWM_FLAG_SHUTDOWN) ||
            !obs.peers.owns(peerStaId, genBefore, obs.txBaPeerAddr))
            return;
        // Disable TID first. Clearing the queue mask before SCD disables
        // q10 triggers 0x21A0. Never recycle the ring on an uncertain stop.
        struct iwm_add_sta_cmd dcmd = {};
        dcmd.sta_id = peerStaId;
        dcmd.mac_id_n_color = htole32(listenMac);
        dcmd.add_modify = IWM_STA_MODE_MODIFY;
        dcmd.modify_mask = IWM_STA_MODIFY_TID_DISABLE_TX;
        dcmd.tid_disable_tx = htole16(0xffff);
        uint32_t status = 0;
        int err = iwm_monterey_ba_sta_cmd(sc, dcmd, genBefore, status);
        if (!err && sc->sc_generation == genBefore)
            err = iwm_flush_tx_path(sc, 1U << kAggQid);
        if (!err && sc->sc_generation == genBefore && !(sc->sc_flags & IWM_FLAG_SHUTDOWN)) {
            struct iwm_scd_txq_cfg_cmd qcmd = {};
            qcmd.scd_queue = kAggQid;
            qcmd.enable = IWM_SCD_CFG_DISABLE_QUEUE;
            qcmd.sta_id = peerStaId;
            qcmd.tid = kAggTid;
            err = iwm_send_cmd_pdu(sc, IWM_SCD_QUEUE_CFG, 0, sizeof(qcmd), &qcmd);
        }
        if (sc->sc_generation != genBefore || (sc->sc_flags & IWM_FLAG_SHUTDOWN))
            return;
        if (err) {
            obs.baCommandFailedGen = genBefore;
            obs.txBaFaulted = true;
            iwm_monterey_publish_ba(sc);
            if (auto *ctl = getController())
                ctl->setProperty("ITL7265TxBaState", "stop-failed");
            return;
        }
        if (!willRemoveSta) {
            struct iwm_add_sta_cmd qclear = {};
            qclear.sta_id = peerStaId;
            qclear.mac_id_n_color = htole32(listenMac);
            qclear.add_modify = IWM_STA_MODE_MODIFY;
            qclear.modify_mask = IWM_STA_MODIFY_QUEUES;
            qclear.tfd_queue_msk = 0;
            if (iwm_monterey_ba_sta_cmd(sc, qclear, genBefore, status))
                obs.baCommandFailedGen = genBefore;
        }
    }
    if (sc->sc_generation != genBefore)
        return;
    obs.txBaQueueEnabled = false;
    obs.txAggStallSinceTick = 0;

    // Reclaim queued mbufs only after SCD has released q10.
    auto drainAggRing = [](OSObject *, void *arg0, void *, void *, void *) -> IOReturn {
        auto *self = static_cast<ItlIwm *>(arg0);
        auto &ring = self->com.txq[ItlMonterey::Observer::kTxAggQid];
        for (int i = 0; i < IWM_TX_RING_COUNT; ++i) {
            if (ring.data[i].m)
                self->iwm_txd_done(&self->com, &ring.data[i]);
        }
        ring.queued = 0;
        ring.cur = 0;
        ring.read = 0;
        ring.tail = 0;
        self->observer7265.txAggSeq = 0;
        if (__atomic_exchange_n(&self->observer7265.awdlTxBackpressured, false, __ATOMIC_ACQ_REL)) {
            if (auto *ctl = self->getController()) {
                extern void itlMontereyWakeAwdlTx(IOEthernetController *owner);
                itlMontereyWakeAwdlTx(ctl);
            }
        }
        return kIOReturnSuccess;
    };
    if (getMainWorkLoop()->inGate())
        drainAggRing(nullptr, this, nullptr, nullptr, nullptr);
    else
        getMainCommandGate()->runAction(drainAggRing, this);

    obs.txBaStaId = ItlMonterey::BaPeer::kInvalid;
    iwm_monterey_publish_ba(sc);
    if (sendDelba && wasQueueEnabled && obs.txReady && sc->sc_generation == genBefore &&
        !(sc->sc_flags & IWM_FLAG_SHUTDOWN)) {
        static constexpr uint8_t kAwdlBssid[6] = {0x00, 0x25, 0x00, 0xff, 0x94, 0x73};
        uint8_t buf[ItlAWDL::kDelbaLength];
        const size_t dlen = ItlAWDL::buildDelba(
            buf, sizeof(buf), obs.txBaPeerAddr, obs.awdlAddr, kAwdlBssid,
            kAggTid, true, 39, ++obs.txBaMgmtSeq);
        if (dlen == sizeof(buf)) {
            unsigned int maxChunks = 1;
            mbuf_t m = nullptr;
            if (mbuf_allocpacket(MBUF_DONTWAIT, dlen, &maxChunks, &m) == 0 && m) {
                memcpy(mbuf_data(m), buf, dlen);
                mbuf_setlen(m, dlen);
                mbuf_pkthdr_setlen(m, dlen);
                montereyAwdlTxSubmit(m);
            }
        }
    }
}

int ItlIwm::iwm_monterey_ensure_peer_sta(struct iwm_softc *sc, const uint8_t peer[6], int genBefore, uint32_t *outStatus)
{
    auto &obs = observer7265;
    constexpr uint32_t listenMac = IWM_FW_CMD_ID_AND_COLOR(0, 0);
    const bool haveStaType = isset(sc->sc_ucode_api, IWM_UCODE_TLV_API_STA_TYPE);
    if (sc->sc_generation != genBefore || obs.standaloneGen != genBefore ||
        obs.baCommandFailedGen == genBefore || obs.baQuarantined ||
        (sc->sc_flags & IWM_FLAG_SHUTDOWN)) {
        *outStatus = 0x80000000U | ENXIO;
        return ENXIO;
    }
    if (obs.peers.find(genBefore, peer)) {
        *outStatus = IWM_ADD_STA_SUCCESS;
        return 0;
    }
    auto *entry = obs.peers.reserve(genBefore, peer);
    if (!entry) {
        *outStatus = 0x80000000U | ENOSPC;
        return ENOSPC;
    }

    struct iwm_add_sta_cmd pcmd = {};
    pcmd.sta_id = entry->staId;
    pcmd.mac_id_n_color = htole32(listenMac);
    IEEE80211_ADDR_COPY(pcmd.addr, peer);
    pcmd.tfd_queue_msk = 0;
    pcmd.tid_disable_tx = htole16(0xffff);
    const uint32_t effBw = obs.boundIs2GHz ? 20U
        : __atomic_load_n(&obs.actualPhyBw, __ATOMIC_RELAXED);
    const uint32_t fatFlag = effBw >= 80U ? IWM_STA_FLG_FAT_EN_80MHZ
        : (effBw >= 40U ? IWM_STA_FLG_FAT_EN_40MHZ : IWM_STA_FLG_FAT_EN_20MHZ);
    const bool canMimo = iwm_mimo_enabled(sc) &&
        ((iwm_fw_valid_tx_ant(sc) & IWM_ANT_AB) == IWM_ANT_AB);
    pcmd.station_flags = htole32(fatFlag |
        (canMimo ? IWM_STA_FLG_MIMO_EN_MIMO2 : IWM_STA_FLG_MIMO_EN_SISO) |
        IWM_STA_FLG_MAX_AGG_SIZE_128K |
        IWM_STA_FLG_AGG_MPDU_DENS_4US);
    pcmd.station_flags_msk = htole32(IWM_STA_FLG_FAT_EN_MSK |
        IWM_STA_FLG_MIMO_EN_MSK |
        IWM_STA_FLG_MAX_AGG_SIZE_MSK |
        IWM_STA_FLG_AGG_MPDU_DENS_MSK);
    if (haveStaType)
        pcmd.station_type = IWM_STA_LINK;
    const int err = iwm_monterey_ba_sta_cmd(sc, pcmd, genBefore, *outStatus);
    if (err)
        return err;
    entry->publish();
    iwm_monterey_publish_ba(sc);
    return 0;
}

int ItlIwm::iwm_monterey_send_peer_lq(struct iwm_softc *sc)
{
    auto &obs = observer7265;
    const uint8_t validTxAnt = iwm_fw_valid_tx_ant(sc);
    const uint8_t singleAnt = ItlAWDL::iwmTxAntenna(validTxAnt, 0);
    if (!singleAnt)
        return EINVAL;
    const bool canMimo = iwm_mimo_enabled(sc) && ((validTxAnt & IWM_ANT_AB) == IWM_ANT_AB);
    const uint32_t phyBw = obs.boundIs2GHz ? 20U
        : __atomic_load_n(&obs.actualPhyBw, __ATOMIC_RELAXED);

    struct iwm_lq_cmd lq = {};
    lq.sta_id = obs.txBaStaId;
    lq.single_stream_ant_msk = singleAnt;
    lq.dual_stream_ant_msk = canMimo ? IWM_ANT_AB : singleAnt;
    lq.agg_time_limit = htole16(4000);
    lq.agg_disable_start_th = 3;
    lq.agg_frame_cnt_limit = 63;

    auto mkVht = [](uint8_t ant, uint32_t bwBits, uint32_t nssIdx, uint32_t mcs, bool sgi) -> uint32_t {
        return htole32((uint32_t(ant) << IWM_RATE_MCS_ANT_POS) |
                       RATE_MCS_VHT_MSK | bwBits | (sgi ? RATE_MCS_SGI_MSK : 0U) |
                       (nssIdx << RATE_VHT_MCS_NSS_POS) | mcs);
    };
    auto mkHt = [](uint8_t ant, uint32_t bwBits, uint32_t mcs, bool sgi) -> uint32_t {
        return htole32((uint32_t(ant) << IWM_RATE_MCS_ANT_POS) |
                       RATE_MCS_HT_MSK | bwBits | (sgi ? RATE_MCS_SGI_MSK : 0U) | mcs);
    };
    auto mkOfdm = [](uint8_t ant, int ridx) -> uint32_t {
        return htole32((uint32_t(ant) << IWM_RATE_MCS_ANT_POS) |
                       iwl_mvm_mac80211_idx_to_hwrate(ridx));
    };

    int idx = 0;
    if (canMimo && phyBw >= 80U) {
        lq.rs_table[idx++] = mkVht(IWM_ANT_AB, RATE_MCS_CHAN_WIDTH_80, 1U, 9U, true);
        lq.rs_table[idx++] = mkVht(IWM_ANT_AB, RATE_MCS_CHAN_WIDTH_80, 1U, 9U, true);
        lq.rs_table[idx++] = mkVht(IWM_ANT_AB, RATE_MCS_CHAN_WIDTH_80, 1U, 8U, true);
        lq.rs_table[idx++] = mkVht(IWM_ANT_AB, RATE_MCS_CHAN_WIDTH_80, 1U, 7U, true);
        lq.rs_table[idx++] = mkVht(IWM_ANT_AB, RATE_MCS_CHAN_WIDTH_80, 1U, 7U, false);
        lq.rs_table[idx++] = mkVht(IWM_ANT_AB, RATE_MCS_CHAN_WIDTH_80, 1U, 5U, false);
        lq.rs_table[idx++] = mkHt(IWM_ANT_AB, RATE_MCS_CHAN_WIDTH_40, 15U, true);
        lq.rs_table[idx++] = mkHt(IWM_ANT_AB, RATE_MCS_CHAN_WIDTH_20, 15U, true);
        lq.rs_table[idx++] = mkHt(IWM_ANT_AB, RATE_MCS_CHAN_WIDTH_20, 12U, false);
        lq.mimo_delim = uint8_t(idx);
    } else if (canMimo && phyBw >= 40U) {
        lq.rs_table[idx++] = mkHt(IWM_ANT_AB, RATE_MCS_CHAN_WIDTH_40, 15U, true);
        lq.rs_table[idx++] = mkHt(IWM_ANT_AB, RATE_MCS_CHAN_WIDTH_40, 15U, true);
        lq.rs_table[idx++] = mkHt(IWM_ANT_AB, RATE_MCS_CHAN_WIDTH_40, 14U, true);
        lq.rs_table[idx++] = mkHt(IWM_ANT_AB, RATE_MCS_CHAN_WIDTH_40, 13U, false);
        lq.rs_table[idx++] = mkHt(IWM_ANT_AB, RATE_MCS_CHAN_WIDTH_20, 15U, true);
        lq.rs_table[idx++] = mkHt(IWM_ANT_AB, RATE_MCS_CHAN_WIDTH_20, 12U, false);
        lq.mimo_delim = uint8_t(idx);
    } else if (canMimo) {
        lq.rs_table[idx++] = mkHt(IWM_ANT_AB, RATE_MCS_CHAN_WIDTH_20, 15U, true);
        lq.rs_table[idx++] = mkHt(IWM_ANT_AB, RATE_MCS_CHAN_WIDTH_20, 14U, true);
        lq.rs_table[idx++] = mkHt(IWM_ANT_AB, RATE_MCS_CHAN_WIDTH_20, 12U, false);
        lq.mimo_delim = uint8_t(idx);
    } else {
        lq.mimo_delim = 0;
    }

    // SISO fallback tail up to IWM_LQ_MAX_RETRY_NUM (16).
    const uint32_t sisoTail[] = {
        phyBw >= 80U ? mkVht(singleAnt, RATE_MCS_CHAN_WIDTH_80, 0U, 7U, true)
                     : mkHt(singleAnt, RATE_MCS_CHAN_WIDTH_20, 7U, true),
        mkHt(singleAnt, RATE_MCS_CHAN_WIDTH_20, 7U, false),
        mkHt(singleAnt, RATE_MCS_CHAN_WIDTH_20, 5U, false),
        mkHt(singleAnt, RATE_MCS_CHAN_WIDTH_20, 3U, false),
        mkOfdm(singleAnt, IWL_RATE_36M_INDEX),
        mkOfdm(singleAnt, IWL_RATE_24M_INDEX),
        mkOfdm(singleAnt, IWL_RATE_12M_INDEX),
        mkOfdm(singleAnt, IWL_RATE_6M_INDEX),
    };
    int t = 0;
    while (idx < IWM_LQ_MAX_RETRY_NUM) {
        lq.rs_table[idx++] = sisoTail[t < (int)nitems(sisoTail) ? t++ : ((int)nitems(sisoTail) - 1)];
    }

    return iwm_send_cmd_pdu(sc, IWM_LQ_CMD, 0, sizeof(lq), &lq);
}

// Revalidate deferred requests under the gate after any sleeping firmware
// command. A different destination or an idle peer may have taken over.
static bool montereyBurstReady(const ItlMonterey::Observer &state, const void *peer)
{
    uint64_t uptime, ns;
    clock_get_uptime(&uptime);
    absolutetime_to_nanoseconds(uptime, &ns);
    return state.txBurst.ready(ns / 1000) && !memcmp(state.txBulkPeerAddr, peer, 6);
}

void ItlIwm::iwm_monterey_tx_ba_task(void *arg)
{
    ItlIwm *that = static_cast<ItlIwm *>(arg);
    if (!that)
        return;
    struct iwm_softc *sc = &that->com;
    auto *ctl = that->getController();
    auto &obs = that->observer7265;
    int s = splnet();

    if (!obs.standaloneActive || !obs.standaloneStaOk || (sc->sc_flags & IWM_FLAG_SHUTDOWN)) {
        obs.txBaWantRequest = false;
        obs.txBaAnswerReady = false;
        obs.txBaPendingDel = ItlMonterey::Observer::kBaKeep;
        splx(s);
        return;
    }

    const int genBefore = sc->sc_generation;
    constexpr uint32_t listenMac = IWM_FW_CMD_ID_AND_COLOR(0, 0);
    const uint8_t peerStaId = obs.txBaStaId;
    constexpr int kAggQid = ItlMonterey::Observer::kTxAggQid;
    constexpr uint8_t kAggTid = ItlMonterey::Observer::kTxAggTid;
    static constexpr uint8_t kAwdlBssid[6] = {0x00, 0x25, 0x00, 0xff, 0x94, 0x73};

    // 1) Handle pending DELBA or stall fallback teardown first.
    const uint8_t closing = __atomic_exchange_n(&obs.txBaPendingDel,
        ItlMonterey::Observer::kBaKeep, __ATOMIC_ACQ_REL);
    if (closing) {
        const bool idle = closing == ItlMonterey::Observer::kBaIdle;
        that->iwm_monterey_tx_ba_teardown(sc, idle);
        if (obs.txBaQueueEnabled || sc->sc_generation != genBefore) {
            splx(s);
            return;
        }
        obs.txBaAttempts = 0;
        if (idle)
            __atomic_fetch_add(&obs.txBaIdleCloses, 1U, __ATOMIC_RELAXED);
        if (ctl)
            ctl->setProperty("ITL7265TxBaState", idle ? "idle" :
                             obs.txBaFaulted ? "stall-fallback" : "delba-closed");
    }

    // 2) Handle received ADDBA Response from peer.
    if (__atomic_exchange_n(&obs.txBaAnswerReady, false, __ATOMIC_ACQ_REL) &&
        sc->sc_generation == genBefore) {
        const auto answer = obs.txBaAnswer;
        if (ctl)
            ctl->setProperty("ITL7265TxBaAnsStatus", (uint32_t)answer.status, 32);
        if (!obs.txBaEnabled || obs.txBaFaulted) {
            // Ignore while disabled or faulted.
        } else if (answer.status != 0 || !answer.immediate || !answer.window ||
                   answer.token != obs.txAmsdu.token || obs.txAmsdu.generation != genBefore) {
            if (ctl)
                ctl->setProperty("ITL7265TxBaState", "peer-declined");
        } else {
            auto currentBurst = [](OSObject *, void *arg0, void *, void *, void *) -> IOReturn {
                auto *self = static_cast<ItlIwm *>(arg0);
                auto &state = self->observer7265;
                return state.txReady && !state.txBaActive && !state.txBaQueueEnabled &&
                    !state.txBaPendingDel && state.txAmsdu.generation == self->com.sc_generation &&
                    state.baCommandFailedGen != self->com.sc_generation &&
                    state.peers.owns(state.txBaStaId, self->com.sc_generation, state.txBaPeerAddr) &&
                    montereyBurstReady(state, state.txBaPeerAddr) ? kIOReturnSuccess : kIOReturnNotReady;
            };
            if (that->getMainCommandGate()->runAction(currentBurst, that) != kIOReturnSuccess ||
                sc->sc_generation != genBefore || (sc->sc_flags & IWM_FLAG_SHUTDOWN)) {
                if (ctl)
                    ctl->setProperty("ITL7265TxBaState", "stale-owner");
            } else {
                // Reset TX ring 10 cleanly so ring.cur == 0 matches ssn == 0 (avoids SCD hardware bug).
                that->iwm_reset_tx_ring(sc, &sc->txq[kAggQid]);
                int qErr = EIO;
                if (that->iwm_nic_lock(sc)) {
                    qErr = that->iwm_enable_txq(sc, peerStaId, kAggQid, IWM_TX_FIFO_BE, 0, kAggTid, 1);
                    that->iwm_nic_unlock(sc);
                }
                obs.txBaQueueErr = qErr ? (0x80000000U | (uint32_t)qErr) : 0U;
                if (ctl)
                    ctl->setProperty("ITL7265TxBaQueueErr", obs.txBaQueueErr, 32);

                if (qErr != 0 || sc->sc_generation != genBefore || (sc->sc_flags & IWM_FLAG_SHUTDOWN)) {
                    if (sc->sc_generation == genBefore && !(sc->sc_flags & IWM_FLAG_SHUTDOWN)) {
                        obs.txBaFaulted = true;
                        if (qErr == EWOULDBLOCK || qErr == ETIMEDOUT) {
                            obs.baCommandFailedGen = genBefore;
                            that->iwm_monterey_publish_ba(sc);
                        }
                    }
                    if (ctl)
                        ctl->setProperty("ITL7265TxBaState",
                            sc->sc_generation != genBefore ? "txq-fw-reset" : "txq-failed");
                } else {
                    obs.txBaQueueEnabled = true;
                    struct iwm_add_sta_cmd mcmd = {};
                    mcmd.sta_id = peerStaId;
                    mcmd.mac_id_n_color = htole32(listenMac);
                    mcmd.add_modify = IWM_STA_MODE_MODIFY;
                    mcmd.modify_mask = IWM_STA_MODIFY_QUEUES | IWM_STA_MODIFY_TID_DISABLE_TX;
                    mcmd.tfd_queue_msk = htole32(1U << kAggQid);
                    mcmd.tid_disable_tx = htole16(uint16_t(~(1U << kAggTid)));
                    uint32_t mstatus = IWM_ADD_STA_SUCCESS;
                    const int merr = that->iwm_monterey_ba_sta_cmd(sc, mcmd, genBefore, mstatus);
                    obs.txBaStaStatus = mstatus;
                    if (ctl)
                        ctl->setProperty("ITL7265TxBaStaStatus", obs.txBaStaStatus, 32);

                    if (merr != 0 || sc->sc_generation != genBefore ||
                        (mstatus & IWM_ADD_STA_STATUS_MASK) != IWM_ADD_STA_SUCCESS) {
                        if (sc->sc_generation == genBefore && !(sc->sc_flags & IWM_FLAG_SHUTDOWN)) {
                            obs.txBaFaulted = true;
                            that->iwm_monterey_tx_ba_teardown(sc, false);
                        }
                        if (ctl)
                            ctl->setProperty("ITL7265TxBaState",
                                sc->sc_generation != genBefore ? "sta-mod-fw-reset" : "sta-mod-failed");
                    } else {
                        const int lqErr = that->iwm_monterey_send_peer_lq(sc);
                        obs.txBaLqErr = lqErr ? (0x80000000U | (uint32_t)lqErr) : 0U;
                        if (ctl)
                            ctl->setProperty("ITL7265TxBaLqErr", obs.txBaLqErr, 32);

                        if (sc->sc_generation != genBefore || (sc->sc_flags & IWM_FLAG_SHUTDOWN)) {
                            if (ctl)
                                ctl->setProperty("ITL7265TxBaState", "lq-fw-reset");
                        } else {
                            // If LQ_CMD was rejected without crashing, gracefully fall back to explicit rate_n_flags.
                            if (lqErr != 0)
                                obs.txBaUseLqTable = false;
                            auto activate = [](OSObject *, void *arg0, void *, void *, void *) -> IOReturn {
                                auto *self = static_cast<ItlIwm *>(arg0);
                                auto &state = self->observer7265;
                                if (!state.txReady || !state.txBaEnabled || !state.txBaQueueEnabled ||
                                    state.txBaPendingDel || state.txAmsdu.generation != self->com.sc_generation ||
                                    state.txBaAnswer.token != state.txAmsdu.token ||
                                    state.baCommandFailedGen == self->com.sc_generation ||
                                    !montereyBurstReady(state, state.txBaPeerAddr) ||
                                    !state.peers.owns(state.txBaStaId, self->com.sc_generation, state.txBaPeerAddr))
                                    return kIOReturnNotReady;
                                auto &ring = self->com.txq[ItlMonterey::Observer::kTxAggQid];
                                self->observer7265.txAggSeq = uint16_t(ring.cur & 0xff);
                                __atomic_store_n(&self->observer7265.txAggLastProgressTicks,
                                    __atomic_load_n(&self->observer7265.watchdogTicks, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
                                self->observer7265.txAggStallSinceTick = 0;
                                state.txBaWindow = MIN(unsigned(state.txBaAnswer.window),
                                                       unsigned(ItlMonterey::Observer::kTxAggWindow));
                                state.txBaActive = true;
                                return kIOReturnSuccess;
                            };
                            const bool active = that->getMainCommandGate()->runAction(activate, that) == kIOReturnSuccess;
                            if (!active && obs.txBaQueueEnabled && sc->sc_generation == genBefore)
                                that->iwm_monterey_tx_ba_teardown(sc, false);
                            if (ctl)
                                ctl->setProperty("ITL7265TxBaState", active ? "active" : "stale-answer");
                        }
                    }
                }
            }
        }
    }

    // Keep the active peer pinned until its queue has been drained. The
    // workloop may see a second destination while firmware commands sleep.
    uint8_t peer[6] = {};
    auto takeRequest = [](OSObject *, void *arg0, void *out, void *, void *) -> IOReturn {
        auto *self = static_cast<ItlIwm *>(arg0);
        auto &state = self->observer7265;
        if (!__atomic_exchange_n(&state.txBaWantRequest, false, __ATOMIC_ACQ_REL) ||
            !montereyBurstReady(state, state.txBaRequestPeer) ||
            state.txBaActive || state.txBaQueueEnabled || state.txBaPendingDel ||
            state.txBaAnswerReady || state.baCommandFailedGen == self->com.sc_generation)
            return kIOReturnNotReady;
        memcpy(out, state.txBaRequestPeer, 6);
        return kIOReturnSuccess;
    };
    if (that->getMainCommandGate()->runAction(takeRequest, that, peer) == kIOReturnSuccess &&
        sc->sc_generation == genBefore && obs.txBaEnabled && !obs.txBaFaulted &&
        obs.txReady && obs.txBaAttempts < 6 && !obs.txBaActive && !obs.txBaQueueEnabled) {
        uint32_t peerStaStatus = IWM_ADD_STA_SUCCESS;
        const int peerErr = that->iwm_monterey_ensure_peer_sta(sc, peer, genBefore, &peerStaStatus);
        if (peerErr != 0 || sc->sc_generation != genBefore) {
            // Capacity or a rejected address must not disable other peers.
            if (ctl) {
                ctl->setProperty("ITL7265TxBaStaStatus", peerStaStatus, 32);
                ctl->setProperty("ITL7265TxBaState", peerErr == ENOSPC ? "peer-full" : "req-peer-sta-failed");
            }
        } else {
            auto sendRequest = [](OSObject *, void *arg0, void *addr, void *, void *) -> IOReturn {
                auto *self = static_cast<ItlIwm *>(arg0);
                auto &state = self->observer7265;
                const auto *entry = state.peers.find(self->com.sc_generation, static_cast<const uint8_t *>(addr));
                if (!entry || !state.txReady || !state.txBaEnabled || state.txBaActive ||
                    state.txBaQueueEnabled || state.txBaAnswerReady || state.txBaPendingDel ||
                    state.baCommandFailedGen == self->com.sc_generation || !montereyBurstReady(state, addr))
                    return kIOReturnNotReady;
                uint8_t request[ItlAWDL::kAddbaResponseLength];
                unsigned chunks = 1;
                mbuf_t m = nullptr;
                if (mbuf_allocpacket(MBUF_DONTWAIT, sizeof(request), &chunks, &m) || !m)
                    return kIOReturnNoMemory;
                state.txBaStaId = entry->staId;
                memcpy(state.txBaPeerAddr, addr, 6);
                state.txAmsdu.begin(self->com.sc_generation, state.txBaAttempts);
                const size_t len = ItlAWDL::buildAddbaRequest(
                    request, sizeof(request), state.txBaPeerAddr, state.awdlAddr, kAwdlBssid,
                    state.txAmsdu.token, kAggTid, 64, 0, ++state.txBaMgmtSeq, state.txAmsdu.offered);
                if (len != sizeof(request)) {
                    mbuf_freem(m);
                    state.txAmsdu.clear();
                    return kIOReturnBadArgument;
                }
                memcpy(mbuf_data(m), request, len);
                mbuf_setlen(m, len);
                mbuf_pkthdr_setlen(m, len);
                if (self->montereyAwdlTxSubmit(m)) {
                    state.txAmsdu.clear();
                    return kIOReturnError;
                }
                ++state.txBaAttempts;
                __atomic_fetch_add(&state.txBaReqsSent, 1U, __ATOMIC_RELAXED);
                return kIOReturnSuccess;
            };
            if (that->getMainCommandGate()->runAction(sendRequest, that, peer) == kIOReturnSuccess) {
                that->iwm_monterey_publish_ba(sc);
                if (ctl)
                    ctl->setProperty("ITL7265TxBaState", "addba-sent");
            }
        }
    }

    splx(s);
}

void ItlIwm::iwm_monterey_rx_ba_task(void *arg)
{
    ItlIwm *that = static_cast<ItlIwm *>(arg);
    if (!that)
        return;
    struct iwm_softc *sc = &that->com;
    auto *ctl = that->getController();
    auto &obs = that->observer7265;
    int s = splnet();

    if (!obs.standaloneActive || !obs.standaloneStaOk || (sc->sc_flags & IWM_FLAG_SHUTDOWN)) {
        splx(s);
        return;
    }

    const int genBefore = sc->sc_generation;
    constexpr uint32_t listenMac = IWM_FW_CMD_ID_AND_COLOR(0, 0);
    auto takeRequest = [](OSObject *, void *arg0, void *out, void *, void *) -> IOReturn {
        auto &state = static_cast<ItlIwm *>(arg0)->observer7265;
        return state.rxBaPending.take(*static_cast<ItlAWDL::AddbaRequest *>(out))
            ? kIOReturnSuccess : kIOReturnNotReady;
    };
    while (sc->sc_generation == genBefore && obs.standaloneActive && obs.standaloneStaOk &&
           !(sc->sc_flags & IWM_FLAG_SHUTDOWN)) {
        // DELBA can arrive while the worker sleeps in a command. Apply
        // removals to that sender only, before taking another request.
        for (auto &entry : obs.peers.slots) {
            if (!entry.live(genBefore))
                continue;
            const uint8_t mask = __atomic_exchange_n(&entry.pendingDelTids, 0, __ATOMIC_ACQ_REL);
            if (!mask)
                continue;
            for (uint8_t tid = 0; tid < 8; ++tid)
                if (mask & (1U << tid))
                    that->iwm_monterey_remove_rx_tid(sc, entry, tid, genBefore);
            that->iwm_monterey_publish_ba(sc);
        }
        ItlAWDL::AddbaRequest req{};
        if (sc->sc_generation != genBefore ||
            that->getMainCommandGate()->runAction(takeRequest, that, &req) != kIOReturnSuccess)
            break;
        bool ok = false;
        if (obs.rxBaEnabled && !obs.rxBaFaulted && req.immediate && req.tid < 8 &&
            obs.baCommandFailedGen != genBefore && !obs.baQuarantined) {
            uint32_t peerStatus = IWM_ADD_STA_SUCCESS;
            const int peerErr = that->iwm_monterey_ensure_peer_sta(sc, req.peer, genBefore, &peerStatus);
            obs.rxBaLastAddPeerStatus = peerStatus;
            if (ctl)
                ctl->setProperty("ITL7265RxBaAddPeerStatus", peerStatus, 32);
            auto *entry = obs.peers.find(genBefore, req.peer);
            if (peerErr || !entry || sc->sc_generation != genBefore) {
                if (ctl)
                    ctl->setProperty("ITL7265RxBaState", peerErr == ENOSPC ? "peer-full" : "peer-sta-rejected");
            } else if (entry->sameAgreement(req)) {
                // The first response may have been lost. Re-ack without
                // restarting the reorder window or resetting sequence state.
                ok = true;
            } else if (!that->iwm_monterey_remove_rx_tid(sc, *entry, req.tid, genBefore)) {
                struct iwm_add_sta_cmd bcmd = {};
                bcmd.sta_id = entry->staId;
                bcmd.mac_id_n_color = htole32(listenMac);
                bcmd.add_modify = IWM_STA_MODE_MODIFY;
                bcmd.add_immediate_ba_tid = req.tid;
                bcmd.add_immediate_ba_ssn = htole16(req.ssn);
                bcmd.rx_ba_window = htole16(req.window);
                bcmd.modify_mask = IWM_STA_MODIFY_ADD_BA_TID;
                const int berr = that->iwm_monterey_ba_sta_cmd(sc, bcmd, genBefore, obs.rxBaLastStatus);
                if (!berr && sc->sc_generation == genBefore && entry->live(genBefore)) {
                    entry->start(req);
                    __atomic_fetch_add(&obs.rxBaSessions, 1U, __ATOMIC_RELAXED);
                    ok = true;
                }
                that->iwm_monterey_publish_ba(sc);
                if (ctl) {
                    ctl->setProperty("ITL7265RxBaStatus", obs.rxBaLastStatus, 32);
                    ctl->setProperty("ITL7265RxBaState", ok ? "active" : "add-ba-declined");
                }
            }
        }
        // Always send an ADDBA Response (accept or decline) if firmware is still healthy.
        if (sc->sc_generation == genBefore && obs.txReady && !(sc->sc_flags & IWM_FLAG_SHUTDOWN)) {
            uint8_t resp[ItlAWDL::kAddbaResponseLength];
            const size_t rlen = ItlAWDL::buildAddbaResponse(
                resp, sizeof(resp), req, obs.awdlAddr, ++obs.rxBaSeq,
                ok ? 0 : ItlAWDL::kAddbaDeclined, true);
            if (rlen == sizeof(resp)) {
                unsigned int maxChunks = 1;
                mbuf_t m = nullptr;
                if (mbuf_allocpacket(MBUF_DONTWAIT, rlen, &maxChunks, &m) == 0 && m) {
                    memcpy(mbuf_data(m), resp, rlen);
                    mbuf_setlen(m, rlen);
                    mbuf_pkthdr_setlen(m, rlen);
                    if (that->montereyAwdlTxSubmit(m) == 0)
                        __atomic_fetch_add(&obs.rxBaAnswers, 1U, __ATOMIC_RELAXED);
                }
            }
        }
    }
    splx(s);
}

void ItlIwm::iwm_monterey_leave(struct iwm_softc *sc)
{
    if (!observer7265.listenActive && !observer7265.singleMacActive && !observer7265.txReady)
        return;
    const int genBefore = sc->sc_generation;
    constexpr uint32_t listenMac = IWM_FW_CMD_ID_AND_COLOR(1, 0);
    const bool wasSingle = observer7265.singleMacActive;
    const bool wasListen = observer7265.listenActive;
    observer7265.txReady = false;
    observer7265.txGen = -1;
    observer7265.singleMacActive = false;
    observer7265.listenActive = false;
    if (wasSingle && observer7265.listenGen == genBefore && !(sc->sc_flags & IWM_FLAG_SHUTDOWN) &&
        sc->sc_ic.ic_bss && sc->sc_ic.ic_bss->ni_associd) {
        iwm_mac_ctxt_cmd(sc, (struct iwm_node *)sc->sc_ic.ic_bss, IWM_FW_CTXT_ACTION_MODIFY, 1);
    } else if (wasListen && !wasSingle && observer7265.listenGen == genBefore && !(sc->sc_flags & IWM_FLAG_SHUTDOWN)) {
        uint32_t status = 0;
        iwm_send_binding(sc, observer7265.boundPhy, observer7265.boundIs2GHz,
            IWM_FW_CTXT_ACTION_MODIFY, observer7265.boundStaMac, IWM_FW_CTXT_INVALID, &status);
        if (sc->sc_generation == genBefore) {
            struct iwm_mac_ctx_cmd rm = {};
            rm.id_and_color = htole32(listenMac);
            rm.action = htole32(IWM_FW_CTXT_ACTION_REMOVE);
            iwm_send_cmd_pdu(sc, IWM_MAC_CONTEXT_CMD, 0, sizeof(rm), &rm);
        }
        if (sc->sc_generation == genBefore) {
            struct iwm_sf_cfg_cmd sf_cmd = {};
            sf_cmd.state = htole32(IWM_SF_INIT_OFF);
            iwm_fill_sf_command(sc, &sf_cmd, NULL);
            iwm_send_cmd_pdu(sc, IWM_REPLY_SF_CFG_CMD, 0, sizeof(sf_cmd), &sf_cmd);
        }
    }
    observer7265.listenAttempted = 0;
    observer7265.runTicks = 0;
}

void ItlIwm::iwm_monterey_listen_task(void *arg)
{
    ItlIwm *that = static_cast<ItlIwm *>(arg);
    if (!that)
        return;
    struct iwm_softc *sc = &that->com;
    auto *ctl = that->getController();
    struct ieee80211com *ic = &sc->sc_ic;
    int s = splnet();

    const int cmdCtl = __atomic_exchange_n(&that->observer7265.pendingCtl, 0, __ATOMIC_ACQ_REL);
    if (cmdCtl != 0) {
        that->observer7265.lastAppliedCtl = cmdCtl;
        if (ctl)
            ctl->setProperty("ITL7265LastCtl", (uint32_t)cmdCtl, 32);
        if (cmdCtl == 10) {
            that->iwm_monterey_leave(sc);
            that->iwm_monterey_standalone_leave(sc);
            that->observer7265.listenDisabled = true;
            that->observer7265.standaloneEnabled = false;
            if (ctl) {
                ctl->setProperty("ITL7265ListenState", "disabled");
                ctl->setProperty("ITL7265StandaloneState", "disabled");
                ctl->setProperty("ITL7265TxState", "disabled");
            }
            splx(s);
            return;
        } else if (cmdCtl == 50) {
            that->iwm_monterey_standalone_leave(sc);
            that->observer7265.standaloneEnabled = false;
            if (ctl)
                ctl->setProperty("ITL7265StandaloneState", "disabled");
            splx(s);
            return;
        } else if (cmdCtl == 71 || cmdCtl == 72) {
            // Live switch TX queue: 71 = qid 17 (AC 3168 style), 72 = qid 2 (monitor inject).
            that->iwm_monterey_standalone_leave(sc);
            that->observer7265.txQid = (cmdCtl == 71) ? (IWM_FIRST_AGG_TX_QUEUE + 7) : IWM_DQA_INJECT_MONITOR_QUEUE;
            that->observer7265.standaloneEnabled = true;
            that->observer7265.standaloneLatched = false;
            that->observer7265.standaloneLatchPublished = false;
            that->observer7265.txDisabled = false;
            splx(s);
            that->iwm_monterey_standalone_task(that);
            return;
        } else if (cmdCtl == 60 || cmdCtl == 61 || cmdCtl == 63) {
            // Native OpenBSD iwm IEEE80211_M_MONITOR / IEEE80211_M_STA switch via stop+init.
            struct _ifnet *ifp = IC2IFP(ic);
            that->iwm_monterey_leave(sc);
            that->iwm_monterey_standalone_leave(sc);
            that->observer7265.listenDisabled = true;
            that->observer7265.standaloneEnabled = false;
            if (cmdCtl == 60) {
                ic->ic_opmode = IEEE80211_M_STA;
            } else {
                const uint8_t targetCh = (cmdCtl == 63) ? 6 : 149;
                ic->ic_opmode = IEEE80211_M_MONITOR;
                ic->ic_ibss_chan = &ic->ic_channels[targetCh];
                that->observer7265.standaloneChan = targetCh;
            }
            if ((ifp->if_flags & (IFF_UP | IFF_RUNNING)) == (IFF_UP | IFF_RUNNING)) {
                that->iwm_stop(ifp);
                that->iwm_init(ifp);
            }
            if (ctl) {
                ctl->setProperty("ITL7265StandaloneState",
                    cmdCtl == 60 ? "native-sta" : (cmdCtl == 63 ? "native-monitor-ch6" : "native-monitor-ch149"));
                ctl->setProperty("ITL7265StandaloneChan", (uint32_t)that->observer7265.standaloneChan, 32);
            }
            splx(s);
            return;
        } else if (cmdCtl >= 51 && cmdCtl <= 57) {
            that->iwm_monterey_standalone_leave(sc);
            that->observer7265.standaloneEnabled = true;
            that->observer7265.standaloneLatched = false;
            that->observer7265.standaloneLatchPublished = false;
            that->observer7265.standaloneAttempted = 0;
            that->observer7265.standaloneTicks = 3;
            that->observer7265.txDisabled = (cmdCtl == 56 || cmdCtl == 57);
            that->observer7265.promiscEnabled = (cmdCtl == 52 || cmdCtl == 54);
            that->observer7265.standaloneChan =
                (cmdCtl == 53 || cmdCtl == 54 || cmdCtl == 57) ? 6 : (cmdCtl == 55 ? 44 : 149);
            splx(s);
            that->iwm_monterey_standalone_task(that);
            return;
        } else if (cmdCtl == 30) {
            that->observer7265.txDisabled = true;
            that->observer7265.txReady = false;
            if (ctl)
                ctl->setProperty("ITL7265TxState", "disabled");
            splx(s);
            return;
        } else if (cmdCtl == 31) {
            that->observer7265.txDisabled = false;
            if (that->observer7265.listenActive || that->observer7265.standaloneStaOk) {
                that->observer7265.txGen = sc->sc_generation;
                that->observer7265.txReady = true;
                if (ctl)
                    ctl->setProperty("ITL7265TxState", "active");
            }
            splx(s);
            return;
        } else if ((cmdCtl >= 91 && cmdCtl <= 95) || cmdCtl == 97) {
            // Live switch standalone MAC mode:
            // 91=LISTENER+AWDL_BSSID, 92=IBSS, 93=IBSS+PROMISC, 94=BSS_STA(+AWDL mcast),
            // 95=LISTENER(+promisc), 97=P2P_GO probe. (96 removed: FW rejects IN_PROBE_REQUEST on BSS_STA with 0x0EE8.)
            that->iwm_monterey_standalone_leave(sc);
            if (cmdCtl == 95)
                that->observer7265.standaloneMacMode = 0U;
            else if (cmdCtl == 97)
                that->observer7265.standaloneMacMode = 6U;
            else
                that->observer7265.standaloneMacMode = (uint32_t)(cmdCtl - 90);
            that->observer7265.standaloneEnabled = true;
            that->observer7265.standaloneLatched = false;
            that->observer7265.standaloneLatchPublished = false;
            that->observer7265.standaloneAttempted = 0;
            that->observer7265.standaloneTicks = 3;
            that->observer7265.txDisabled = false;
            if (ctl)
                ctl->setProperty("ITL7265StandaloneMacMode", that->observer7265.standaloneMacMode, 32);
            splx(s);
            that->iwm_monterey_standalone_task(that);
            return;
        } else if (cmdCtl == 89 || cmdCtl == 90) {
            const bool shortBudget = cmdCtl == 89;
            __atomic_store_n(&that->observer7265.shortUnicastBudget, shortBudget, __ATOMIC_RELAXED);
            if (ctl)
                ctl->setProperty("ITL7265ShortUnicastBudget", shortBudget);
            splx(s);
            return;
        } else if (cmdCtl >= 86 && cmdCtl <= 88) {
            const unsigned antenna = cmdCtl == 86 ? 0 : (cmdCtl == 87 ? IWM_ANT_A : IWM_ANT_B);
            __atomic_store_n(&that->observer7265.antennaOverride, antenna, __ATOMIC_RELAXED);
            if (ctl)
                ctl->setProperty("ITL7265AntennaOverride", (uint32_t)antenna, 32);
            splx(s);
            return;
        } else if (cmdCtl == 84 || cmdCtl == 85) {
            const bool enabled = cmdCtl == 84;
            __atomic_store_n(&gItl7265PeerPacing, enabled, __ATOMIC_RELAXED);
            if (ctl)
                ctl->setProperty("ITL7265PeerPacing", enabled);
            splx(s);
            return;
        } else if (cmdCtl == 103 || cmdCtl == 104) {
            // Live switch EDCA BE TXOP burst: 103=3008us, 104=0us (off).
            const uint16_t txop = cmdCtl == 103 ? 3008U : 0U;
            __atomic_store_n(&that->observer7265.edcaTxopUS, txop, __ATOMIC_RELAXED);
            that->iwm_monterey_standalone_leave(sc);
            that->observer7265.standaloneEnabled = true;
            that->observer7265.standaloneLatched = false;
            that->observer7265.standaloneLatchPublished = false;
            that->observer7265.standaloneAttempted = 0;
            that->observer7265.standaloneTicks = 3;
            that->observer7265.txDisabled = false;
            if (ctl)
                ctl->setProperty("ITL7265EdcaTxopUS", (uint32_t)txop, 32);
            splx(s);
            that->iwm_monterey_standalone_task(that);
            return;
        } else if (cmdCtl == 105 || cmdCtl == 106) {
            // Live toggle RX Block Ack (A-MPDU receive): 105=on, 106=off.
            const bool en = cmdCtl == 105 && !that->observer7265.baQuarantined &&
                that->observer7265.baCommandFailedGen != sc->sc_generation;
            that->observer7265.rxBaEnabled = en;
            if (en)
                that->observer7265.rxBaFaulted = false;
            if (ctl)
                ctl->setProperty("ITL7265RxBaEnabled", (uint32_t)(en ? 1 : 0), 32);
            splx(s);
            return;
        } else if (cmdCtl == 107 || cmdCtl == 108) {
            // Live toggle TX Block Ack (A-MPDU upload): 107=on, 108=off.
            const bool en = cmdCtl == 107 && !that->observer7265.baQuarantined &&
                that->observer7265.baCommandFailedGen != sc->sc_generation;
            that->observer7265.txBaEnabled = en;
            if (en) {
                that->observer7265.txBaFaulted = false;
                that->observer7265.txBaAttempts = 0;
            } else {
                that->iwm_monterey_tx_ba_teardown(sc, true);
            }
            if (ctl) {
                ctl->setProperty("ITL7265TxBaEnabled", (uint32_t)(en ? 1 : 0), 32);
                ctl->setProperty("ITL7265TxBaState", en ? "idle" : "disabled");
            }
            splx(s);
            return;
        } else if (cmdCtl == 111 || cmdCtl == 112) {
            // Keep old control numbers harmless on firmware affected by 0xEDC.
            bool enable = cmdCtl == 111;
            auto setEnabled = [](OSObject *, void *arg0, void *flag, void *, void *) -> IOReturn {
                auto &state = static_cast<ItlIwm *>(arg0)->observer7265;
                state.txAmsdu.setEnabled(*static_cast<bool *>(flag));
                *static_cast<bool *>(flag) = state.txAmsdu.isEnabled();
                return kIOReturnSuccess;
            };
            if (that->getMainCommandGate()->runAction(setEnabled, that, &enable) == kIOReturnSuccess && ctl)
                ctl->setProperty("ITL7265TxAmsduEnabled", (uint32_t)enable, 32);
            splx(s);
            return;
        } else if (cmdCtl == 109 || cmdCtl == 110) {
            // Live toggle TX BA rate mode: 109=LQ_CMD + STA_RATE (FW auto-stepping), 110=explicit rate_n_flags.
            const bool useLq = cmdCtl == 109;
            that->observer7265.txBaUseLqTable = useLq;
            if (ctl)
                ctl->setProperty("ITL7265TxBaUseLq", (uint32_t)(useLq ? 1 : 0), 32);
            splx(s);
            return;
        } else if (cmdCtl >= 100 && cmdCtl <= 102) {
            // Live switch standalone 5 GHz PHY width: 100=20MHz, 101=40MHz, 102=80MHz.
            const uint32_t bw = cmdCtl == 102 ? 80U : (cmdCtl == 101 ? 40U : 20U);
            __atomic_store_n(&that->observer7265.standalonePhyBw, bw, __ATOMIC_RELAXED);
            that->iwm_monterey_standalone_leave(sc);
            that->observer7265.standaloneEnabled = true;
            that->observer7265.standaloneLatched = false;
            that->observer7265.standaloneLatchPublished = false;
            that->observer7265.standaloneAttempted = 0;
            that->observer7265.standaloneTicks = 3;
            that->observer7265.txDisabled = false;
            if (ctl)
                ctl->setProperty("ITL7265PhyBw", bw, 32);
            splx(s);
            that->iwm_monterey_standalone_task(that);
            return;
        } else if (cmdCtl >= 73 && cmdCtl <= 78) {
            // Live switch unicast TX PHY mode:
            // 73=Auto-Adaptive (24M ctrl + 36M..867M VHT ladder),
            // 78=HT-MCS7-20M (72M), 77=HT-MCS15-20M-2x2 (144M), 76=HT-MCS15-40M-2x2 (300M),
            // 75=VHT-MCS8-20M-2x2 (173M), 74=VHT-MCS9-80M-2x2 (867M).
            const uint32_t mode = (uint32_t)(79 - cmdCtl);
            __atomic_store_n(&that->observer7265.unicastTxMode, mode, __ATOMIC_RELAXED);
            if (mode == 6U) {
                __atomic_store_n(&that->observer7265.autoRateStep, 3U, __ATOMIC_RELAXED);
                that->observer7265.autoRateCleanStreak = 0;
                that->observer7265.autoRateFailStreak = 0;
            }
            if (ctl)
                ctl->setProperty("ITL7265TxMode", mode, 32);
            splx(s);
            return;
        } else if (cmdCtl >= 79 && cmdCtl <= 83) {
            const unsigned rate = cmdCtl == 79 ? 36 : (cmdCtl == 80 ? 54 : (cmdCtl == 81 ? 6 : (cmdCtl == 82 ? 12 : 24)));
            __atomic_store_n(&that->observer7265.unicastTxMode, 0U, __ATOMIC_RELAXED);
            __atomic_store_n(&that->observer7265.unicastRateMbps, rate, __ATOMIC_RELAXED);
            if (ctl) {
                ctl->setProperty("ITL7265TxMode", (uint32_t)0, 32);
                ctl->setProperty("ITL7265UnicastRateMbps", (uint32_t)rate, 32);
            }
            splx(s);
            return;
        } else if (cmdCtl == 40) {
            const bool canTx = that->observer7265.txReady &&
                (that->observer7265.standaloneActive ||
                 (ic->ic_state == IEEE80211_S_RUN && ic->ic_bss &&
                  ic->ic_bss->ni_chan && ic->ic_bss->ni_chan != IEEE80211_CHAN_ANYC));
            if (canTx) {
                uint8_t frame[48] = {};
                frame[0] = 0xd0; // Action frame
                memset(&frame[4], 0xff, 6); // DA = broadcast
                IEEE80211_ADDR_COPY(&frame[10], that->observer7265.awdlAddr);
                static constexpr uint8_t awdlBssid[] = {0x00, 0x25, 0x00, 0xff, 0x94, 0x73};
                IEEE80211_ADDR_COPY(&frame[16], awdlBssid);
                frame[24] = 0x7f; // Vendor-specific action
                frame[25] = 0x00; frame[26] = 0x17; frame[27] = 0xf2; // Apple OUI
                frame[28] = 0x08; // AWDL type
                frame[29] = 0x10; // version 1.0
                frame[30] = 0x00; // PSF subtype
                unsigned int maxChunks = 1;
                mbuf_t tx = nullptr;
                if (mbuf_allocpacket(MBUF_DONTWAIT, sizeof(frame), &maxChunks, &tx) == 0 && tx) {
                    memcpy(mbuf_data(tx), frame, sizeof(frame));
                    mbuf_setlen(tx, sizeof(frame));
                    mbuf_pkthdr_setlen(tx, sizeof(frame));
                    that->montereyAwdlTxSubmit(tx);
                }
            }
            splx(s);
            return;
        } else if (cmdCtl == 11 || cmdCtl == 12 || cmdCtl == 21 || cmdCtl == 22) {
            that->iwm_monterey_leave(sc);
            that->observer7265.listenDisabled = false;
            that->observer7265.faultLatched = false;
            that->observer7265.faultPublished = false;
            that->observer7265.fallbackAnnounced = false;
            that->observer7265.listenMode = (cmdCtl == 21 || cmdCtl == 22) ? 1U : 0U;
            that->observer7265.promiscEnabled = (cmdCtl == 12 || cmdCtl == 22);
            if (that->observer7265.listenMode == 0)
                that->observer7265.dualMacFailed = false;
            else
                that->observer7265.singleMacFailed = false;
            that->observer7265.listenAttempted = 1;
            if (ctl) {
                ctl->setProperty("ITL7265ListenMode", that->observer7265.listenMode, 32);
                ctl->setProperty("ITL7265Promisc", (uint32_t)(that->observer7265.promiscEnabled ? 1 : 0), 32);
            }
        }
    }

    if (that->observer7265.faultLatched) {
        if (ctl) {
            ctl->setProperty("ITL7265ListenState", "fault-latched");
            ctl->setProperty("ITL7265TxState", "fault-latched");
        }
        splx(s);
        return;
    }
    if ((sc->sc_flags & IWM_FLAG_SHUTDOWN) || ic->ic_state != IEEE80211_S_RUN ||
        !ic->ic_bss || !ic->ic_bss->ni_associd) {
        if (ctl)
            ctl->setProperty("ITL7265ListenState", "skipped-not-run");
        splx(s);
        return;
    }
    struct iwm_node *in = (struct iwm_node *)ic->ic_bss;
    if (!in->in_phyctxt || !in->in_phyctxt->channel) {
        if (ctl)
            ctl->setProperty("ITL7265ListenState", "skipped-no-phy");
        splx(s);
        return;
    }

    const uint32_t staMac = IWM_FW_CMD_ID_AND_COLOR(in->in_id, in->in_color);
    const uint32_t listenMac = IWM_FW_CMD_ID_AND_COLOR(1, 0);
    const uint32_t phy = IWM_FW_CMD_ID_AND_COLOR(in->in_phyctxt->id, in->in_phyctxt->color);
    const bool is2GHz = IEEE80211_IS_CHAN_2GHZ(in->in_phyctxt->channel);
    const uint32_t ch = ieee80211_chan2ieee(ic, in->in_phyctxt->channel);
    if (that->observer7265.standaloneActive || that->observer7265.standaloneStaOk)
        that->iwm_monterey_standalone_leave(sc);

    const int genBefore = sc->sc_generation;

    uint8_t awdlAddr[6];
    if (!ctl || !itlMontereyCopyAwdlAddress(ctl, awdlAddr)) {
        IEEE80211_ADDR_COPY(awdlAddr, ic->ic_myaddr);
        awdlAddr[0] |= 0x02;
    }
    IEEE80211_ADDR_COPY(that->observer7265.awdlAddr, awdlAddr);
    IEEE80211_ADDR_COPY(that->observer7265.listenBssid, ic->ic_bss->ni_bssid);
    that->observer7265.listenGen = genBefore;
    that->observer7265.boundPhy = phy;
    that->observer7265.boundStaMac = staMac;
    that->observer7265.boundIs2GHz = is2GHz;
    that->observer7265.listenActive = false;
    that->observer7265.singleMacActive = false;
    that->observer7265.txReady = false;
    that->observer7265.txGen = -1;

    if (that->observer7265.listenMode == 1) {
        // Single-MAC fallback/mode: modify the existing STA MAC filter_flags in place
        // (zero extra MAC context, zero BINDING_CONTEXT_CMD).
        that->observer7265.singleMacActive = true;
        const int smErr = that->iwm_mac_ctxt_cmd(sc, in, IWM_FW_CTXT_ACTION_MODIFY, 1);
        const uint32_t reset = (sc->sc_generation != genBefore) ? 1 : 0;
        that->observer7265.singleMacErr = (uint32_t)smErr;
        if (reset) {
            that->observer7265.singleMacActive = false;
            that->iwm_monterey_fault(sc, "single-mac-reset", false);
        } else if (smErr == 0) {
            that->observer7265.listenActive = true;
            if (!that->observer7265.txDisabled) {
                that->observer7265.txGen = genBefore;
                that->observer7265.txReady = true;
            }
        } else {
            that->observer7265.singleMacActive = false;
            that->observer7265.singleMacFailed = true;
            that->observer7265.faultLatched = true;
        }
        if (ctl) {
            char macStr[24];
            snprintf(macStr, sizeof(macStr), "%02x:%02x:%02x:%02x:%02x:%02x",
                     awdlAddr[0], awdlAddr[1], awdlAddr[2], awdlAddr[3], awdlAddr[4], awdlAddr[5]);
            ctl->setProperty("ITL7265AwdlMac", macStr);
            ctl->setProperty("ITL7265ListenChannel", ch, 32);
            ctl->setProperty("ITL7265ListenMode", (uint32_t)1, 32);
            ctl->setProperty("ITL7265Promisc", (uint32_t)(that->observer7265.promiscEnabled ? 1 : 0), 32);
            ctl->setProperty("ITL7265SingleMacErr", (uint32_t)smErr, 32);
            ctl->setProperty("ITL7265ListenReset", reset, 32);
            ctl->setProperty("ITL7265DualMacFailed", (uint32_t)(that->observer7265.dualMacFailed ? 1 : 0), 32);
            if (reset) {
                ctl->setProperty("ITL7265ListenState", "single-fw-reset");
                ctl->setProperty("ITL7265TxState", "fault-latched");
            } else if (smErr != 0) {
                ctl->setProperty("ITL7265ListenState", "single-failed");
                ctl->setProperty("ITL7265TxState", "skipped");
            } else {
                ctl->setProperty("ITL7265ListenState",
                    that->observer7265.promiscEnabled ? "single-promisc" : "single-active");
                ctl->setProperty("ITL7265TxState",
                    that->observer7265.txDisabled ? "disabled" : "active");
            }
        }
        splx(s);
        return;
    }

    // Dual-MAC LISTENER mode:
    // Intel iwlwifi mvm/binding.c + mvm/sf.c: on firmware without SMART_FIFO_OFFLOAD,
    // Smart FIFO MUST be disabled (IWM_SF_UNINIT) BEFORE binding a second MAC context.
    struct iwm_sf_cfg_cmd sf_cmd = {};
    sf_cmd.state = htole32(IWM_SF_UNINIT);
    that->iwm_fill_sf_command(sc, &sf_cmd, NULL);
    const int sfErr = that->iwm_send_cmd_pdu(sc, IWM_REPLY_SF_CFG_CMD, 0, sizeof(sf_cmd), &sf_cmd);

    struct iwm_device_power_cmd pwr_cmd = {};
    const int pwrErr = (sfErr == 0 && sc->sc_generation == genBefore)
        ? that->iwm_send_cmd_pdu(sc, IWM_POWER_TABLE_CMD, 0, sizeof(pwr_cmd), &pwr_cmd)
        : -1;

    struct iwm_mac_ctx_cmd cmd = {};
    cmd.id_and_color = htole32(listenMac);
    cmd.action = htole32(IWM_FW_CTXT_ACTION_ADD);
    cmd.mac_type = htole32(IWM_FW_MAC_TYPE_LISTENER);
    cmd.tsf_id = htole32(IWM_TSF_ID_B);
    IEEE80211_ADDR_COPY(cmd.node_addr, awdlAddr);
    static constexpr uint8_t awdlBssid[] = {0x00, 0x25, 0x00, 0xff, 0x94, 0x73};
    IEEE80211_ADDR_COPY(cmd.bssid_addr, awdlBssid);
    cmd.cck_rates = htole32(is2GHz ? 0x0f : 0);
    cmd.ofdm_rates = htole32(0x15);
    cmd.short_slot = htole32(IWM_MAC_FLG_SHORT_SLOT);
    cmd.filter_flags = htole32(IWM_MAC_FILTER_IN_CONTROL_AND_MGMT |
        (that->observer7265.promiscEnabled ? IWM_MAC_FILTER_IN_PROMISC : IWM_MAC_FILTER_ACCEPT_GRP));
    constexpr struct { uint8_t ac, fifo, aifsn; uint16_t min, max; } edca[] = {
        {IWM_AC_BE, IWM_TX_FIFO_BE, 3, 15, 1023}, {IWM_AC_BK, IWM_TX_FIFO_BK, 7, 15, 1023},
        {IWM_AC_VI, IWM_TX_FIFO_VI, 2, 7, 15}, {IWM_AC_VO, IWM_TX_FIFO_VO, 2, 3, 7},
    };
    for (const auto &entry : edca) {
        auto &ac = cmd.ac[entry.ac];
        ac.cw_min = htole16(entry.min);
        ac.cw_max = htole16(entry.max);
        ac.aifsn = entry.aifsn;
        ac.fifos_mask = 1U << entry.fifo;
    }
    cmd.qos_flags = htole32(IWM_MAC_QOS_FLG_UPDATE_EDCA);

    const int macErr = (sfErr == 0 && pwrErr == 0 && sc->sc_generation == genBefore)
        ? that->iwm_send_cmd_pdu(sc, IWM_MAC_CONTEXT_CMD, 0, sizeof(cmd), &cmd)
        : -1;
    int bindErr = -1;
    uint32_t bindStatus = 0;
    if (macErr == 0 && sc->sc_generation == genBefore) {
        bindErr = that->iwm_send_binding(sc, phy, is2GHz,
            IWM_FW_CTXT_ACTION_MODIFY, staMac, listenMac, &bindStatus);
        if ((bindErr != 0 || bindStatus != 0) && sc->sc_generation == genBefore) {
            struct iwm_mac_ctx_cmd rm = {};
            rm.id_and_color = htole32(listenMac);
            rm.action = htole32(IWM_FW_CTXT_ACTION_REMOVE);
            that->iwm_send_cmd_pdu(sc, IWM_MAC_CONTEXT_CMD, 0, sizeof(rm), &rm);
        } else if (bindErr == 0 && bindStatus == 0 && sc->sc_generation == genBefore) {
            that->observer7265.listenActive = true;
            if (!that->observer7265.txDisabled) {
                that->observer7265.txGen = genBefore;
                that->observer7265.txReady = true;
            }
        }
    }

    int txQueueErr = 0;
    int txStaErr = 0;
    uint32_t txStaStatus = 1;

    const uint32_t reset = (sc->sc_generation != genBefore) ? 1 : 0;
    if (reset) {
        that->iwm_monterey_fault(sc, "listen-task-reset", false);
    } else if (sfErr != 0 || pwrErr != 0 || macErr != 0 || bindErr != 0 || bindStatus != 0) {
        // Soft rejection without firmware reset: automatically fall back to Single-MAC mode.
        if (!that->observer7265.dualMacFailed) {
            that->observer7265.dualMacFailed = true;
            that->observer7265.listenMode = 1;
            that->observer7265.listenAttempted = 0;
            that->observer7265.runTicks = 3;
        }
    }
    if (ctl) {
        char macStr[24];
        snprintf(macStr, sizeof(macStr), "%02x:%02x:%02x:%02x:%02x:%02x",
                 awdlAddr[0], awdlAddr[1], awdlAddr[2], awdlAddr[3], awdlAddr[4], awdlAddr[5]);
        ctl->setProperty("ITL7265AwdlMac", macStr);
        ctl->setProperty("ITL7265ListenChannel", ch, 32);
        ctl->setProperty("ITL7265ListenMode", that->observer7265.listenMode, 32);
        ctl->setProperty("ITL7265Promisc", (uint32_t)(that->observer7265.promiscEnabled ? 1 : 0), 32);
        ctl->setProperty("ITL7265DualMacFailed", (uint32_t)(that->observer7265.dualMacFailed ? 1 : 0), 32);
        ctl->setProperty("ITL7265SfErr", (uint32_t)sfErr, 32);
        ctl->setProperty("ITL7265PwrErr", (uint32_t)pwrErr, 32);
        ctl->setProperty("ITL7265ListenMacErr", (uint32_t)macErr, 32);
        ctl->setProperty("ITL7265ListenBindErr", (uint32_t)bindErr, 32);
        ctl->setProperty("ITL7265ListenBindStatus", bindStatus, 32);
        ctl->setProperty("ITL7265ListenReset", reset, 32);
        ctl->setProperty("ITL7265TxQueueErr", (uint32_t)txQueueErr, 32);
        ctl->setProperty("ITL7265TxStaErr", (uint32_t)txStaErr, 32);
        ctl->setProperty("ITL7265TxStaStatus", txStaStatus, 32);
        if (reset) {
            ctl->setProperty("ITL7265ListenState",
                that->observer7265.faultLatched ? "fault-latched" : "dual-reset-fallback");
            ctl->setProperty("ITL7265TxState",
                that->observer7265.faultLatched ? "fault-latched" : "fallback-pending");
        } else if (sfErr != 0) {
            ctl->setProperty("ITL7265ListenState", "sf-failed-fallback");
            ctl->setProperty("ITL7265TxState", "fallback-pending");
        } else if (pwrErr != 0) {
            ctl->setProperty("ITL7265ListenState", "pwr-failed-fallback");
            ctl->setProperty("ITL7265TxState", "fallback-pending");
        } else if (macErr != 0) {
            ctl->setProperty("ITL7265ListenState", "mac-failed-fallback");
            ctl->setProperty("ITL7265TxState", "fallback-pending");
        } else if (bindErr != 0 || bindStatus != 0) {
            ctl->setProperty("ITL7265ListenState", "bind-failed-fallback");
            ctl->setProperty("ITL7265TxState", "fallback-pending");
        } else {
            ctl->setProperty("ITL7265ListenState",
                that->observer7265.promiscEnabled ? "dual-promisc" : "dual-active");
            if (that->observer7265.txDisabled)
                ctl->setProperty("ITL7265TxState", "disabled");
            else if (that->observer7265.txReady)
                ctl->setProperty("ITL7265TxState", "active");
            else if (txQueueErr != 0)
                ctl->setProperty("ITL7265TxState", "queue-failed");
            else
                ctl->setProperty("ITL7265TxState", "sta-failed");
        }
    }
    splx(s);
}
#endif
