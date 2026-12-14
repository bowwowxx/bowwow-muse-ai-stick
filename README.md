# bowwow-muse-ai-stick

掛在身上的 Muse AI 助理，硬體是 **M5Stack StickS3**（ESP32-S3）。
按住正面鍵說話、放開送出，Muse 會用自己的聲音回答，頭像會跟著動。

| 待機：Wi-Fi 名稱、日期時間 | 回覆：中文字幕 | 隨身掛著 |
|:---:|:---:|:---:|
| <img src="docs/images/idle-wifi-clock.jpg" width="240" alt="待機畫面"> | <img src="docs/images/reply-caption.jpg" width="240" alt="中文回覆字幕"> | <img src="docs/images/wearing.jpg" width="240" alt="掛繩隨身"> |

## 功能

- 按住說話，放開送出；回覆用 Muse 原生語音播放（喇叭關掉時只顯示文字）
- Muse 先回「我查一下」再去查資料時，會多等 10 秒接住後面的答案（原本 3 秒）；10 秒內還沒查完，再按住問一次就好
- 可選：對話進指定的副聊天室，不混進主聊天（填自己帳號的 session_id）
- 同步 My Muse 角色，待機、喚醒、工作中各有動畫
- 中文字幕（Big5 常用字精簡字型，可以跟動畫一起用）
- 待機畫面顯示目前連的 **Wi-Fi 名稱** 和 **日期時間**（NTP 對時，UTC+8）
- 側鍵點一下關螢幕，按住開選單
- 可以存多組 Wi-Fi，出門用手機熱點、在家自動連回家裡的網路；選單的 **Network** 可以手動切換，也可以指定一個優先網路
- **電子魚缸餵食**：按一下正面鍵連上魚缸，晃兩下就餵 12 顆（見下方）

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
| 正面鍵短按 | 連線魚缸（開啟魚缸功能時） |
| 側鍵點一下 | 關螢幕（按任一鍵喚醒） |
| 側鍵按住 | 開選單；選單裡的 **Speaker** 可以切靜音 |

選單的 **Network**：按正面鍵換下一個已存的網路，停 2 秒就切過去並排到第一位。對話中會顯示 Busy，不會切。新網路還是用 USB 或 Muse App 加。

## 電子魚缸餵食

這個 StickS3 當「飼料盒」，搭配魚缸。按一下連線，晃兩下就餵食。

### 第一次配對（只要一次）

USB 接上 StickS3，送 `aqua.pair`（跟加 Wi-Fi 一樣用 `chat.Board(...).write_line(...)`），
60 秒內把 StickS3 靠近魚缸，畫面出現「魚缸配對完成」就好。重開機、一般重燒都不用再配。

### 餵食

1. 短按一下正面鍵 →「連線魚缸中...」→「魚缸已連線 晃兩下餵食」
2. 快速晃兩下 →「餵食成功 12顆」
3. 要再餵就再晃；5 秒內只算一次
4. 60 秒沒餵就自動斷線，平常不連線

螢幕暗著時，第一下只是叫醒螢幕，再按一下才連線。按住正面鍵說話不受影響。

### 指令

| 指令 | 作用 |
|---|---|
| `aqua` / `aqua.status` | 顯示狀態 |
| `aqua.connect` | 跟短按正面鍵一樣，連線 60 秒 |
| `aqua.on` / `aqua.off` | 開／關技能（會記住） |
| `aqua.pair` | 開 60 秒配對窗 |
| `aqua.forget` | 忘記這個魚缸（只刪它的配對） |
| `aqua.debug=1` / `aqua.debug=0` | 印出晃動數值 |

魚缸被整片清除重燒，或畫面出現「不是配對的魚缸」，再送一次 `aqua.pair` 就好。

### 魚缸端需要符合

- 廣播封包帶 service UUID `8e210001-7b44-4f91-a7d2-1c0a6e120001`
- Command `…0002`（write）、Ack `…0003`（notify）、Status `…0004`（read），Protocol v1
- 接受 bonding；同一個 request ID 重送時不重複餵

程式在 `esp32/main/aquarium/`，和原本程式的接點都用 `CONFIG_BOWWOW_AQUARIUM` 包住，關掉就和沒加一樣。
想改回「扶正再傾倒」的餵法，打開 `CONFIG_BOWWOW_AQUARIUM_POUR`（再用 `aqua.cal` 校正扶正姿勢）。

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
| `MUSE_TURN_SETTLE_S` | 最後一句回覆後等幾秒才結束這輪（官方 3，這裡設 10） |
| `MUSE_MENU_WIFI_NETWORK` | 選單加 Network，切換已存的 Wi-Fi |
| `MUSE_WIFI_PREFERRED` | 開機或斷線時先找這個網路（填自己的網路名稱，只寫在 build 目錄的 sdkconfig，不要 commit） |
| `BOWWOW_AQUARIUM` | 電子魚缸餵食技能（會一併打開 BLE 掃描與 central 角色） |
| `BOWWOW_AQUARIUM_POUR` | 魚缸改用「扶正再傾倒」餵食（預設晃動） |

## 授權

基於 [facebookincubator/muse-gadget-sdk](https://github.com/facebookincubator/muse-gadget-sdk)，授權照原專案的 Apache-2.0，見 [`LICENSE`](LICENSE)。
`esp32/main/aquarium/aquarium_bmi270_config.c` 是 Bosch Sensortec 的 BMI270 設定檔，BSD-3-Clause，授權聲明在檔案開頭。
