//#define BAMBULE_DEBUGGING

// works with M5Stack 2.1.1, not with 3.3.7
#if defined(ARDUINO_M5STACK_ATOMS3)
#include "M5AtomS3.h"
#else if defined(ARDUINO_M5STACK_CORE2)
#include <M5Core2.h>
// for CHSV
// 3.10.3 with esp32 2.0.17: errors
#include <FastLED.h>
#include "previewR.h"
#endif
CHSV color = CHSV(0, 255, 255);
#include "OTAWebUpdater.h"
// untested
#if defined(CONFIG_BT_SPP_ENABLED)
#include <BluetoothSerial.h>
BluetoothSerial SerialBT;
#define Serial SerialBT
#endif

byte filamentOld=255;
bool updateAlways=false/*true*/;
struct rgb_t {
  byte r, g, b;
};
rgb_t progressC;
struct filament_t {
  byte uid[4];
  unsigned int nozzle_temp_max, nozzle_temp_min;
  char setting_id[9+1];
  byte mode;
  rgb_t tray_color[3];
  char tray_info_idx[5+1];
  char tray_type[9+1];
  char friendly_name[80+1];
};
filament_t filaments[]={                                                                                                                   // RFID tags:
  {{0x0A,0x58,0xB5,0x71}, 270,230, "GFSG01_05", 2,{{255,255,255},{  0,  0,  0},{  0,  0,  0}}, "GFG01", "PETG",    "Bambu\nPETG\nTranslucent"},
  {{0x8A,0x57,0xAC,0x70}, 270,240, "GFSG50_05", 1,{{ 88, 48, 97},{  0,  0,  0},{  0,  0,  0}}, "GFG50", "PETG-CF", "Bambu\nPETG-CF"},
  {{0x21,0x22,0x23,0x24}, 250,200, "GFSU00_06", 1,{{200, 16, 46},{  0,  0,  0},{  0,  0,  0}}, "GFU00", "TPU",     "Bambu\nTPU\n95A\nHF"}, // comdirect
  {{0xC5,0x39,0x9B,0xB4}, 240,190, "GFSL99_01", 3,{{255,  0,  0},{  0,178,  0},{  0,  0,255}}, "GFL96", "PLA",     "Generic\nPLA\nSilk"}, // barclaycard
  {{0x7F,0xF0,0x50,0x41}, 240,190, "GFSA00_04", 1,{{255,255,255},{  0,  0,  0},{  0,  0,  0}}, "GFA00", "PLA",     "Bambu\nPLA\nBasic"} // BahnCard
};


//#include "defines.h"
#define _ASYNC_MQTT_LOGLEVEL_               1

#include <WiFi.h>

extern "C"
{
#include "freertos/FreeRTOS.h"
#include "freertos/timers.h"
}

#define ASYNC_TCP_SSL_ENABLED       true
//#define ASYNC_TCP_SSL_ENABLED       false

// esp32 >=3.0: mbedtls/net.h: No such file or directory
#include <AsyncMQTT_ESP32.h>


#include <Arduino_JSON.h>
#include <HTTPClient.h>
HTTPClient http;

#include "MFRC522_I2C.h"
MFRC522 mfrc522(0x28);  // Create MFRC522 instance.  创建MFRC522实例


//#define MQTT_HOST         IPAddress(192, 168, 2, 110)
#define MQTT_HOST         "espressif"        // Broker address

#if ASYNC_TCP_SSL_ENABLED
#define MQTT_SECURE     true
const uint8_t MQTT_SERVER_FINGERPRINT[] = {0xae, 0x13, 0xd4, 0xd2, 0xc8, 0x90, 0xa8, 0x84, 0x95, 0x73, 0x1e, 0x07, 0x29, 0x8e, 0xb5, 0x84, 0x7c, 0x14, 0xe0, 0x54};
#define MQTT_PORT       8883
#else
#define MQTT_PORT       1883
#endif

const char *SubTopic  = "device/0309DA451001417/report";
const char *PubTopic  = "device/0309DA451001417/request";

AsyncMqttClient mqttClient;
TimerHandle_t mqttReconnectTimer;
TimerHandle_t wifiReconnectTimer;

void connectToWifi()
{
  Serial.println("Connecting to Wi-Fi...");
  WiFi.begin(/*WIFI_SSID, WIFI_PASSWORD*/);
}

void connectToMqtt()
{
  Serial.println("Connecting to MQTT...");
  mqttClient.connect();
}

void WiFiEvent(WiFiEvent_t event)
{
  switch (event)
  {
#if USING_CORE_ESP32_CORE_V200_PLUS

    case ARDUINO_EVENT_WIFI_READY:
      Serial.println("WiFi ready");
      break;

    case ARDUINO_EVENT_WIFI_STA_START:
      Serial.println("WiFi STA starting");
      break;

    case ARDUINO_EVENT_WIFI_STA_CONNECTED:
      Serial.println("WiFi STA connected");
      break;

    case ARDUINO_EVENT_WIFI_STA_GOT_IP6:
    case ARDUINO_EVENT_WIFI_STA_GOT_IP:
      Serial.print("ARDUINO_EVENT_WIFI_STA_GOT_IP[6], IP address: ");
      Serial.print(WiFi.localIP());
      Serial.print(", hostname: ");
      Serial.println(WiFi.getHostname());
      connectToMqtt();
      break;

    case ARDUINO_EVENT_WIFI_STA_LOST_IP:
      Serial.println("WiFi lost IP");
      break;

    case ARDUINO_EVENT_WIFI_STA_DISCONNECTED:
      Serial.println("ARDUINO_EVENT_WIFI_STA_DISCONNECTED");
      xTimerStop(mqttReconnectTimer, 0); // ensure we don't reconnect to MQTT while reconnecting to Wi-Fi
      //xTimerStart(wifiReconnectTimer, 0);
      break;
#else

    case SYSTEM_EVENT_STA_GOT_IP:
      Serial.println("WiFi connected");
      Serial.println("IP address: ");
      Serial.println(WiFi.localIP());
      connectToMqtt();
      break;

    case SYSTEM_EVENT_STA_DISCONNECTED:
      Serial.println("WiFi lost connection");
      xTimerStop(mqttReconnectTimer, 0); // ensure we don't reconnect to MQTT while reconnecting to Wi-Fi
      xTimerStart(wifiReconnectTimer, 0);
      break;
#endif

    default:
      Serial.print("unknown event ");
      Serial.println(event);
      break;
  }
}

void printSeparationLine()
{
  Serial.println("************************************************");
}

void onMqttConnect(bool sessionPresent)
{
  Serial.print("Connected to MQTT broker: ");
  Serial.print(MQTT_HOST);
  Serial.print(", port: ");
  Serial.println(MQTT_PORT);
  Serial.print("PubTopic: ");
  Serial.println(PubTopic);

  printSeparationLine();
  Serial.print("Session present: ");
  Serial.println(sessionPresent);

  uint16_t packetIdSub = mqttClient.subscribe(SubTopic, 0);
  Serial.print("Subscribing at QoS 0, packetId: ");
  Serial.println(packetIdSub);

  /*mqttClient.publish(PubTopic, 0, true, R"(
{
    "print": {
        "sequence_id": "0",
        "command": "gcode_line",
        "param": "M17\nM400 S1\nM1006 S1\nM1006 L70 M70 N99\nM1006 E25 F25 N35\nM1006 E27 F25 N14\nM1006 E29 F25 N24\nM1006 W\nM18"
    }
}
  )");
  Serial.println("Publishing at QoS 0");*/

  printSeparationLine();
}

void onMqttDisconnect(AsyncMqttClientDisconnectReason reason)
{
  //(void) reason;

  Serial.print("Disconnected from MQTT, reason: ");
  switch(reason) {
    case AsyncMqttClientDisconnectReason::TCP_DISCONNECTED:Serial.println("TCP_DISCONNECTED");break;
    case AsyncMqttClientDisconnectReason::MQTT_UNACCEPTABLE_PROTOCOL_VERSION:Serial.println("MQTT_UNACCEPTABLE_PROTOCOL_VERSION");break;
    case AsyncMqttClientDisconnectReason::MQTT_IDENTIFIER_REJECTED:Serial.println("MQTT_IDENTIFIER_REJECTED");break;
    case AsyncMqttClientDisconnectReason::MQTT_SERVER_UNAVAILABLE:Serial.println("MQTT_SERVER_UNAVAILABLE");break;
    case AsyncMqttClientDisconnectReason::MQTT_MALFORMED_CREDENTIALS:Serial.println("MQTT_MALFORMED_CREDENTIALS");break;
    case AsyncMqttClientDisconnectReason::MQTT_NOT_AUTHORIZED:Serial.println("MQTT_NOT_AUTHORIZED");break;
    case AsyncMqttClientDisconnectReason::ESP8266_NOT_ENOUGH_SPACE:Serial.println("ESP8266_NOT_ENOUGH_SPACE");break;
    case AsyncMqttClientDisconnectReason::TLS_BAD_FINGERPRINT:Serial.println("TLS_BAD_FINGERPRINT");break;
  }

  if (WiFi.isConnected())
  {
    xTimerStart(mqttReconnectTimer, 0);
  }
}

void onMqttSubscribe(const uint16_t& packetId, const uint8_t& qos)
{
  Serial.println("Subscribe acknowledged.");
  Serial.print("  packetId: ");
  Serial.println(packetId);
  Serial.print("  qos: ");
  Serial.println(qos);
  M5.Lcd.clear(BLACK);
}

void onMqttUnsubscribe(const uint16_t& packetId)
{
  Serial.println("Unsubscribe acknowledged.");
  Serial.print("  packetId: ");
  Serial.println(packetId);
}

char buf[4096];
char progress_json[256];
void onMqttMessage(char* topic, char* payload, const AsyncMqttClientMessageProperties& properties,
                   const size_t& len, const size_t& index, const size_t& total)
{
  bool updated=false;

  Serial.println("Publish received.");
  Serial.print("  topic: ");
  Serial.println(topic);
  Serial.print("  qos: ");
  Serial.println(properties.qos);
  Serial.print("  dup: ");
  Serial.println(properties.dup);
  Serial.print("  retain: ");
  Serial.println(properties.retain);
  Serial.print("  len: ");
  Serial.println(len);
  Serial.print("  index: ");
  Serial.println(index);
  Serial.print("  total: ");
  Serial.println(total);
  Serial.print("  payload: ");

  //String buf=String(payload,len);
  //strncpy doesn't 0-terminate!
  memcpy(buf+index,payload,len);
  buf[index+len]='\0';

  Serial.println(buf);
  //if(len!=total) return;
  if(len+index!=total) return;
  JSONVar root = JSON.parse(buf);
  if (JSON.typeof(root) == "undefined") {
    Serial.println("Parsing input failed!");
    return;
  }

  JSONVar myObject;
  if(root.hasOwnProperty("print")) {
    myObject = root["print"];
  } else {
    Serial.println("no 'print' property!");
    return;
  }
  /*Serial.print("   myObject: ");
  Serial.println(myObject);*/

  static int nozzle_temper;
  if(myObject.hasOwnProperty("nozzle_temper")) {
    nozzle_temper = (int) myObject["nozzle_temper"];
    //updated = true;
  }
  Serial.print("   nozzle_temper: ");
  Serial.println(nozzle_temper);

  static int bed_temper;
  if(myObject.hasOwnProperty("bed_temper")) {
    bed_temper = (int) myObject["bed_temper"];
    //updated = true;
  }
  Serial.print("   bed_temper: ");
  Serial.println(bed_temper);

  static unsigned int layer_num;
  if(myObject.hasOwnProperty("layer_num")) {
    layer_num = (int) myObject["layer_num"];
  }
  Serial.print("   layer_num: ");
  Serial.println(layer_num);

  static unsigned int total_layer_num;
  if(myObject.hasOwnProperty("total_layer_num")) {
    total_layer_num = (int) myObject["total_layer_num"];
  }
  Serial.print("   total_layer_num: ");
  Serial.println(total_layer_num);

  byte progress;
  if(total_layer_num!=0) {
    if(total_layer_num==layer_num) progress=0;
    else progress=100*layer_num/total_layer_num;
  }
  /*rgb_t color;
  if(nozzle_temper<40 && bed_temper<40) {color.r=0; color.g=255; color.b=0;}
  else {
    updated=true;
    if(nozzle_temper<80 && bed_temper<80) {color.r=255; color.g=255; color.b=0;}
    else {color.r=255; color.g=0; color.b=0;}
  }*/
  // 15..300 -> 2..0
  if(nozzle_temper>=40 || bed_temper>=40) updated=true;
  int clamped;
  #define BOUND_LOW   15
  #define BOUND_HIGH 300
  clamped = constrain(max(nozzle_temper,bed_temper), BOUND_LOW, BOUND_HIGH+(BOUND_HIGH-BOUND_LOW)/2);  // limits range of sensor values
  int mapped;
  mapped=map(clamped,BOUND_LOW,BOUND_HIGH+(BOUND_HIGH-BOUND_LOW)/2,255*2/6,0);
  color.setHSV(mapped, 255, 255);
  CRGB colorRGB = CRGB(color);

if(progressC.r==0 && progressC.g==0 && progressC.b==0) progressC={88,48,97};

  if(updated || updateAlways) {
    http.setReuse(true);
    http.begin("http://awtrixb92134/api/notify");
    sprintf(progress_json,R"(
{
  "progress": "%i",
  "progressC": [%i,%i,%i],
  "progressBC": [0,0,0],
  "text": "%i/%i °C",
  "noScroll": true,
  "color": [%i,%i,%i],

  "wakeup": true,
  "stack": false
}
    )",progress,progressC.r,progressC.g,progressC.b,nozzle_temper,bed_temper,/*color.r,color.g,color.b*/colorRGB[0],colorRGB[1],colorRGB[2]);
    Serial.print("    progress_json: ");
    Serial.println(progress_json);
    int httpCode = http.POST(progress_json);
    Serial.print("    httpCode: ");
    Serial.println(httpCode);
    http.end();
  }
}

void onMqttPublish(const uint16_t& packetId)
{
  Serial.println("Publish acknowledged");
  Serial.print("  packetId: ");
  Serial.println(packetId);
}

void setup()
{
#if defined(CONFIG_BT_SPP_ENABLED)
uint64_t chipid;
char chipname[256];
chipid = ESP.getEfuseMac();
sprintf(chipname, "SerialBT_%04X", (uint16_t)(chipid >> 32));
//Serial.printf("Bluetooth: %s\n", chipname);
SerialBT.begin(chipname);
#endif

  Serial.begin(115200);

  while (!Serial && millis() < 5000);

  delay(500);

  Serial.print("\nStarting FullyFeatureSSL_ESP32 on ");
  Serial.println(ARDUINO_BOARD);
  Serial.println(ASYNC_MQTT_ESP32_VERSION);

  mqttReconnectTimer = xTimerCreate("mqttTimer", pdMS_TO_TICKS(2000), pdFALSE, (void*)0, reinterpret_cast<TimerCallbackFunction_t>(connectToMqtt));
  wifiReconnectTimer = xTimerCreate("wifiTimer", pdMS_TO_TICKS(2000), pdFALSE, (void*)0, reinterpret_cast<TimerCallbackFunction_t>(connectToWifi));

  WiFi.onEvent(WiFiEvent);

  mqttClient.setCredentials("bblp","21949224");
  mqttClient.onConnect(onMqttConnect);
  mqttClient.onDisconnect(onMqttDisconnect);
  mqttClient.onSubscribe(onMqttSubscribe);
  mqttClient.onUnsubscribe(onMqttUnsubscribe);
  mqttClient.onMessage(onMqttMessage);
  mqttClient.onPublish(onMqttPublish);

  mqttClient.setServer(MQTT_HOST, MQTT_PORT);

#if ASYNC_TCP_SSL_ENABLED
  mqttClient.setSecure(MQTT_SECURE);
  /*if (MQTT_SECURE)
  {
    mqttClient.addServerFingerprint((const uint8_t *)MQTT_SERVER_FINGERPRINT);
  }*/
#endif

  connectToWifi();
  setup_OTAWebUpdater();

  Serial.println("M5.begin()");
  M5.begin();                // Init M5Core2.  初始化 M5Core2
#if defined(ARDUINO_M5STACK_CORE2)
  M5.Axp.SetVibration(false);  // Open the vibration.   关闭震动马达
  M5.Axp.SetLed(0);
#endif

#ifndef BAMBULE_DEBUGGING
  Serial.println("Wire.begin()");
  Wire.begin();  // Wire init, adding the I2C bus.  Wire初始化, 加入i2c总线
  Serial.println("PCD_Init()");
  mfrc522.PCD_Init();  // Init MFRC522.  初始化 MFRC522
  Serial.println("post PCD_Init()");
#endif

  //M5.Lcd.setTextSize(2);
  //M5.Lcd.loadFont("filename", SD);
  // src\Fonts\GFXFF
//  M5.Lcd.setFreeFont(&FreeSans18pt7b);
#if defined(ARDUINO_M5STACK_CORE2)
  M5.Lcd.setRotation(0);
  M5.Lcd.setFreeFont(&FreeSansBold24pt7b);
#else
  M5.Lcd.setRotation(2);
  M5.Lcd.setFreeFont(&FreeSansBold9pt7b);
#endif
  M5.Lcd.setBrightness(255);
  M5.Lcd.setTextDatum(MC_DATUM);
  // doesn't werk?
  M5.Lcd.setTextWrap(true, true);
  M5.Lcd.clear(WHITE);
}

unsigned int sequence_id=0;
char ams_filament_setting_json[1024];
void loop()
{
loop_OTAWebUpdater();

#ifdef BAMBULE_DEBUGGING
Serial.print(".");
#endif
    M5.update();  // Read the press state of the key.  读取按键 A, B, C 的状态
#if defined(ARDUINO_M5STACK_CORE2)
    /*Serial.print(" M5.BtnA.read(): ");Serial.print(M5.BtnA.read()); Serial.print(" M5.BtnB.read(): ");Serial.print(M5.BtnB.read()); Serial.print(" M5.BtnC.read(): ");Serial.print(M5.BtnC.read()); Serial.println();
    Serial.print(" M5.BtnA.isPressed(): ");Serial.print(M5.BtnA.isPressed()); Serial.print(" M5.BtnB.isPressed(): ");Serial.print(M5.BtnB.isPressed()); Serial.print(" M5.BtnC.isPressed(): ");Serial.print(M5.BtnC.isPressed()); Serial.println();
    Serial.print(" M5.BtnA.wasPressed(): ");Serial.print(M5.BtnA.wasPressed()); Serial.print(" M5.BtnB.wasPressed(): ");Serial.print(M5.BtnB.wasPressed()); Serial.print(" M5.BtnC.wasPressed(): ");Serial.print(M5.BtnC.wasPressed()); Serial.println();*/
    if (M5.BtnA.wasReleased() || M5.BtnA.pressedFor(1000, 200)) {
      Serial.println("BtnA");
        updateAlways=!updateAlways;
    }
#endif
#ifndef BAMBULE_DEBUGGING
    bool newCardPresent=mfrc522.PICC_IsNewCardPresent();
    //Serial.print("newCardPresent="); Serial.println(newCardPresent);
    bool readCardSerial=mfrc522.PICC_ReadCardSerial();
    //Serial.print("readCardSerial="); Serial.println(readCardSerial);
    if (!newCardPresent || !readCardSerial) {  //如果没有读取到新的卡片
        /*M5.Lcd.setCursor(0, 0);
        M5.Lcd.clear(BLACK);*/
#endif
        delay(200);
#ifndef BAMBULE_DEBUGGING
        return;
    }
#endif
#if defined(ARDUINO_M5STACK_CORE2)
    M5.Axp.SetVibration(true);  // Open the vibration.   开启震动马达
    M5.Axp.SetLed(1);
#endif
    Serial.println("RFID detected.");
    Serial.print("  UID: ");
    for (byte i = 0; i < mfrc522.uid.size; i++) {  // Output the stored UID data.  将存储的UID数据输出
        //M5.Lcd.print(mfrc522.uid.uidByte[i] < 0x10 ? " 0" : " "); M5.Lcd.print(mfrc522.uid.uidByte[i], HEX);
        Serial.print(mfrc522.uid.uidByte[i] < 0x10 ? " 0" : " "); Serial.print(mfrc522.uid.uidByte[i], HEX);
    }
    Serial.println();

    for(byte filament=0; filament<sizeof(filaments)/sizeof(filaments[0]); filament++) {
      //Serial.print("filament="); Serial.println(filament);
      bool found=true;
      for(byte uid=0; uid<sizeof(filaments[0].uid)/sizeof(filaments[0].uid[0]); uid++) {
        //Serial.print("uid="); Serial.println(uid); Serial.print("filaments[filament].uid[uid]="); Serial.println(filaments[filament].uid[uid],HEX); Serial.print("mfrc522.uid.uidByte[uid]="); Serial.println(mfrc522.uid.uidByte[uid],HEX);
        if(filaments[filament].uid[uid]!=mfrc522.uid.uidByte[uid]) {
          found=false;
          break;
        }
      }
#ifdef BAMBULE_DEBUGGING
filament=0;
#else
      if(found) {
#endif
       Serial.print("  filament: "); Serial.println(filament);
       //Serial.print("  filamentOld: "); Serial.println(filamentOld);
       if(filamentOld!=filament) {
        filamentOld=filament;
        sprintf(ams_filament_setting_json, R"(
{
  "print": {
    "ams_id": 255,
    "command": "ams_filament_setting",
    "nozzle_temp_max": %i,
    "nozzle_temp_min": %i,
    "sequence_id": "%i",
    "setting_id": "%s",
    "tray_color": "%02X%02X%02XFF",
    "tray_id": 254,
    "tray_info_idx": "%s",
    "tray_type": "%s"
  }
}
          )",
          filaments[filament].nozzle_temp_max,
          filaments[filament].nozzle_temp_min,
          sequence_id++,
          filaments[filament].setting_id,
          filaments[filament].tray_color[0].r,filaments[filament].tray_color[0].g,filaments[filament].tray_color[0].b,
          filaments[filament].tray_info_idx,
          filaments[filament].tray_type
        );
        Serial.print("  ams_filament_setting_json: ");
        Serial.println(ams_filament_setting_json);
        mqttClient.publish(PubTopic, 0, true, ams_filament_setting_json);
        
        bool sound=false;
        if(sound) {
          char gcode_line_json[1024];
          sprintf(gcode_line_json, R"(
  {
      "print": {
          "sequence_id": "%i",
          "command": "gcode_line",
          "param": "M17\nM400 S1\nM1006 S1\nM1006 L70 M70 N99\nM1006 E25 F25 N35\nM1006 E27 F25 N14\nM1006 E29 F25 N24\nM1006 W\nM18"
      }
  }
            )",
            sequence_id++
          );
          Serial.print("  gcode_line: ");
          Serial.println(gcode_line_json);
          mqttClient.publish(PubTopic, 0, true, gcode_line_json);
        }
        
        progressC=filaments[filament].tray_color[0];
        switch(filaments[filament].mode) {
        case 1:
          M5.Lcd.clear(M5.Lcd.color565(filaments[filament].tray_color[0].r,filaments[filament].tray_color[0].g,filaments[filament].tray_color[0].b));
          break;
        case 2:
          for(unsigned int y=0; y<M5.Lcd.height(); y++) {
            M5.Lcd.drawFastHLine(0,y, M5.Lcd.width(), M5.Lcd.color565(filaments[filament].tray_color[y%2].r,filaments[filament].tray_color[y%2].g,filaments[filament].tray_color[y%2].b));
          }
          break;
        case 3:
          for(byte i=0; i<3; i++) {
            M5.Lcd.fillRect(i*M5.Lcd.width()/3,0, M5.Lcd.width()/3-1,M5.Lcd.height()-1, M5.Lcd.color565(filaments[filament].tray_color[i].r,filaments[filament].tray_color[i].g,filaments[filament].tray_color[i].b));
          }
          break;
        }
        if(filaments[filament].tray_color[0].r==255 && filaments[filament].tray_color[0].g==255 && filaments[filament].tray_color[0].b==255) M5.Lcd.setTextColor(BLACK);
        else M5.Lcd.setTextColor(WHITE);
        M5.Lcd.setCursor(0/*M5.Lcd.width()/2*/, /*M5.Lcd.height()/2*//*+*/M5.Lcd.fontHeight());
        M5.Lcd.print(filaments[filament].friendly_name);

#if defined(ARDUINO_M5STACK_CORE2)
        M5.Spk.PlaySound(previewR, sizeof(previewR));  // Play the DingDong sound.  播放 DingDong 声音
#endif
      }
      break;
#ifndef BAMBULE_DEBUGGING
     } else {
      char url[80];
      sprintf(url,"http://192.168.30.1/bambule/%02X-%02X-%02X-%02X",mfrc522.uid.uidByte[0],mfrc522.uid.uidByte[1],mfrc522.uid.uidByte[2],mfrc522.uid.uidByte[3]);
      http.begin(url);
      int httpCode = http.GET();
      Serial.print("    httpCode: ");
      Serial.println(httpCode);
      http.end();
     }
#endif
    }
    //Serial.println("SetVibration(false)");
#if defined(ARDUINO_M5STACK_CORE2)
    M5.Axp.SetVibration(false);  // Open the vibration.   关闭震动马达
    M5.Axp.SetLed(0);
#endif
}
