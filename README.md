# ForbiddenItlwm-Monterey

針對 **macOS Monterey 12.7.6（21H1320）與 Intel Wireless-AC 7265D** 的社群實驗分支。在 ThinkPad T450 上，Finder 的 AirDrop 已能與 iPhone 17 和 iPad 雙向傳檔。

> **使用限制**　這張網卡目前需要在一般 Wi-Fi 連線和 AirDrop 之間切換。使用 AirDrop 時請保持 Wi-Fi 開啟，並中斷與基地台的連線。需要同時上網時，建議使用有線網路。[Apple 建議在使用 AirDrop 時中斷個人熱點](https://support.apple.com/zh-tw/119857)。若正使用接收端 iPhone 的 USB 熱點，請先備妥其他網路再做對照。

## 0.9.28 實驗版

在 0.9.27 上，Mac 傳檔給 iPad 時同時接收 iPhone 的檔案，曾出現韌體錯誤 `0x2073`，兩筆傳輸都中斷。當時的紀錄顯示驅動在切換共用站台時，新增站台命令逾時。0.9.28 針對這條路徑做了以下修改，仍待雙裝置實機複測。

- **同時接收與傳送**　兩個對端分別使用站台 3 和 4，各自管理接收端 Block Ack 協商和重送序號。硬體傳送佇列 10 一次仍只服務一台，其他裝置走一般佇列 5。兩個站台都占用時，新的裝置仍能用一般模式傳檔。離開獨立模式或重設韌體後才會釋放站台。
- **大檔傳送**　實測邀請預覽約 1.14 MB，部分 iPad 傳輸的封包間隔超過 250 毫秒。新版在同一對端 4 秒內累積 1.5 MiB 大型單播訊框後才協商 Block Ack，間隔達 1 秒就重新計算。累積期間封包立即送出。這些門檻是依本機紀錄選定的實驗值。
- **錯誤處理**　站台命令逾時後停止在本次韌體執行期間繼續設定 Block Ack。若首次獨立模式錯誤符合上述 `0x2073`、站台編號和 `ADD_STA` 命令，驅動會在韌體重新初始化後嘗試恢復一般收發，該次開機停用傳送和接收加速。已中斷的 AirDrop 需要重傳。

若收發停住，可先關閉再開啟 Wi-Fi，確認已回到獨立 AWDL 模式。建議先測單一裝置的兩個方向，再測兩台重疊傳輸。

### 舊版注意事項

> **使用 7265D 時請避開 0.9.26。** 實機在提交 9 組雙封包後發生韌體錯誤 `0xEDC`，驅動只剩接收能力。若仍在這一版開機，請先執行 `sudo sysctl -w debug.itl7265_ctl=112` 停用傳送端 A-MSDU，再更新 EFI。已發生錯誤時，停用功能本身不會恢復收發。

0.9.27 依照 [Intel 在 Linux 的修正](https://github.com/torvalds/linux/commit/cfb21b11b891b08b79be07be57c40a85bb926668)，封鎖 7265D 傳送端的 A-MSDU。第三階段的雙封包組裝程式保留在原始碼和主機測試中。接收端仍能解開 A-MSDU，大檔傳送仍支援 A-MPDU。

## 測試環境

| 項目 | 測試配置 |
| --- | --- |
| 主機 | ThinkPad T450，Intel Core i7-5600U |
| Wi-Fi | Intel AC 7265D，PCI `8086:095b`，rev `0x59`，韌體 `iwm-7265D-29` |
| 藍牙 | Intel Bluetooth 4.2，USB `8087:0a2a` |
| Wi-Fi 驅動 | `Monterey7265Probe.kext` 0.9.28（ProbeVersion 38），基準版 0.9.25（35） |
| Lilu 外掛 | `BT7265AirDropAdv.kext` 1.0.6 |
| AirDrop 對端 | iPhone 17（iOS 26）、iPad（iPad7,3） |

其他 macOS build、7265 非 D 版及其他 Intel 網卡的相容性仍待驗證。外掛會在記憶體中修補特定版本的 `bluetoothd` 和 `sharingd`，更新系統前請先停用外掛並重新核對相容性。

## 實測表現

### 0.9.27 傳送測試

兩次完成的大檔測試使用 5 GHz 頻道 149、80 MHz 及藍牙外掛 1.0.6。下表列出 Mac 端的單次紀錄。速率取自系統傳輸遙測，總時間包含連線與收尾，兩者計算的時間範圍不同。

| 方向 | 開始傳送前 | 最長進度間隔 | 收尾 | 總時間 | 紀錄速率 |
| --- | ---: | ---: | ---: | ---: | ---: |
| Mac → iPhone 17 | 1.07 秒 | 5.01 秒 | 0.52 秒 | 13.95 秒 | 16.00 MB/s |
| Mac → iPad | 0.41 秒 | 0.81 秒 | 0.64 秒 | 20.17 秒 | 10.43 MB/s |

同一輪另有一次 iPhone 邀請在等待回覆約 120 秒後逾時，以及一筆在連線時取消的要求。這兩次單獨傳送都有啟用並在閒置後關閉 Block Ack，當時韌體錯誤計數為 0。後續雙裝置重疊傳輸出現上述錯誤。這些數據不足以推算成功率。測試時建議先解鎖接收裝置並保持亮屏，留意是否有待回覆的提示。0.9.27 的反向傳檔在重疊測試中中斷，未列入完成速率。

### 0.9.25 基準

以下是 0.9.25 搭配 1.0.6 在同一頻道及頻寬下的兩次大檔傳輸紀錄。實際表現會隨頻道、干擾和對端排程改變。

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

`verify-7265.sh` 會核對韌體雜湊，使用 AddressSanitizer、UndefinedBehaviorSanitizer 及模擬韌體測試封包、雙站台收發、佇列關閉順序與逾時處理。`build-monterey.sh` 會下載固定版本的 MacKernelSDK 與 Lilu 原始碼、驗證 SHA-256，再將兩支 kext 放入 `build/`。在 21H1320 上還會核對 IO80211FamilyLegacy 的虛擬函式表與匯入符號。Xcode 14.2 連結時可能提示部分 libkmod 物件來自 macOS 13.1 SDK，0.9.25 的實測建置也有此提示。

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
| `ITL7265BaPeerCount`、`ITL7265TxBaStaId` | 已建立的對端站台數和傳送協商使用的站台編號。255 表示未指定 |
| `ITL7265RxBaTidsSta3`、`ITL7265RxBaTidsSta4` | 兩個站台各自的接收協商位元遮罩，最低位代表 TID 0 |
| `ITL7265BaCmdBlocked`、`ITL7265BaQuarantined` | 前者表示本次韌體執行期間停止相關命令，後者表示該次開機停用加速。正常時均為 0 |
| `ITL7265TxBaWarmupFrames` | 達到大檔門檻前，走一般佇列的大型單播訊框數 |
| `ITL7265TxBaReqsSent`、`ITL7265TxBaAnswersRx` | 傳送端 Block Ack 請求和回覆次數 |
| `ITL7265TxAggSub`、`ITL7265TxBaIdleCloses` | 送交 A-MPDU 佇列的訊框數及閒置關閉次數 |
| `ITL7265SwErrCount`、`ITL7265TxAggStalls` | 韌體錯誤和傳送佇列停滯次數，測試期間應維持不變 |

執行 `python3 src/tools/monterey_latency.py --minutes 15` 可讀取最近 15 分鐘的 `sharingd` 傳送事件。摘要只列本機時間、狀態和秒數。工具會略過裝置名稱、位址、檔名及原始日誌。

- `start_s` 從開始連線算到傳送端回報開始，包含等待對端接受的時間。
- `phase` 標示最後觀察到的階段，分為連線 `connect`、等待回覆 `wait`、傳送 `transfer` 及完成 `done`。`wait_s` 從傳送端進入等待狀態算到開始傳送或提前結束。僅憑這個欄位無法確定接收端有沒有收到邀請。
- `max_progress_gap_s` 是進度更新的最長間隔。系統可能合併進度事件，這個數值無法單獨證明網路中斷。
- `tail_s` 從最後一次進度更新算到結束，`total_s` 從開始連線算到結束。紀錄缺漏時顯示 `-` 或 `incomplete`。

回報問題時請附上 macOS build、網卡型號與修訂版、兩支 kext 版本、傳輸方向、對端系統與上述遙測。請註明問題發生在裝置探索、接受邀請、傳輸中或完成時。

## 原始碼與授權

- [Monterey 的 IO80211 與 AWDL 整合](src/ForbiddenItlwm/)
- [Intel iwm 硬體控制與封包處理](src/itlwm/hal_iwm/)
- [BT7265AirDropAdv 相容性外掛](BT7265AirDropAdv/)（BSD-3-Clause）
- [上游 GPL v2 授權全文](src/LICENSE) 與 [Intel 韌體授權](src/iwlwifi-firmware-license)

感謝 [ForbiddenItlwm](https://github.com/retropineaple/ForbiddenItlwm)、[OpenIntelWireless/itlwm](https://github.com/OpenIntelWireless/itlwm)、OpenBSD iwm 與 [Lilu](https://github.com/acidanthera/Lilu) 的開發者。本分支由社群獨立維護，開發與除錯使用了 AI 輔助。
