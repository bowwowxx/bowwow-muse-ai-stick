# bowwow-muse-ai-stick

掛在身上的 Muse AI 助理，硬體是 **M5Stack StickS3**（ESP32-S3）。
按住正面鍵說話、放開送出，Muse 會用自己的聲音回答，頭像會跟著動。

| 待機：Wi-Fi 名稱、日期時間 | 回覆：中文字幕 | 隨身掛著 |
|:---:|:---:|:---:|
| <img src="docs/images/idle-wifi-clock.jpg" width="240" alt="待機畫面"> | <img src="docs/images/reply-caption.jpg" width="240" alt="中文回覆字幕"> | <img src="docs/images/wearing.jpg" width="240" alt="掛繩隨身"> |

## 功能

- 按住說話，放開送出；回覆用 Muse 原生語音播放（喇叭關掉時只顯示文字）
- 可選：對話進指定的副聊天室，不混進主聊天（填自己帳號的 session_id）
- 同步 My Muse 角色，待機、喚醒、工作中各有動畫
- 中文字幕（Big5 常用字精簡字型，可以跟動畫一起用）
- 待機畫面顯示目前連的 **Wi-Fi 名稱** 和 **日期時間**（NTP 對時，UTC+8）
- 側鍵點一下關螢幕，按住開選單
- 可以存多組 Wi-Fi，出門用手機熱點、在家自動連回家裡的網路
- **電子魚缸餵食**：靠近配對好的 Holo Aquarium，扶正再像倒飼料一樣傾倒，魚缸就餵 12 顆（見下方）

## 建置與燒錄

需要 ESP-IDF v6.0.3，還有從 Muse 取得的 SDK token（只放在 build 目錄，不要 commit）。

```sh
cd esp32
tools/muse/sticks3_assistant.sh build
tools/muse/sticks3_assistant.sh flash /dev/cu.usbmodemXXXX
tools/muse/sticks3_assistant.sh monitor /dev/cu.usbmodemXXXX
```

第一次使用要用 Muse App 配對：Settings → Devices → Add Device，找 `MuseGadget-XXXXXX`。

## 加 Wi-Fi（用 USB）

```sh
cd esp32/tools/muse
python -c "import chat; b=chat.Board('/dev/cu.usbmodemXXXX'); \
  b.write_line('wifi.ssid=網路名稱'); b.write_line('wifi.pass=密碼'); b.write_line('wifi.connect')"
```

ESP32-S3 只支援 2.4GHz。用 iPhone 熱點的話，要打開「最大化相容性」。

## 操作

| 按鍵 | 動作 |
|---|---|
| 正面鍵按住 | 說話，放開送出 |
| 側鍵點一下 | 關螢幕（按任一鍵喚醒） |
| 側鍵按住 | 開選單；選單裡的 **Speaker** 可以切靜音 |

## 電子魚缸餵食

StickS3 當「飼料盒」，搭配 ESP32-C6 的 Holo Aquarium（Bowwow Aquarium BLE Protocol v1）。
不用按任何鍵，全靠藍牙距離和動作感測。

### 第一次設定（各做一次）

USB 接上 StickS3，用 `chat.Board(...).write_line(...)` 送指令（跟加 Wi-Fi 一樣）：

1. **配對**：送 `aqua.pair`，60 秒內把 StickS3 貼近魚缸，畫面出現「魚缸配對完成」就好。
   配對會記住，重開機、一般重燒都不用再配。
2. **校正**：把 StickS3 拿成「準備倒飼料前」的扶正姿勢，送 `aqua.cal`。

### 餵食

1. 走近魚缸，畫面出現「已靠近魚缸 請扶正」
2. 扶正停約 0.3 秒
3. 往出料口方向傾倒超過 60°，停約 0.25 秒 → 魚缸回覆後顯示「餵食成功 12顆」
4. 要再餵：先扶正，5 秒冷卻後再倒；一直倒著不放只算一次

Muse 對話中、手機設定模式中會自動暫停，提示字只在待機時出現，不會蓋住對話。

### 指令

| 指令 | 作用 |
|---|---|
| `aqua` / `aqua.status` | 顯示狀態，並讀一次魚缸狀態 |
| `aqua.on` / `aqua.off` | 開／關技能（會記住） |
| `aqua.pair` | 開 60 秒配對窗 |
| `aqua.forget` | 忘記這個魚缸（只刪它的配對，其他藍牙配對不動） |
| `aqua.cal` | 以目前姿勢當扶正 |
| `aqua.imu` | 讀加速度計 |
| `aqua.debug=1` / `aqua.debug=0` | 靠近時印出傾角等除錯資訊 |

### 什麼時候要重新配對

- 魚缸整片清除（erase flash）後重燒，或魚缸清掉了配對資料
- StickS3 送過 `aqua.forget`

這時再送一次 `aqua.pair` 靠近即可，StickS3 會自動丟掉舊金鑰重配。
畫面出現「不是配對的魚缸」也是這個情況。

### 魚缸端需要符合

- 廣播封包帶 128-bit service UUID `8e210001-7b44-4f91-a7d2-1c0a6e120001`
- Command `…0002`（write with response）、Ack `…0003`（notify）、Status `…0004`（read）
- Command／Ack 12 bytes、Status 20 bytes，little-endian，version 1
- 接受 bonding，加密後才開放讀寫；同一個 request ID 重送時不重複餵

### 程式位置

`esp32/main/aquarium/`：協定、距離與手勢判斷（`tests/` 有 host 單元測試）、BMI270 加速度計、
BLE client、服務 task。和原本程式的接點都用 `CONFIG_BOWWOW_AQUARIUM` 包住，關掉就和沒加一樣。

## 設定開關

客製功能都用 Kconfig 開關包住，只在 `esp32/devices/sdkconfig.muse-m5stack-sticks3-assistant` 打開：

| 開關 | 作用 |
|---|---|
| `MUSE_NATIVE_TTS` | 回覆用 Muse 原生語音 |
| `MUSE_CHAT_SIDE_CHAT` | 對話進副聊天室（預設關閉；打開時把 `MUSE_CHAT_SIDE_CHAT_ID` 設成自己的 session_id） |
| `MUSE_AVATAR_SOURCE_DEFAULT_PERSONAL` | 預設用 My Muse 角色 |
| `MUSE_AVATAR_MIN_INTERNAL_KB` | 放寬角色同步和動畫的記憶體門檻 |
| `MUSE_CJK_FONT_TC_SUBSET` | 中文精簡字型 |
| `MUSE_AUX_TAP_SLEEP` | 側鍵點一下關螢幕、按住開選單 |
| `MUSE_HOME_WIFI_NAME` | 待機顯示 Wi-Fi 名稱 |
| `MUSE_HOME_CLOCK` | 待機顯示日期時間 |
| `BOWWOW_AQUARIUM` | 電子魚缸餵食技能（會一併打開 BLE 掃描與 central 角色） |

## 授權

基於 [facebookincubator/muse-gadget-sdk](https://github.com/facebookincubator/muse-gadget-sdk)，授權照原專案的 Apache-2.0，見 [`LICENSE`](LICENSE)。
`esp32/main/aquarium/aquarium_bmi270_config.c` 是 Bosch Sensortec 的 BMI270 設定檔，BSD-3-Clause，授權聲明在檔案開頭。
