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
#include "AirportItlwm.hpp"
#ifdef ITL_MONTEREY_PASSIVE
#include <AWDLManagementFrame.hpp>
#include <AWDLDataFrame.hpp>
#include <AWDLLocalSchedule.hpp>
#include <AWDLPeerProbe.hpp>
#include <libkern/version.h>
extern int itlMontereyTransmitAwdlFrame(ItlHalService *hal, mbuf_t packet);
extern uint8_t itlMontereyAwdlChannel(ItlHalService *hal);
extern unsigned itlMontereyAwdlTxFreeDataSlots(ItlHalService *hal);
extern void itlMontereyAwdlSetBackpressured(ItlHalService *hal, bool backpressured);
extern bool itlMontereyPeerPacingEnabled();

static uint64_t montereyUptimeUS()
{
    uint64_t uptime = 0, ns = 0;
    clock_get_uptime(&uptime);
    absolutetime_to_nanoseconds(uptime, &ns);
    return ns / 1000;
}
#endif

#include <crypto/sha1.h>
#include <net80211/ieee80211_priv.h>
#include <net80211/ieee80211_var.h>

#define super IO80211Controller
OSDefineMetaClassAndStructors(AirportItlwm, IO80211Controller);
OSDefineMetaClassAndStructors(CTimeout, OSObject)

IO80211WorkLoop *_fWorkloop;
IOCommandGate *_fCommandGate;

bool AirportItlwm::init(OSDictionary *properties)
{
    bool ret = super::init(properties);
    awdlSyncEnable = true;
    power_state = 0;
    memset(geo_location_cc, 0, sizeof(geo_location_cc));
    return ret;
}

#define  PCI_MSI_FLAGS        2    /* Message Control */
#define  PCI_CAP_ID_MSI        0x05    /* Message Signalled Interrupts */
#define  PCI_MSIX_FLAGS        2    /* Message Control */
#define  PCI_CAP_ID_MSIX    0x11    /* MSI-X */
#define  PCI_MSIX_FLAGS_ENABLE    0x8000    /* MSI-X enable */
#define  PCI_MSI_FLAGS_ENABLE    0x0001    /* MSI feature enabled */

static void pciMsiSetEnable(IOPCIDevice *device, UInt8 msiCap, int enable)
{
    u16 control;
    
    control = device->configRead16(msiCap + PCI_MSI_FLAGS);
    control &= ~PCI_MSI_FLAGS_ENABLE;
    if (enable)
        control |= PCI_MSI_FLAGS_ENABLE;
    device->configWrite16(msiCap + PCI_MSI_FLAGS, control);
}

static void pciMsiXClearAndSet(IOPCIDevice *device, UInt8 msixCap, UInt16 clear, UInt16 set)
{
    u16 ctrl;
    
    ctrl = device->configRead16(msixCap + PCI_MSIX_FLAGS);
    ctrl &= ~clear;
    ctrl |= set;
    device->configWrite16(msixCap + PCI_MSIX_FLAGS, ctrl);
}

IOService* AirportItlwm::probe(IOService *provider, SInt32 *score)
{
    bool isMatch = false;
    super::probe(provider, score);
    UInt8 msiCap;
    UInt8 msixCap;
    IOPCIDevice* device = OSDynamicCast(IOPCIDevice, provider);
    if (!device)
        return NULL;
#ifdef ITL_MONTEREY_PASSIVE
    if (device->configRead16(kIOPCIConfigVendorID) != 0x8086 ||
        device->configRead16(kIOPCIConfigDeviceID) != 0x095b)
        return NULL;
    if (ItlIwm::iwm_match(device)) {
        isMatch = true;
        fHalService = new ItlIwm;
    }
#else
    if (ItlIwx::iwx_match(device)) {
        isMatch = true;
        fHalService = new ItlIwx;
    }
    if (!isMatch && ItlIwm::iwm_match(device)) {
        isMatch = true;
        fHalService = new ItlIwm;
    }
    if (!isMatch && ItlIwn::iwn_match(device)) {
        isMatch = true;
        fHalService = new ItlIwn;
    }
#endif
    if (isMatch) {
        device->findPCICapability(PCI_CAP_ID_MSIX, &msixCap);
        if (msixCap)
            pciMsiXClearAndSet(device, msixCap, PCI_MSIX_FLAGS_ENABLE, 0);
        device->findPCICapability(PCI_CAP_ID_MSI, &msiCap);
        if (msiCap)
            pciMsiSetEnable(device, msiCap, 1);
        if (!msiCap && !msixCap) {
            XYLog("%s No MSI cap\n", __FUNCTION__);
            fHalService->release();
            fHalService = NULL;
            return NULL;
        }
        return this;
    }
    return NULL;
}

bool AirportItlwm::configureInterface(IONetworkInterface *netif)
{
    IONetworkData *nd;
    struct _ifnet *ifp = &fHalService->get80211Controller()->ic_ac.ac_if;
    
    if (super::configureInterface(netif) == false) {
        XYLog("super failed\n");
        return false;
    }
    
    nd = netif->getParameter(kIONetworkStatsKey);
    if (!nd || !(fpNetStats = (IONetworkStats *)nd->getBuffer())) {
        XYLog("network statistics buffer unavailable?\n");
        return false;
    }
    ifp->netStat = fpNetStats;
    ether_ifattach(ifp, OSDynamicCast(IOEthernetInterface, netif));
    fpNetStats->collisions = 0;
#ifdef __PRIVATE_SPI__
    netif->configureOutputPullModel(fHalService->getDriverInfo()->getTxQueueSize(), 0, 0, IOEthernetInterface::kOutputPacketSchedulingModelNormal, 0);
#endif
    
    return true;
}

IONetworkInterface *AirportItlwm::createInterface()
{
    AirportItlwmInterface *netif = new AirportItlwmInterface;
    if (!netif)
        return NULL;
    if (!netif->init(this, fHalService)) {
        netif->release();
        return NULL;
    }
    return netif;
}

void AirportItlwm::associateSSID(uint8_t *ssid, uint32_t ssid_len, const struct ether_addr &bssid, uint32_t authtype_lower, uint32_t authtype_upper, uint8_t *key, uint32_t key_len, int key_index) 
{
    struct ieee80211com *ic = fHalService->get80211Controller();
    
    ieee80211_disable_rsn(ic);
    ieee80211_disable_wep(ic);
    
    struct ieee80211_wpaparams	 wpa;
    struct ieee80211_nwkey		 nwkey;
    bzero(&wpa, sizeof(wpa));
    bzero(&nwkey, sizeof(nwkey));
    
    memset(ic->ic_des_essid, 0, IEEE80211_NWID_LEN);
    memcpy(ic->ic_des_essid, ssid, ssid_len);
    ic->ic_des_esslen = ssid_len;
    
    bool is_zero = true;
    for (int i = 0; i < IEEE80211_ADDR_LEN; i++)
    is_zero &= bssid.octet[i] == 0;
    
    if (!is_zero) {
        IEEE80211_ADDR_COPY(ic->ic_des_bssid, bssid.octet);
        ic->ic_flags |= IEEE80211_F_DESBSSID;
    }
    else {
        memset(ic->ic_des_bssid, 0, IEEE80211_ADDR_LEN);	
        ic->ic_flags &= ~IEEE80211_F_DESBSSID;
    }

    // AUTHTYPE_WPA3_SAE AUTHTYPE_WPA3_FT_SAE
    // we don't really support WPA3, but we have announced we support WPA3 in card capability function. so we fake it as WPA2 to support some WPA2/WPA3 mix wifi connection.
    if (authtype_upper == APPLE80211_AUTHTYPE_WPA3_SAE || authtype_upper == APPLE80211_AUTHTYPE_WPA3_FT_SAE) {
        wpa.i_protos |= IEEE80211_WPA_PROTO_WPA2;
        authtype_upper |= APPLE80211_AUTHTYPE_WPA2_PSK;// hack
    }
    // AUTHTYPE_WPA3_ENTERPRISE AUTHTYPE_WPA3_FT_ENTERPRISE
    if (authtype_upper == APPLE80211_AUTHTYPE_WPA3_ENTERPRISE || authtype_upper == APPLE80211_AUTHTYPE_WPA3_FT_ENTERPRISE) {
        wpa.i_protos |= IEEE80211_WPA_PROTO_WPA2;
        authtype_upper |= APPLE80211_AUTHTYPE_WPA2;// hack
    }
    
    if (authtype_upper & (APPLE80211_AUTHTYPE_WPA | APPLE80211_AUTHTYPE_WPA_PSK | APPLE80211_AUTHTYPE_WPA2 | APPLE80211_AUTHTYPE_WPA2_PSK | APPLE80211_AUTHTYPE_SHA256_PSK | APPLE80211_AUTHTYPE_SHA256_8021X)) {
        XYLog("%s %d\n", __FUNCTION__, __LINE__);
        wpa.i_protos = IEEE80211_WPA_PROTO_WPA1 | IEEE80211_WPA_PROTO_WPA2;
    }
    
    if (authtype_upper & (APPLE80211_AUTHTYPE_WPA_PSK | APPLE80211_AUTHTYPE_WPA2_PSK | APPLE80211_AUTHTYPE_SHA256_PSK)) {
        XYLog("%s %d\n", __FUNCTION__, __LINE__);
        wpa.i_akms |= IEEE80211_WPA_AKM_PSK | IEEE80211_WPA_AKM_SHA256_PSK;
        wpa.i_enabled = 1;
        memcpy(ic->ic_psk, key, sizeof(ic->ic_psk));
        ic->ic_flags |= IEEE80211_F_PSK;
        ieee80211_ioctl_setwpaparms(ic, &wpa);
    }
    if (authtype_upper & (APPLE80211_AUTHTYPE_WPA | APPLE80211_AUTHTYPE_WPA2 | APPLE80211_AUTHTYPE_SHA256_8021X)) {
        XYLog("%s %d\n", __FUNCTION__, __LINE__);
        wpa.i_akms |= IEEE80211_WPA_AKM_8021X | IEEE80211_WPA_AKM_SHA256_8021X;	
        wpa.i_enabled = 1;
        ieee80211_ioctl_setwpaparms(ic, &wpa);
    }
    
    if (authtype_lower == APPLE80211_AUTHTYPE_SHARED) {
        XYLog("shared key authentication is not supported!\n");
        return;
    }
    
    if (authtype_upper == APPLE80211_AUTHTYPE_NONE && authtype_lower == APPLE80211_AUTHTYPE_OPEN) { // Open or WEP Open System
        if (key_len > 0) {
            XYLog("%s %d\n", __FUNCTION__, __LINE__);
            nwkey.i_wepon = IEEE80211_NWKEY_WEP;
            nwkey.i_defkid = key_index + 1;
            nwkey.i_key[key_index].i_keylen = (int)key_len;
            nwkey.i_key[key_index].i_keydat = key;
            ieee80211_ioctl_setnwkeys(ic, &nwkey);
        }
    }
}

void AirportItlwm::setPTK(const u_int8_t *key, size_t key_len) {
    struct ieee80211com *ic = fHalService->get80211Controller();
    struct ieee80211_node	* ni = ic->ic_bss;
    struct ieee80211_key *k;
    int keylen;
    
    ni->ni_rsn_supp_state = RNSA_SUPP_PTKDONE;
    
    if (ni->ni_rsncipher != IEEE80211_CIPHER_USEGROUP) {
        u_int64_t prsc;
        
        /* check that key length matches that of pairwise cipher */
        keylen = ieee80211_cipher_keylen(ni->ni_rsncipher);
        if (key_len != keylen) {
            XYLog("PTK length mismatch. expected %d, got %zu\n", keylen, key_len);
            return;
        }
        prsc = /*(gtk == NULL) ? LE_READ_6(key->rsc) :*/ 0;
        
        /* map PTK to 802.11 key */
        k = &ni->ni_pairwise_key;
        memset(k, 0, sizeof(*k));
        k->k_cipher = ni->ni_rsncipher;
        k->k_rsc[0] = prsc;
        k->k_len = keylen;
        memcpy(k->k_key, key, k->k_len);
        /* install the PTK */
        if ((*ic->ic_set_key)(ic, ni, k) != 0) {
            XYLog("setting PTK failed\n");
            return;
        }
        else
            XYLog("setting PTK successfully\n");
        ni->ni_flags &= ~IEEE80211_NODE_RSN_NEW_PTK;
        ni->ni_flags &= ~IEEE80211_NODE_TXRXPROT;
        ni->ni_flags |= IEEE80211_NODE_RXPROT;
    } else if (ni->ni_rsncipher != IEEE80211_CIPHER_USEGROUP)
        XYLog("%s: unexpected pairwise key update received from %s\n",
              ic->ic_if.if_xname, ether_sprintf(ni->ni_macaddr));
}

void AirportItlwm::setGTK(const u_int8_t *gtk, size_t key_len, u_int8_t kid, u_int8_t *rsc) {
    struct ieee80211com *ic = fHalService->get80211Controller();
    struct ieee80211_node	* ni = ic->ic_bss;
    struct ieee80211_key *k;
    int keylen;
    
    if (gtk != NULL) {
        /* check that key length matches that of group cipher */
        keylen = ieee80211_cipher_keylen(ni->ni_rsngroupcipher);
        if (key_len != keylen) {
            XYLog("GTK length mismatch. expected %d, got %zu\n", keylen, key_len);
            return;
        }
        /* map GTK to 802.11 key */
        k = &ic->ic_nw_keys[kid];
        if (k->k_cipher == IEEE80211_CIPHER_NONE || k->k_len != keylen || memcmp(k->k_key, gtk, keylen) != 0) {
            memset(k, 0, sizeof(*k));
            k->k_id = kid;    /* 0-3 */
            k->k_cipher = ni->ni_rsngroupcipher;
            k->k_flags = IEEE80211_KEY_GROUP;
            //if (gtk[6] & (1 << 2))
            //  k->k_flags |= IEEE80211_KEY_TX;
            k->k_rsc[0] = LE_READ_6(rsc);
            k->k_len = keylen;
            memcpy(k->k_key, gtk, k->k_len);
            /* install the GTK */
            if ((*ic->ic_set_key)(ic, ni, k) != 0) {
                XYLog("setting GTK failed\n");
                return;
            }
            else
                XYLog("setting GTK successfully\n");
        }
    }
    
    if (true) {
        ni->ni_flags |= IEEE80211_NODE_TXRXPROT;
#ifndef IEEE80211_STA_ONLY
        if (ic->ic_opmode != IEEE80211_M_IBSS ||
            ++ni->ni_key_count == 2)
#endif
        {
            XYLog("marking port %s valid\n",
                  ether_sprintf(ni->ni_macaddr));
            ni->ni_port_valid = 1;
            ieee80211_set_link_state(ic, LINK_STATE_UP);
            ni->ni_assoc_fail = 0;
            if (ic->ic_opmode == IEEE80211_M_STA)
                ic->ic_rsngroupcipher = ni->ni_rsngroupcipher;
        }
    }
}


bool AirportItlwm::
createMediumTables(const IONetworkMedium **primary)
{
    IONetworkMedium    *medium;
    
    OSDictionary *mediumDict = OSDictionary::withCapacity(1);
    if (mediumDict == NULL) {
        XYLog("Cannot allocate OSDictionary\n");
        return false;
    }
    
    medium = IONetworkMedium::medium(0x80, 11000000);
    IONetworkMedium::addMedium(mediumDict, medium);
    medium->release();
    if (primary) {
        *primary = medium;
    }
    
    bool result = publishMediumDictionary(mediumDict);
    if (!result)
        XYLog("Cannot publish medium dictionary!\n");

    mediumDict->release();
    return result;
}

bool AirportItlwm::start(IOService *provider)
{
    int boot_value = 0;
    if (!super::start(provider)) {
        return false;
    }
    if (!serviceMatching("AppleSMC")) {
        super::stop(provider);
        XYLog("No matching AppleSMC dictionary, failing\n");
        return false;
    }
    pciNub = OSDynamicCast(IOPCIDevice, provider);
    if (!pciNub) {
        super::stop(provider);
        return false;
    }
    pciNub->setBusMasterEnable(true);
    pciNub->setIOEnable(true);
    pciNub->setMemoryEnable(true);
    pciNub->configWrite8(0x41, 0);
    if (pciNub->requestPowerDomainState(kIOPMPowerOn,
                                        (IOPowerConnection *) getParentEntry(gIOPowerPlane), IOPMLowestState) != IOPMNoErr) {
        super::stop(provider);
        return false;
    }
    if (initPCIPowerManagment(pciNub) == false) {
        super::stop(pciNub);
        return false;
    }
    if (_fWorkloop == NULL) {
        XYLog("No _fWorkloop!!\n");
        super::stop(pciNub);
        releaseAll();
        return false;
    }
    _fCommandGate = IOCommandGate::commandGate(this, (IOCommandGate::Action)AirportItlwm::tsleepHandler);
    if (_fCommandGate == 0) {
        XYLog("No command gate!!\n");
        super::stop(pciNub);
        releaseAll();
        return false;
    }
    _fWorkloop->addEventSource(_fCommandGate);
    const IONetworkMedium *primaryMedium;
    if (!createMediumTables(&primaryMedium) ||
        !setCurrentMedium(primaryMedium) || !setSelectedMedium(primaryMedium)) {
        XYLog("setup medium fail\n");
        releaseAll();
        return false;
    }
    fHalService->initWithController(this, _fWorkloop, _fCommandGate);
    fHalService->get80211Controller()->ic_event_handler = eventHandler;
    
    if (PE_parse_boot_argn("-novht", &boot_value, sizeof(boot_value)))
        fHalService->get80211Controller()->ic_userflags |= IEEE80211_F_NOVHT;
    if (PE_parse_boot_argn("-noht40", &boot_value, sizeof(boot_value)))
        fHalService->get80211Controller()->ic_userflags |= IEEE80211_F_NOHT40;
    
    if (!fHalService->attach(pciNub)) {
        XYLog("attach fail\n");
        super::stop(pciNub);
        releaseAll();
        return false;
    }
    if (!attachInterface((IONetworkInterface **)&fNetIf, true)) {
        XYLog("attach to interface fail\n");
        fHalService->detach(pciNub);
        super::stop(pciNub);
        releaseAll();
        return false;
    }
    fWatchdogWorkLoop = IOWorkLoop::workLoop();
    if (fWatchdogWorkLoop == NULL) {
        XYLog("init watchdog workloop fail\n");
        fHalService->detach(pciNub);
        super::stop(pciNub);
        releaseAll();
        return false;
    }
    watchdogTimer = IOTimerEventSource::timerEventSource(this, OSMemberFunctionCast(IOTimerEventSource::Action, this, &AirportItlwm::watchdogAction));
    if (!watchdogTimer) {
        XYLog("init watchdog fail\n");
        fHalService->detach(pciNub);
        super::stop(pciNub);
        releaseAll();
        return false;
    }
    fWatchdogWorkLoop->addEventSource(watchdogTimer);
#ifdef ITL_MONTEREY_PASSIVE
    awdlBeaconTimer = IOTimerEventSource::timerEventSource(this,
        OSMemberFunctionCast(IOTimerEventSource::Action, this, &AirportItlwm::awdlBeaconAction));
    if (awdlBeaconTimer && _fWorkloop) {
        _fWorkloop->addEventSource(awdlBeaconTimer);
        uint64_t up = 0, ns = 0;
        clock_get_uptime(&up);
        absolutetime_to_nanoseconds(up, &ns);
        awdlEpochUS = ns / 1000;
        awdlBeaconTimer->setTimeoutMS(110);
    }
    awdlPaceTimer = IOTimerEventSource::timerEventSource(this,
        OSMemberFunctionCast(IOTimerEventSource::Action, this, &AirportItlwm::awdlPaceAction));
    if (awdlPaceTimer && _fWorkloop->addEventSource(awdlPaceTimer) != kIOReturnSuccess) {
        awdlPaceTimer->release();
        awdlPaceTimer = nullptr;
    }
#endif
    scanSource = IOTimerEventSource::timerEventSource(this, &fakeScanDone);
    _fWorkloop->addEventSource(scanSource);
    scanSource->enable();
    setLinkStatus(kIONetworkLinkValid);
    if (TAILQ_EMPTY(&fHalService->get80211Controller()->ic_ess))
        fHalService->get80211Controller()->ic_flags |= IEEE80211_F_AUTO_JOIN;
    registerService();
    fNetIf->registerService();
    return true;
}

void AirportItlwm::watchdogAction(IOTimerEventSource *timer)
{
    struct _ifnet *ifp = &fHalService->get80211Controller()->ic_ac.ac_if;
    (*ifp->if_watchdog)(ifp);
    watchdogTimer->setTimeoutMS(kWatchDogTimerPeriod);
}

void AirportItlwm::fakeScanDone(OSObject *owner, IOTimerEventSource *sender)
{
    AirportItlwm *that = (AirportItlwm *)owner;
    that->getNetworkInterface()->postMessage(APPLE80211_M_SCAN_DONE);
}

const OSString * AirportItlwm::newVendorString() const
{
    return OSString::withCString("Apple");
}

const OSString * AirportItlwm::newModelString() const
{
    return OSString::withCString(fHalService->getDriverInfo()->getFirmwareName());
}

bool AirportItlwm::initPCIPowerManagment(IOPCIDevice *provider)
{
    UInt16 reg16;

    reg16 = provider->configRead16(kIOPCIConfigCommand);

    reg16 |= ( kIOPCICommandBusMaster       |
               kIOPCICommandMemorySpace     |
               kIOPCICommandMemWrInvalidate );

    reg16 &= ~kIOPCICommandIOSpace;  // disable I/O space

    provider->configWrite16( kIOPCIConfigCommand, reg16 );
    provider->findPCICapability(kIOPCIPowerManagementCapability,
                                &pmPCICapPtr);
    if (pmPCICapPtr) {
        UInt16 pciPMCReg = provider->configRead32( pmPCICapPtr ) >> 16;
        if (pciPMCReg & kPCIPMCPMESupportFromD3Cold)
            magicPacketSupported = true;
        provider->configWrite16((pmPCICapPtr + 4), 0x8000 );
        IOSleep(10);
    }
    return true;
}

bool AirportItlwm::createWorkLoop()
{
    _fWorkloop = IO80211WorkLoop::workLoop();
    return _fWorkloop != 0;
}

IOWorkLoop *AirportItlwm::getWorkLoop() const
{
    return _fWorkloop;
}

IOReturn AirportItlwm::selectMedium(const IONetworkMedium *medium)
{
    setSelectedMedium(medium);
    return kIOReturnSuccess;
}

void AirportItlwm::stop(IOService *provider)
{
    XYLog("%s\n", __FUNCTION__);
    struct _ifnet *ifp = &fHalService->get80211Controller()->ic_ac.ac_if;
    super::stop(provider);
    disableAdapter(fNetIf);
    setLinkStatus(kIONetworkLinkValid);
    fHalService->detach(pciNub);
    ether_ifdetach(ifp);
    detachInterface(fNetIf, true);
    OSSafeReleaseNULL(fNetIf);
    releaseAll();
}

bool AirportItlwm::
setLinkStatus(UInt32 status, const IONetworkMedium * activeMedium, UInt64 speed, OSData * data)
{
    struct _ifnet *ifq = &fHalService->get80211Controller()->ic_ac.ac_if;
    if (status == currentStatus) {
        return true;
    }
    bool ret = super::setLinkStatus(status, activeMedium, speed, data);
    currentStatus = status;
    if (fNetIf) {
        if (status & kIONetworkLinkActive) {
#ifdef __PRIVATE_SPI__
            fNetIf->startOutputThread();
#endif
            getCommandGate()->runAction(setLinkStateGated, (void *)kIO80211NetworkLinkUp, (void *)0);
            fNetIf->setLinkQualityMetric(100);
        } else if (!(status & kIONetworkLinkNoNetworkChange)) {
#ifdef __PRIVATE_SPI__
            fNetIf->stopOutputThread();
            fNetIf->flushOutputQueue();
#endif
            ifq_flush(&ifq->if_snd);
            mq_purge(&fHalService->get80211Controller()->ic_mgtq);
            getCommandGate()->runAction(setLinkStateGated, (void *)kIO80211NetworkLinkDown, (void *)fHalService->get80211Controller()->ic_deauth_reason);
        }
    }
    return ret;
}

IOReturn AirportItlwm::
setLinkStateGated(OSObject *target, void *arg0, void *arg1, void *arg2, void *arg3)
{
    AirportItlwm *that = OSDynamicCast(AirportItlwm, target);
    IOReturn ret = that->getNetworkInterface()->setLinkState((IO80211LinkState)(uint64_t)arg0, (unsigned int)(uint64_t)arg1);
#ifndef ITL_MONTEREY_PASSIVE
    if (that->fAWDLInterface) {
#if __IO80211_TARGET >= __MAC_13_0
        that->fAWDLInterface->setEnabledBySystem(true);
#endif
        that->fAWDLInterface->setLinkState((IO80211LinkState)(uint64_t)arg0, (unsigned int)(uint64_t)arg1);
    }
#endif
    return ret;
}

void AirportItlwm::releaseAll()
{
#ifdef ITL_MONTEREY_PASSIVE
    if (_fWorkloop && awdlPaceTimer) {
        awdlPaceTimer->cancelTimeout();
        awdlPaceTimer->disable();
        _fWorkloop->removeEventSource(awdlPaceTimer);
        awdlPaceTimer->release();
        awdlPaceTimer = nullptr;
    }
    for (auto &entry : awdlPacedPackets) {
        if (entry.packet)
            mbuf_freem(entry.packet);
        entry = {};
    }
#endif
    if (fHalService) {
        fHalService->release();
        fHalService = NULL;
    }
    if (_fWorkloop) {
        if (_fCommandGate) {
//            _fCommandGate->disable();
            _fWorkloop->removeEventSource(_fCommandGate);
            _fCommandGate->release();
            _fCommandGate = NULL;
        }
        if (scanSource) {
            scanSource->cancelTimeout();
            scanSource->disable();
            _fWorkloop->removeEventSource(scanSource);
            scanSource->release();
            scanSource = NULL;
        }
        if (fWatchdogWorkLoop && watchdogTimer) {
            watchdogTimer->cancelTimeout();
            fWatchdogWorkLoop->removeEventSource(watchdogTimer);
            watchdogTimer->release();
            watchdogTimer = NULL;
            fWatchdogWorkLoop->release();
            fWatchdogWorkLoop = NULL;
        }
#ifdef ITL_MONTEREY_PASSIVE
        if (awdlBeaconTimer) {
            awdlBeaconTimer->cancelTimeout();
            awdlBeaconTimer->disable();
            _fWorkloop->removeEventSource(awdlBeaconTimer);
            awdlBeaconTimer->release();
            awdlBeaconTimer = NULL;
        }
#endif
        _fWorkloop->release();
        _fWorkloop = NULL;
    }
    unregistPM();
}

void AirportItlwm::free()
{
    XYLog("%s\n", __FUNCTION__);
    if (fHalService != NULL) {
        fHalService->release();
        fHalService = NULL;
    }
    if (syncFrameTemplate != NULL && syncFrameTemplateLength > 0) {
        IOFree(syncFrameTemplate, syncFrameTemplateLength);
        syncFrameTemplateLength = 0;
        syncFrameTemplate = NULL;
    }
    if (roamProfile != NULL) {
        IOFree(roamProfile, sizeof(struct apple80211_roam_profile_band_data));
        roamProfile = NULL;
    }
    if (btcProfile != NULL) {
        IOFree(btcProfile, sizeof(struct apple80211_btc_profiles_data));
        btcProfile = NULL;
    }
    super::free();
}

IOReturn AirportItlwm::enable(IONetworkInterface *netif)
{
    XYLog("%s\n", __PRETTY_FUNCTION__);
    super::enable(netif);
    _fCommandGate->enable();
    if (power_state)
        enableAdapter(netif);
    return kIOReturnSuccess;
}

IOReturn AirportItlwm::disable(IONetworkInterface *netif)
{
    XYLog("%s\n", __PRETTY_FUNCTION__);
    super::disable(netif);
    setLinkStatus(kIONetworkLinkValid);
    return kIOReturnSuccess;
}

IOReturn AirportItlwm::enableAdapter(IONetworkInterface *netif)
{
    fHalService->enable(netif);
    watchdogTimer->setTimeoutMS(kWatchDogTimerPeriod);
    watchdogTimer->enable();
    return kIOReturnSuccess;
}

void AirportItlwm::disableAdapter(IONetworkInterface *netif)
{
    watchdogTimer->cancelTimeout();
    watchdogTimer->disable();
    fHalService->disable(netif);
}

IOReturn AirportItlwm::getHardwareAddress(IOEthernetAddress *addrP)
{
    if (IEEE80211_ADDR_EQ(etheranyaddr, fHalService->get80211Controller()->ic_myaddr))
        return kIOReturnError;
    else {
        IEEE80211_ADDR_COPY(addrP, fHalService->get80211Controller()->ic_myaddr);
        return kIOReturnSuccess;
    }
}

IOReturn AirportItlwm::setHardwareAddress(const IOEthernetAddress *addrP)
{
    if (!fNetIf || !addrP)
        return kIOReturnError;
    if_setlladdr(&fHalService->get80211Controller()->ic_ac.ac_if, addrP->bytes);
    if (fHalService->get80211Controller()->ic_state > IEEE80211_S_INIT) {
        fHalService->disable(fNetIf);
        fHalService->enable(fNetIf);
    }
    return kIOReturnSuccess;
}

IOReturn AirportItlwm::getHardwareAddressForInterface(
                                               IO80211Interface *netif, IOEthernetAddress *addr)
{
    return getHardwareAddress(addr);
}

#ifdef __PRIVATE_SPI__
IOReturn AirportItlwm::outputStart(IONetworkInterface *interface, IOOptionBits options)
{
    struct _ifnet *ifp = &fHalService->get80211Controller()->ic_ac.ac_if;
    mbuf_t m = NULL;
    if (ifq_is_oactive(&ifp->if_snd))
        return kIOReturnNoResources;
    while (kIOReturnSuccess == interface->dequeueOutputPackets(1, &m)) {
        if (outputPacket(m, NULL)!= kIOReturnOutputSuccess ||
            ifq_is_oactive(&ifp->if_snd))
            return kIOReturnNoResources;
    }
    return kIOReturnSuccess;
}
#endif

UInt32 AirportItlwm::outputPacket(mbuf_t m, void *param)
{
//    XYLog("%s\n", __FUNCTION__);
    IOReturn ret = kIOReturnOutputSuccess;
    struct _ifnet *ifp = &fHalService->get80211Controller()->ic_ac.ac_if;
    
    if (fHalService->get80211Controller()->ic_state != IEEE80211_S_RUN || ifp->if_snd.queue == NULL) {
        if (m && mbuf_type(m) != MBUF_TYPE_FREE)
            freePacket(m);
        return kIOReturnOutputDropped;
    }
    if (m == NULL) {
        XYLog("%s m==NULL!!\n", __FUNCTION__);
        ifp->netStat->outputErrors++;
        ret = kIOReturnOutputDropped;
    }
    if (!(mbuf_flags(m) & MBUF_PKTHDR) ){
        XYLog("%s pkthdr is NULL!!\n", __FUNCTION__);
        ifp->netStat->outputErrors++;
        freePacket(m);
        ret = kIOReturnOutputDropped;
    }
    if (mbuf_type(m) == MBUF_TYPE_FREE) {
        XYLog("%s mbuf is FREE!!\n", __FUNCTION__);
        ifp->netStat->outputErrors++;
        ret = kIOReturnOutputDropped;
    }
    if (!ifp->if_snd.queue->lockEnqueue(m)) {
        freePacket(m);
        ret = kIOReturnOutputDropped;
    }
    (*ifp->if_start)(ifp);
    return ret;
}

UInt32 AirportItlwm::getFeatures() const
{
    return fHalService->getDriverInfo()->supportedFeatures();
}

IOReturn AirportItlwm::setPromiscuousMode(IOEnetPromiscuousMode mode)
{
    return kIOReturnSuccess;
}

IOReturn AirportItlwm::setMulticastMode(IOEnetMulticastMode mode)
{
    return kIOReturnSuccess;
}

IOReturn AirportItlwm::setMulticastList(IOEthernetAddress* addr, UInt32 len)
{
    return fHalService->getDriverController()->setMulticastList(addr, len);
}

SInt32 AirportItlwm::monitorModeSetEnabled(
                                    IO80211Interface *interface, bool enabled, UInt32 dlt)
{
    return kIOReturnSuccess;
}

bool AirportItlwm::
useAppleRSNSupplicant(IO80211Interface *interface)
{
#ifdef USE_APPLE_SUPPLICANT
    return true;
#else
    return false;
#endif
}

IOReturn AirportItlwm::getPacketFilters(const OSSymbol *group, UInt32 *filters) const
{
    IOReturn    rtn = kIOReturnSuccess;
    if (group == gIOEthernetWakeOnLANFilterGroup && magicPacketSupported)
        *filters = kIOEthernetWakeOnMagicPacket;
    else if (group == gIONetworkFilterGroup)
        *filters = kIOPacketFilterMulticast | kIOPacketFilterPromiscuous;
    else
        rtn = IOEthernetController::getPacketFilters(group, filters);
    return rtn;
}

IOReturn AirportItlwm::
tsleepHandler(OSObject* owner, void* arg0, void* arg1, void* arg2, void* arg3)
{
    AirportItlwm* dev = OSDynamicCast(AirportItlwm, owner);
    if (dev == 0)
        return kIOReturnError;
    
    if (arg1 == 0) {
        if (_fCommandGate->commandSleep(arg0, THREAD_INTERRUPTIBLE) == THREAD_AWAKENED)
            return kIOReturnSuccess;
        else
            return kIOReturnTimeout;
    } else {
        AbsoluteTime deadline;
        clock_interval_to_deadline((*(int*)arg1), kNanosecondScale, reinterpret_cast<uint64_t*> (&deadline));
        if (_fCommandGate->commandSleep(arg0, deadline, THREAD_INTERRUPTIBLE) == THREAD_AWAKENED)
            return kIOReturnSuccess;
        else
            return kIOReturnTimeout;
    }
}

static IOPMPowerState powerStateArray[kPowerStateCount] =
{
    {1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
    {1, kIOPMDeviceUsable, kIOPMPowerOn, kIOPMPowerOn, 0, 0, 0, 0, 0, 0, 0, 0}
};

void AirportItlwm::unregistPM()
{
    if (powerOffThreadCall) {
        thread_call_free(powerOffThreadCall);
        powerOffThreadCall = NULL;
    }
    if (powerOnThreadCall) {
        thread_call_free(powerOnThreadCall);
        powerOnThreadCall = NULL;
    }
}

IOReturn AirportItlwm::setPowerState(unsigned long powerStateOrdinal, IOService *policyMaker)
{
    IOReturn result = IOPMAckImplied;
    
    if (pmPowerState == powerStateOrdinal)
        return result;
    switch (powerStateOrdinal) {
        case kPowerStateOff:
            if (powerOffThreadCall) {
                retain();
                if (thread_call_enter(powerOffThreadCall))
                    release();
                result = 5000000;
            }
            break;
        case kPowerStateOn:
            if (powerOnThreadCall) {
                retain();
                if (thread_call_enter(powerOnThreadCall))
                    release();
                result = 5000000;
            }
            break;
            
        default:
            break;
    }
    return result;
}

IOReturn AirportItlwm::setWakeOnMagicPacket(bool active)
{
    magicPacketEnabled = active;
    return kIOReturnSuccess;
}

static void handleSetPowerStateOff(thread_call_param_t param0,
                             thread_call_param_t param1)
{
    AirportItlwm *self = (AirportItlwm *)param0;

    if (param1 == 0)
    {
        self->getCommandGate()->runAction((IOCommandGate::Action)
                                           handleSetPowerStateOff,
                                           (void *) 1);
    }
    else
    {
        self->setPowerStateOff();
        self->release();
    }
}

static void handleSetPowerStateOn(thread_call_param_t param0,
                            thread_call_param_t param1)
{
    AirportItlwm *self = (AirportItlwm *) param0;

    if (param1 == 0)
    {
        self->getCommandGate()->runAction((IOCommandGate::Action)
                                           handleSetPowerStateOn,
                                           (void *) 1);
    }
    else
    {
        self->setPowerStateOn();
        self->release();
    }
}

IOReturn AirportItlwm::registerWithPolicyMaker(IOService *policyMaker)
{
    IOReturn ret;
    
    pmPowerState = kPowerStateOn;
    pmPolicyMaker = policyMaker;
    
    powerOffThreadCall = thread_call_allocate(
                                            (thread_call_func_t)handleSetPowerStateOff,
                                            (thread_call_param_t)this);
    powerOnThreadCall  = thread_call_allocate(
                                            (thread_call_func_t)handleSetPowerStateOn,
                                              (thread_call_param_t)this);
    ret = pmPolicyMaker->registerPowerDriver(this,
                                             powerStateArray,
                                             kPowerStateCount);
    return ret;
}

void AirportItlwm::setPowerStateOff()
{
    XYLog("%s\n", __FUNCTION__);
    pmPowerState = kPowerStateOff;
    disableAdapter(fNetIf);
    pmPolicyMaker->acknowledgeSetPowerState();
}

void AirportItlwm::setPowerStateOn()
{
    XYLog("%s\n", __FUNCTION__);
    pmPowerState = kPowerStateOn;
    pmPolicyMaker->acknowledgeSetPowerState();
}

int AirportItlwm::
outputRaw80211Packet(IO80211Interface *interface, mbuf_t m)
{
    XYLog("%s len=%zu\n", __FUNCTION__, mbuf_len(m));
    freePacket(m);
    return kIOReturnOutputDropped;
}

UInt32 AirportItlwm::
hardwareOutputQueueDepth(IO80211Interface *interface)
{
    return 0;
}

SInt32 AirportItlwm::
performCountryCodeOperation(IO80211Interface *interface, IO80211CountryCodeOp op)
{
    return 0;
}

SInt32 AirportItlwm::
stopDMA()
{
    if (fNetIf)
        disable(fNetIf);
    return 0;
}

SInt32 AirportItlwm::
enableFeature(IO80211FeatureCode code, void *data)
{
    if (code == kIO80211Feature80211n) {
        return 0;
    }
    return 102;
}

int AirportItlwm::
outputActionFrame(OSObject *object, mbuf_t m)
{
    XYLog("%s len=%zu\n", __FUNCTION__, mbuf_len(m));
#ifdef ITL_MONTEREY_PASSIVE
    if (m && fAWDLInterface && object == (OSObject *)fAWDLInterface &&
        awdlLocalAddrValid && fHalService) {
        const size_t bodyLen = mbuf_pkthdr_len(m);
        if (bodyLen > 0 && bodyLen <= 1460) {
            const size_t totalLen = 24 + bodyLen;
            unsigned int maxChunks = 1;
            mbuf_t tx = nullptr;
            if (mbuf_allocpacket(MBUF_DONTWAIT, totalLen, &maxChunks, &tx) == 0 && tx) {
                auto *out = static_cast<uint8_t *>(mbuf_data(tx));
                memset(out, 0, 24);
                out[0] = 0xd0;
                out[1] = 0x00;
                memset(out + 4, 0xff, 6);
                memcpy(out + 10, awdlLocalAddr, 6);
                static constexpr uint8_t kAwdlBssid[6] = {0x00, 0x25, 0x00, 0xff, 0x94, 0x73};
                memcpy(out + 16, kAwdlBssid, 6);
                if (mbuf_copydata(m, 0, bodyLen, out + 24) == 0) {
                    mbuf_setlen(tx, totalLen);
                    mbuf_pkthdr_setlen(tx, totalLen);
                    itlMontereyTransmitAwdlFrame(fHalService, tx);
                } else {
                    mbuf_freem(tx);
                }
            }
        }
    }
#endif
    if (m)
        mbuf_freem(m);
    return 0;
}

int AirportItlwm::
bpfOutput80211Radio(OSObject *object, mbuf_t m)
{
    XYLog("%s len=%zu\n", __FUNCTION__, mbuf_len(m));
    mbuf_freem(m);
    return 0;
}

SInt32 AirportItlwm::
enableVirtualInterface(IO80211VirtualInterface *interface)
{
    XYLog("%s interface=%s role=%d\n", __FUNCTION__, interface->getBSDName(), interface->getInterfaceRole());
    SInt32 ret = super::enableVirtualInterface(interface);
    if (!ret) {
#if __IO80211_TARGET >= __MAC_13_0 || defined(ITL_MONTEREY_PASSIVE)
        interface->setEnabledBySystem(true);
#endif
        interface->setLinkState(kIO80211NetworkLinkUp, 0);
        interface->postMessage(APPLE80211_M_LINK_CHANGED);
        return kIOReturnSuccess;
    }
    return ret;
}

SInt32 AirportItlwm::
disableVirtualInterface(IO80211VirtualInterface *interface)
{
    XYLog("%s interface=%s role=%d\n", __FUNCTION__, interface->getBSDName(), interface->getInterfaceRole());
    SInt32 ret = super::disableVirtualInterface(interface);
    if (!ret) {
        interface->setLinkState(kIO80211NetworkLinkDown, 0);
        interface->postMessage(APPLE80211_M_LINK_CHANGED);
        return kIOReturnSuccess;
    }
    return ret;
}

IO80211VirtualInterface *AirportItlwm::
createVirtualInterface(ether_addr *ether, UInt role)
{
    if (role - 1 > 3)
        return super::createVirtualInterface(ether, role);
#ifdef ITL_MONTEREY_PASSIVE
    if (role == APPLE80211_VIF_AWDL) {
        IO80211P2PInterface *inf = new IO80211P2PInterface;
        if (inf) {
            if (inf->init(this, ether, role, "awdl")) {
                fAWDLInterface = inf;
                if (ether) {
                    memcpy(awdlLocalAddr, ether->octet, 6);
                    awdlLocalAddrValid = true;
                }
                XYLog("%s role=%d P2PInterface succeed\n", __FUNCTION__, role);
            } else {
                inf->release();
                return NULL;
            }
        }
        return inf;
    }
#endif
    IO80211VirtualInterface *inf = new IO80211VirtualInterface;
    if (inf) {
        if (inf->init(this, ether, role, role == APPLE80211_VIF_AWDL ? "awdl" : "p2p"))
            XYLog("%s role=%d succeed\n", __FUNCTION__, role);
        else {
            inf->release();
            return NULL;
        }
    }
    return inf;
}

int AirportItlwm::
bpfOutputPacket(OSObject *object, UInt dltType, mbuf_t m)
{
    XYLog("%s dltType=%d\n", __FUNCTION__, dltType);
    if (dltType == DLT_IEEE802_11_RADIO || dltType == DLT_IEEE802_11)
        return bpfOutput80211Radio(object, m);
    if (dltType == DLT_RAW)
        return outputActionFrame(object, m);
    mbuf_freem(m);
    return 1;
}

void AirportItlwm::
requestPacketTx(void *object, UInt )
{
    struct TxPacketRequest request;
    if (object == NULL)
        return;
    IO80211VirtualInterface *interface = OSDynamicCast(IO80211VirtualInterface, (OSObject *)object);
    if (interface) {
        memset(&request, 0, sizeof(request));
        if (interface->getInterfaceRole() == APPLE80211_VIF_AWDL) {
#ifdef ITL_MONTEREY_PASSIVE
            ++awdlReqTxCalls;
            uint8_t localAddr[6];
            if (!fHalService || !copyAwdlAddress(localAddr)) {
                setProperty("ITL7265ReqTxCalls", (uint32_t)awdlReqTxCalls, 32);
                return;
            }
            unsigned freeSlots = itlMontereyAwdlTxFreeDataSlots(fHalService);
            if (freeSlots == 0) {
                ++awdlReqTxBackpressure;
                itlMontereyAwdlSetBackpressured(fHalService, true);
                __atomic_store_n(&awdlTxNeedDrain, true, __ATOMIC_RELEASE);
                if (awdlPaceTimer)
                    awdlPaceTimer->setTimeoutUS(150);
                if (awdlReqTxBackpressure <= 4 || (awdlReqTxBackpressure & 0xff) == 0)
                    setProperty("ITL7265ReqTxBackpressure", (uint32_t)awdlReqTxBackpressure, 32);
                return;
            }
            static constexpr uint8_t kAwdlBssid[6] = {0x00, 0x25, 0x00, 0xff, 0x94, 0x73};
            static constexpr uint8_t kAwdlSnap[8] = {0xaa, 0xaa, 0x03, 0x00, 0x17, 0xf2, 0x08, 0x00};
            unsigned lastBatch = 0;
            unsigned lastDequeued = 0;
            for (int pass = 0; pass < 3 && freeSlots > 0; ++pass) {
                memset(&request, 0, sizeof(request));
                const unsigned batch = freeSlots < 62 ? freeSlots : 62;
                lastBatch = batch;
                request.t = batch;
                request.mU = batch;
                request.mM = batch;
                request.pkt_cnt = batch;
                request.unk2 = batch;
                request.unk3 = batch;
                request.unk4 = batch;
                interface->dequeueTxPackets(&request);
                unsigned dequeuedNow = 0;
                for (int i = 0; i < 8; ++i) {
                    mbuf_t m = request.bufs[i];
                    while (m) {
                        ++dequeuedNow;
                        ++awdlReqTxDeq;
                        mbuf_t next = mbuf_nextpkt(m);
                        mbuf_setnextpkt(m, NULL);
                        int txErr = EINVAL;
                        const size_t ethLen = mbuf_pkthdr_len(m);
                        if (ethLen >= 30 && ethLen <= 1600) {
                            uint8_t ethBuf[1600];
                            if (mbuf_copydata(m, 0, ethLen, ethBuf) == 0) {
                                if (memcmp(ethBuf + 14, kAwdlSnap, sizeof(kAwdlSnap)) == 0) {
                                    ++awdlReqTxSnap;
                                    const size_t payloadLen = ethLen - 14;
                                    const size_t totalLen = 24 + payloadLen;
                                    unsigned int maxChunks = 1;
                                    mbuf_t tx = nullptr;
                                    if (mbuf_allocpacket(MBUF_DONTWAIT, totalLen + 2, &maxChunks, &tx) == 0 && tx) {
                                        auto *out = static_cast<uint8_t *>(mbuf_data(tx));
                                        memset(out, 0, 24);
                                        out[0] = 0x08;
                                        out[1] = 0x00;
                                        memcpy(out + 4, ethBuf, 6);
                                        memcpy(out + 10, localAddr, 6);
                                        memcpy(out + 16, kAwdlBssid, 6);
                                        memcpy(out + 24, ethBuf + 14, payloadLen);
                                        mbuf_setlen(tx, totalLen);
                                        mbuf_pkthdr_setlen(tx, totalLen);
                                        txErr = transmitAwdlData(tx);
                                    } else {
                                        txErr = ENOBUFS;
                                    }
                                } else if (ethLen >= 54 && ethBuf[12] == 0x86 && ethBuf[13] == 0xdd) {
                                    ++awdlReqTxEth;
                                    const size_t ipLen = ethLen - 14;
                                    const size_t maxFrame = 24 + 16 + ipLen;
                                    unsigned int maxChunks = 1;
                                    mbuf_t tx = nullptr;
                                    if (mbuf_allocpacket(MBUF_DONTWAIT, maxFrame, &maxChunks, &tx) == 0 && tx) {
                                        auto *out = static_cast<uint8_t *>(mbuf_data(tx));
                                        memset(out, 0, 24);
                                        out[0] = 0x08;
                                        out[1] = 0x00;
                                        memcpy(out + 4, ethBuf, 6);
                                        memcpy(out + 10, localAddr, 6);
                                        memcpy(out + 16, kAwdlBssid, 6);
                                        size_t payloadWritten = 0;
                                        if (ItlAWDL::buildIPv6DataPayload(ethBuf + 14, ipLen, awdlDataSeq++,
                                                out + 24, maxFrame - 24, &payloadWritten) == ItlAWDL::BuildResult::Ready) {
                                            mbuf_setlen(tx, 24 + payloadWritten);
                                            mbuf_pkthdr_setlen(tx, 24 + payloadWritten);
                                            txErr = transmitAwdlData(tx);
                                        } else {
                                            mbuf_freem(tx);
                                        }
                                    } else {
                                        txErr = ENOBUFS;
                                    }
                                } else {
                                    ++awdlReqTxDrop;
                                }
                            } else {
                                ++awdlReqTxDrop;
                            }
                        } else {
                            ++awdlReqTxDrop;
                        }
                        interface->reportTransmitStatus(m, txErr ? kIOReturnError : kIOReturnSuccess, NULL);
                        m = next;
                    }
                }
                lastDequeued = dequeuedNow;
                if (dequeuedNow < batch)
                    break;
                freeSlots = itlMontereyAwdlTxFreeDataSlots(fHalService);
            }
            if (awdlReqTxCalls <= 4 || (awdlReqTxCalls & 0x3ff) == 0) {
                setProperty("ITL7265ReqTxCalls", (uint32_t)awdlReqTxCalls, 32);
                setProperty("ITL7265ReqTxDeq", (uint32_t)awdlReqTxDeq, 32);
                setProperty("ITL7265ReqTxSnap", (uint32_t)awdlReqTxSnap, 32);
                setProperty("ITL7265ReqTxEth", (uint32_t)awdlReqTxEth, 32);
                setProperty("ITL7265ReqTxDrop", (uint32_t)awdlReqTxDrop, 32);
            }
            if (lastBatch > 0 && lastDequeued >= lastBatch) {
                const unsigned remSlots = itlMontereyAwdlTxFreeDataSlots(fHalService);
                if (remSlots == 0) {
                    itlMontereyAwdlSetBackpressured(fHalService, true);
                    __atomic_store_n(&awdlTxNeedDrain, true, __ATOMIC_RELEASE);
                    if (awdlPaceTimer)
                        awdlPaceTimer->setTimeoutUS(150);
                } else {
                    __atomic_store_n(&awdlTxNeedDrain, true, __ATOMIC_RELEASE);
                    if (awdlPaceTimer)
                        awdlPaceTimer->setTimeoutUS(50);
                }
            }
#endif
        }
    }
}

#ifdef ITL_MONTEREY_PASSIVE
void AirportItlwm::wakeAwdlTx()
{
    __atomic_store_n(&awdlTxNeedDrain, true, __ATOMIC_RELEASE);
    if (awdlPaceTimer)
        awdlPaceTimer->setTimeoutUS(50);
}

void itlMontereyWakeAwdlTx(IOEthernetController *owner)
{
    if (auto *airport = OSDynamicCast(AirportItlwm, owner))
        airport->wakeAwdlTx();
}

bool AirportItlwm::copyAwdlAddress(uint8_t out[6])
{
    if (!out)
        return false;
    if (fAWDLInterface) {
        ifnet_t ifp = fAWDLInterface->getIfnet();
        if (ifp && ifnet_lladdr_copy_bytes(ifp, out, 6) == 0) {
            bool nonZero = false;
            for (int i = 0; i < 6; ++i)
                nonZero |= (out[i] != 0);
            if (nonZero) {
                memcpy(awdlLocalAddr, out, 6);
                awdlLocalAddrValid = true;
                return true;
            }
        }
    }
    if (!awdlLocalAddrValid)
        return false;
    memcpy(out, awdlLocalAddr, 6);
    return true;
}

void AirportItlwm::noteAwdlPeerTiming(const uint8_t *frame, size_t length, uint8_t channel)
{
    if (!_fWorkloop || !_fWorkloop->inGate() || !channel)
        return;
    ItlAWDL::PeerSyncInfo info{};
    if (!ItlAWDL::peerSyncFromAction(frame, length, &info))
        return;
    const auto *address = frame + 10;
    if (address[0] & 1)
        return;
    auto *slot = &awdlPeerTiming[0];
    for (auto &peer : awdlPeerTiming) {
        if (peer.schedule.valid && memcmp(peer.address, address, 6) == 0) {
            slot = &peer;
            break;
        }
        if (peer.schedule.heardUS < slot->schedule.heardUS)
            slot = &peer;
    }
    if (memcmp(slot->address, address, 6)) {
        slot->schedule.reset();
        slot->schedule.assumeZero = true;
        memcpy(slot->address, address, 6);
    }
    const auto now = montereyUptimeUS();
    slot->schedule.note(info, now, channel);
    slot->schedule.notePeerFrame(now, channel);
    ++awdlPaceScheduleSamples;
    if (awdlPaceScheduleSamples == 1 || awdlPaceScheduleSamples % 16 == 0)
        setProperty("ITL7265PeerTimingSamples", (uint32_t)awdlPaceScheduleSamples, 32);
}

int AirportItlwm::transmitAwdlData(mbuf_t packet)
{
    if (!itlMontereyPeerPacingEnabled() || !awdlPaceTimer || !_fWorkloop ||
        !_fWorkloop->inGate() || mbuf_len(packet) < 24)
        return itlMontereyTransmitAwdlFrame(fHalService, packet);
    const auto *address = static_cast<const uint8_t *>(mbuf_data(packet)) + 4;
    if (address[0] & 1)
        return itlMontereyTransmitAwdlFrame(fHalService, packet);
    const auto now = montereyUptimeUS();
    const auto channel = itlMontereyAwdlChannel(fHalService);
    for (const auto &peer : awdlPeerTiming) {
        if (!peer.schedule.valid || memcmp(peer.address, address, 6))
            continue;
        const auto wait = ItlMonterey::peerWaitUS(peer.schedule, now, channel);
        if (!wait)
            break;
        for (auto &entry : awdlPacedPackets) {
            if (entry.packet)
                continue;
            entry = {packet, now + wait, channel};
            ++awdlPaceQueued;
            armAwdlPaceTimer(now);
            return 0;
        }
        break;
    }
    return itlMontereyTransmitAwdlFrame(fHalService, packet);
}

void AirportItlwm::armAwdlPaceTimer(uint64_t nowUS)
{
    uint64_t due = UINT64_MAX;
    for (const auto &entry : awdlPacedPackets) {
        if (entry.packet && entry.dueUS < due)
            due = entry.dueUS;
    }
    if (due != UINT64_MAX && awdlPaceTimer)
        awdlPaceTimer->setTimeoutUS(due > nowUS ? uint32_t(due - nowUS) : 1);
}

void AirportItlwm::awdlPaceAction(IOTimerEventSource *timer)
{
    const auto now = montereyUptimeUS();
    const auto channel = fHalService ? itlMontereyAwdlChannel(fHalService) : 0;
    const bool enabled = itlMontereyPeerPacingEnabled();
    for (auto &entry : awdlPacedPackets) {
        if (!entry.packet || (enabled && entry.channel == channel && entry.dueUS > now))
            continue;
        auto packet = entry.packet;
        const auto originalChannel = entry.channel;
        entry = {};
        if (!channel || channel != originalChannel) {
            mbuf_freem(packet);
            ++awdlPaceDropped;
        } else if (!itlMontereyTransmitAwdlFrame(fHalService, packet)) {
            ++awdlPaceSubmitted;
        } else {
            ++awdlPaceDropped;
        }
    }
    setProperty("ITL7265PaceQueued", (uint32_t)awdlPaceQueued, 32);
    setProperty("ITL7265PaceSubmitted", (uint32_t)awdlPaceSubmitted, 32);
    setProperty("ITL7265PaceDropped", (uint32_t)awdlPaceDropped, 32);
    if (timer == awdlPaceTimer)
        armAwdlPaceTimer(montereyUptimeUS());
    if (fAWDLInterface && fHalService &&
        __atomic_exchange_n(&awdlTxNeedDrain, false, __ATOMIC_ACQ_REL) &&
        itlMontereyAwdlTxFreeDataSlots(fHalService) > 0) {
        requestPacketTx(fAWDLInterface, 0);
    }
}

IOReturn AirportItlwm::storeNativeMI(IO80211VirtualInterface *interface,
                                    const uint8_t *request, bool unicast)
{
    if (interface != fAWDLInterface || !awdlBeaconTimer || strcmp(osversion, "21H1320"))
        return kIOReturnSuccess;
    if (unicast && !ItlMonterey::individualMIPeer(request + 4))
        return kIOReturnSuccess; // 149 also carries requests other than a targeted MI.

    // Both offsets were checked against the 21H1320 IO80211FamilyLegacy.
    // Read the in-object buffer, never dereference a pointer from the ioctl.
    OSMetaClassBase *manager = nullptr;
    memcpy(&manager, reinterpret_cast<const uint8_t *>(interface) + 0xb8, sizeof(manager));
    if (!manager || !manager->metaCast("IO80211AWDLPeerManager"))
        return kIOReturnSuccess;
    const auto *object = reinterpret_cast<const uint8_t *>(manager);
    const auto *templateBytes = object + 0x5660;
    uint32_t managerLength = 0;
    memcpy(&managerLength, object + 0x5b10, sizeof(managerLength));
    const auto length = ItlMonterey::nativeMILength(
        request, ItlMonterey::kMIRequestBytes, reinterpret_cast<uintptr_t>(templateBytes), managerLength);
    if (!length || !ItlAWDL::masterIndicationWellFormed(templateBytes, length)) {
        ++awdlMIRejected;
        setProperty("ITL7265NativeMIRejected", (uint32_t)awdlMIRejected, 32);
        return kIOReturnSuccess;
    }
    if (unicast) {
        memcpy(awdlUnicastMI, templateBytes, length);
        memcpy(awdlUnicastMIPeer, request + 4, 6);
        awdlUnicastMILength = length;
        awdlUnicastMIExpiresUS = montereyUptimeUS() + 250000;
        setProperty("ITL7265UnicastMICaptured", (uint32_t)++awdlUnicastMICaptured, 32);
        awdlBeaconTimer->setTimeoutUS(1000);
    } else {
        memcpy(awdlBroadcastMI, templateBytes, length);
        awdlBroadcastMILength = length;
        setProperty("ITL7265BroadcastMICaptured", (uint32_t)++awdlBroadcastMICaptured, 32);
        setProperty("ITL7265BroadcastMITemplateLen", (uint32_t)length, 32);
    }
    return kIOReturnSuccess;
}

void AirportItlwm::awdlBeaconAction(IOTimerEventSource *timer)
{
    if (fAWDLInterface && fHalService &&
        __atomic_exchange_n(&awdlTxNeedDrain, false, __ATOMIC_ACQ_REL) &&
        itlMontereyAwdlTxFreeDataSlots(fHalService) > 0) {
        requestPacketTx(fAWDLInterface, 0);
    }
    if (fAWDLInterface) {
        using Cache = ItlAWDL::PeerCacheRequests;
        constexpr UInt peerCacheEvent = 51;
        Cache::Indication indication{};
        bool changed = false;
        for (unsigned count = 0; count < Cache::kIndications && awdlPeerCache.next(&indication); ++count) {
            uint8_t response[Cache::kControlBytes];
            Cache::control(indication, response);
            if (fAWDLInterface->reportDataPathEvents(peerCacheEvent, response, sizeof(response)) == kIOReturnSuccess)
                ++awdlPeerCachePosted;
            else
                ++awdlPeerCachePostFailed;
            changed = true;
        }
        if (changed) {
            setProperty("ITL7265PeerCachePosted", (uint32_t)awdlPeerCachePosted, 32);
            setProperty("ITL7265PeerCachePostFailed", (uint32_t)awdlPeerCachePostFailed, 32);
        }
    }

    if (fAWDLInterface && fHalService && awdlSyncEnable &&
        syncFrameTemplate && syncFrameTemplateLength > 0 && syncFrameTemplateLength <= 1400) {
        const uint8_t ch = itlMontereyAwdlChannel(fHalService);
        if (ch != 0) {
            uint8_t addr[6];
            if (ItlAWDL::fixedScheduleChannel(ch) && copyAwdlAddress(addr)) {
                uint64_t up = 0, ns = 0;
                clock_get_uptime(&up);
                absolutetime_to_nanoseconds(up, &ns);
                const uint64_t nowUS = ns / 1000;
                if (nowUS >= awdlEpochUS) {
                    uint8_t tlvs[1600];
                    size_t tlvLength = 0;
                    const bool peerTlvOk = ItlAWDL::buildMontereyMasterTLVs(
                        syncFrameTemplate, syncFrameTemplateLength, addr, ch,
                        tlvs, sizeof(tlvs), &tlvLength);
                    if (awdlReportedTlvOk != peerTlvOk || awdlReportedTlvLength != tlvLength) {
                        awdlReportedTlvOk = peerTlvOk;
                        awdlReportedTlvLength = tlvLength;
                        setProperty("ITL7265PeerTlvOk", (uint32_t)peerTlvOk, 32);
                        setProperty("ITL7265PeerTlvLen", (uint32_t)tlvLength, 32);
                    }
                    if (!peerTlvOk) {
                        if (timer)
                            timer->setTimeoutMS(55);
                        return;
                    }
                    ItlAWDL::SyncPrefix pref{};
                    pref.nextChannel = ch;
                    pref.masterChannel = ch;
                    pref.guardTime = 0;
                    pref.awPeriod = (awdlHasSyncParams && awdlSyncParams.availability_window_period)
                        ? awdlSyncParams.availability_window_period : 16;
                    pref.afPeriod = (awdlHasSyncParams && awdlSyncParams.synchronization_frame_period)
                        ? awdlSyncParams.synchronization_frame_period : 110;
                    pref.flags = 0x1800;
                    pref.extensionLength = (awdlHasSyncParams && awdlSyncParams.extension_length)
                        ? awdlSyncParams.extension_length : 16;
                    pref.commonLength = (awdlHasSyncParams && awdlSyncParams.availability_window_length)
                        ? awdlSyncParams.availability_window_length : 16;
                    pref.minExtension = 3;
                    pref.multicastExtension = 3;
                    pref.unicastExtension = 3;
                    pref.actionExtension = 3;
                    memcpy(pref.master, addr, 6);
                    // IO80211's window sequence and the on-air sync TLV share one clock.
                    ItlAWDL::LocalWindow window{};
                    if (!ItlAWDL::localExtendedWindow(pref.awPeriod, awdlEpochUS, nowUS, &window)) {
                        if (timer)
                            timer->setTimeoutMS(55);
                        return;
                    }
                    if (!awdlWindowReported || window.startUS != awdlReportedWindowStartUS) {
                        if (awdlWindowReported) {
                            uint8_t endBuf[40] = {};
                            const uint32_t endTs = uint32_t(window.startUS);
                            endBuf[4] = (uint8_t)(endTs >> 24);
                            endBuf[5] = (uint8_t)(endTs >> 16);
                            endBuf[6] = (uint8_t)(endTs >> 8);
                            endBuf[7] = (uint8_t)endTs;
                            const uint32_t bcn = 1;
                            memcpy(endBuf + 12, &bcn, 4);
                            fAWDLInterface->postMessage(APPLE80211_M_AWDL_AVAILABILITY_WINDOW_END, endBuf, sizeof(endBuf));
                        }
                        uint8_t startBuf[36] = {};
                        const uint16_t seq = window.sequence;
                        startBuf[0] = (uint8_t)(seq & 0xff);
                        startBuf[1] = (uint8_t)(seq >> 8);
                        const uint32_t syncState = 1; // Master
                        memcpy(startBuf + 4, &syncState, 4);
                        memcpy(startBuf + 8, addr, 6);
                        memcpy(startBuf + 14, addr, 6);
                        const uint32_t ts = uint32_t(window.startUS);
                        startBuf[20] = (uint8_t)(ts >> 24);
                        startBuf[21] = (uint8_t)(ts >> 16);
                        startBuf[22] = (uint8_t)(ts >> 8);
                        startBuf[23] = (uint8_t)ts;
                        const uint32_t ver = 1;
                        const uint32_t ch32 = ch;
                        const uint32_t chFlags = 0x2u | (ch <= 14 ? 0x8u : 0x10u);
                        memcpy(startBuf + 24, &ver, 4);
                        memcpy(startBuf + 28, &ch32, 4);
                        memcpy(startBuf + 32, &chFlags, 4);
                        fAWDLInterface->postMessage(APPLE80211_M_AWDL_AVAILABILITY_WINDOW_START, startBuf, sizeof(startBuf));
                        awdlWindowReported = true;
                        awdlReportedWindowStartUS = window.startUS;
                        ++awdlWindowReports;
                        if (awdlWindowReports <= 5 || (awdlWindowReports % 20) == 0)
                            setProperty("ITL7265AwStartSent", awdlWindowReports, 32);
                    }
                    if (awdlUnicastMILength && nowUS >= awdlUnicastMIExpiresUS)
                        awdlUnicastMILength = 0;
                    bool sendUnicastMI = awdlUnicastMILength != 0;
                    const bool sendBeacon = nowUS >= awdlNextBeaconUS;
                    if (sendBeacon && !sendUnicastMI)
                        awdlNextBeaconUS = nowUS + uint64_t(pref.afPeriod) * 512;
                    const uint64_t untilBeacon = awdlNextBeaconUS > nowUS ? awdlNextBeaconUS - nowUS : 1000;
                    if (timer)
                        timer->setTimeoutUS(uint32_t(MIN(window.remainingUS, untilBeacon)));
                    if (!sendBeacon && !sendUnicastMI)
                        return;
                    bool isMif = (awdlBroadcastTurns & 1) != 0;
                    bool nativeBroadcastMI = false;
                    if (sendUnicastMI || (isMif && awdlBroadcastMILength)) {
                        const auto *source = sendUnicastMI ? awdlUnicastMI : awdlBroadcastMI;
                        const auto length = sendUnicastMI ? awdlUnicastMILength : awdlBroadcastMILength;
                        size_t built = 0;
                        if (ItlAWDL::buildMontereyMasterTLVs(source, length, addr, ch,
                                tlvs, sizeof(tlvs), &built)) {
                            tlvLength = built;
                            nativeBroadcastMI = !sendUnicastMI;
                            isMif = true;
                        } else {
                            // An invalid native MI must not overwrite the working sync template.
                            if (sendUnicastMI) {
                                awdlUnicastMILength = 0;
                                return;
                            }
                            if (!ItlAWDL::buildMontereyMasterTLVs(syncFrameTemplate, syncFrameTemplateLength,
                                        addr, ch, tlvs, sizeof(tlvs), &tlvLength))
                                return;
                        }
                    }
                    uint8_t syncPayload[73];
                    size_t syncLen = 0;
                    if (ItlAWDL::buildLocalFixedSchedule(pref, awdlEpochUS, nowUS, 0,
                            syncPayload, sizeof(syncPayload), &syncLen) == ItlAWDL::BuildResult::Ready) {
                        ItlAWDL::LocalFrame lf{};
                        memcpy(lf.source, addr, 6);
                        memset(lf.receiver, 0xff, 6);
                        if (sendUnicastMI)
                            memcpy(lf.receiver, awdlUnicastMIPeer, 6);
                        lf.subtype = isMif ? 3 : 0;
                        lf.sequence = awdlBeaconSeq++ & 0x0fff;
                        if (!sendUnicastMI)
                            ++awdlBroadcastTurns;
                        lf.phyTime = (uint32_t)nowUS;
                        lf.targetTime = (uint32_t)nowUS;
                        lf.sync = syncPayload;
                        lf.syncLength = syncLen;
                        lf.staticTLVs = tlvs;
                        lf.staticLength = tlvLength;
                        uint8_t frameBuf[1800];
                        size_t frameLen = 0;
                        if (ItlAWDL::buildLocalFrame(lf, frameBuf, sizeof(frameBuf), &frameLen) == ItlAWDL::BuildResult::Ready &&
                            frameLen <= MCLBYTES) {
                            unsigned int maxChunks = 1;
                            mbuf_t tx = nullptr;
                            if (mbuf_allocpacket(MBUF_DONTWAIT, frameLen, &maxChunks, &tx) == 0 && tx) {
                                memcpy(mbuf_data(tx), frameBuf, frameLen);
                                mbuf_setlen(tx, frameLen);
                                mbuf_pkthdr_setlen(tx, frameLen);
                                if (sendUnicastMI)
                                    awdlUnicastMILength = 0;
                                if (itlMontereyTransmitAwdlFrame(fHalService, tx) == 0) {
                                    if (sendUnicastMI)
                                        setProperty("ITL7265UnicastMISent", (uint32_t)++awdlUnicastMISent, 32);
                                    else if (nativeBroadcastMI) {
                                        ++awdlBroadcastMISent;
                                        if (awdlBroadcastMISent == 1 || awdlBroadcastMISent % 16 == 0)
                                            setProperty("ITL7265BroadcastMISent", (uint32_t)awdlBroadcastMISent, 32);
                                    }
                                    ++awdlPsfSent;
                                    if (awdlPsfSent - awdlPsfPublished >= 10 || awdlPsfSent <= 5) {
                                        awdlPsfPublished = awdlPsfSent;
                                        setProperty("ITL7265PsfSent", (uint32_t)awdlPsfSent, 32);
                                    }
                                }
                            }
                        }
                    }
                    return;
                }
            }
        }
    }
    if (timer)
        timer->setTimeoutMS(55);
}

void AirportItlwm::deliverAwdlActionFrame(const uint8_t *frame, size_t len, uint32_t channel, int32_t rssi)
{
    if (!fAWDLInterface || !frame || len <= 24 || !channel || channel > 255)
        return;
    const size_t trimmed = ItlAWDL::trimZeroPadding(frame, len);
    ItlAWDL::ActionFrame decoded{};
    if (trimmed <= 24 || ItlAWDL::parseAction(frame, trimmed, &decoded) != ItlAWDL::ParseResult::Valid)
        return;
    noteAwdlPeerTiming(frame, trimmed, uint8_t(channel));
    const size_t bodyLen = trimmed - 24;
    unsigned int maxChunks = 1;
    mbuf_t m = nullptr;
    if (mbuf_allocpacket(MBUF_DONTWAIT, bodyLen, &maxChunks, &m) != 0 || !m)
        return;
    memcpy(mbuf_data(m), frame + 24, bodyLen);
    mbuf_setlen(m, bodyLen);
    mbuf_pkthdr_setlen(m, bodyLen);
    ItlAWDL::ManagementMetadata meta{};
    memcpy(meta.peer, frame + 10, 6);
    meta.version = 1;
    meta.channel = channel;
    meta.channelFlags = (channel <= 14)
        ? (APPLE80211_C_FLAG_2GHZ | APPLE80211_C_FLAG_20MHZ)
        : (APPLE80211_C_FLAG_5GHZ | APPLE80211_C_FLAG_20MHZ);
    meta.rssi = rssi;
    fAWDLInterface->bpfTapInput(m, DLT_RAW, &meta, sizeof(meta));
}

void AirportItlwm::deliverAwdlDataFrame(const uint8_t *frame, size_t len)
{
    if (!fAWDLInterface || !frame || len < 32)
        return;
    // Deaggregate QoS A-MSDU AWDL data frames (f[0] == 0x88 && (f[24] & 0x80)) sent by modern Apple peers.
    if (frame[0] == 0x88 && (frame[24] & 0x80) && !(frame[1] & 0xc7) && !(frame[22] & 0x0f)) {
        static constexpr uint8_t kAwdlBssid[6] = {0x00, 0x25, 0x00, 0xff, 0x94, 0x73};
        if (memcmp(frame + 16, kAwdlBssid, 6) == 0) {
            size_t at = 26;
            unsigned delivered = 0;
            while (at + 14 < len) {
                const uint8_t *da = frame + at;
                const uint8_t *sa = frame + at + 6;
                const size_t subLen = (size_t(frame[at + 12]) << 8) | frame[at + 13];
                if (subLen == 0 || subLen > len - (at + 14))
                    break;
                ItlAWDL::IPv6PayloadView ip{};
                if (ItlAWDL::parseIPv6DataPayload(frame + at + 14, subLen, &ip) == ItlAWDL::ParseResult::Valid) {
                    ItlAWDL::DataFrameView subView{ip, sa, da, 0};
                    const size_t ethMax = 14 + ip.length;
                    unsigned int maxChunks = 1;
                    mbuf_t m = nullptr;
                    if (mbuf_allocpacket(MBUF_DONTWAIT, ethMax, &maxChunks, &m) == 0 && m) {
                        size_t written = 0;
                        if (ItlAWDL::copyDataEthernet(subView, static_cast<uint8_t *>(mbuf_data(m)), ethMax, &written) == ItlAWDL::BuildResult::Ready) {
                            mbuf_setlen(m, written);
                            mbuf_pkthdr_setlen(m, written);
                            fAWDLInterface->inputPacket(m, NULL);
                            ++delivered;
                            ++awdlRxAmsduSub;
                        } else {
                            mbuf_freem(m);
                        }
                    }
                }
                at += 14 + subLen;
                if (at < len) {
                    const size_t pad = (4 - ((14 + subLen) & 3)) & 3;
                    if (pad > len - at)
                        break;
                    at += pad;
                }
            }
            if (delivered) {
                if (awdlRxAmsduSub <= 4 || (awdlRxAmsduSub & 0x1f) == 0)
                    setProperty("ITL7265RxAmsduSub", (uint32_t)awdlRxAmsduSub, 32);
                return;
            }
        }
    }
    ItlAWDL::DataFrameView view{};
    if (ItlAWDL::parseDataFrame(frame, len, false, &view) != ItlAWDL::ParseResult::Valid) {
        ++awdlRxDataDrop;
        const uint32_t hdr = (uint32_t(frame[0]) << 24) | (uint32_t(frame[1]) << 16) |
                             (uint32_t(frame[24]) << 8) | uint32_t(frame[25]);
        awdlRxLastDropHdr = hdr;
        if (awdlRxDataDrop <= 8 || (awdlRxDataDrop & 0x1f) == 0) {
            setProperty("ITL7265RxDataDrop", (uint32_t)awdlRxDataDrop, 32);
            setProperty("ITL7265RxLastDropHdr", hdr, 32);
        }
        return;
    }
    const size_t ethMax = 14 + view.ip.length;
    unsigned int maxChunks = 1;
    mbuf_t m = nullptr;
    if (mbuf_allocpacket(MBUF_DONTWAIT, ethMax, &maxChunks, &m) != 0 || !m)
        return;
    size_t written = 0;
    if (ItlAWDL::copyDataEthernet(view, static_cast<uint8_t *>(mbuf_data(m)), ethMax, &written) != ItlAWDL::BuildResult::Ready) {
        mbuf_freem(m);
        return;
    }
    mbuf_setlen(m, written);
    mbuf_pkthdr_setlen(m, written);
    fAWDLInterface->inputPacket(m, NULL);
}

bool itlMontereyCopyAwdlAddress(IOEthernetController *owner, uint8_t out[6])
{
    AirportItlwm *ctl = OSDynamicCast(AirportItlwm, owner);
    return ctl ? ctl->copyAwdlAddress(out) : false;
}

void itlMontereyReceiveAwdlAction(IOEthernetController *owner, const uint8_t *frame,
                                  size_t len, uint32_t channel, int32_t rssi)
{
    if (AirportItlwm *ctl = OSDynamicCast(AirportItlwm, owner))
        ctl->deliverAwdlActionFrame(frame, len, channel, rssi);
}

void itlMontereyReceiveAwdlData(IOEthernetController *owner, const uint8_t *frame, size_t len)
{
    if (AirportItlwm *ctl = OSDynamicCast(AirportItlwm, owner))
        ctl->deliverAwdlDataFrame(frame, len);
}
#endif
