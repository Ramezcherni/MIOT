// ESP32 emetteur pour Wokwi.
// Il lit la telecommande et la lumiere, puis publie vers le middleware.
// Dans Wokwi, le Wi-Fi simule a acces a Internet : le broker doit etre public.
// Pour rejoindre cerveau.js, lance-le avec le meme broker, pas 127.0.0.1.

#include <WiFi.h>
#include <PubSubClient.h>
#include <IRremoteESP8266.h>
#include <IRrecv.h>
#include <IRutils.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

const char* WIFI_SSID = "Wokwi-GUEST";
const char* WIFI_PASS = "";
const char* MQTT_HOST = "broker.hivemq.com";
const uint16_t PIN_IR = 4;
const int PIN_LDR = 34;

WiFiClient net;
PubSubClient mqtt(net);
IRrecv irrecv(PIN_IR);
decode_results results;
Adafruit_SSD1306 oled(128, 64, &Wire, -1);

// Identifiant unique : sur broker.hivemq.com deux cartes avec le meme
// clientId se deconnectent l'une l'autre.
String clientId = "wokwi-emetteur-";

// L'emetteur ne commande rien directement : il publie seulement le code IR
// sur iot/ir/code. C'est cerveau.js qui traduit et publie sur
// iot/actionneurs/cmd, que le recepteur ecoute.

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
    if (mqtt.connect(clientId.c_str())) break;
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

  clientId += WiFi.macAddress();

  mqtt.setServer(MQTT_HOST, 1883);
  reconnect();
  ecran("Emetteur pret", WiFi.localIP().toString());
}

void loop() {
  if (!mqtt.connected()) reconnect();
  mqtt.loop();

  if (irrecv.decode(&results)) {
    if (results.value != 0xFFFFFFFFULL) {
      String code = resultToHexidecimal(&results);
      code.replace("0x", "");
      code.toUpperCase();
      String json = "{\"code\":\"" + code + "\"}";
      bool envoye = mqtt.publish("iot/ir/code", json.c_str());
      Serial.println("IR " + code + (envoye ? " publie" : " NON publie"));
      if (!envoye) {
        reconnect();  // buffer plein ou connexion perdue : on republie
        mqtt.publish("iot/ir/code", json.c_str());
      }

      ecran("IR recu", code);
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
