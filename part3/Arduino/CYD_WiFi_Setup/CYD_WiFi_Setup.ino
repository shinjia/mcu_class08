// 銘傳 AIoT | 用 BLE 設定 ESP32 CYD 的 Wi-Fi | TFT_eSPI
#include <Arduino.h>
#include <WiFi.h>
#include <Preferences.h>
#include <TFT_eSPI.h>
#include <BLEDevice.h>
#include <BLE2902.h>
#include <BLESecurity.h>
#include <esp_system.h>
#include <atomic>
#include <deque>
#include <string>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include "ProvisionRules.h"

#ifndef CONFIG_BLUEDROID_ENABLED
#error This teaching sketch requires Arduino-ESP32 3.3.12 with Bluedroid.
#endif

constexpr char NAME[]="CYD-WIFI-01";  // 各組各用不同的編號
constexpr char SID[]="7cb10001-aca8-4cf8-a51e-2432a0b298cc";
constexpr char CMD[]="7cb10002-aca8-4cf8-a51e-2432a0b298cc";
constexpr char EVT[]="7cb10003-aca8-4cf8-a51e-2432a0b298cc";
constexpr int BOOT_KEY=0, BACKLIGHT=21, MAX_SCAN=20, MAX_SAVED=6, WIRE_MAX=240;
constexpr uint32_t WINDOW_MS=180000, JOIN_MS=18000;

struct Frame { char data[WIRE_MAX+1]; };
struct Saved {
  uint32_t version=1;
  int32_t active=-1;
  int32_t used=0;
  provision::Profile profiles[MAX_SAVED]{};
};

TFT_eSPI tft;
Preferences prefs;
Saved saved;
bool storage=false;
BLEServer* server=nullptr;
BLECharacteristic* feedback=nullptr;
BLEAdvertising* ads=nullptr;
QueueHandle_t rx=nullptr;
std::atomic<bool> connected{false}, authenticated{false}, windowOpen{false};
std::atomic<bool> wentAway{false}, changed{false}, authFailed{false};
std::atomic<uint16_t> connId{0};
std::atomic<uint32_t> pinCode{0};
std::deque<std::string> replies;
std::string scanned[MAX_SCAN];
int found=0;
bool scanning=false, joining=false, trial=false, beganJoin=false;
provision::Profile candidate;
uint32_t tick=0, sessionStart=0, notifyAt=0;
String state="Offline", activeSsid;

void paint() {
  tft.fillScreen(0x1083);
  tft.setTextColor(TFT_WHITE);
  tft.setTextWrap(false);
  tft.drawString("CYD Wi-Fi Setup",12,10,4);
  tft.drawString(NAME,12,50,2);
  tft.setTextColor(0x6E7F);
  if(windowOpen.load()){
    char line[30];
    snprintf(line,sizeof(line),"BLE PIN: %06lu",(unsigned long)pinCode.load());
    tft.drawString(authenticated.load()?"BLE paired":line,12,74,2);
    tft.drawString("BOOT: close setup",12,209,2);
  } else {
    tft.drawString("BLE setup closed",12,74,2);
    tft.drawString("Press BOOT to open setup",12,209,2);
  }
  tft.setTextColor(TFT_WHITE);
  tft.drawString(state,12,109,4);
  if(activeSsid.length()) tft.drawString(activeSsid,12,147,2);
  if(WiFi.status()==WL_CONNECTED) tft.drawString(WiFi.localIP().toString(),12,171,2);
}

class LinkEvents : public BLEServerCallbacks {
  void onConnect(BLEServer*,esp_ble_gatts_cb_param_t* p) override {
    connId.store(p->connect.conn_id); connected.store(true); authenticated.store(false);
    changed.store(true);
  }
  void onDisconnect(BLEServer*,esp_ble_gatts_cb_param_t*) override {
    connected.store(false); authenticated.store(false); wentAway.store(true); changed.store(true);
  }
};
class SecurityEvents : public BLESecurityCallbacks {
  bool onSecurityRequest() override {return windowOpen.load();}
  void onPassKeyNotify(uint32_t passkey) override {pinCode.store(passkey);changed.store(true);}
  void onAuthenticationComplete(esp_ble_auth_cmpl_t result) override {
    const bool ok=result.success && (result.auth_mode&ESP_LE_AUTH_REQ_MITM)
        && (result.auth_mode&ESP_LE_AUTH_REQ_SC_ONLY) && windowOpen.load();
    authenticated.store(ok); authFailed.store(!ok); changed.store(true);
  }
};
class RxEvents : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic* c) override {
    const String v=c->getValue(); c->setValue(String(""));
    if(!windowOpen.load()||!authenticated.load()||!connected.load())return;
    size_t n=v.length();
    while(n&&v.c_str()[n-1]=='\0')--n;
    if(!n||n>WIRE_MAX||memchr(v.c_str(),'\0',n)) return;
    Frame data{};
    memcpy(data.data,v.c_str(),n);
    xQueueSend(rx,&data,0);
    provision::wipe(&data,sizeof(data));
  }
};
static LinkEvents linkEvents;
static SecurityEvents securityEvents;
static RxEvents rxEvents;

bool send(std::string value) {
  if(!windowOpen.load()||!connected.load()||!authenticated.load()||replies.size()>=48)return false;
  replies.push_back(std::move(value)); return true;
}
void notifyOne(uint32_t now) {
  if(replies.empty()||now-notifyAt<45||!authenticated.load()||!connected.load()||!windowOpen.load())return;
  auto &s=replies.front();
  feedback->setValue(reinterpret_cast<const uint8_t*>(s.data()),s.size());
  feedback->notify();
  replies.pop_front();notifyAt=now;
}
void drain() {
  replies.clear(); Frame frame{};
  while(xQueueReceive(rx,&frame,0)==pdPASS)provision::wipe(&frame,sizeof(frame));
}
void closeSetup() {
  windowOpen.store(false);authenticated.store(false);ads->stop();
  if(connected.load())server->disconnect(connId.load());
  drain();paint();
}
void openSetup(uint32_t now) {
  if(connected.load())return;
  pinCode=100000+esp_random()%900000;
  BLESecurity::setPassKey(true,pinCode.load());
  authFailed.store(false); sessionStart=now;windowOpen.store(true);
  ads->start();paint();
}
bool validSaved() {
  if(saved.version!=1||saved.used<0||saved.used>MAX_SAVED||
       saved.active < -1 || saved.active>=saved.used)return false;
  for(int i=0;i<saved.used;++i){
    const auto& p=saved.profiles[i];
    if(!memchr(p.ssid,0,sizeof(p.ssid))||!memchr(p.pass,0,sizeof(p.pass)))return false;
    provision::Profile temp;
    if(!provision::profile(p.ssid,p.pass,temp))return false;
    provision::wipe(&temp,sizeof(temp));
  }
  return true;
}
bool saveSuccessful() {
  Saved next=saved;
  int idx=-1;
  for(int i=0;i<next.used;++i)if(!strcmp(next.profiles[i].ssid,candidate.ssid)){idx=i;break;}
  if(idx<0){
    if(next.used==MAX_SAVED){provision::wipe(&next,sizeof(next));return false;}
    idx=next.used++;
  }
  next.profiles[idx]=candidate;next.active=idx;
  const bool ok=storage&&prefs.putBytes("profiles",&next,sizeof(next))==sizeof(next);
  if(ok)saved=next;
  provision::wipe(&next,sizeof(next));return ok;
}
void startWiFi(const provision::Profile& p,bool testing) {
  candidate=p;trial=testing;joining=true;
  WiFi.setAutoReconnect(false);
  WiFi.disconnect(false,false);
  beganJoin=false;
  tick=millis();state=testing?"Connecting":"Restoring";activeSsid=candidate.ssid;paint();
}
void finishWiFi(uint32_t now) {
  if(!joining)return;
  const wl_status_t status=WiFi.status();
  if(!beganJoin&&now-tick>=250&&status!=WL_CONNECTED){
    WiFi.begin(candidate.ssid,candidate.pass[0]?candidate.pass:nullptr);
    beganJoin=true; tick=millis();
    return;
  }
  if(beganJoin&&status==WL_CONNECTED&&WiFi.SSID()==candidate.ssid&&WiFi.localIP()[0]!=0){
    joining=false;state="Wi-Fi connected"; WiFi.setAutoReconnect(true);
    if(trial){
      bool ok=saveSuccessful();
      send(std::string(ok?"OK|":"V|")+WiFi.localIP().toString().c_str());
    }
    provision::wipe(&candidate,sizeof(candidate));paint();
  } else if(now-tick>=JOIN_MS){
    joining=false;state="Wi-Fi failed";activeSsid="";
    WiFi.disconnect(false,false);
    provision::wipe(&candidate,sizeof(candidate));
    if(trial)send("E|JOIN_FAILED");
    paint();
    if(trial && saved.active>=0)startWiFi(saved.profiles[saved.active],false);
  }
}
void listSaved() {
  send("P0|");
  for(int i=0;i<saved.used;++i) send("P|"+std::string(saved.profiles[i].ssid));
  send("P1|");
}
void finishScan(int count) {
  scanning=false;found=0;
  if(count<0){WiFi.scanDelete();send("E|SCAN_FAILED");return;}
  for(int i=0;i<count && found<MAX_SCAN;++i) {
    const String name=WiFi.SSID(i);
    std::string s(name.c_str(),name.length());
    if(s.empty()||s.size()>32||!provision::clean(s))continue;
    bool seen=false;for(int k=0;k<found;++k)seen|=scanned[k]==s;
    if(!seen)scanned[found++]=s;
  }
  WiFi.scanDelete();send("S0|");
  for(int i=0;i<found;++i)send("S|"+scanned[i]);
  send("S1|");
}
void handle(const char* frame) {
  if(!authenticated.load()||!windowOpen.load())return;
  std::string s(frame);
  if(s=="H"){send("READY|");return;}
  if(s=="L"){listSaved();return;}
  if(joining&&trial){send("E|BUSY");return;}
  if(s=="S"){
    if(scanning||joining){send("E|BUSY");return;}
    found=0; send("SCAN|");
    int v=WiFi.scanNetworks(true,false);
    if(v==WIFI_SCAN_RUNNING)scanning=true;else finishScan(v);
    return;
  }
  if(scanning){send("E|BUSY");return;}
  provision::Profile next;
  bool ok=false;
  std::string first, second;
  if(s.compare(0,2,"M:")==0 && provision::fields(s.substr(2),first,second))
    ok=provision::profile(first,second,next);
  else if(s.compare(0,2,"W:")==0 && provision::fields(s.substr(2),first,second)){
    const int i=provision::index(first,found);
    if(i>=0)ok=provision::profile(scanned[i],second,next);
  } else if(s.compare(0,2,"Q:")==0)
    ok=provision::qr(s.substr(2),next);
  else if(s.compare(0,2,"P:")==0){
    const int i=provision::index(s.substr(2),saved.used);
    if(i>=0){next=saved.profiles[i];ok=true;}
  }
  if(ok) {send("JOIN|");startWiFi(next,true);}
  else send("E|INPUT");
  provision::wipe(&next,sizeof(next));
  if(!s.empty())provision::wipe(&s[0],s.size());
  if(!second.empty())provision::wipe(&second[0],second.size());
}
void setup() {
  pinMode(BOOT_KEY,INPUT_PULLUP);
  tft.init();tft.setRotation(1);pinMode(BACKLIGHT,OUTPUT);digitalWrite(BACKLIGHT,HIGH);
  WiFi.persistent(false);WiFi.mode(WIFI_STA);WiFi.setAutoReconnect(true);
  storage=prefs.begin("cyd_wifi_prov",false);
  if(storage&&prefs.getBytesLength("profiles")==sizeof(saved)){
    if(prefs.getBytes("profiles",&saved,sizeof(saved))!=sizeof(saved)||!validSaved())saved=Saved{};
  }
  rx=xQueueCreate(6,sizeof(Frame));
  if(!rx){state="BLE unavailable";paint();return;}
  BLEDevice::init(NAME);BLEDevice::setMTU(247);
  BLEDevice::setSecurityCallbacks(&securityEvents);
  BLESecurity::setAuthenticationMode(false,true,true);
  BLESecurity::setCapability(ESP_IO_CAP_OUT);
  BLESecurity::setEncryptionLevel(ESP_BLE_SEC_ENCRYPT_MITM);
  BLESecurity::setForceAuthentication(true);
  server=BLEDevice::createServer();server->setCallbacks(&linkEvents);
  BLEService* service=server->createService(SID);
  BLECharacteristic* input=service->createCharacteristic(CMD,BLECharacteristic::PROPERTY_WRITE);
  input->setAccessPermissions(ESP_GATT_PERM_WRITE_ENC_MITM);
  input->setCallbacks(&rxEvents);
  feedback=service->createCharacteristic(EVT,BLECharacteristic::PROPERTY_NOTIFY);
  auto* cccd=new BLE2902();
  feedback->addDescriptor(cccd);
  service->start();
  ads=BLEDevice::getAdvertising();ads->addServiceUUID(SID);ads->setScanResponse(true);
  paint();
  if(saved.active>=0)startWiFi(saved.profiles[saved.active],false);
}
void loop() {
  if(!rx){delay(30);return;}
  uint32_t now=millis();
  static bool seenHigh=false, last=false, pressed=false;
  static uint32_t bounce=0;
  const bool down=digitalRead(BOOT_KEY)==LOW;
  if(!down)seenHigh=true;
  if(down!=last){last=down;bounce=now;}
  if(seenHigh && now-bounce>=32 && down!=pressed){
    pressed=down;
    if(pressed){if(windowOpen.load())closeSetup();else openSetup(now);}
  }
  if(windowOpen.load()&&now-sessionStart>=WINDOW_MS)closeSetup();
  if(wentAway.exchange(false)){
    drain();found=0;
    if(windowOpen.load()&&!connected.load())ads->start();
  }
  if(authFailed.exchange(false)&&connected.load())server->disconnect(connId.load());
  if(changed.exchange(false))paint();
  Frame frame{};
  if(xQueueReceive(rx,&frame,0)==pdPASS){handle(frame.data);provision::wipe(&frame,sizeof(frame));}
  if(scanning){const int n=WiFi.scanComplete();if(n!=WIFI_SCAN_RUNNING)finishScan(n);}
  finishWiFi(now);notifyOne(now);
  delay(5);
}
