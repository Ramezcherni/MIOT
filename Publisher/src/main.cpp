// SmartSense AI — Publisher (noeud capteurs, ESP32, PlatformIO + Wokwi)
//
// Capteurs  : BME280 (I2C 0x77 puce custom Wokwi, 0x76 module reel), PIR, potentiometre
//
// Flux MQTT (Mosquitto local sur le PC, via la passerelle Wokwi) :
//   publie  smartsense/device01/telemetry   toutes les 2 s (+ immediat sur changement)
//   publie  smartsense/device01/alert       a chaque changement d'alerte
//   ecoute  smartsense/device01/command     set_threshold (seuil temperature 15-40 C)
//   ecoute  smartsense/device01/ai          resultats IA publies par le serveur
//
// Scenarios :
//   1. Smart lighting   : le potentiometre (D34) regle la luminosite 0-100 %.
//   2. Motion lighting  : le PIR (D32) est envoye au Subscriber via telemetry.
//   3. Automatic door   : le PIR est envoye au Subscriber via telemetry.
//   4. Temperature      : BME280 + seuil reglable -> alerte high_temperature.
//   5. Combined control : tous les etats passent par MQTT (dashboard + serveur).

#include <WiFi.h>
#include <PubSubClient.h>
#include <Wire.h>
#include <ArduinoJson.h>
#include <Adafruit_Sensor.h>
#include <Adafruit_BME280.h>
#include <IRremote.hpp>

// ------------------------------------------------------------------ Reseau
const char* WIFI_SSID = "Wokwi-GUEST";
const char* WIFI_PASS = "";
// "host.wokwi.internal" = le PC qui fait tourner la passerelle Wokwi.
// Sur une vraie carte, mettre l'IP du PC (ex. "192.168.1.20").
const char* MQTT_HOST = "host.wokwi.internal";
const uint16_t MQTT_PORT = 1883;
const char* DEVICE_ID = "device01";
const char* CLIENT_ID = "smartsense-publisher";

// ------------------------------------------------------------------ Topics
const char* TOPIC_TELEMETRY = "smartsense/device01/telemetry";
const char* TOPIC_ALERT     = "smartsense/device01/alert";
const char* TOPIC_COMMAND   = "smartsense/device01/command";
const char* TOPIC_AI        = "smartsense/device01/ai";

// ------------------------------------------------------------------ Broches
const int PIN_I2C_SDA = 21;
const int PIN_I2C_SCL = 22;
const int PIN_PIR     = 32;
const int PIN_POT     = 34;   // regle le seuil de temperature (15-40 C)
const int PIN_IR      = 33;   // recepteur IR (commandes telecommande)

const float SEUIL_TEMP_MIN = 15.0f;
const float SEUIL_TEMP_MAX = 40.0f;
const float SEUIL_TEMP_DEFAUT = 30.0f;

// ------------------------------------------------------------------ Objets
WiFiClient net;
PubSubClient mqtt(net);
Adafruit_BME280 bme;

bool hasBME = false;

// ------------------------------------------------------------------ Etat
float temperature = NAN;
float humidite = NAN;
float pression = NAN;

int potBrut = 0;
float seuil = SEUIL_TEMP_DEFAUT;
float dernierSeuilEnvoye = -1.0f;

bool mouvement = false;
bool dernierMouvementEtat = false;
unsigned long compteurMouvements = 0;

String aiActivite = "inconnue";
bool aiAnomalie = false;

bool alerteTemp = false;
String alerteActive = "";

bool demandeTelemetryImmediate = false;
bool demandeMajAlertes = false;

// Horloges
unsigned long dernierTelemetry = 0;
unsigned long dernierCapteur = 0;
unsigned long dernierEssaiMqtt = 0;

// ------------------------------------------------------------------ Outils

bool publierAlerte(const String& type, const String& message) {
  if (!mqtt.connected()) return false;
  JsonDocument doc;
  doc["device"] = DEVICE_ID;
  doc["alert"] = type;
  doc["message"] = message;
  doc["temperature"] = round(temperature * 10.0f) / 10.0f;
  doc["threshold"] = seuil;
  if (type != "cleared") doc["source"] = (type == "ai_anomaly") ? "ai" : "device";
  char buf[240];
  serializeJson(doc, buf);
  bool ok = mqtt.publish(TOPIC_ALERT, buf);
  if (ok) {
    Serial.print("ALERTE : ");
    Serial.println(message);
  }
  return ok;
}

// ------------------------------------------------------------------ Capteurs

void lireCapteurs() {
  if (hasBME) {
    temperature = bme.readTemperature();
    humidite = bme.readHumidity();
    pression = bme.readPressure() / 100.0f;
  }
  if (isnan(temperature)) temperature = 0;
  if (isnan(humidite)) humidite = 0;
  if (isnan(pression)) pression = 0;
}

void lirePotentiometre() {
  potBrut = analogRead(PIN_POT);
  // Le potentiometre regle le seuil de temperature (15-40 C).
  float valeur = SEUIL_TEMP_MIN + (potBrut / 4095.0f) * (SEUIL_TEMP_MAX - SEUIL_TEMP_MIN);
  valeur = constrain(valeur, SEUIL_TEMP_MIN, SEUIL_TEMP_MAX);
  seuil = round(valeur * 2.0f) / 2.0f;   // pas de 0,5 C
}

void publierCommandeLampe(bool on);
void publierCommandeServo(int angle);
void publierCommandeBuzzer();

void gererIr() {
  if (!IrReceiver.decode()) return;
  uint8_t code = IrReceiver.decodedIRData.command;
  IrReceiver.resume();

  // Codes de la telecommande (NEC) : memes que cerveau.js.
  if (code == 0x30 || code == 0x7A) {
    // ON / relais ON -> lampe ON
    publierCommandeLampe(true);
  } else if (code == 0x18 || code == 0x10) {
    // OFF / relais OFF -> lampe OFF
    publierCommandeLampe(false);
  } else if (code == 0x38) {
    publierCommandeServo(90);
  } else if (code == 0x5A) {
    publierCommandeServo(0);
  } else if (code == 0x42) {
    publierCommandeBuzzer();
  }
  Serial.print("IR code: 0x");
  Serial.println(code, HEX);
}

void publierCommandeLampe(bool on) {
  if (!mqtt.connected()) return;
  JsonDocument doc;
  doc["action"] = "light";
  doc["value"] = on;
  char buf[120];
  serializeJson(doc, buf);
  mqtt.publish(TOPIC_COMMAND, buf);
}

void publierCommandeServo(int angle) {
  if (!mqtt.connected()) return;
  JsonDocument doc;
  doc["action"] = "servo";
  doc["angle"] = angle;
  char buf[120];
  serializeJson(doc, buf);
  mqtt.publish(TOPIC_COMMAND, buf);
}

void publierCommandeBuzzer() {
  if (!mqtt.connected()) return;
  mqtt.publish(TOPIC_COMMAND, "{\"action\":\"buzzer\"}");
}

void majAlertes() {
  // Meme arrondi que la telemetrie (0,1 C) pour eviter une alerte a 30,0 C > 30,0 C.
  float tempArrondie = round(temperature * 10.0f) / 10.0f;
  alerteTemp = tempArrondie > seuil;

  String nouvelle = "";
  if (alerteTemp) nouvelle = "high_temperature";
  else if (aiAnomalie) nouvelle = "ai_anomaly";

  if (nouvelle != alerteActive) {
    bool ok = true;
    if (nouvelle == "high_temperature") {
      ok = publierAlerte("high_temperature",
                         "Temperature " + String(temperature, 1) + " C > seuil " +
                             String(seuil, 1) + " C");
    } else if (nouvelle == "ai_anomaly") {
      ok = publierAlerte("ai_anomaly", "Anomalie environnementale detectee par l'IA");
    } else {
      ok = publierAlerte("cleared", "Retour a la normale");
    }
    // Ne valider le nouvel etat que si le message est parti (sinon on reessaie
    // apres la reconnexion MQTT).
    if (ok) alerteActive = nouvelle;
  }
}

// ------------------------------------------------------------------ MQTT

void onMessage(char* topic, byte* payload, unsigned int length) {
  JsonDocument doc;
  if (deserializeJson(doc, payload, length)) return;

  if (!strcmp(topic, TOPIC_AI)) {
    const char* act = doc["activity"] | "";
    if (strlen(act)) aiActivite = act;
    aiAnomalie = doc["anomaly"] | false;
    Serial.print("IA : ");
    Serial.print(aiActivite);
    Serial.print(" anomalie=");
    Serial.println(aiAnomalie ? "oui" : "non");
    demandeMajAlertes = true;
    demandeTelemetryImmediate = true;
    return;
  }

  if (!strcmp(topic, TOPIC_COMMAND)) {
    const char* action = doc["action"] | "";
    if (strcmp(action, "set_threshold") != 0) return;

    float valeur = doc["value"] | doc["valeur"] | doc["threshold"] | seuil;
    if (isnan(valeur)) return;
    valeur = constrain(valeur, SEUIL_TEMP_MIN, SEUIL_TEMP_MAX);
    seuil = round(valeur * 2.0f) / 2.0f;   // pas de 0,5 C
    Serial.print("Nouveau seuil : ");
    Serial.print(seuil, 1);
    Serial.println(" C");
    demandeMajAlertes = true;
    demandeTelemetryImmediate = true;
  }
}

void souscrire() {
  mqtt.subscribe(TOPIC_COMMAND);
  mqtt.subscribe(TOPIC_AI);
  Serial.println("Abonne a command et ai");
}

void connecterMqtt() {
  Serial.print("Connexion MQTT ");
  Serial.print(MQTT_HOST);
  Serial.println("...");

  if (mqtt.connect(CLIENT_ID)) {
    Serial.println("MQTT connecte");
    souscrire();
    // Force la publication de l'alerte et de la telemetrie apres connexion.
    demandeMajAlertes = true;
    demandeTelemetryImmediate = true;
  } else {
    Serial.print("Echec MQTT, rc=");
    Serial.println(mqtt.state());
  }
}

void maintenirMqtt() {
  if (mqtt.connected()) {
    mqtt.loop();
    return;
  }
  unsigned long maintenant = millis();
  if (maintenant - dernierEssaiMqtt < 3000) return;
  dernierEssaiMqtt = maintenant;
  connecterMqtt();
}

void publierTelemetry() {
  if (!mqtt.connected()) return;
  JsonDocument doc;
  doc["device"] = DEVICE_ID;
  doc["node"] = "publisher";
  doc["uptime"] = millis() / 1000;
  doc["temperature"] = round(temperature * 10.0f) / 10.0f;
  doc["humidity"] = round(humidite * 10.0f) / 10.0f;
  doc["pressure"] = round(pression * 10.0f) / 10.0f;
  doc["motion"] = mouvement;
  doc["motion_count"] = compteurMouvements;
  doc["pot"] = potBrut;
  doc["brightness"] = 100;                    // lampe PWM par defaut
  doc["threshold"] = seuil;
  doc["alert"] = alerteActive.length() ? alerteActive.c_str() : nullptr;
  doc["ai_activity"] = aiActivite;
  doc["ai_anomaly"] = aiAnomalie;

  char buf[380];
  serializeJson(doc, buf);
  mqtt.publish(TOPIC_TELEMETRY, buf);
}

// ------------------------------------------------------------------ Setup

void setup() {
  Serial.begin(115200);
  delay(200);

  pinMode(PIN_PIR, INPUT);
  pinMode(PIN_POT, INPUT);
  pinMode(PIN_IR, INPUT);

  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);

  // Puce custom Wokwi a 0x77, module BME280 reel a 0x76.
  hasBME = bme.begin(0x77);
  if (!hasBME) hasBME = bme.begin(0x76);
  Serial.print("BME280: ");
  Serial.println(hasBME ? "oui" : "NON (verifier I2C / adresse)");

  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print("WiFi");
  while (WiFi.status() != WL_CONNECTED) {
    delay(400);
    Serial.print(".");
  }
  Serial.println();
  Serial.print("IP : ");
  Serial.println(WiFi.localIP());

  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCallback(onMessage);
  // Le topic ai contient aussi la prediction, l'anomalie de mouvement et les
  // recommandations (payload plus grand que l'ancien message activite/anomalie).
  mqtt.setBufferSize(4096);
  mqtt.setKeepAlive(30);

  IrReceiver.begin(PIN_IR);
  lirePotentiometre();
  lireCapteurs();
  majAlertes();
  connecterMqtt();
}

// ------------------------------------------------------------------ Loop

void loop() {
  maintenirMqtt();
  unsigned long maintenant = millis();

  if (demandeMajAlertes) {
    demandeMajAlertes = false;
    majAlertes();
  }
  if (demandeTelemetryImmediate && mqtt.connected()) {
    demandeTelemetryImmediate = false;
    publierTelemetry();
    dernierTelemetry = maintenant;
    dernierSeuilEnvoye = seuil;
  }

  // Capteurs + potentiometre + LDR : toutes les secondes
  if (maintenant - dernierCapteur >= 1000) {
    dernierCapteur = maintenant;
    lireCapteurs();
    lirePotentiometre();
    majAlertes();
    // Publication immediate si le seuil a change.
    if (mqtt.connected() && seuil != dernierSeuilEnvoye) {
      publierTelemetry();
      dernierTelemetry = maintenant;
      dernierSeuilEnvoye = seuil;
    }
  }

  // IR : traitement des codes telecommande.
  gererIr();

  // PIR : detection de mouvement (scenarios 2 et 3)
  bool pir = digitalRead(PIN_PIR) == HIGH;
  if (pir != dernierMouvementEtat) {
    dernierMouvementEtat = pir;
    mouvement = pir;
    if (pir) {
      compteurMouvements++;
      Serial.println("Mouvement detecte");
    } else {
      Serial.println("Mouvement termine");
    }
    // Publication immediate pour une reaction rapide du Subscriber.
    if (mqtt.connected()) {
      publierTelemetry();
      dernierTelemetry = maintenant;
      dernierSeuilEnvoye = seuil;
    }
  }

  // Telemetrie : toutes les 2 s
  if (maintenant - dernierTelemetry >= 2000) {
    dernierTelemetry = maintenant;
    publierTelemetry();
    dernierSeuilEnvoye = seuil;
  }

  delay(10);
}
