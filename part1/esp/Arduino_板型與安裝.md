# Arduino 板型與安裝

- 目標板是 2.8 吋 ESP32-2432S028R、原版 ESP32 後面三色 LED、預設 ILI9341。Arduino IDE 的開發板管理員安裝 **esp32 by Espressif Systems 3.3.12**；板型選 **ESP32 Dev Module**，同時選正確序列埠。Flash Mode 選 **DIO**，Flash Size 依實際板子，常見原版為 4 MB。不確定時先沿用你已成功上傳的設定。
- 函式庫管理員安裝 **TFT_eSPI（Bodmer）**。BLE 用 ESP32 核心的內建函式庫，不要額外安裝同名舊版 ESP32 BLE Arduino。此包不需觸控、額外感測器或馬達。
- **已經用同一塊 CYD 跑過 TFT_eSPI 顯示**：直接沿用已驗證的函式庫板型設定（例如六合一桌上工具的 ILI9341 設定），不必重複設定。
- **第一次設定 TFT_eSPI**：在 Arduino IDE 的「檔案 → 偏好設定」找到草稿碼簿。進入其中的 libraries/TFT_eSPI，先備份 User_Setup_Select.h。把本包 esp/setup/CYD_TFT_Setup.h 複製到同一層；在 User_Setup_Select.h 註解掉預設的 #include <User_Setup.h>，只啟用下列這一行板型設定：

      #include "CYD_TFT_Setup.h"

  這是 TFT_eSPI 函式庫共用設定，會影響其他使用同一份函式庫的專案。換別種螢幕時請還原或切換設定，不要同時啟用兩份。上傳前選與原板相同的分割配置，並維持 Erase All Flash Before Sketch Upload = Disabled。
- **腳位**：TFT SCLK 14、MOSI 13、MISO 12、CS 15、DC 2、背光 21；RGB 4／16／17，LOW 為亮。LCD 沒有獨立重設腳，不將 GPIO 4 當作顯示重設。若是已確認的 ST7789 或其他變體，要在 TFT_eSPI 選對應驅動與實際腳位，不能直接套用這份 ILI9341 設定；不再用舊版程式的 CYD_PANEL_ST7789 巨集切換。
- 每次打開一個範例資料夾中同名的 .ino，不必加入額外的顯示程式分頁。序列監控視窗 115200。各組把 BOARD_NAME 最後的 01 改成組別；用 nRF Connect 測完先 Disconnect，再換 App Inventor。

- 第 1 層辨認與連線：畫面 `WAITING`→`LINKED`→`WAITING`。nRF Connect 可讀到狀態欄 `L1 READY`，不用訂閱。
- 第 2 層：寫入 `R`、`G`、`B` 或 `OFF` 控制板後 RGB，TFT 同時顯示，訂閱狀態欄後可收到相同文字。
- 第 3 層：寫入 `L,0,0,99,99` 測一條對角線；寫入 `C` 清掉畫布，手機訂閱後收到 `CLEARED`。畫線不為每段回覆；`Notify` 示範只回報完成清除。
- 若程式上傳完但畫面不亮，先用 115200 序列埠確認是否開機並印出廣播名稱，再確認 LCD 控制器、背光與腳位。畫面能亮而手機掃不到時，先查 App 藍牙權限、是否已有其它手機連上及板子名稱。

顯示函式庫設定參考：[TFT_eSPI 原始板型選擇檔](https://github.com/Bodmer/TFT_eSPI/blob/master/User_Setup_Select.h)。
