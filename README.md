# ForbiddenItlwm-Monterey

針對 **macOS Monterey 12.7.6（21H1320）與 Intel Wireless-AC 7265D** 的社群實驗分支。在 ThinkPad T450 上，Finder 的 AirDrop 已能與 iPhone 17 和 iPad 雙向傳檔。

> **使用限制**　這張網卡目前需要在一般 Wi-Fi 連線和 AirDrop 之間切換。使用 AirDrop 時請保持 Wi-Fi 開啟，並中斷與基地台的連線。需要同時上網時，可使用有線網路或 USB 網路共享。

## 0.9.27 實驗版

> **使用 7265D 時請避開 0.9.26。** 實機在提交 9 組雙封包後發生韌體錯誤 `0xEDC`，驅動只剩接收能力。若仍在這一版開機，請先執行 `sudo sysctl -w debug.itl7265_ctl=112` 停用傳送端 A-MSDU，再更新 EFI。已發生錯誤時，停用功能本身不會恢復收發。

0.9.27 依照 [Intel 在 Linux 的修正](https://github.com/torvalds/linux/commit/cfb21b11b891b08b79be07be57c40a85bb926668)，封鎖 7265D 傳送端的 A-MSDU。第三階段的雙封包組裝程式保留在原始碼和主機測試中。接收端仍能解開 A-MSDU，大檔傳送仍支援 A-MPDU。

先前使用累積封包數啟用 Block Ack，可能在傳送邀請預覽時就開始協商，閒置後也會沿用上一筆傳輸的佇列。現在同一裝置在 750 毫秒內累積至少 768 KiB 的大型單播訊框才開始協商。判斷期間每個封包都會直接送出。間隔達 250 毫秒後重新計算，驅動會在佇列清空並持續閒置後關閉協商。這些門檻是依本機紀錄選定的實驗值。

主機測試及 Monterey ABI 比對已通過。0.9.27 的實機起傳時間和吞吐量仍待驗證。

## 測試環境

| 項目 | 測試配置 |
| --- | --- |
| 主機 | ThinkPad T450，Intel Core i7-5600U |
| Wi-Fi | Intel AC 7265D，PCI `8086:095b`，rev `0x59`，韌體 `iwm-7265D-29` |
| 藍牙 | Intel Bluetooth 4.2，USB `8087:0a2a` |
| Wi-Fi 驅動 | `Monterey7265Probe.kext` 0.9.27（ProbeVersion 37），基準版 0.9.25（35） |
| Lilu 外掛 | `BT7265AirDropAdv.kext` 1.0.6 |
| AirDrop 對端 | iPhone 17（iOS 26）、iPad（iPad7,3） |

其他 macOS build、7265 非 D 版及其他 Intel 網卡的相容性仍待驗證。外掛會在記憶體中修補特定版本的 `bluetoothd` 和 `sharingd`，更新系統前請先停用外掛並重新核對相容性。

## 實測表現

以下是 0.9.25 搭配 1.0.6 在 5 GHz 頻道 149、80 MHz 下的兩次大檔傳輸紀錄。速率取自傳輸遙測，實際表現會隨頻道、干擾和對端排程改變。

| 方向 | 檔案大小 | 紀錄速率 | TCP RTT |
| --- | ---: | ---: | ---: |
| iPhone 17 → Mac | 333.0 MB | 27.56 MB/s | 8 ms |
| Mac → iPhone 17 | 206.7 MB | 15.80 MB/s | 12 ms |

iPad 已在先前版本完成雙向傳檔。上表只涵蓋 iPhone 17。0.9.25 的 Mac 接收端支援 A-MPDU 與 A-MSDU 解聚合，傳送端使用 A-MPDU。實測中 Mac 傳送大檔時偶有短暫停頓。

## 與上游的關係

本分支以 [ForbiddenItlwm 的 3caa21b 版本](https://github.com/retropineaple/ForbiddenItlwm/tree/3caa21bcb2df8c808590e3fdcfabeaf136e4ccfd) 為基礎，沿用 AirportItlwm、原生 IO80211 介面與 Apple Wireless Direct Link（AWDL）。驅動透過 `awdl0` 收發探索和資料訊框，macOS 負責服務探索、連線與檔案傳輸。

7265D 的韌體在已連線的 Wi-Fi 上加入監聽介面時曾觸發 `SW_ERR 0x65`。本分支因此採用獨立 AWDL 模式，並針對以下環節調整實作。

- **Monterey 介面**　配合 21H1320 的 IO80211FamilyLegacy，讓系統服務能找到並使用 `awdl0`。
- **7265D 無線傳輸**　以 `BSS_STA` 取得硬體 ACK，將多播過濾器綁定 AWDL BSSID，讓 Bonjour 探索封包通過。收發兩端使用 Block Ack，降低大量傳輸的開銷。
- **藍牙與收尾**　配套 Lilu 外掛讓 AirDrop 喚醒廣播優先使用單一 BLE 廣播槽，並處理 iOS 26 傳檔結尾的等待逾時與誤報取消。

## 從原始碼建置

本機建置環境為 Intel x86_64、Xcode 14.2（Apple Clang 14）與 Python 3.12。先確認 `xcrun` 能找到 Clang。

```sh
git clone https://github.com/Linwayne04/ForbiddenItlwm-Monterey.git
cd ForbiddenItlwm-Monterey
sh src/verify-7265.sh
sh build-monterey.sh
```

`verify-7265.sh` 會核對韌體雜湊，使用 AddressSanitizer、UndefinedBehaviorSanitizer 及模擬的傳送佇列測試封包與錯誤處理。`build-monterey.sh` 會下載固定版本的 MacKernelSDK 與 Lilu 原始碼、驗證 SHA-256，再將兩支 kext 放入 `build/`。在 21H1320 上還會核對 IO80211FamilyLegacy 的虛擬函式表與匯入符號。Xcode 14.2 連結時可能提示部分 libkmod 物件來自 macOS 13.1 SDK，0.9.25 的實測建置也有此提示。

## OpenCore 測試配置

先準備可獨立開機的備援 EFI，再使用測試用 EFI。這兩支 kext 使用 Monterey 的私有介面，若開機或網路異常，從備援 EFI 開機並還原原先的驅動和 `config.plist`。

1. 確認 `sw_vers -buildVersion` 顯示 `21H1320`，核對網卡為 7265D。單憑 PCI ID 無法區分所有 7265 修訂版。
2. 將 `build/Monterey7265Probe.kext` 與 `build/BT7265AirDropAdv.kext` 複製至測試 EFI 的 `EFI/OC/Kexts/`。同步更新 OpenCore 的 `Kernel → Add`，停用會接管同一張卡的其他 itlwm 或 AirportItlwm 項目。
3. 實測機載入順序為 Lilu 1.7.2、IntelBluetoothFirmware、IntelBTPatcher、BlueToolFixup、BT7265AirDropAdv、Monterey7265Probe。前四項需另外準備。使用 OpenCore 隨附的 `ocvalidate` 核對設定。
4. 實測機的 `/Library/Preferences/com.apple.MobileBluetooth.debug.plist` 內，`LE` 字典的 `SupportsMultipleAdvertising` 布林值為 `false`。這項設定讓 Intel Bluetooth 4.2 使用單一廣播槽。請先備份既有設定，保留其他鍵值。
5. 從測試 EFI 開機。若需單獨停用藍牙與 `sharingd` 相容性修補，可加入開機參數 `-bt7265advoff`。

## 實機驗證

1. 開啟藍牙與 Wi-Fi，中斷基地台連線，開啟 Finder → AirDrop。
2. 在終端機確認兩支驅動的版本與 AWDL 狀態。

   ```sh
   kmutil showloaded | grep -E 'Monterey7265Probe|BT7265AirDropAdv'
   python3 src/tools/monterey_runtime.py
   ```

3. 確認 `StandaloneState` 為 `standalone-active`。大檔測試時記下實際頻道、頻寬及 `SwErrCount`，檢查傳輸後錯誤計數是否增加。
4. 從兩端各傳一份檔案，核對接收端能開啟檔案，並確認雙方都顯示完成。測試結束後，從 Wi-Fi 選單重新連回基地台。

### 判讀傳送延遲

從 Mac 向同一台裝置傳送檔案，傳送前後各執行一次 `python3 src/tools/monterey_runtime.py`。工具會比對載入中驅動與本機建置產物的 UUID。比較下列計數的增量。

| IORegistry 欄位 | 含義 |
| --- | --- |
| `ITL7265TxAmsduSupported`、`ITL7265TxAmsduEnabled`、`ITL7265TxAmsduPairs` | 7265D 上都應為 0，舊版控制碼 111 無法開啟雙封包 |
| `ITL7265TxBaWarmupFrames` | 達到大檔門檻前，走一般佇列的大型單播訊框數 |
| `ITL7265TxBaReqsSent`、`ITL7265TxBaAnswersRx` | 傳送端 Block Ack 請求和回覆次數 |
| `ITL7265TxAggSub`、`ITL7265TxBaIdleCloses` | 送交 A-MPDU 佇列的訊框數及閒置關閉次數 |
| `ITL7265SwErrCount`、`ITL7265TxAggStalls` | 韌體錯誤和傳送佇列停滯次數，測試期間應維持不變 |

執行 `python3 src/tools/monterey_latency.py --minutes 15` 可讀取最近 15 分鐘的 `sharingd` 傳送事件。摘要只列本機時間、狀態和秒數。工具會略過裝置名稱、位址、檔名及原始日誌。

- `start_s` 從開始連線算到傳送端回報開始，包含等待對端接受的時間。
- `max_progress_gap_s` 是進度更新的最長間隔。系統可能合併進度事件，這個數值無法單獨證明網路中斷。
- `tail_s` 從最後一次進度更新算到結束，`total_s` 從開始連線算到結束。紀錄缺漏時顯示 `-` 或 `incomplete`。

回報問題時請附上 macOS build、網卡型號與修訂版、兩支 kext 版本、傳輸方向、對端系統與上述遙測。請註明問題發生在裝置探索、接受邀請、傳輸中或完成時。

## 原始碼與授權

- [Monterey 的 IO80211 與 AWDL 整合](src/ForbiddenItlwm/)
- [Intel iwm 硬體控制與封包處理](src/itlwm/hal_iwm/)
- [BT7265AirDropAdv 相容性外掛](BT7265AirDropAdv/)（BSD-3-Clause）
- [上游 GPL v2 授權全文](src/LICENSE) 與 [Intel 韌體授權](src/iwlwifi-firmware-license)

感謝 [ForbiddenItlwm](https://github.com/retropineaple/ForbiddenItlwm)、[OpenIntelWireless/itlwm](https://github.com/OpenIntelWireless/itlwm)、OpenBSD iwm 與 [Lilu](https://github.com/acidanthera/Lilu) 的開發者。本分支由社群獨立維護，開發與除錯使用了 AI 輔助。
