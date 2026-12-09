// ESP32 n°2 — LED, buzzer, relais, servomoteur.
// A téléverser seulement quand la carte est branchée.

#include <WiFi.h>
#include <PubSubClient.h>
#include <ESP32Servo.h>
#include <ArduinoJson.h>

const char* WIFI_SSID = "VOTRE_WIFI";
const char* WIFI_PASS = "VOTRE_MOT_DE_PASSE";
const char* MQTT_HOST = "192.168.1.50";

const int PIN_R = 25, PIN_G = 26, PIN_B = 27;
const int PIN_BUZZ = 13, PIN_RELAIS = 18, PIN_SERVO = 14;
const bool RELAIS_ACTIF_BAS = true;

WiFiClient net;
PubSubClient mqtt(net);
Servo volet;
bool lampe = false, relais = false;

void couleur(int r, int g, int b) {
  ledcWrite(0, r);
  ledcWrite(1, g);
  ledcWrite(2, b);
}

void ecrireRelais(bool on) {
  bool niveau = RELAIS_ACTIF_BAS ? !on : on;
  digitalWrite(PIN_RELAIS, niveau ? HIGH : LOW);
}

void publier() {
  StaticJsonDocument<160> doc;
  doc["lampe"] = lampe;
  doc["relais"] = relais;
  doc["servo"] = volet.read();
  char buf[160];
  serializeJson(doc, buf);
  mqtt.publish("iot/actionneurs/etat", buf);
}

void onMessage(char* topic, byte* payload, unsigned int len) {
  StaticJsonDocument<160> doc;
  if (deserializeJson(doc, payload, len)) return;
  const char* action = doc["action"];
  if (!action) return;

  if (!strcmp(action, "lampe")) {
    lampe = doc["valeur"] | false;
    couleur(lampe ? 255 : 0, lampe ? 255 : 0, lampe ? 255 : 0);
  } else if (!strcmp(action, "relais")) {
    relais = doc["valeur"] | false;
    ecrireRelais(relais);
  } else if (!strcmp(action, "servo")) {
    volet.write(doc["angle"] | 0);
  } else if (!strcmp(action, "buzzer")) {
    digitalWrite(PIN_BUZZ, HIGH);
    delay(200);
    digitalWrite(PIN_BUZZ, LOW);
  }
  publier();
}

void reconnect() {
  while (!mqtt.connected()) {
    if (mqtt.connect("esp32-actionneurs")) {
      mqtt.subscribe("iot/actionneurs/cmd");
      break;
    }
    delay(2000);
  }
}

void setup() {
  ledcSetup(0, 5000, 8);
  ledcAttachPin(PIN_R, 0);
  ledcSetup(1, 5000, 8);
  ledcAttachPin(PIN_G, 1);
  ledcSetup(2, 5000, 8);
  ledcAttachPin(PIN_B, 2);
  pinMode(PIN_BUZZ, OUTPUT);
  pinMode(PIN_RELAIS, OUTPUT);
  ecrireRelais(false);
  volet.attach(PIN_SERVO);
  volet.write(0);

  WiFi.begin(WIFI_SSID, WIFI_PASS);
  while (WiFi.status() != WL_CONNECTED) delay(400);
  mqtt.setServer(MQTT_HOST, 1883);
  mqtt.setCallback(onMessage);
  reconnect();
  publier();
}

void loop() {
  if (!mqtt.connected()) reconnect();
  mqtt.loop();
}
