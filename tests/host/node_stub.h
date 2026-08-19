// [build5.08] Заглушки Arduino/ESP32 для КОМПИЛЯЦИОННОЙ проверки скетча узла.
// НЕ ЧАСТЬ ПРОШИВКИ. Цель — не эмуляция, а обнаружение ошибок области
// видимости ('X was not declared in this scope') без Arduino IDE.
#pragma once
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <cstdarg>
#include <cstdlib>
#include <cmath>
#include <string>
#include <vector>

// ---- String ----
struct String : std::string {
  String() {}
  String(const char* s) : std::string(s ? s : "") {}
  String(const std::string& s) : std::string(s) {}
  String(int v)           { char b[24]; snprintf(b,sizeof(b),"%d",v);  assign(b); }
  String(unsigned v)      { char b[24]; snprintf(b,sizeof(b),"%u",v);  assign(b); }
  String(unsigned long v,int base){ char b[24]; snprintf(b,sizeof(b), base==16?"%lx":"%lu", v); assign(b); }
  String(unsigned v,int base){ char b[24]; snprintf(b,sizeof(b), base==16?"%x":"%u", v); assign(b); }
  String(int v,int base)     { char b[24]; snprintf(b,sizeof(b), base==16?"%x":"%d", v); assign(b); }
  String(uint8_t v,int base) { char b[24]; snprintf(b,sizeof(b), base==16?"%x":"%u", (unsigned)v); assign(b); }
  String(long v)          { char b[32]; snprintf(b,sizeof(b),"%ld",v); assign(b); }
  String(unsigned long v) { char b[32]; snprintf(b,sizeof(b),"%lu",v); assign(b); }
  String(float v,int d=2) { char b[40]; snprintf(b,sizeof(b),"%.*f",d,v); assign(b); }
  String(double v,int d=2){ char b[40]; snprintf(b,sizeof(b),"%.*f",d,v); assign(b); }
  int length() const { return (int)size(); }
  int indexOf(const char* p) const { auto n=find(p); return n==npos?-1:(int)n; }
  int indexOf(const String& p) const { auto n=find(p); return n==npos?-1:(int)n; }
  int indexOf(char c,int f=0) const { auto n=find(c,(size_t)f); return n==npos?-1:(int)n; }
  String substring(int a) const { return String(substr((size_t)a)); }
  String substring(int a,int b) const { return String(substr((size_t)a,(size_t)(b-a))); }
  long toInt() const { return strtol(c_str(),nullptr,10); }
  float toFloat() const { return strtof(c_str(),nullptr); }
  void trim() {}
  bool startsWith(const char* p) const { return rfind(p,0)==0; }
  void replace(const char* a,const char* b){
    size_t n; std::string A(a),B(b);
    while((n=find(A))!=npos) std::string::replace(n,A.size(),B);
  }
};
inline String operator+(const String&a,const String&b){return String(std::string(a)+std::string(b));}
inline String operator+(const String&a,const char*b){return String(std::string(a)+b);}
inline String operator+(const char*a,const String&b){return String(std::string(a)+std::string(b));}

// ---- базовые функции ----
static unsigned long millis(){return 0;}
static unsigned long micros(){return 0;}
static void delay(unsigned long){}
static void delayMicroseconds(unsigned){}
static void pinMode(int,int){}
static void digitalWrite(int,int){}
static int  digitalRead(int){return 0;}
static int  analogRead(int){return 0;}
static void attachInterrupt(int,void(*)(),int){}
static int  digitalPinToInterrupt(int p){return p;}
static void noInterrupts(){}
static void interrupts(){}
template<class T> T max(T a,T b){return a>b?a:b;}
template<class T> T min(T a,T b){return a<b?a:b;}
#define LOW 0
#define HIGH 1
#define INPUT 0
#define OUTPUT 1
#define INPUT_PULLUP 2
#define RISING 3
#define IRAM_ATTR
#define PROGMEM
#define A0 0
#define HEX 16
#define DEC 10
#define ARDUINO 200          // включает #ifdef ARDUINO в node_main_link.h/node_ec.h
#define DEVICE_DISCONNECTED_C -127.0f
using std::isfinite;
using std::isnan;
template<class T> T constrain(T v,T lo,T hi){return v<lo?lo:(v>hi?hi:v);}

struct IPAddress {
  uint8_t b[4]={0,0,0,0};
  IPAddress(){} IPAddress(uint8_t a,uint8_t c,uint8_t d,uint8_t e){b[0]=a;b[1]=c;b[2]=d;b[3]=e;}
  IPAddress(uint32_t){} 
  operator uint32_t() const {return 0;}
  uint8_t& operator[](int i){return b[i];}
  String toString() const {return String("0.0.0.0");}
  bool fromString(const String&){return true;}
  bool operator==(const IPAddress&) const {return false;}
};

// ---- Serial ----
struct SerialT {
  void begin(unsigned long){}
  void print(const char*){} void print(const String&){} void print(int){} void print(char){}
  void println(const char* s=""){(void)s;} void println(const String&){} void println(int){}
  void println(long){} void println(unsigned long){} void println(const IPAddress&){}
  void println(float){} void println(double){}
  void printf(const char*,...){}
  // Терминальный ввод: нужен стенду аттестации каскада (build6_afe_probe),
  // который управляется командами оператора через Serial Monitor.
  int  available(){ return 0; }
  int  read(){ return -1; }
  void flush(){}
} Serial;

// ---- Wire / I2C ----
struct WireT {
  void begin(int=0,int=0){} void setClock(unsigned long){}
  void beginTransmission(uint8_t){} uint8_t endTransmission(bool=true){return 0;}
  uint8_t requestFrom(uint8_t,uint8_t){return 0;}
  size_t write(uint8_t){return 1;} int read(){return 0;} int available(){return 0;}
} Wire;

// ---- WiFi ----
#define WL_CONNECTED 3
#define WIFI_AP_STA 3
#define WIFI_STA 1
#define WIFI_AP 2
struct WiFiT {
  int status(){return WL_CONNECTED;}
  void mode(int){} void persistent(bool){} void setAutoReconnect(bool){} void setSleep(bool){}
  void begin(const char*,const char*){} void disconnect(bool=false,bool=false){}
  void config(IPAddress,IPAddress,IPAddress,IPAddress){}
  bool softAP(const char*,const char*,int=1,bool=false,int=4){return true;}
  bool softAPConfig(IPAddress,IPAddress,IPAddress){return true;}
  IPAddress localIP(){return IPAddress();}
  IPAddress softAPIP(){return IPAddress();}
  IPAddress subnetMask(){return IPAddress();}
  int RSSI(){return -50;}
  void setHostname(const char*){}
  int scanNetworks(){return 0;}
  String SSID(int){return String("");}
} WiFi;

struct WiFiUDP {
  void begin(uint16_t){} int parsePacket(){return 0;}
  int read(char*,size_t){return 0;}
  void beginPacket(IPAddress,uint16_t){} void endPacket(){}
  void print(const String&){} size_t write(const uint8_t*,size_t){return 0;}
};
struct MDNSt { bool begin(const char*){return true;} IPAddress queryHost(const char*){return IPAddress();}
               void addService(const char*,const char*,uint16_t){} } MDNS;

// ---- HTTP ----
#define HTTP_GET 1
#define HTTP_POST 2
#define HTTP_ANY 3
struct WebServer {
  WebServer(int=80){}
  void begin(){} void handleClient(){} void enableCORS(bool){}
  void collectHeaders(const char**,size_t){}
  void on(const char*,void(*)()){}
  void on(const char*,int,void(*)()){}
  void send(int,const char*,const String&){}
  void sendHeader(const char*,const String&){}
  String arg(const char*){return String("");}
  bool hasArg(const char*){return false;}
  String header(const char*){return String("");}
  bool hasHeader(const char*){return false;}
  int method(){return HTTP_GET;}
  String uri(){return String("");}
};
struct HTTPClient {
  void setConnectTimeout(int){} void setTimeout(int){}
  bool begin(const String&){return true;} void end(){}
  void addHeader(const char*,const String&){}
  int POST(const String&){return 200;}
  String getString(){return String("{\"ok\":true}");}
  String errorToString(int){return String("");}
};

// ---- Preferences ----
struct Preferences {
  bool begin(const char*,bool=false){return true;} void end(){}
  String getString(const char*,String d=String("")){return d;}
  void putString(const char*,const String&){}
  uint32_t getUInt(const char*,uint32_t d=0){return d;}
  void putUInt(const char*,uint32_t){}
  int getInt(const char*,int d=0){return d;}
  void putInt(const char*,int){}
  uint8_t getUChar(const char*,uint8_t d=0){return d;}
  void putUChar(const char*,uint8_t){}
  bool getBool(const char*,bool d=false){return d;}
  // Блочное хранение: стенд аттестации сохраняет массив паспортов каналов
  // целиком, чтобы результат многочасовой аттестации пережил перезагрузку.
  size_t putBytes(const char*,const void*,size_t n){return n;}
  size_t getBytes(const char*,void*,size_t n){return n;}
  size_t getBytesLength(const char*){return 0;}
  void putBool(const char*,bool){}
  float getFloat(const char*,float d=0){return d;}
  void putFloat(const char*,float){}
};

// ---- ArduinoJson (минимум) ----

struct JsonRef {
  JsonRef operator[](const char*){return JsonRef();}
  template<class T> JsonRef& operator=(T){return *this;}
  operator String() const {return String("");}
};
struct JsonObject { JsonRef operator[](const char*){return JsonRef();} };
struct JsonArray  { JsonObject createNestedObject(){return JsonObject();} };
struct DynamicJsonDocument {
  DynamicJsonDocument(size_t){}
  JsonRef operator[](const char*){return JsonRef();}
  JsonArray createNestedArray(const char*){return JsonArray();}
};
static void serializeJson(DynamicJsonDocument&, String& out){ out = String("{}"); }

// ---- SPI / TFT ----
struct SPIt { void begin(int,int,int,int){} } SPI;
#define ST77XX_BLACK 0
#define ST77XX_WHITE 1
#define ST77XX_RED 2
#define ST77XX_GREEN 3
#define ST77XX_YELLOW 4
#define ST77XX_CYAN 5
#define ST77XX_ORANGE 6
#define ST77XX_MAGENTA 7
#define ST77XX_BLUE 8
#define INITR_BLACKTAB 0
#define INITR_GREENTAB 1
struct Adafruit_ST7735 {
  Adafruit_ST7735(int,int,int){}
  void initR(int){} void fillScreen(uint16_t){} void setRotation(int){}
  void setTextWrap(bool){} void setCursor(int,int){} void setTextColor(uint16_t){}
  void setTextColor(uint16_t,uint16_t){} void setTextSize(int){}
  void print(const char*){} void print(const String&){} void print(float,int=2){} void print(int){}
  void println(const char*){} void printf(const char*,...){}
  void fillRect(int,int,int,int,uint16_t){} void drawRect(int,int,int,int,uint16_t){}
  void drawFastHLine(int,int,int,uint16_t){} void drawFastVLine(int,int,int,uint16_t){}
  void drawPixel(int,int,uint16_t){}
  void drawRoundRect(int,int,int,int,int,uint16_t){}
  void fillRoundRect(int,int,int,int,int,uint16_t){}
  void drawRGBBitmap(int,int,uint16_t*,int,int){}
  void drawLine(int,int,int,int,uint16_t){}
  void fillCircle(int,int,int,uint16_t){}
};
struct GFXcanvas16 {
  GFXcanvas16(int,int){}
  void fillScreen(uint16_t){} void setCursor(int,int){} void setTextColor(uint16_t){}
  void setTextSize(int){} void print(const char*){} void print(const String&){}
  void print(float,int=2){} void print(int){} void printf(const char*,...){}
  void fillRect(int,int,int,int,uint16_t){} void drawRect(int,int,int,int,uint16_t){}
  void drawFastHLine(int,int,int,uint16_t){} void drawFastVLine(int,int,int,uint16_t){}
  uint16_t* getBuffer(){static uint16_t b[1]; return b;}
  void drawRoundRect(int,int,int,int,int,uint16_t){}
  void fillRoundRect(int,int,int,int,int,uint16_t){}
  void drawLine(int,int,int,int,uint16_t){}
  void fillCircle(int,int,int,uint16_t){}
  void setTextColor(uint16_t,uint16_t){}
  int width(){return 160;} int height(){return 128;}
};

// ---- 1-Wire / Dallas ----
struct OneWire { OneWire(int){} void begin(int){} };
struct DeviceAddress { uint8_t a[8]; uint8_t& operator[](int i){return a[i];} };
struct DallasTemperature {
  DallasTemperature(OneWire*){} void begin(){}
  int getDeviceCount(){return 0;}
  bool getAddress(DeviceAddress&,int){return false;}
  void setResolution(int){} void requestTemperatures(){}
  float getTempC(DeviceAddress){return 0;}
  float getTempCByIndex(int){return 25.0f;}
  void setWaitForConversion(bool){}
  bool isConversionComplete(){return true;}
};

// ---- ESP ----
struct ESPt { void restart(){} uint32_t getFreeHeap(){return 100000;} } ESP;
static uint32_t esp_random(){return 12345;}

// ---- FreeRTOS / heap_caps (Build 6: задачи по ядрам, буфер в PSRAM) ----
#define MALLOC_CAP_INTERNAL 0x800
#define MALLOC_CAP_SPIRAM   0x400
#define MALLOC_CAP_8BIT     0x004
static void* heap_caps_malloc(size_t sz, uint32_t){ return malloc(sz); }
static void* heap_caps_realloc(void* p, size_t sz, uint32_t){ return realloc(p,sz); }
static size_t heap_caps_get_free_size(uint32_t){ return 100000; }
static size_t heap_caps_get_largest_free_block(uint32_t){ return 80000; }

typedef void* QueueHandle_t;
typedef void* TaskHandle_t;
typedef int BaseType_t;
#define pdTRUE 1
#define pdFALSE 0
#define pdMS_TO_TICKS(x) (x)
static QueueHandle_t xQueueCreate(int,int){ static int q; return &q; }
static BaseType_t xQueueSend(QueueHandle_t,const void*,int){ return pdTRUE; }
static BaseType_t xQueueReceive(QueueHandle_t,void*,int){ return pdFALSE; }
static BaseType_t xQueuePeek(QueueHandle_t,void*,int){ return pdFALSE; }
static void vTaskDelay(int){}
static BaseType_t xTaskCreatePinnedToCore(void(*)(void*),const char*,int,void*,int,TaskHandle_t*,int){ return pdTRUE; }

// ---- EspUsbHost (Build 6: транспорт SCPI к блоку питания) ----
struct EspUsbHostDeviceInfo {
  uint16_t vid=0, pid=0;
  uint8_t  address=0;
  const char* product=nullptr;
};
struct EspUsbHost {
  bool begin(){return true;}
  void task(){}
  const char* lastErrorName(){return "";}
  void onDeviceConnected(void(*)(const EspUsbHostDeviceInfo&)){}
  void onDeviceDisconnected(void(*)(const EspUsbHostDeviceInfo&)){}
};
struct EspUsbHostCdcSerial {
  EspUsbHostCdcSerial(EspUsbHost&){}
  bool begin(unsigned long){return true;}
  void end(){}
  bool connected(){return true;}
  void setAddress(uint8_t){}
  void clearAddress(){}
  void setBaudRate(unsigned long){}
  void setDtr(bool){}
  void setRts(bool){}
  int  available(){return 0;}
  int  read(){return -1;}
  void print(const char*){}
  void print(const String&){}
};
static void xQueueOverwrite(QueueHandle_t,const void*){}
