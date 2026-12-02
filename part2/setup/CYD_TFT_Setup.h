// Copy beside User_Setup_Select.h in the TFT_eSPI library directory.
// Enable this file instead of the default User_Setup.h; not a sketch tab.
#pragma once
#define USER_SETUP_INFO "CYD ESP32-2432S028R (ILI9341; separate touch SPI)"
#define ILI9341_2_DRIVER
#define TFT_MISO 12
#define TFT_MOSI 13
#define TFT_SCLK 14
#define TFT_CS   15
#define TFT_DC    2
#define TFT_RST  -1
#define TFT_BL   21
#define TFT_BACKLIGHT_ON HIGH
#define LOAD_GLCD
#define LOAD_FONT2
#define LOAD_FONT4
#define LOAD_FONT6
#define LOAD_FONT7
#define LOAD_FONT8
#define SPI_FREQUENCY 40000000
#define SPI_READ_FREQUENCY 16000000
// No TOUCH_CS / USE_HSPI_PORT here: XPT2046 has its own HSPI pins in the sketch.
