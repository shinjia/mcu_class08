// 銘傳 AIoT｜CYD BLE 三步驟示範，例 3
// 目標：ESP32-2432S028R（原版 ESP32），Arduino-ESP32 3.3.12。
// 改最後兩碼，班級每組使用不同裝置名稱。
#define LESSON 3
#define BOARD_NAME "CYD-L3-01"
#include <Arduino.h>
#include <TFT_eSPI.h>
#include <BLEDevice.h>
#include <BLE2902.h>
#include <atomic>
#include <cstring>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

constexpr char SERVICE_UUID[] = "76c60001-84b7-4b82-a682-50cc13f17e9a";
constexpr char COMMAND_UUID[] = "76c60002-84b7-4b82-a682-50cc13f17e9a";
constexpr char STATUS_UUID[]  = "76c60003-84b7-4b82-a682-50cc13f17e9a";
constexpr int BL=21, RED_LED=4, GREEN_LED=16, BLUE_LED=17; // RGB active LOW
constexpr uint16_t BACKGROUND=0x0864, ACCENT=0x4E7F, INK=0x35DE, WHITE=0xFFFF;
constexpr int HEADER=38;

TFT_eSPI tft;
BLEServer *server=nullptr;
BLECharacteristic *statusChar=nullptr;
std::atomic<bool> connected{false};
std::atomic<bool> restartAdvertising{false};

struct Command { char text[20]; };
QueueHandle_t commands=nullptr;
std::atomic<unsigned> dropped{0};

void textAt(const char *s, int x, int y, int z, uint16_t color=WHITE) {
  tft.setCursor(x,y);
  tft.setTextSize(z);
  tft.setTextColor(color);
  tft.print(s);
}

void showHeader(bool active) {
  tft.fillRect(0,0,tft.width(),HEADER,BACKGROUND);
  textAt(BOARD_NAME,10,11,2);
  textAt(active ? "LINKED" : "WAITING",214,11,2,ACCENT);
}

class ConnectionEvents : public BLEServerCallbacks {
  void onConnect(BLEServer *) override { connected.store(true); }
  void onDisconnect(BLEServer *) override {
    connected.store(false);
    restartAdvertising.store(true);
  }
};

class CommandEvents : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic *ch) override {
    if (!connected.load() || !commands) return;
    const auto value=ch->getValue();
    size_t n=value.length();
    while (n && value.c_str()[n-1]=='\0') --n; // AI2 may append NUL.
    if (!n || n>=sizeof(Command::text) || memchr(value.c_str(),'\0',n)) return;
    Command msg{};
    memcpy(msg.text,value.c_str(),n);
    if (xQueueSend(commands,&msg,0)!=pdPASS) dropped.fetch_add(1);
  }
};

static ConnectionEvents connectionEvents;
static CommandEvents commandEvents;

void publish(const char *payload) {
  if (!statusChar) return;
  statusChar->setValue(payload);
  if (connected.load()) statusChar->notify();
  Serial.printf("status: %s\n",payload);
}

void setLed(const char *s) {
  digitalWrite(RED_LED, strcmp(s,"R")==0 ? LOW : HIGH);
  digitalWrite(GREEN_LED,strcmp(s,"G")==0 ? LOW : HIGH);
  digitalWrite(BLUE_LED,strcmp(s,"B")==0 ? LOW : HIGH);
}

#if LESSON == 2
void showRGB(const char *s) {
  uint16_t color=0x4208;
  if (!strcmp(s,"R")) color=0xF800;
  if (!strcmp(s,"G")) color=0x07E0;
  if (!strcmp(s,"B")) color=0x001F;
  setLed(s);
  tft.fillRect(0,HEADER,tft.width(),tft.height()-HEADER,BACKGROUND);
  tft.fillRoundRect(24,58,tft.width()-48,100,14,color);
  textAt("RGB =",24,180,3);
  textAt(s,126,177,4,ACCENT);
}
#endif

#if LESSON == 3
void blankCanvas() {
  tft.fillRect(0,HEADER,tft.width(),tft.height()-HEADER,0x0000);
}
bool parseLine(const char *s, int (&v)[4]) {
  if (*s++!='L' || *s++!=',') return false;
  for (int i=0;i<4;++i) {
    if (*s<'0' || *s>'9') return false;
    int n=*s++-'0';
    if (*s>='0' && *s<='9') n=n*10+(*s++-'0');
    v[i]=n;
    if (i<3) { if (*s++!=',') return false; }
    else if (*s) return false;
  }
  return true;
}
#endif

void applyCommand(const char *s) {
#if LESSON == 2
  if (!strcmp(s,"R") || !strcmp(s,"G") || !strcmp(s,"B") || !strcmp(s,"OFF")) {
    showRGB(s);     // 實際更新完成後才回報執行狀態。
    publish(s);
  }
#elif LESSON == 3
  if (!strcmp(s,"C")) {
    blankCanvas();  // 實際清除完成後才回報。
    publish("CLEARED");
    return;
  }
  int v[4];
  if (!parseLine(s,v)) return;
  const int xmax=tft.width()-1, ymax=tft.height()-HEADER-1;
  tft.drawLine(v[0]*xmax/99, HEADER+v[1]*ymax/99,
               v[2]*xmax/99, HEADER+v[3]*ymax/99, INK);
#else
  (void)s;
#endif
}

void setup() {
  Serial.begin(115200);
  for (int pin : {RED_LED,GREEN_LED,BLUE_LED}) { pinMode(pin,OUTPUT); digitalWrite(pin,HIGH); }
  pinMode(BL,OUTPUT);
  digitalWrite(BL,LOW);
  tft.init();
  tft.setRotation(1); // 橫向 320x240。
  tft.fillScreen(BACKGROUND);
  digitalWrite(BL,HIGH);
  showHeader(false);
#if LESSON == 1
  textAt("BLE discovery",20,72,3);
  textAt("1. Scan with phone",20,131,2);
  textAt("2. Connect / Disconnect",20,162,2);
#elif LESSON == 2
  showRGB("OFF");
#elif LESSON == 3
  blankCanvas();
#endif

#if LESSON != 1
  commands=xQueueCreate(64,sizeof(Command));
  if (!commands) { Serial.println("Cannot allocate command queue"); return; }
#endif
  BLEDevice::init(BOARD_NAME);
  server=BLEDevice::createServer();
  server->setCallbacks(&connectionEvents);
  BLEService *service=server->createService(SERVICE_UUID);
#if LESSON == 1
  // 唯讀識別欄位不需要手機寫入，方便 nRF Connect 觀察完整 GATT 結構。
  auto *info=service->createCharacteristic(STATUS_UUID,BLECharacteristic::PROPERTY_READ);
  info->setValue("L1 READY");
#else
  auto *cmd=service->createCharacteristic(COMMAND_UUID,
    BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR);
  cmd->setCallbacks(&commandEvents);
  statusChar=service->createCharacteristic(STATUS_UUID,
    BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY);
#if defined(CONFIG_BLUEDROID_ENABLED)
  statusChar->addDescriptor(new BLE2902()); // Bluedroid 的 CCCD；NimBLE 自行處理。
#endif
  statusChar->setValue(LESSON==2 ? "OFF" : "READY");
#endif
  service->start();

  BLEAdvertising *adv=BLEDevice::getAdvertising();
  adv->addServiceUUID(SERVICE_UUID);
  adv->setScanResponse(true); // 長 UUID 與完整裝置名稱可分在廣播與掃描回覆。
  adv->setMinInterval(160);   // 160 x 0.625 ms = 100 ms。
  adv->setMaxInterval(160);
  adv->start();
  Serial.printf("%s: advertising\n",BOARD_NAME);
}

void loop() {
  static bool last=false;
  if (restartAdvertising.exchange(false)) {
    if (commands) xQueueReset(commands);
    if (server) server->startAdvertising(); // 單連線教學：斷線後再讓下一台連。
    Serial.printf("%s: disconnected; advertising again\n",BOARD_NAME);
  }
  const bool active=connected.load();
  if (active!=last) {
    showHeader(active); // 不重畫畫布，不會在畫圖過程中閃爍。
    last=active;
    Serial.printf("%s: %s\n",BOARD_NAME,active ? "connected" : "waiting");
  }
  if (active && commands) {
    Command c{};
    for (int i=0;i<12 && connected.load() && xQueueReceive(commands,&c,0)==pdPASS;++i) {
      applyCommand(c.text);
    }
  }
  const unsigned missed=dropped.exchange(0);
  if (missed) Serial.printf("Dropped %u writes; try slower drawing.\n",missed);
  delay(2);
}
