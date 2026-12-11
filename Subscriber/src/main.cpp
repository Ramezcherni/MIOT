
// ESP32 recepteur pour Wokwi

#include <WiFi.h>
#include <PubSubClient.h>
#include <ESP32Servo.h>
#include <ArduinoJson.h>

const char* WIFI_SSID = "Wokwi-GUEST";
const char* WIFI_PASS = "";
const char* MQTT_HOST = "broker.hivemq.com";

const int PIN_R = 25, PIN_G = 26, PIN_B = 27;
const int PIN_BUZZ = 13, PIN_RELAIS = 18, PIN_SERVO = 14;

const bool RELAIS_ACTIF_BAS = true;

WiFiClient net;
PubSubClient mqtt(net);
Servo volet;

// Identifiant unique : deux cartes avec le meme clientId sur un broker
// public se deconnectent l'une l'autre.
String clientId = "wokwi-recepteur-";

bool lampe = false, relais = false;

// RGB LED - ESP32 Core 3.x
void couleur(int r, int g, int b) {
  ledcWrite(PIN_R, r);
  ledcWrite(PIN_G, g);
  ledcWrite(PIN_B, b);
}

void ecrireRelais(bool on) {
  bool niveau = RELAIS_ACTIF_BAS ? !on : on;
  digitalWrite(PIN_RELAIS, niveau ? HIGH : LOW);
}

void publier() {
  JsonDocument doc;

  doc["lampe"] = lampe;
  doc["relais"] = relais;
  doc["servo"] = volet.read();

  char buf[160];
  serializeJson(doc, buf);

  mqtt.publish("iot/actionneurs/etat", buf);
}

void onMessage(char* topic, byte* payload, unsigned int len) {
  JsonDocument doc;

  if (deserializeJson(doc, payload, len)) return;

  const char* action = doc["action"];
  if (!action) return;

  Serial.print("Ordre recu : ");
  Serial.println(action);

  if (!strcmp(action, "lampe")) {
    lampe = doc["valeur"] | false;

    couleur(
      lampe ? 255 : 0,
      lampe ? 255 : 0,
      lampe ? 255 : 0
    );

  } else if (!strcmp(action, "relais")) {
    relais = doc["valeur"] | false;
    ecrireRelais(relais);

  } else if (!strcmp(action, "servo")) {
    int angle = doc["angle"] | 0;
    angle = constrain(angle, 0, 180);
    volet.write(angle);

  } else if (!strcmp(action, "buzzer")) {
    digitalWrite(PIN_BUZZ, HIGH);
    delay(200);
    digitalWrite(PIN_BUZZ, LOW);
  }

  publier();
}

void reconnect() {
  while (!mqtt.connected()) {
    if (mqtt.connect(clientId.c_str())) {
      mqtt.subscribe("iot/actionneurs/cmd");
      Serial.println("Abonne a iot/actionneurs/cmd");
      break;
    }

    delay(2000);
  }
}

void setup() {
  Serial.begin(115200);

  // Configure RGB PWM - ESP32 Core 3.x
  ledcAttach(PIN_R, 5000, 8);
  ledcAttach(PIN_G, 5000, 8);
  ledcAttach(PIN_B, 5000, 8);

  pinMode(PIN_BUZZ, OUTPUT);
  pinMode(PIN_RELAIS, OUTPUT);

  ecrireRelais(false);

  volet.attach(PIN_SERVO);
  volet.write(0);

  WiFi.begin(WIFI_SSID, WIFI_PASS);

  while (WiFi.status() != WL_CONNECTED) {
    delay(400);
  }

  clientId += WiFi.macAddress();

  mqtt.setServer(MQTT_HOST, 1883);
  mqtt.setCallback(onMessage);

  reconnect();
  publier();
}

void loop() {
  if (!mqtt.connected()) reconnect();

  mqtt.loop();
}
