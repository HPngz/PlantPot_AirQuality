#include <Adafruit_GFX.h>
#include <Adafruit_ST7735.h>
#include <SPI.h>
#include "DHTesp.h"
#include "pic.h"
#include "temp.h"
#include "hum.h"
#include "aqi.h"

// ================= TFT =================
#define TFT_CS   5
#define TFT_DC   2
#define TFT_RST  14
Adafruit_ST7735 tft(TFT_CS, TFT_DC, TFT_RST);

// ================= Sensor =================
const int DHT_PIN = 4;
const int MQ135_PIN = 33;
DHTesp dht;

// ================= Button =================
#define BTN_PIN 25 

// ================= Screen =================
const int SCREEN_WIDTH  = 128;
const int SCREEN_HEIGHT = 160;

// ================= Table Layout of Integrated Mode =================
const int TOP_AREA_H   = SCREEN_HEIGHT / 3;
const int DATA_AREA_H  = SCREEN_HEIGHT - TOP_AREA_H;
const int ROW_H        = DATA_AREA_H / 3;
const int COL_SPLIT_X  = 60;

// ================= Mode Switch =================
bool autoPage = false;      // 上电默认整合模式
int page = 0;
const int TOTAL_PAGES = 3;

// ================= Timer =================
unsigned long lastPageSwitch = 0;
const unsigned long PAGE_INTERVAL = 1500;
bool forceRedraw = true;  //切换模式时强制显示，否则会因为计时器在等，黑屏几秒
unsigned long bootTime = 0; //避免开机时按钮数据混乱，误触发

// ================= Button Debounce =================
int lastBtnState   = HIGH;
int stableBtnState = HIGH; //确定按钮稳定的值，防抖动
unsigned long lastBtnTime = 0;
const unsigned long BTN_DEBOUNCE = 30; //按钮防抖
const unsigned long BOOT_DELAY = 1000; //开机后1s暂停检测，防止误触

// ================= Table State =================
bool tableJustEntered = true;   // 刚进入整合模式，控制画一次表格，防止闪烁

// ================= Color =================
#define WHITE  0xFFFF
#define BLACK  0x0000
#define RED    0xF800
#define GREEN  0x07E0
#define BLUE   0x001F
#define YELLOW 0xFFE0
#define CYAN   0x07FF
#define ORANGE 0xFC00
#define BROWN  0xA145

// ================= Last Values =================
float lastTemp = -99; //初始化/切换模式时保证判断条件符合不相同，刷新到新的数值
float lastHum  = -99;
int   lastAQI  = -1;
int lastPPTPage = -1;

// ================= TextWidth =================
int getTextWidth(String text, int size) {
  return text.length() * 6 * size; //adafruit—gfx的字体，每个字符宽度是6px
}

// ================= Color Mapping =================
uint16_t getTempColor(float t) {
  if (t < 15) return BLUE;
  if (t <= 25) return GREEN;
  return RED;
}

uint16_t getHumColor(float h) {
  if (h < 30) return BROWN;
  if (h <= 60) return GREEN;
  return BLUE;
}

uint16_t getAQIColor(int a) {
  if (a <= 20) return RED;
  if (a <= 40) return ORANGE;
  if (a <= 60) return YELLOW;
  if (a <= 80) return CYAN;
  return GREEN;
}

// ================= Image-Centered =================
void drawCenteredImage(const uint16_t* image) {
  int imgX = (SCREEN_WIDTH - IMG_SIZE) / 2;
  int imgY = (TOP_AREA_H - IMG_SIZE) / 2;
  tft.drawRGBBitmap(imgX, imgY, image, IMG_SIZE, IMG_SIZE);
}

// ================= Top Image =================
void drawTopImage() {
  drawCenteredImage(topImage);
}

// ================= PPT Top Image =================
void drawPPTTopImage(int page) {
  if (page == 0) {
    drawCenteredImage(tempImage);
  }
  else if (page == 1) {
    drawCenteredImage(humImage);
  }
  else {
    drawCenteredImage(aqiImage);
  }
}


// ================= Draw Table Frame =================
void drawTableFrame() {

  tft.fillScreen(BLACK);

  //画横线
  tft.drawLine(0, TOP_AREA_H, SCREEN_WIDTH, TOP_AREA_H, WHITE); //（起点，终点，颜色）
  for (int i = 1; i <= 2; i++) { //画两条
    int y = TOP_AREA_H + i * ROW_H;
    tft.drawLine(0, y, SCREEN_WIDTH, y, WHITE);
  }

  drawTopImage();

  //画竖线
  tft.drawLine(COL_SPLIT_X, TOP_AREA_H, COL_SPLIT_X, SCREEN_HEIGHT, WHITE);

  //左侧标题
  tft.setTextSize(2);
  tft.setTextColor(WHITE, BLACK);

  String labels[3] = {"Temp", "Hum", "AQI"};

  for (int i = 0; i < 3; i++) {
    int y = TOP_AREA_H + i * ROW_H;
    int w = getTextWidth(labels[i], 2);
    int x = (COL_SPLIT_X - w) / 2;
    int textY = y + (ROW_H - 16) / 2;
    tft.setCursor(x, textY);
    tft.print(labels[i]);
  }
}

// ================= Draw Table Value =================
void drawTableValue(int row, String value, uint16_t color) {

  int y = TOP_AREA_H + row * ROW_H;

  //把数值的地方清空
  tft.fillRect(
    COL_SPLIT_X + 1,
    y + 1,
    SCREEN_WIDTH - COL_SPLIT_X - 2,
    ROW_H - 2,
    BLACK
  );

  tft.setTextSize(2);
  tft.setTextColor(color, BLACK);

  int w = getTextWidth(value, 2);
  int cellW = SCREEN_WIDTH - COL_SPLIT_X;
  int x = COL_SPLIT_X + (cellW - w) / 2;
  int textY = y + (ROW_H - 16) / 2;

  tft.setCursor(x, textY);
  tft.print(value);
}

// ================= Center Text in Auto Mode =================
void drawCenteredText(String text, int y, int size, uint16_t color) {
  int w = getTextWidth(text, size);
  int x = (SCREEN_WIDTH - w) / 2;
  tft.setTextSize(size);
  tft.setTextColor(color, BLACK);
  tft.setCursor(x, y);
  tft.print(text);
}

// ================= Sensor Reader =================
void readSensors(float &temp, float &hum, int &aqi) {
  // 读温湿度
  auto d = dht.getTempAndHumidity();
  temp = d.temperature;
  hum = d.humidity;

  // 读空气质量（平均10次）
  float sum = 0;
  for (int i = 0; i < 10; i++) {
    sum += analogRead(MQ135_PIN);
  }
  float v = (sum / 10.0) * (3.3 / 4095.0);
  aqi = constrain(100 - (int)((v / 3.3) * 100), 0, 100);
}

// ================= Mode Toggle =================
void toggleMode() {
  autoPage = !autoPage;
  page = 0;
  lastPageSwitch = millis();
  forceRedraw = true;

  // 重置所有上次的值
  lastTemp = -99;
  lastHum = -99;
  lastAQI = -1;

  if (!autoPage) {
    tableJustEntered = true;
  }
}

// ================= Button =================
void checkButton() {
  static bool buttonReady = false;

  // 启动后延迟1秒再检测按钮
  if (!buttonReady) {
    if (millis() - bootTime < BOOT_DELAY) return;
    int btn = digitalRead(BTN_PIN);
    lastBtnState = btn;
    stableBtnState = btn;
    buttonReady = true;
    return;
  }

  // 读取按钮
  int btn = digitalRead(BTN_PIN);

  // 状态改变，重置防抖计时
  if (btn != lastBtnState) {
    lastBtnTime = millis();
    lastBtnState = btn;
  }

  // 防抖：稳定后才触发
  if (millis() - lastBtnTime > BTN_DEBOUNCE) {
    if (stableBtnState != btn) {
      stableBtnState = btn;
      if (stableBtnState == LOW) {
        toggleMode();
      }
    }
  }
}

// ================= Update PPT Page=================
void updatePPTPage(float temp, float hum, int aqi) {
  // 清除下半区
  tft.fillRect(0, TOP_AREA_H, SCREEN_WIDTH, DATA_AREA_H, BLACK);

  // 只有页面变了才画顶部图
  if (page != lastPPTPage) {
    drawPPTTopImage(page);
    lastPPTPage = page;
  }

  int y = TOP_AREA_H + 10;

  if (page == 0) {
    drawCenteredText("Temp", y, 2, WHITE);
    drawCenteredText(String(temp, 1) + "C", y + 40, 3, getTempColor(temp));
  }
  else if (page == 1) {
    drawCenteredText("Humidity", y, 2, WHITE);
    drawCenteredText(String(hum, 1) + "%", y + 40, 3, getHumColor(hum));
  }
  else {
    drawCenteredText("AirQual", y, 2, WHITE);
    drawCenteredText(String(aqi) + "%", y + 40, 3, getAQIColor(aqi));
  }

  page = (page + 1) % TOTAL_PAGES;
}

// ================= SETUP =================
void setup() {

  Serial.begin(115200);
  bootTime = millis();

  pinMode(BTN_PIN, INPUT_PULLUP);
  dht.setup(DHT_PIN, DHTesp::DHT11);

  tft.initR(INITR_BLACKTAB);
  tft.fillScreen(BLACK);

  drawTableFrame();
}

// ================= LOOP =================
void loop() {

  // 读取传感器
  float temp, hum;
  int aqi;
  readSensors(temp, hum, aqi);

  // 检查按钮
  checkButton();

  // ===== PPT MODE =====
  if (autoPage) {
    if (forceRedraw || millis() - lastPageSwitch >= PAGE_INTERVAL) {
      forceRedraw = false;
      lastPageSwitch = millis();
      updatePPTPage(temp, hum, aqi);
    }
  }

  // ===== TABLE MODE =====
  else {
    // 刚进入表格模式，画一次框架
    if (tableJustEntered) {
      drawTableFrame();
      tableJustEntered = false;
    }

    // 温度变化就更新
    if (temp != lastTemp) {
      drawTableValue(0, String(temp, 1) + "C", getTempColor(temp));
      lastTemp = temp;
    }

    // 湿度变化就更新
    if (hum != lastHum) {
      drawTableValue(1, String(hum, 1) + "%", getHumColor(hum));
      lastHum = hum;
    }

    // AQI 变化超过2就更新
    if (lastAQI < 0 || abs(aqi - lastAQI) >= 2) {
      drawTableValue(2, String(aqi) + "%", getAQIColor(aqi));
      lastAQI = aqi;
    }
  }
}