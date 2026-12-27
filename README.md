# ForbiddenItlwm-Monterey

針對 **macOS Monterey 12.7.6（21H1320）與 Intel Wireless-AC 7265D** 的社群實驗分支。在 ThinkPad T450 上，Finder 的 AirDrop 已能與 iPhone 17 和 iPad 雙向傳檔。

> **使用限制**　這張網卡目前需要在一般 Wi-Fi 連線和 AirDrop 之間切換。使用 AirDrop 時請保持 Wi-Fi 開啟，並中斷與基地台的連線。需要同時上網時，可使用有線網路或 USB 網路共享。

## 測試環境

| 項目 | 已驗證組合 |
| --- | --- |
| 主機 | ThinkPad T450，Intel Core i7-5600U |
| Wi-Fi | Intel AC 7265D，PCI `8086:095b`，rev `0x59`，韌體 `iwm-7265D-29` |
| 藍牙 | Intel Bluetooth 4.2，USB `8087:0a2a` |
| Wi-Fi 驅動 | `Monterey7265Probe.kext` 0.9.25，ProbeVersion 35 |
| Lilu 外掛 | `BT7265AirDropAdv.kext` 1.0.6 |
| AirDrop 對端 | iPhone 17（iOS 26）、iPad（iPad7,3） |

其他 macOS build、7265 非 D 版及其他 Intel 網卡的相容性仍待驗證。外掛會在記憶體中修補特定版本的 `bluetoothd` 和 `sharingd`，更新系統前請先停用外掛並重新核對相容性。

## 實測表現

以下是 0.9.25 搭配 1.0.6 在 5 GHz 頻道 149、80 MHz 下的兩次大檔傳輸紀錄。速率取自傳輸遙測，實際表現會隨頻道、干擾和對端排程改變。

| 方向 | 檔案大小 | 紀錄速率 | TCP RTT |
| --- | ---: | ---: | ---: |
| iPhone 17 → Mac | 333.0 MB | 27.56 MB/s | 8 ms |
| Mac → iPhone 17 | 206.7 MB | 15.80 MB/s | 12 ms |

iPad 已在先前版本完成雙向傳檔。上表只涵蓋 iPhone 17。Mac 接收端支援 A-MPDU 與 A-MSDU 解聚合，傳送端目前使用 A-MPDU。實測中 Mac 傳送大檔時偶有短暫停頓。

## 與上游的關係

本分支以 [ForbiddenItlwm 的 3caa21b 版本](https://github.com/retropineaple/ForbiddenItlwm/tree/3caa21bcb2df8c808590e3fdcfabeaf136e4ccfd) 為基礎，沿用 AirportItlwm、原生 IO80211 介面與 Apple Wireless Direct Link（AWDL）。驅動透過 `awdl0` 收發探索和資料訊框，macOS 負責服務探索、連線與檔案傳輸。

7265D 的韌體在已連線的 Wi-Fi 上加入監聽介面時曾觸發 `SW_ERR 0x65`。本分支因此採用獨立 AWDL 模式，並針對以下環節調整實作。

- **Monterey 介面**　配合 21H1320 的 IO80211FamilyLegacy，讓系統服務能找到並使用 `awdl0`。
- **7265D 無線傳輸**　以 `BSS_STA` 取得硬體 ACK，將多播過濾器綁定 AWDL BSSID，讓 Bonjour 探索封包通過。收發兩端使用 Block Ack，降低大量傳輸的開銷。
- **藍牙與收尾**　配套 Lilu 外掛讓 AirDrop 喚醒廣播優先使用單一 BLE 廣播槽，並處理 iOS 26 傳檔結尾的等待逾時與誤報取消。

## 從原始碼建置

在 Intel Mac 上使用 Xcode 14、Python 3.9 以上版本與 macOS 內建工具，從專案根目錄執行以下命令。

```sh
sh build-monterey.sh
```

建置腳本會下載指定版本的 MacKernelSDK 與 Lilu 原始碼、驗證 SHA-256，再將兩支 kext 放入 `build/`。在 21H1320 上還會核對 IO80211FamilyLegacy 的虛擬函式表與匯入符號。

## 已部署環境的驗證方式

以下步驟適用於已配置兩支 kext 的測試機。測試核心驅動前，請保留可獨立開機的備援 EFI。

1. 開啟藍牙與 Wi-Fi，中斷基地台連線，開啟 Finder → AirDrop。
2. 在終端機確認兩支驅動的版本與 AWDL 狀態。

   ```sh
   kmutil showloaded | grep -E 'Monterey7265Probe|BT7265AirDropAdv'
   ioreg -r -c AirportItlwm -d 1 | grep -E 'ITL7265(ProbeVersion|StandaloneState|ActualPhyChan|ActualPhyBw|SwErrCount)'
   ```

3. 確認 `StandaloneState` 為 `standalone-active`。大檔測試時記下實際頻道、頻寬及 `SwErrCount`，檢查傳輸後錯誤計數是否增加。
4. 從兩端各傳一份檔案，核對接收端能開啟檔案，並確認雙方都顯示完成。測試結束後，從 Wi-Fi 選單重新連回基地台。

回報問題時請附上 macOS build、網卡型號與修訂版、兩支 kext 版本、傳輸方向、對端系統與上述遙測。請註明問題發生在裝置探索、接受邀請、傳輸中或完成時。

## 原始碼與授權

- [Monterey 的 IO80211 與 AWDL 整合](src/ForbiddenItlwm/)
- [Intel iwm 硬體控制與封包處理](src/itlwm/hal_iwm/)
- [上游 GPL v2 授權全文](src/LICENSE) 與 [Intel 韌體授權](src/iwlwifi-firmware-license)

感謝 [ForbiddenItlwm](https://github.com/retropineaple/ForbiddenItlwm)、[OpenIntelWireless/itlwm](https://github.com/OpenIntelWireless/itlwm)、OpenBSD iwm 與 [Lilu](https://github.com/acidanthera/Lilu) 的開發者。本分支由社群獨立維護，開發與除錯使用了 AI 輔助。
