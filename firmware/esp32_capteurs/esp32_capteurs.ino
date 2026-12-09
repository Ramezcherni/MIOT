// ESP32 n°1 — récepteur IR, LDR, écran OLED.
// A téléverser seulement quand la carte est branchée.
// Avant ça : Arduino IDE, carte "ESP32 Dev Module", bouton Vérifier.

#include <WiFi.h>
#include <PubSubClient.h>
#include <IRremoteESP8266.h>
#include <IRrecv.h>
#include <IRutils.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

const char* WIFI_SSID = "VOTRE_WIFI";
const char* WIFI_PASS = "VOTRE_MOT_DE_PASSE";
const char* MQTT_HOST = "192.168.1.50";  // IP de la Raspberry Pi, plus tard

const uint16_t PIN_IR = 4;
const int PIN_LDR = 34;

WiFiClient net;
PubSubClient mqtt(net);
IRrecv irrecv(PIN_IR);
decode_results results;
Adafruit_SSD1306 oled(128, 64, &Wire, -1);

void ecran(const String& a, const String& b) {
  oled.clearDisplay();
  oled.setTextSize(1);
  oled.setTextColor(SSD1306_WHITE);
  oled.setCursor(0, 8);
  oled.println(a);
  oled.setCursor(0, 32);
  oled.println(b);
  oled.display();
}

void reconnect() {
  while (!mqtt.connected()) {
    if (mqtt.connect("esp32-capteurs")) break;
    delay(2000);
  }
}

void setup() {
  Serial.begin(115200);
  Wire.begin(21, 22);
  oled.begin(SSD1306_SWITCHCAPVCC, 0x3C);
  irrecv.enableIRIn();

  WiFi.begin(WIFI_SSID, WIFI_PASS);
  while (WiFi.status() != WL_CONNECTED) delay(400);

  mqtt.setServer(MQTT_HOST, 1883);
  reconnect();
  ecran("Pret", WiFi.localIP().toString());
}

void loop() {
  if (!mqtt.connected()) reconnect();
  mqtt.loop();

  if (irrecv.decode(&results)) {
    if (results.value != 0xFFFFFFFF) {
      String code = resultToHexidecimal(&results);
      code.replace("0x", "");
      code.toUpperCase();
      String json = "{\"code\":\"" + code + "\"}";
      mqtt.publish("iot/ir/code", json.c_str());
      ecran("IR recu", code);
      Serial.println(code);
    }
    irrecv.resume();
  }

  static unsigned long t0 = 0;
  if (millis() - t0 > 2000) {
    t0 = millis();
    int lum = analogRead(PIN_LDR);
    String json = "{\"ldr\":" + String(lum) + "}";
    mqtt.publish("iot/capteurs/ldr", json.c_str());
  }
}
