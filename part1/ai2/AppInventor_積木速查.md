# App Inventor 積木速查｜Android

三個 .aia 各自包含 MIT BluetoothLE 20240822。若要從空白專案重做，可在 Designer 的 Extensions → Import extension 匯入同資料夾的 BluetoothLE.aix，再把元件拖進畫面。使用 BluetoothLE，別選經典藍牙的 BluetoothClient。

## 三個專案共用

- 掃描：按「掃描」執行 StartScanning。等數秒按「停止」，執行 StopScanning，將 DeviceList 顯示在 ListPicker。
- 連線：從清單選本組 CYD。把 ListPicker.SelectionIndex 交給 Connect。看到 Connected 事件才開放控制按鈕。
- 斷線：用 Disconnect；等 Disconnected 再掃。換專案前也先中斷舊連線。

## 第二關：按鈕和回報

- Connected → RegisterForStrings（自訂服務 UUID、狀態欄位 UUID、UTF-16 = false）。
- 紅、綠、藍、全關 → WriteStringsWithResponse（同一服務 UUID、指令欄位 UUID、UTF-16 = false、含一個字串的清單，填 R、G、B 或 OFF）。
- StringsReceived → 將清單第一個字串顯示為板端回報。Write 的傳輸確認不等於燈已執行；實際狀態以板端 Notify 為準。

## 第三關：畫布與節流

- Canvas.TouchDown 記起點，Dragged 更新終點，TouchUp 補最後一點。
- 用 Clock 定期取最近位置，將座標換算至 0–99，再送一行 L,x0,y0,x1,y1。使用 WriteStrings（無回覆寫入）讓每段線不必等資料層回覆。畫太快時小轉折可能被合併，第一輪慢慢畫。
- 清除按鈕送 C，收到板端 CLEARED 才清手機畫面。未收到回報時先斷線重連，確認 Notify 可運作，再試一次。
- 官方擴充來源：https://mit-cml.github.io/extensions/ ；積木文件：https://iot.appinventor.mit.edu/iot/reference/bluetoothle 。
