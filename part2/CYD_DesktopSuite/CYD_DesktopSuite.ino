// Ming Chuan IoT | CYD Desktop Suite | 6 offline tools, one sketch
// Target: ESP32-2432S028R, TFT_eSPI + XPT2046_Touchscreen.
#include <cstdio>
#include <cstring>
// Common display, touch and settings for ESP32-2432S028R (320 x 240 landscape).
#include <Arduino.h>
#include <LittleFS.h>
#include <SPI.h>
#include <TFT_eSPI.h>
#include <XPT2046_Touchscreen.h>
#include <Preferences.h>

TFT_eSPI tft;
SPIClass touchSPI(HSPI);  // TFT_eSPI uses VSPI: do not enable USE_HSPI_PORT.
XPT2046_Touchscreen cydTouch(33);   // Poll touch; no IRQ required.
constexpr int WIDTH = 320, HEIGHT = 240;
constexpr int TOUCH_X_MIN = 200, TOUCH_X_MAX = 3700;
constexpr int TOUCH_Y_MIN = 240, TOUCH_Y_MAX = 3800;
constexpr bool TOUCH_SWAP_XY = false, TOUCH_FLIP_X = false, TOUCH_FLIP_Y = false;
// For a different panel orientation, use Serial Monitor (115200) and four corners.
constexpr bool PRINT_TOUCH_RAW = false;
struct Touch { bool down; int x, y; };
Touch readTouch();

void initHardware() {
  Serial.begin(115200);
  tft.init();
  tft.setRotation(1);
  pinMode(21, OUTPUT);
  digitalWrite(21, HIGH);
  touchSPI.begin(25, 39, 32, 33);
  cydTouch.begin(touchSPI);
  cydTouch.setRotation(1);

}

Touch readTouch() {
  // getPoint() itself refreshes the sample; reject low pressure.
  TS_Point p = cydTouch.getPoint();
  if (p.z < 400) return {false, 0, 0};
  if (PRINT_TOUCH_RAW) Serial.printf("touch raw (%d,%d) z=%d\n", p.x, p.y, p.z);
  int rawX = TOUCH_SWAP_XY ? p.y : p.x;
  int rawY = TOUCH_SWAP_XY ? p.x : p.y;
  int x = constrain(map(rawX, TOUCH_X_MIN, TOUCH_X_MAX, 0, WIDTH - 1), 0, WIDTH - 1);
  int y = constrain(map(rawY, TOUCH_Y_MIN, TOUCH_Y_MAX, 0, HEIGHT - 1), 0, HEIGHT - 1);
  if (TOUCH_FLIP_X) x = WIDTH - 1 - x;
  if (TOUCH_FLIP_Y) y = HEIGHT - 1 - y;
  return {true, x, y};
}
bool hit(int x, int y, int bx, int by, int w, int h) {
  return x >= bx && x < bx + w && y >= by && y < by + h;
}
// Release generates one tap. Ignore dragging and tiny pressure glitches.
bool rawTap(int& x, int& y) {
  static bool pressing = false, releasing = false;
  static uint32_t began = 0, released = 0;
  static int startX = 0, startY = 0, lastX = 0, lastY = 0;
  static bool moved = false;
  Touch t = readTouch();
  uint32_t now = millis();
  if (t.down) {
    releasing = false;
    if (!pressing) {
      pressing = true;
      began = now;
      startX = t.x; startY = t.y; moved = false;
    }
    lastX = t.x; lastY = t.y;
    moved = moved || abs(t.x - startX) > 22 || abs(t.y - startY) > 22;
    return false;
  }
  if (!pressing) return false;
  if (!releasing) { releasing = true; released = now; return false; }
  if (now - released < 26) return false;
  pressing = false; releasing = false;
  if (released - began < 24 || moved) return false;
  x = lastX; y = lastY;
  return true;
}
enum class Tool : uint8_t { Menu, Notes, Timer, Crochet, Chess, Score, Vote };
void enterTool(Tool next);
Tool currentTool = Tool::Menu;
bool menuRequested = false;
bool menuHit(int x, int y) { return hit(x, y, 251, 1, 68, 34); }
bool tap(int& x, int& y) {
  if (!rawTap(x, y)) return false;
  if (currentTool != Tool::Menu && menuHit(x, y)) {
    menuRequested = true;
    return false;
  }
  return true;
}

void button(int x,int y,int w,int h,const char* label,uint16_t bg,uint16_t fg=TFT_WHITE) {
  tft.fillRoundRect(x, y, w, h, 8, bg);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(fg, bg);
  tft.drawString(label, x + w / 2, y + h / 2, 2);
}
void title(const char* label,uint16_t bg) {
  tft.fillRect(0, 0, WIDTH, 35, bg);
  tft.setTextDatum(ML_DATUM);
  tft.setTextColor(TFT_WHITE, bg);
  tft.drawString(label, 10, 17, 2);
  if (currentTool != Tool::Menu) button(253, 3, 63, 28, "MENU", 0x2128);
}

namespace notes {
Preferences prefs;
bool storageReady = false;
void init(const char* name) {
  storageReady = prefs.begin(name, false);
  if (!storageReady) Serial.printf("NVS open failed: %s\n", name);
}

// 6 categories x 3 cards. One monochrome card = 288 * 160 / 8 = 5760 bytes.
// NVS stores the color mask. LittleFS holds the actual handwriting.
// Default groups: Yellow and Blue. All other color groups are optional.
static const uint16_t colors[] = {0xFE60, 0xFD20, 0xF34C, 0x6CDF, 0x6771, 0xBD5F};
static const char* names[] = {"YELLOW", "ORANGE", "PINK", "BLUE", "GREEN", "PURPLE"};
static constexpr int BX=16, BY=38, BW=288, BH=160;
static constexpr int CARD_BYTES=BW*BH/8;
static constexpr uint16_t CANVAS_COLOR=0xFFFF, HEADER_COLOR=0x7A80;
static uint8_t paper[CARD_BYTES];
enum NoteView { NOTE_HOME, ADD_GROUP, NOTE_GROUP, NOTE_EDIT, FS_CONFIRM };
static NoteView view = NOTE_HOME;
static uint8_t mask=0, group=0, slot=0;
static bool fsReady=false, dirty=false, eraser=false, drawing=false, held=false;
static int prevX=0, prevY=0, downX=0, downY=0;
static const char* notice="";
static uint32_t lastChangeMs = 0;

static void fileName(char* dest, size_t capacity, uint8_t g, uint8_t n) {
  snprintf(dest, capacity, "/cydnote_%u_%u.bin", static_cast<unsigned>(g),
           static_cast<unsigned>(n));
}

static void drawBase(const char* heading) {
  tft.fillScreen(TFT_BLACK);
  title(heading, HEADER_COLOR);
}

static void footer() {
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.fillRect(0, 209, 320, 30, TFT_BLACK);
  tft.drawCentreString(notice, 160, 214, 2);
}

static void drawNotes() {
  if (view == NOTE_EDIT) {
    drawBase(eraser ? "NOTES / ERASER" : "NOTES / PEN");
    tft.fillRect(BX, BY, BW, BH, CANVAS_COLOR);
    tft.drawBitmap(BX, BY, paper, BW, BH, TFT_BLACK);
    button(5,204,70,32,"BACK",0x39E7);
    button(81,204,82,32,eraser ? "PEN" : "ERASE",0x39E7);
    button(169,204,73,32,"CLEAR",0x39E7);
    button(248,204,67,32,"SAVE",TFT_YELLOW,TFT_BLACK);
    tft.setTextColor(TFT_WHITE, HEADER_COLOR);
    if (*notice) tft.drawRightString(notice, 245, 12, 1);
    return;
  }
  if (view == NOTE_HOME) {
    drawBase("STICKY NOTES");
    if (!fsReady) {
      tft.setTextColor(TFT_WHITE,TFT_BLACK);
      tft.drawCentreString("LittleFS could not be mounted.",160,57,2);
      tft.drawCentreString("Do not format a board with files.",160,86,2);
      button(12,137,141,48,"RETRY",0x39E7);
      button(167,137,141,48,"FORMAT...",0xB986);
      footer();
      return;
    }
    int i=0;
    for (int g=0;g<6;++g) if (mask & (1U<<g)) {
      int bx=8+(i%3)*104, by=46+(i/3)*62;
      tft.fillRoundRect(bx+7,by+7,90,46,6,0x39E7);
      tft.fillRoundRect(bx+4,by+3,90,46,6,0x7BEF);
      button(bx,by,90,46,names[g],colors[g],TFT_BLACK);
      ++i;
    }
    if (mask!=63) button(78,176,164,29,"+ COLOR GROUP",TFT_YELLOW,TFT_BLACK);
    footer();
  } else if (view == ADD_GROUP) {
    drawBase("ADD COLOR GROUP");
    int i=0;
    for (int g=0;g<6;++g) if (!(mask & (1U<<g))) {
      int bx=8+(i%3)*104, by=49+(i/3)*63;
      button(bx,by,95,51,names[g],colors[g],TFT_BLACK);
      ++i;
    }
    button(75,177,170,30,"BACK",0x39E7);
    footer();
  } else if (view == NOTE_GROUP) {
    drawBase(names[group]);
    char path[40];
    for (int i=0;i<3;++i) {
      fileName(path,sizeof(path),group,i);
      char text[16];
      snprintf(text,sizeof(text),"%s %d", LittleFS.exists(path) ? "CARD" : "+ NEW",i+1);
      button(8+104*i,61,96,67,text,colors[group],TFT_BLACK);
    }
    button(75,157,170,42,"BACK",0x39E7);
    footer();
  } else {
    drawBase("FORMAT LITTLEFS?");
    tft.setTextColor(TFT_WHITE,TFT_BLACK);
    tft.drawCentreString("Deletes ALL files in this partition.",160,66,2);
    tft.drawCentreString("Only format a blank classroom board.",160,96,2);
    button(12,146,141,53,"CANCEL",0x39E7);
    button(167,146,141,53,"ERASE FILES",0xB986);
  }
}

static bool saveCard() {
  char path[40], staging[48];
  fileName(path,sizeof(path),group,slot);
  snprintf(staging,sizeof(staging),"%s.tmp",path);
  LittleFS.remove(staging);
  File f=LittleFS.open(staging,"w");
  if (!f) { notice="SAVE FAILED"; return false; }
  const size_t n=f.write(paper,sizeof(paper));
  f.close();
  // LittleFS can atomically rename a file over the existing card.
  // On failure leave the former card intact.
  if (n!=sizeof(paper) || !LittleFS.rename(staging,path)) {
    LittleFS.remove(staging);
    notice="SAVE FAILED";
    return false;
  }
  dirty=false;
  notice="SAVED";
  return true;
}

static void openCard(int i) {
  char path[40];
  slot=i;
  fileName(path,sizeof(path),group,slot);
  memset(paper,0,sizeof(paper));
  if (LittleFS.exists(path)) {
    File f=LittleFS.open(path,"r");
    if (!f || f.size()!=sizeof(paper) || f.read(paper,sizeof(paper))!=sizeof(paper)) {
      notice="Card could not be read";
      drawNotes();
      return;
    }
  }
  dirty=false; eraser=false; held=false; drawing=false;
  notice=""; view=NOTE_EDIT; drawNotes();
}

static void paint(int x, int y) {
  const int radius=eraser ? 4 : 1;
  for (int dy=-radius;dy<=radius;++dy) for(int dx=-radius;dx<=radius;++dx) {
    if(dx*dx+dy*dy>radius*radius)continue;
    const int cx=x+dx-BX, cy=y+dy-BY;
    if(cx<0 || cx>=BW || cy<0 || cy>=BH)continue;
    size_t p=static_cast<size_t>(cy)*BW+cx;
    uint8_t bit=0x80U>>(p%8);
    bool marked=(paper[p/8]&bit)!=0;
    if ((eraser && !marked) || (!eraser && marked)) continue;
    if(eraser)paper[p/8]&=static_cast<uint8_t>(~bit); else paper[p/8]|=bit;
    tft.drawPixel(BX+cx,BY+cy,eraser ? CANVAS_COLOR : TFT_BLACK);
    dirty=true; lastChangeMs=millis();
  }
}

static void paintLine(int x0,int y0,int x1,int y1) {
  int dx=abs(x1-x0), sx=x0<x1?1:-1, dy=-abs(y1-y0), sy=y0<y1?1:-1, err=dx+dy;
  tft.startWrite();
  for(;;) {
    paint(x0,y0);
    if(x0==x1 && y0==y1)break;
    int e2=2*err;
    if(e2>=dy){err+=dy;x0+=sx;}
    if(e2<=dx){err+=dx;y0+=sy;}
  }
  tft.endWrite();
}

static void editTouch() {
  const Touch p=readTouch();
  if (p.down) {
    if (!held) { downX=p.x;downY=p.y;held=true;drawing=false; }
    if (hit(downX,downY,BX,BY,BW,BH) && hit(p.x,p.y,BX,BY,BW,BH)) {
      paintLine(drawing ? prevX : p.x,drawing ? prevY : p.y,p.x,p.y);
      prevX=p.x;prevY=p.y;drawing=true;
    } else {
      drawing=false;
    }
    return;
  }
  if(!held)return;
  held=false;
  if (menuHit(downX, downY)) { menuRequested=true; return; }
  if(hit(downX,downY,5,204,70,32)) {
    if(!dirty || saveCard()){view=NOTE_GROUP;notice="";}
    drawNotes();
  } else if(hit(downX,downY,81,204,82,32)) {
    eraser=!eraser;notice="";drawNotes();
  } else if(hit(downX,downY,169,204,73,32)) {
    memset(paper,0,sizeof(paper));dirty=true;lastChangeMs=millis();notice="";drawNotes();
  } else if(hit(downX,downY,248,204,67,32)) {
    saveCard();drawNotes();
  }
}

void setup() {
  init("cyd_stickies");
  mask=prefs.getUChar("colors",0x09)&63U;
  fsReady=LittleFS.begin(false); // never automatically format during boot
  drawNotes();
}

void loop() {
  if (view == NOTE_EDIT) {
    editTouch();
    // Flush after a short quiet interval, not once per pixel or drag event.
    if (!menuRequested && !held && dirty && millis() - lastChangeMs >= 1800U) {
      lastChangeMs=millis();
      saveCard(); drawNotes();
    }
  } else {
    int x,y;
    if (tap(x,y)) {
      notice="";
      if(view==NOTE_HOME) {
        if(!fsReady) {
          if(hit(x,y,12,137,141,48)) { fsReady=LittleFS.begin(false);drawNotes(); }
          else if(hit(x,y,167,137,141,48)) { view=FS_CONFIRM;drawNotes(); }
        } else if(mask!=63 && hit(x,y,78,176,164,29)) {
          view=ADD_GROUP;drawNotes();
        } else {
          int i=0;
          for(int g=0;g<6;++g) if(mask&(1U<<g)) {
            if(hit(x,y,8+104*(i%3),46+62*(i/3),90,46)) {
              group=g;view=NOTE_GROUP;drawNotes();break;
            }
            ++i;
          }
        }
      } else if(view==FS_CONFIRM) {
        if(hit(x,y,12,146,141,53)) { view=NOTE_HOME;drawNotes(); }
        else if(hit(x,y,167,146,141,53)) {
          fsReady=LittleFS.format() && LittleFS.begin(false);
          view=NOTE_HOME;
          if(!fsReady)notice="Format/mount failed";
          drawNotes();
        }
      } else if(view==ADD_GROUP) {
        if(hit(x,y,75,177,170,30)){view=NOTE_HOME;drawNotes();}
        else {
          int i=0;
          for(int g=0;g<6;++g) if(!(mask&(1U<<g))) {
            if(hit(x,y,8+104*(i%3),49+63*(i/3),95,51)) {
              uint8_t next=mask|(1U<<g);
              if(prefs.putUChar("colors",next)==sizeof(uint8_t)) {mask=next;view=NOTE_HOME;}
              else notice="Color group could not be saved";
              drawNotes();break;
            }
            ++i;
          }
        }
      } else if(view==NOTE_GROUP) {
        if(hit(x,y,75,157,170,42)){view=NOTE_HOME;drawNotes();}
        else for(int i=0;i<3;++i)if(hit(x,y,8+104*i,61,96,67)){openCard(i);break;}
      }
    }
  }
}
bool leave() {
  if (view == NOTE_EDIT && dirty && !saveCard()) {
    drawNotes();
    return false;
  }
  drawing = held = false;
  if (view == FS_CONFIRM) view = NOTE_HOME;
  return true;
}
}

namespace timer {
Preferences prefs;
bool storageReady = false;
void init(const char* name) {
  storageReady = prefs.begin(name, false);
  if (!storageReady) Serial.printf("NVS open failed: %s\n", name);
}

// Countdown runs in the background; reboot restores a paused checkpoint.
static const uint16_t secondsList[] = {10, 20, 30, 60, 120, 180};
static const char* captions[] = {"10 sec", "20 sec", "30 sec", "1 min", "2 min", "3 min"};
static constexpr uint8_t LED_RED = 4; // active LOW on ESP32-2432S028R
static constexpr uint16_t ACCENT = 0xB986;
enum TimerScreen { PRESETS, RUNNING, PAUSED, FINISHED };
static TimerScreen page = PRESETS;
static int lastChoice = -1;
static uint32_t beganMs = 0, remainingMs = 0, lastShown = UINT32_MAX;
static bool storageOK = true;
static uint32_t checkpointAt = 0;
constexpr uint32_t CHECKPOINT_MS = 10000;
enum SavedPhase : uint32_t { SAVE_IDLE, SAVE_PAUSED, SAVE_FINISHED };
struct TimerRecord { uint32_t version, phase, remaining, preset; };
static void checkpoint(SavedPhase phase, uint32_t remainder) {
  const TimerRecord rec{1, phase, remainder, lastChoice < 0 ? 255U : uint32_t(lastChoice)};
  storageOK = storageReady && prefs.putBytes("timer_v2", &rec, sizeof(rec)) == sizeof(rec);
  if (!storageOK) Serial.println("Timer checkpoint failed");
  checkpointAt = millis();
}

static void led(bool on) { digitalWrite(LED_RED, on ? LOW : HIGH); }

static void drawTime(uint32_t secs) {
  if (secs == lastShown) return;
  lastShown = secs;
  char s[12];
  snprintf(s, sizeof(s), "%02lu:%02lu",
           static_cast<unsigned long>(secs / 60), static_cast<unsigned long>(secs % 60));
  tft.fillRect(12, 76, 296, 85, TFT_BLACK);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.drawCentreString(s, 160, 83, 7);
}

static uint32_t liveRemaining(uint32_t now);

static void draw() {
  tft.fillScreen(TFT_BLACK);
  title("QUICK TIMER", ACCENT);
  if (page == PRESETS) {
    for (int i = 0; i < 6; ++i) {
      const int bx = 8 + 104 * (i % 3);
      const int by = 58 + 68 * (i / 3);
      button(bx, by, 96, 56, captions[i], i == lastChoice ? ACCENT : 0x39E7);
    }
    tft.setTextColor(TFT_WHITE, TFT_BLACK);
    tft.drawCentreString(storageOK ? "Tap a preset to start" : "Preset could not be saved", 160, 211, 2);
  } else if (page == FINISHED) {
    tft.setTextColor(TFT_WHITE, TFT_BLACK);
    tft.drawCentreString("TIME IS UP!", 160, 94, 4);
    if (!storageOK) tft.drawCentreString("SAVE FAILED", 160, 143, 2);
    button(58, 172, 204, 54, "BACK TO PRESETS", ACCENT);
  } else {
    tft.setTextColor(TFT_WHITE, TFT_BLACK);
    tft.drawCentreString(!storageOK ? "SAVE FAILED" : page == RUNNING ? "RUNNING" : "PAUSED", 160, 54, 2);
    lastShown = UINT32_MAX;
    drawTime(((page == RUNNING ? liveRemaining(millis()) : remainingMs) + 999) / 1000);
    button(8, 172, 148, 54, page == RUNNING ? "PAUSE" : "RESUME", ACCENT);
    button(164, 172, 148, 54, "CANCEL", 0x39E7);
  }
}

static void startPreset(int i) {
  lastChoice = i;
  remainingMs = 1000UL * secondsList[i];
  beganMs = millis();
  page = RUNNING;
  checkpoint(SAVE_PAUSED, remainingMs);
  draw();
}

static uint32_t liveRemaining(uint32_t now) {
  const uint32_t spent = now - beganMs; // wrap-safe for these short intervals
  return spent < remainingMs ? remainingMs - spent : 0;
}

void setup() {
  init("cyd_qtimer");
  pinMode(LED_RED, OUTPUT);
  led(false);
  const uint8_t saved = prefs.getUChar("last", 255);
  if (saved < 6) lastChoice = saved; // import original standalone preset
  TimerRecord rec{};
  if (prefs.getBytesLength("timer_v2") == sizeof(rec)
      && prefs.getBytes("timer_v2", &rec, sizeof(rec)) == sizeof(rec)
      && rec.version == 1 && (rec.preset < 6 || rec.preset == 255)) {
    if (rec.preset < 6) lastChoice = rec.preset;
    if (rec.phase == SAVE_PAUSED && rec.preset < 6 && rec.remaining > 0
        && rec.remaining <= 1000UL * secondsList[rec.preset]) {
      page = PAUSED;
      remainingMs = rec.remaining;
    } else if (rec.phase == SAVE_FINISHED) page = FINISHED;
  }
  storageOK = storageReady;
  draw();
}

void background(bool visible) {
  if (page != RUNNING) return;
  const uint32_t now = millis(), live = liveRemaining(now);
  if (!live) {
    remainingMs = 0; page = FINISHED;
    checkpoint(SAVE_FINISHED, 0);
    led(true);
    if (visible) draw();
  } else {
    if (now - checkpointAt >= CHECKPOINT_MS) {
      const bool wasOK = storageOK;
      checkpoint(SAVE_PAUSED, live);
      if (visible && wasOK != storageOK) draw();
    }
    if (visible) drawTime((live + 999) / 1000);
  }
}
void leave() {
  if (page == RUNNING) {
    const uint32_t live = liveRemaining(millis());
    if (live) checkpoint(SAVE_PAUSED, live);
    else background(false);
  }
}
void loop() {
  int x, y;
  if (tap(x, y)) {
    if (page == PRESETS) {
      for (int i = 0; i < 6; ++i) {
        if (hit(x, y, 8 + 104 * (i % 3), 58 + 68 * (i / 3), 96, 56)) {
          startPreset(i);
          break;
        }
      }
    } else if (page == FINISHED) {
      if (hit(x, y, 58, 172, 204, 54)) { led(false); page = PRESETS; checkpoint(SAVE_IDLE, 0); draw(); }
    } else if (hit(x, y, 164, 172, 148, 54)) {
      led(false); page = PRESETS; checkpoint(SAVE_IDLE, 0); draw();
    } else if (hit(x, y, 8, 172, 148, 54)) {
      if (page == RUNNING) {
        remainingMs = liveRemaining(millis());
        page = remainingMs ? PAUSED : FINISHED;
        led(page == FINISHED);
        checkpoint(page == PAUSED ? SAVE_PAUSED : SAVE_FINISHED, remainingMs);
      } else {
        beganMs = millis();
        page = RUNNING;
        checkpoint(SAVE_PAUSED, remainingMs);
      }
      draw();
    }
  }
}
}

namespace crochet {
Preferences prefs;
bool storageReady = false;
void init(const char* name) {
  storageReady = prefs.begin(name, false);
  if (!storageReady) Serial.printf("NVS open failed: %s\n", name);
}
// ESP32-2432S028R CYD | Crochet row counter | No wireless

constexpr uint32_t MAX_ROWS = 999999;
constexpr uint16_t BLUE = 0x043B;
constexpr uint16_t PANEL = 0x192D;
uint32_t rows = 0;
bool confirmReset = false;
bool stored = false;

void draw() {
  tft.fillScreen(0x0845);
  title("CROCHET COUNTER", BLUE);
  if (confirmReset) {
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(TFT_WHITE, 0x0845);
    tft.drawString("Reset row count to 0?", 160, 108, 2);
    button(22, 150, 130, 66, "CANCEL", PANEL);
    button(168, 150, 130, 66, "RESET", 0xC1A6);
    return;
  }
  char value[16];
  snprintf(value, sizeof(value), "%lu", static_cast<unsigned long>(rows));
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(TFT_WHITE, 0x0845);
  tft.setTextSize(5);
  tft.drawString(value, 160, 94, 1);
  tft.setTextSize(1);
  tft.setTextColor(0xAD75, 0x0845);
  tft.drawString(stored ? "ROWS   |   SAVED" : "ROWS   |   RAM ONLY", 160, 137, 2);
  button(8, 164, 70, 66, "+1", BLUE);
  button(86, 164, 70, 66, "+5", BLUE);
  button(164, 164, 70, 66, "-1", PANEL);
  button(242, 164, 70, 66, "ZERO", 0xA187);
}

void change(uint32_t next) {
  if (next == rows) return;
  rows = next;
  stored = storageReady && prefs.putUInt("rows", rows) == sizeof(uint32_t);
}

void press(int x, int y) {
  if (confirmReset) {
    if (hit(x, y, 168, 150, 130, 66)) change(0);
    else if (!hit(x, y, 22, 150, 130, 66)) return;
    confirmReset = false;
  } else if (hit(x, y, 8, 164, 70, 66)) {
    change(rows < MAX_ROWS ? rows + 1 : MAX_ROWS);
  } else if (hit(x, y, 86, 164, 70, 66)) {
    change(rows <= MAX_ROWS - 5 ? rows + 5 : MAX_ROWS);
  } else if (hit(x, y, 164, 164, 70, 66)) {
    change(rows ? rows - 1 : 0);
  } else if (hit(x, y, 242, 164, 70, 66)) {
    confirmReset = true;
  } else {
    return;
  }
  draw();
}

void setup() {
  init("cyd6_crochet");
  if (storageReady) {
    const uint32_t prior = prefs.getUInt("rows", 0);
    crochet::rows = prior <= crochet::MAX_ROWS ? prior : 0;
    crochet::stored = prior <= crochet::MAX_ROWS;
  }
  crochet::draw();
}

void loop() {
  int x, y;
  if (tap(x, y)) crochet::press(x, y);
}
}

namespace chess {
Preferences prefs;
bool storageReady = false;
void init(const char* name) {
  storageReady = prefs.begin(name, false);
  if (!storageReady) Serial.printf("NVS open failed: %s\n", name);
}
// ESP32-2432S028R CYD | Two-side elapsed chess clock | No wireless

constexpr uint16_t BG = 0x0845, FIELD = 0x192D, GREEN = 0x46B0;
constexpr int PAUSED = -1;
constexpr uint64_t MAX_MS = 359999000ULL; // 99:59:59 screen limit
struct ClockRecord {
  uint32_t version;
  uint32_t elapsed[2]; // milliseconds for White and Black
};
ClockRecord saved{1, {0, 0}};
int active = PAUSED;
uint32_t tick = 0, checkpointAt = 0;
uint32_t visible[2] = {0, 0};
bool confirmReset = false;
bool stored = false;

// Unsigned subtraction works across millis() rollover. We update every loop;
// the accumulated time is separate from the rolling monotonic timestamp.
void advance(uint32_t now) {
  if (active != PAUSED) {
    const uint64_t elapsed = saved.elapsed[active] + uint64_t(now - tick);
    saved.elapsed[active] = elapsed > MAX_MS ? MAX_MS : elapsed;
  }
  tick = now;
}

void store() {
  // One blob is a single snapshot, so both sides are restored together.
  // Save only on transitions and at spaced intervals, never each screen frame.
  checkpointAt = millis();
  stored = storageReady && prefs.putBytes("clock", &saved, sizeof(saved)) == sizeof(saved);
}

void drawTime(int side, bool force) {
  const uint32_t secs = saved.elapsed[side] / 1000;
  if (!force && visible[side] == secs) return;
  visible[side] = secs;
  const int x = side * 156 + 6;
  const uint16_t fill = side ? FIELD : TFT_WHITE;
  tft.fillRect(x + 8, 86, 136, 51, fill);
  char label[16];
  snprintf(label, sizeof(label), "%02lu:%02lu:%02lu",
           static_cast<unsigned long>(secs / 3600),
           static_cast<unsigned long>((secs / 60) % 60),
           static_cast<unsigned long>(secs % 60));
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(side ? TFT_WHITE : TFT_BLACK, fill);
  tft.setTextSize(2);
  tft.drawString(label, x + 73, 110, 1);
  tft.setTextSize(1);
}

void draw() {
  tft.fillScreen(BG);
  title("CHESS CLOCK", GREEN);
  if (confirmReset) {
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(TFT_WHITE, BG);
    tft.drawString("Reset both clocks to 0?", 160, 106, 2);
    button(22, 150, 130, 66, "CANCEL", FIELD);
    button(168, 150, 130, 66, "RESET", 0xC1A6);
    return;
  }
  for (int side = 0; side < 2; ++side) {
    const int x = side * 156 + 6;
    const uint16_t fill = side ? FIELD : TFT_WHITE;
    const uint16_t fg = side ? TFT_WHITE : TFT_BLACK;
    tft.fillRoundRect(x, 45, 150, 113, 12, fill);
    tft.drawRoundRect(x, 45, 150, 113, 12, active == side ? GREEN : 0x52AA);
    if (active == side) tft.drawRoundRect(x + 2, 47, 146, 109, 10, GREEN);
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(fg, fill);
    tft.drawString(side ? "BLACK" : "WHITE", x + 75, 69, 2);
    drawTime(side, true);
  }
  tft.setTextColor(stored ? 0xAD75 : 0xFC86, BG);
  tft.drawString(!stored ? "STORAGE UNAVAILABLE" :
                 active == PAUSED ? "PAUSED   |   SAVED" : "CHECKPOINT ON SWITCH / PAUSE",
                 160, 173, 2);
  button(12, 190, 144, 42, "PAUSE", FIELD);
  button(164, 190, 144, 42, "NEW MATCH", 0xA187);
}

void press(int x, int y, uint32_t now) {
  if (confirmReset) {
    if (hit(x, y, 168, 150, 130, 66)) {
      saved = ClockRecord{1, {0, 0}};
      store();
    } else if (!hit(x, y, 22, 150, 130, 66)) {
      return;
    }
    confirmReset = false;
  } else if (hit(x, y, 6, 45, 150, 113) || hit(x, y, 162, 45, 150, 113)) {
    const int next = x < 160 ? 0 : 1;
    if (active == next) return;
    advance(now);
    if (active != PAUSED) store();
    active = next;
    tick = checkpointAt = millis();
  } else if (hit(x, y, 12, 190, 144, 42) || hit(x, y, 164, 190, 144, 42)) {
    if (active != PAUSED) {
      advance(now);
      active = PAUSED;
      store();
    }
    confirmReset = x >= 164;
  } else {
    return;
  }
  draw();
}

void setup() {
  init("cyd6_chess");
  if (storageReady) {
    const size_t size = prefs.getBytesLength("clock");
    chess::stored = size == 0;
    if (size == sizeof(chess::ClockRecord)) {
      chess::ClockRecord prior{};
      if (prefs.getBytes("clock", &prior, sizeof(prior)) == sizeof(prior)
          && prior.version == 1 && prior.elapsed[0] <= chess::MAX_MS
          && prior.elapsed[1] <= chess::MAX_MS) {
        chess::saved = prior;
        chess::stored = true;
      }
    }
  }
  chess::tick = millis();
  chess::draw();
}

void loop() {
  chess::advance(millis());
  if (active != PAUSED && millis() - checkpointAt >= 10000U) {
    const bool wasStored = stored;
    store();
    if (wasStored != stored) draw();
  }
  int x, y;
  if (tap(x, y)) chess::press(x, y, millis());
  if (!chess::confirmReset) {
    chess::drawTime(0, false);
    chess::drawTime(1, false);
  }
}
void leave() {
  if (active != PAUSED || !stored) {
    advance(millis()); active = PAUSED; store();
  }
  confirmReset = false;
}
}

namespace tableTennis {
Preferences prefs;
bool storageReady = false;
void init(const char* name) {
  storageReady = prefs.begin(name, false);
  if (!storageReady) Serial.printf("NVS open failed: %s\n", name);
}

// One NVS record: left/right points, left/right games, last scoring side.
constexpr uint16_t LIMIT = 9999;
constexpr uint16_t BG_LEFT = 0x136B, BG_RIGHT = 0x3811, BG_KEY = 0x2945;
uint16_t score[5] = {};
bool confirming = false, failed = false;

int winner() {
  if (score[0] >= 11 && int(score[0]) - int(score[1]) >= 2) return 1;
  if (score[1] >= 11 && int(score[1]) - int(score[0]) >= 2) return 2;
  return 0;
}
void commit(const uint16_t* next) {
  failed = storageReady && prefs.putBytes("match_v1", next, sizeof(score)) != sizeof(score);
  if (!failed) memcpy(score, next, sizeof(score));
}
void panel(int side, uint16_t bg) {
  const int x = side ? 164 : 8;
  tft.fillRoundRect(x, 48, 148, 120, 12, bg);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(TFT_WHITE, bg);
  tft.drawString(side ? "RIGHT" : "LEFT", x + 74, 67, 2);
  tft.drawNumber(score[side], x + 74, 107, 4);
  char label[26];
  snprintf(label, sizeof(label), "Games: %u", unsigned(score[side + 2]));
  tft.drawString(label, x + 74, 146, 2);
}
void render() {
  tft.fillScreen(TFT_BLACK);
  title("TABLE TENNIS", BG_LEFT);
  if (confirming) {
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(TFT_WHITE, TFT_BLACK);
    tft.drawString("Clear points and games?", 160, 99, 2);
    button(14, 132, 140, 52, "Cancel", BG_KEY);
    button(166, 132, 140, 52, "Clear", TFT_RED);
    return;
  }
  panel(0, BG_LEFT);
  panel(1, BG_RIGHT);
  button(8, 176, 94, 40, "Undo", score[4] ? BG_KEY : TFT_DARKGREY);
  button(110, 176, 100, 40, "Next game", winner() ? BG_LEFT : TFT_DARKGREY);
  button(218, 176, 94, 40, "Reset", BG_KEY);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(failed || !storageReady ? TFT_YELLOW : TFT_WHITE, TFT_BLACK);
  tft.drawString(failed ? "Save failed: change not applied" : !storageReady ? "NVS unavailable: not saved" : winner() ? "Game complete: tap Next game" : "Tap a side to add one point", 160, 228, 2);
}
void setup() {
  init("cyd_pong");
  if (storageReady && prefs.getBytesLength("match_v1") == sizeof(score)) {
    uint16_t saved[5] = {};
    if (prefs.getBytes("match_v1", saved, sizeof(saved)) == sizeof(saved)
        && saved[0] <= LIMIT && saved[1] <= LIMIT && saved[2] <= LIMIT
        && saved[3] <= LIMIT && saved[4] <= 2) memcpy(score, saved, sizeof(score));
  }
  render();
}
void loop() {
  int x, y;
  if (!tap(x, y)) return;
  if (confirming) {
    if (hit(x, y, 166, 132, 140, 52)) { const uint16_t zero[5] = {}; commit(zero); }
    else if (!hit(x, y, 14, 132, 140, 52)) return;
    confirming = false;
    render();
    return;
  }
  uint16_t next[5];
  memcpy(next, score, sizeof(next));
  const int won = winner();
  if (hit(x, y, 218, 176, 94, 40)) { confirming = true; render(); return; }
  if (hit(x, y, 8, 176, 94, 40) && score[4]) {
    const int side = score[4] - 1;
    if (next[side]) --next[side];
    next[4] = 0;
  } else if (hit(x, y, 110, 176, 100, 40) && won && score[won + 1] < LIMIT) {
    ++next[won + 1];
    next[0] = next[1] = next[4] = 0;
  } else if (!won && (hit(x, y, 8, 48, 148, 120) || hit(x, y, 164, 48, 148, 120))) {
    const int side = x >= 164;
    if (next[side] >= LIMIT) return;
    ++next[side];
    next[4] = side + 1;
  } else return;
  commit(next);
  render();
}
}

namespace vote {
Preferences prefs;
bool storageReady = false;
void init(const char* name) {
  storageReady = prefs.begin(name, false);
  if (!storageReady) Serial.printf("NVS open failed: %s\n", name);
}

// Four counts and the most recently changed color (1–4).
constexpr uint16_t LIMIT = 9999;
constexpr uint16_t COLORS[4] = {0xA121, 0x1D06, 0x1197, 0xFE20};
constexpr uint16_t LABELS[4] = {TFT_WHITE, TFT_WHITE, TFT_WHITE, TFT_BLACK};
const char* const NAMES[4] = {"RED", "GREEN", "BLUE", "YELLOW"};
uint16_t votes[5] = {};
bool confirming = false, failed = false;
void commit(const uint16_t* next) {
  failed = storageReady && prefs.putBytes("votes_v1", next, sizeof(votes)) != sizeof(votes);
  if (!failed) memcpy(votes, next, sizeof(votes));
}
void render() {
  tft.fillScreen(TFT_BLACK);
  title("FOUR-COLOR VOTE", 0x3811);
  if (confirming) {
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(TFT_WHITE, TFT_BLACK);
    tft.drawString("Clear all four counters?", 160, 99, 2);
    button(14, 132, 140, 52, "Cancel", TFT_DARKGREY);
    button(166, 132, 140, 52, "Clear", TFT_RED);
    return;
  }
  for (int i = 0; i < 4; ++i) {
    const int x = 8 + (i % 2) * 156, y = 45 + (i / 2) * 69;
    tft.fillRoundRect(x, y, 148, 62, 9, COLORS[i]);
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(LABELS[i], COLORS[i]);
    tft.drawString(NAMES[i], x + 74, y + 14, 2);
    tft.drawNumber(votes[i], x + 74, y + 42, 4);
  }
  button(8, 187, 148, 31, "Undo", votes[4] ? 0x2832 : TFT_DARKGREY);
  button(164, 187, 148, 31, "Clear all", 0x5830);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(failed || !storageReady ? TFT_YELLOW : TFT_WHITE, TFT_BLACK);
  tft.drawString(failed ? "Save failed: change not applied" : !storageReady ? "NVS unavailable: not saved" : "Tap any color to add a vote", 160, 229, 2);
}
void setup() {
  init("cyd_vote");
  if (storageReady && prefs.getBytesLength("votes_v1") == sizeof(votes)) {
    uint16_t saved[5] = {};
    if (prefs.getBytes("votes_v1", saved, sizeof(saved)) == sizeof(saved)
        && saved[0] <= LIMIT && saved[1] <= LIMIT && saved[2] <= LIMIT
        && saved[3] <= LIMIT && saved[4] <= 4) memcpy(votes, saved, sizeof(votes));
  }
  render();
}
void loop() {
  int x, y;
  if (!tap(x, y)) return;
  if (confirming) {
    if (hit(x, y, 166, 132, 140, 52)) { const uint16_t zero[5] = {}; commit(zero); }
    else if (!hit(x, y, 14, 132, 140, 52)) return;
    confirming = false;
    render();
    return;
  }
  uint16_t next[5];
  memcpy(next, votes, sizeof(next));
  if (hit(x, y, 164, 187, 148, 31)) { confirming = true; render(); return; }
  if (hit(x, y, 8, 187, 148, 31) && votes[4]) {
    const int i = votes[4] - 1;
    if (next[i]) --next[i];
    next[4] = 0;
  } else {
    int selected = -1;
    for (int i = 0; i < 4; ++i)
      if (hit(x, y, 8 + (i % 2) * 156, 45 + (i / 2) * 69, 148, 62)) selected = i;
    if (selected < 0 || next[selected] >= LIMIT) return;
    ++next[selected];
    next[4] = selected + 1;
  }
  commit(next);
  render();
}
}

// Main menu owns navigation. Each tool owns its screen and its own data.
bool opened[7]{};
static const char* const toolLabels[] = {
  "Sticky Notes", "Quick Timer", "Crochet Counter",
  "Chess Clock", "Table Tennis", "Four-color Vote"
};
static constexpr uint16_t accents[] = {
  0xFE60, 0xE386, 0x6DDF, 0x7674, 0xC45F, 0x5EBC
};

void drawMenu() {
  constexpr uint16_t BG = 0x0863, HEADER = 0x192A, CARD = 0x218B;
  tft.fillScreen(BG);
  title("CYD DESKTOP SUITE", HEADER);
  for (int i=0; i<6; ++i) {
    const int x=8+156*(i%2), y=44+58*(i/2);
    tft.fillRoundRect(x,y,148,49,9,CARD);
    tft.fillRoundRect(x+7,y+12,23,25,5,accents[i]);
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(TFT_BLACK,accents[i]);
    char n[2]={char('1'+i),0};
    tft.drawString(n,x+18,y+25,2);
    tft.setTextDatum(ML_DATUM);
    tft.setTextColor(TFT_WHITE,CARD);
    tft.drawString(toolLabels[i],x+38,y+25,2);
  }
  tft.setTextColor(0xAD96,BG);
  tft.drawCentreString("6 OFFLINE TOOLS",160,221,2);
}

void enterTool(Tool next) {
  currentTool = next;
  const int index = static_cast<int>(next);
  const bool first = !opened[index];
  opened[index] = true;
  switch (next) {
    case Tool::Notes: first ? notes::setup() : notes::drawNotes(); break;
    case Tool::Timer: first ? timer::setup() : timer::draw(); break;
    case Tool::Crochet: first ? crochet::setup() : crochet::draw(); break;
    case Tool::Chess: first ? chess::setup() : chess::draw(); break;
    case Tool::Score: first ? tableTennis::setup() : tableTennis::render(); break;
    case Tool::Vote: first ? vote::setup() : vote::render(); break;
    default: drawMenu(); break;
  }
}

void returnToMenu() {
  menuRequested = false;
  switch (currentTool) {
    case Tool::Notes: if (!notes::leave()) return; break;
    case Tool::Timer: timer::leave(); break;
    case Tool::Crochet: crochet::confirmReset = false; break;
    case Tool::Chess: chess::leave(); break;
    case Tool::Score: tableTennis::confirming = false; break;
    case Tool::Vote: vote::confirming = false; break;
    default: return;
  }
  enterTool(Tool::Menu);
}

void setup() {
  initHardware();
  pinMode(timer::LED_RED, OUTPUT);
  timer::led(false);
  drawMenu();
}

void loop() {
  if (opened[static_cast<int>(Tool::Timer)]) timer::background(currentTool == Tool::Timer);
  switch (currentTool) {
    case Tool::Notes: notes::loop(); break;
    case Tool::Timer: timer::loop(); break;
    case Tool::Crochet: crochet::loop(); break;
    case Tool::Chess: chess::loop(); break;
    case Tool::Score: tableTennis::loop(); break;
    case Tool::Vote: vote::loop(); break;
    case Tool::Menu: {
      int x,y;
      if (tap(x,y)) for (int i=0; i<6; ++i) {
        if (hit(x,y,8+156*(i%2),44+58*(i/2),148,49)) {
          enterTool(static_cast<Tool>(i+1));
          break;
        }
      }
      break;
    }
  }
  if (menuRequested) returnToMenu();
  delay(7);
}
