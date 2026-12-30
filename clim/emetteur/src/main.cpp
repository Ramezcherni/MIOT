// SmartSense AI — Clim Emetteur (noeud capteurs, ESP32, PlatformIO)
//
// Capteurs : BME280 (I2C SDA 21 / SCL 22, 0x76 ou 0x77, detection auto),
//            potentiometre (D34) = consigne temperature clim 16-30 C,
//            recepteur IR (D27) = telecommande.
//
// Flux MQTT (Mosquitto local sur le PC) :
//   publie  smartsense/device01/telemetry   toutes les 2 s (+ immediat sur changement)
//   publie  smartsense/device01/alert       sur changement (high_temperature / ai_anomaly / cleared)
//   ecoute  smartsense/device01/command     set_threshold (consigne 16-30 C)
//   ecoute  smartsense/device01/ai          activite / anomalie IA
//   publie  smartsense/device01/command     ordres issus de la telecommande IR
//
// Communication : tout passe par Mosquitto sur le PC (plus d'ESP-NOW).
// Telecommande : touche 1 ouvre la clim, touche 2 ferme la clim, touches
// d'affichage (temperature / consigne / etat) et silence.

#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#if __has_include(<Adafruit_BME280.h>)
#include <Adafruit_BME280.h>
#define HAS_BME_LIB 1
#else
#define HAS_BME_LIB 0
#endif

// ------------------------------------------------------------------ Reseau
// Wokwi : "Wokwi-GUEST" + "host.wokwi.internal" (passerelle Wokwi vers le PC).
const char* WIFI_SSID = "Orange-1607";
const char* WIFI_PASS = "E3HM6N7eBqH";
const char* MQTT_HOST = "192.168.1.109";
const uint16_t MQTT_PORT = 1883;
const char* DEVICE_ID = "device01";
const char* CLIENT_ID = "smartsense-clim-emetteur";
// ------------------------------------------------------------------ ThingsBoard (MQTT direct)
const char* TB_HOST = "mqtt.eu.thingsboard.cloud";
const uint16_t TB_PORT = 1883;
const char* TB_TOKEN = "gJ9z0dRCMFe8gFvK0XwW";
const char* TB_TOPIC_TELEMETRY = "v1/devices/me/telemetry";
// ------------------------------------------------------------------ Topics
const char* TOPIC_TELEMETRY = "smartsense/device01/telemetry";
const char* TOPIC_ALERT     = "smartsense/device01/alert";
const char* TOPIC_COMMAND   = "smartsense/device01/command";
const char* TOPIC_AI        = "smartsense/device01/ai";

// ------------------------------------------------------------------ Broches
const int PIN_I2C_SDA = 21;
const int PIN_I2C_SCL = 22;
const int PIN_POT     = 34;
const int PIN_IR      = 27;

const int CONSIGNE_MIN = 16;
const int CONSIGNE_MAX = 30;

// ------------------------------------------------------------------ Objets
WiFiClient net;
PubSubClient mqtt(net);
WiFiClient netTB;
PubSubClient mqttTB(netTB);
#if HAS_BME_LIB
Adafruit_BME280 bme;
#endif

// ------------------------------------------------------------------ Etat capteurs
float temperature = 0.0f;
float humidite = 0.0f;
float pression = 0.0f;
bool bmePresent = false;
bool bmeOk = false;          // Adafruit_BME280
bool bmeWireOk = false;      // lecture registres brute (secours)
uint8_t bmeWireAddr = 0;
uint16_t digT1 = 0;
int16_t digT2 = 0;
int16_t digT3 = 0;
unsigned long dernierEssaiBme = 0;

// ------------------------------------------------------------------ Etat potentiometre / consigne
int potBrut = 0;
int luminosite = 0;
int consignePot = 24;
int consigne = 24;
int dernierPotBrut = -1;
bool potInitialise = false;

bool overrideActif = false;      // consigne imposee par le dashboard (set_threshold)
int potBrutOverride = 0;

// ------------------------------------------------------------------ Etat IA / alertes
String aiActivite = "inconnue";
bool aiAnomalie = false;
bool alerteTemp = false;
String alerteActive = "";

bool demandeTelemetryImmediate = false;
bool demandeMajAlertes = false;

// ------------------------------------------------------------------ Horloges
unsigned long dernierTelemetry = 0;
unsigned long dernierCapteur = 0;
unsigned long dernierEssaiMqtt = 0;
unsigned long dernierEssaiTb = 0;
unsigned long dernierIrMs = 0;
int dernierConsignePubliee = -1;

// ------------------------------------------------------------------ Decodage IR (interruption)
volatile uint8_t irState = 0;
volatile uint8_t irBit = 0;
volatile uint32_t irValue = 0;
volatile uint32_t irPendingCode = 0;
volatile unsigned long irLastEdgeUs = 0;
volatile uint32_t irEdgeCount = 0;
uint32_t lastIrEdgeSeen = 0;
uint32_t irReportBaseEdges = 0;
unsigned long lastIrActivityMs = 0;
bool irRawReported = false;

void IRAM_ATTR onIrEdge() {
  unsigned long now = micros();
  unsigned long dur = now - irLastEdgeUs;
  irLastEdgeUs = now;
  irEdgeCount = irEdgeCount + 1;

  int level = digitalRead(PIN_IR);
  if (level == HIGH) {
    // Fin d'une impulsion LOW
    if (dur >= 7000 && dur <= 11500) {
      irState = 1;
      return;
    }
    if (irState == 2 && (dur < 200 || dur > 1200)) {
      irState = 0;
    }
  } else {
    // Fin d'une impulsion HIGH
    if (irState == 1) {
      if (dur >= 3500 && dur <= 5500) {
        irState = 2;
        irBit = 0;
        irValue = 0;
      } else {
        irState = 0;
      }
      return;
    }
    if (irState == 2) {
      if (dur < 200 || dur > 2500) {
        irState = 0;
        return;
      }
      irValue >>= 1;
      if (dur > 1050) irValue |= 0x80000000UL;
      irBit = irBit + 1;
      if (irBit == 32) {
        irPendingCode = irValue;
        irState = 0;
      }
    }
  }
}

bool lireNec(uint32_t& code) {
  noInterrupts();
  uint32_t c = irPendingCode;
  if (c != 0) irPendingCode = 0;
  interrupts();
  if (c == 0) return false;
  code = c;
  return true;
}

// ------------------------------------------------------------------ BME280

uint8_t lireReg8(uint8_t addr, uint8_t reg) {
  Wire.beginTransmission(addr);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return 0;
  if (Wire.requestFrom((int)addr, 1) != 1) return 0;
  return Wire.read();
}

bool initCapteurWire(uint8_t addr) {
  uint8_t id = lireReg8(addr, 0xD0);
  if (id != 0x58 && id != 0x60) return false;

  Wire.beginTransmission(addr);
  Wire.write(0xE0);
  Wire.write(0xB6);
  Wire.endTransmission();
  delay(10);

  Wire.beginTransmission(addr);
  Wire.write(0x88);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom((int)addr, 6) != 6) return false;
  uint8_t cal[6];
  for (int i = 0; i < 6; i++) cal[i] = Wire.read();
  digT1 = (uint16_t)(cal[0] | (cal[1] << 8));
  digT2 = (int16_t)(cal[2] | (cal[3] << 8));
  digT3 = (int16_t)(cal[4] | (cal[5] << 8));

  Wire.beginTransmission(addr);
  Wire.write(0xF4);
  Wire.write(0x27); // osrs_t x1, osrs_p x1, mode normal
  if (Wire.endTransmission() != 0) return false;
  delay(20);

  bmeWireAddr = addr;
  bmeWireOk = true;
  Serial.print(id == 0x60 ? "BME280 Wire 0x" : "BMP280 Wire 0x");
  Serial.println(addr, HEX);
  return true;
}

float lireTempWire() {
  Wire.beginTransmission(bmeWireAddr);
  Wire.write(0xFA);
  if (Wire.endTransmission(false) != 0) return NAN;
  if (Wire.requestFrom((int)bmeWireAddr, 3) != 3) return NAN;
  uint32_t msb = Wire.read();
  uint32_t lsb = Wire.read();
  uint32_t xlsb = Wire.read();
  int32_t adcT = (int32_t)(((msb << 16) | (lsb << 8) | xlsb) >> 4);
  if (adcT == 0x80000) return NAN;
  int32_t var1 = ((((adcT >> 3) - ((int32_t)digT1 << 1))) * ((int32_t)digT2)) >> 11;
  int32_t var2 = (((((adcT >> 4) - ((int32_t)digT1)) * ((adcT >> 4) - ((int32_t)digT1))) >> 12) * ((int32_t)digT3)) >> 14;
  int32_t tFine = var1 + var2;
  return ((tFine * 5 + 128) >> 8) / 100.0f;
}

void initialiserCapteurTemp() {
  bmeOk = false;
  bmeWireOk = false;
#if HAS_BME_LIB
  bmeOk = bme.begin(0x76);
  if (!bmeOk) bmeOk = bme.begin(0x77);
#endif
  if (!bmeOk) {
    if (!initCapteurWire(0x76)) initCapteurWire(0x77);
  }
  Serial.print("BME280: ");
  Serial.println((bmeOk || bmeWireOk) ? "oui" : "NON");
}

void lireCapteurs() {
  if (!bmeOk && !bmeWireOk && millis() - dernierEssaiBme >= 2000) {
    dernierEssaiBme = millis();
    initialiserCapteurTemp();
  }

  float t = NAN;
  float h = NAN;
  float p = NAN;
#if HAS_BME_LIB
  if (bmeOk) {
    t = bme.readTemperature();
    h = bme.readHumidity();
    p = bme.readPressure() / 100.0f;
  }
#endif
  if (isnan(t) && bmeWireOk) t = lireTempWire();

  bool valide = !isnan(t) && t > -40.0f && t < 85.0f;
  if ((bmeOk || bmeWireOk) && !valide) {
    bmeOk = false;
    bmeWireOk = false;
  }
  bmePresent = valide;
  temperature = valide ? t : 0.0f;
  humidite = (valide && !isnan(h)) ? h : 0.0f;
  pression = (valide && !isnan(p)) ? p : 0.0f;
}

void lirePotentiometre() {
  long somme = 0;
  for (int i = 0; i < 8; i++) somme += analogRead(PIN_POT);
  potBrut = (int)(somme / 8);
  luminosite = constrain((int)round(potBrut * 100.0f / 4095.0f), 0, 100);
  int calc = constrain(
      CONSIGNE_MIN + (int)round(potBrut * (float)(CONSIGNE_MAX - CONSIGNE_MIN) / 4095.0f),
      CONSIGNE_MIN, CONSIGNE_MAX);

  if (!potInitialise) {
    potInitialise = true;
    dernierPotBrut = potBrut;
    consignePot = calc;
    consigne = calc;
    return;
  }

  if (abs(potBrut - dernierPotBrut) >= 60) {
    dernierPotBrut = potBrut;
    consignePot = calc;
  }

  if (overrideActif && abs(potBrut - potBrutOverride) >= 60) {
    overrideActif = false;
    Serial.println("Consigne : retour au potentiometre");
  }
  if (!overrideActif) consigne = consignePot;
}

// ------------------------------------------------------------------ Alertes

bool publierAlerte(const String& type, const String& message) {
  if (!mqtt.connected()) return false;
  JsonDocument doc;
  doc["device"] = DEVICE_ID;
  doc["alert"] = type;
  doc["message"] = message;
  doc["temperature"] = round(temperature * 10.0f) / 10.0f;
  doc["threshold"] = consigne;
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

void majAlertes() {
  float tempArrondie = round(temperature * 10.0f) / 10.0f;
  alerteTemp = bmePresent && tempArrondie > (float)consigne;

  String nouvelle = "";
  if (alerteTemp) nouvelle = "high_temperature";
  else if (aiAnomalie) nouvelle = "ai_anomaly";

  if (nouvelle != alerteActive) {
    bool ok = true;
    if (nouvelle == "high_temperature") {
      ok = publierAlerte(
          "high_temperature",
          "Temperature " + String(temperature, 1) + " C > consigne " +
              String(consigne) + " C");
    } else if (nouvelle == "ai_anomaly") {
      ok = publierAlerte("ai_anomaly", "Anomalie environnementale detectee par l'IA");
    } else {
      ok = publierAlerte("cleared", "Retour a la normale");
    }
    if (ok) alerteActive = nouvelle;
  }
}

// ------------------------------------------------------------------ Commandes MQTT (telecommande IR)

void publierCommandeClim(bool open) {
  if (!mqtt.connected()) return;
  JsonDocument doc;
  doc["action"] = "clim";
  doc["value"] = open;
  doc["angle"] = open ? 90 : 0;
  char buf[120];
  serializeJson(doc, buf);
  mqtt.publish(TOPIC_COMMAND, buf);
  Serial.print("Commande clim : ");
  Serial.println(open ? "OUVRIR" : "FERMER");
}

void publierCommandeSilence() {
  if (!mqtt.connected()) return;
  mqtt.publish(TOPIC_COMMAND, "{\"action\":\"silence\"}");
}

void publierCommandeDisplay(int page) {
  if (!mqtt.connected()) return;
  JsonDocument doc;
  doc["action"] = "display";
  doc["page"] = page;
  char buf[80];
  serializeJson(doc, buf);
  mqtt.publish(TOPIC_COMMAND, buf);
}

void gererIr() {
  uint32_t edges = irEdgeCount;
  if (edges != lastIrEdgeSeen) {
    lastIrEdgeSeen = edges;
    lastIrActivityMs = millis();
    irRawReported = false;
  }

  uint32_t code = 0;
  if (lireNec(code) && code != 0 && code != 0xFFFFFFFF && millis() - dernierIrMs >= 350) {
    dernierIrMs = millis();
    irReportBaseEdges = edges;
    irRawReported = true;
    Serial.print("CODE ");
    Serial.println(code, HEX);

    uint8_t cmd = (uint8_t)((code >> 16) & 0xFF);
    uint8_t invCmd = (uint8_t)((code >> 24) & 0xFF);
    bool necCmdOk = ((uint8_t)(cmd ^ invCmd) == 0xFF);

    if ((necCmdOk && (cmd == 0x45 || cmd == 0x0C || cmd == 0x30)) ||
        code == 0xBA45FF00 || code == 0xF30CFF00 || code == 0xCF30FF00 || code == 0xFF30CF) {
      publierCommandeClim(true);
    } else if ((necCmdOk && (cmd == 0x46 || cmd == 0x18)) ||
               code == 0xB946FF00 || code == 0xE718FF00 || code == 0xFF18E7) {
      publierCommandeClim(false);
    } else if ((necCmdOk && cmd == 0x15) || code == 0xEA15FF00) {
      publierCommandeClim(true);
    } else if ((necCmdOk && cmd == 0x09) || code == 0xF609FF00) {
      publierCommandeClim(false);
    } else if ((necCmdOk && cmd == 0x40) || code == 0xBF40FF00) {
      publierCommandeDisplay(1);
    } else if ((necCmdOk && cmd == 0x43) || code == 0xBC43FF00) {
      publierCommandeDisplay(2);
    } else if ((necCmdOk && (cmd == 0x07 || cmd == 0x0D || cmd == 0x16)) ||
               code == 0xF807FF00 || code == 0xF20DFF00 || code == 0xE916FF00) {
      publierCommandeDisplay(3);
    } else if ((necCmdOk && cmd == 0x19) || code == 0xE619FF00) {
      publierCommandeSilence();
    } else {
      Serial.print("Code IR inconnu cmd=0x");
      Serial.println(cmd, HEX);
    }
  } else if (!irRawReported && (edges - irReportBaseEdges) >= 8 &&
             lastIrActivityMs != 0 && millis() - lastIrActivityMs > 120) {
    irReportBaseEdges = edges;
    irRawReported = true;
    Serial.print("IR signal recu (non-NEC), edges=");
    Serial.println(edges);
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
    float valeur = doc["value"] | doc["valeur"] | doc["threshold"] | (float)consigne;
    if (isnan(valeur)) return;
    int nouvelle = constrain((int)round(valeur), CONSIGNE_MIN, CONSIGNE_MAX);
    overrideActif = true;
    potBrutOverride = potBrut;
    consigne = nouvelle;
    consignePot = nouvelle;
    Serial.print("Nouvelle consigne : ");
    Serial.print(consigne);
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

void connecterMqttTB() {
  Serial.print("Connexion ThingsBoard ");
  Serial.print(TB_HOST);
  Serial.println("...");
  if (mqttTB.connect("smartsense-clim-emetteur-tb", TB_TOKEN, "")) {
    Serial.println("ThingsBoard connecte");
  } else {
    Serial.print("Echec ThingsBoard, rc=");
    Serial.println(mqttTB.state());
  }
}

void maintenirMqttTB() {
  if (mqttTB.connected()) {
    mqttTB.loop();
    return;
  }
  unsigned long maintenant = millis();
  if (maintenant - dernierEssaiTb < 5000) return;
  dernierEssaiTb = maintenant;
  connecterMqttTB();
}

void publierTelemetry() {
  if (!mqtt.connected()) return;
  JsonDocument doc;
  doc["device"] = DEVICE_ID;
  doc["node"] = "emetteur";
  doc["uptime"] = millis() / 1000;
  doc["temperature"] = round(temperature * 10.0f) / 10.0f;
  doc["humidity"] = round(humidite * 10.0f) / 10.0f;
  doc["pressure"] = round(pression * 10.0f) / 10.0f;
  doc["bme_ok"] = bmePresent;
  doc["pot"] = potBrut;
  doc["brightness"] = luminosite;
  doc["threshold"] = consigne;
  doc["consigne"] = consigne;
  doc["alert"] = alerteActive.length() ? alerteActive.c_str() : nullptr;
  doc["ai_activity"] = aiActivite;
  doc["ai_anomaly"] = aiAnomalie;

  char buf[400];
  serializeJson(doc, buf);
  mqtt.publish(TOPIC_TELEMETRY, buf);
  if (mqttTB.connected()) {
    mqttTB.publish(TB_TOPIC_TELEMETRY, buf);
  }
  dernierConsignePubliee = consigne;
}

// ------------------------------------------------------------------ Setup

void setup() {
  Serial.begin(115200);
  delay(300);

  pinMode(PIN_POT, INPUT);
  pinMode(PIN_IR, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(PIN_IR), onIrEdge, CHANGE);

  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
  initialiserCapteurTemp();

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
  // Le topic ai contient prediction et recommandations.
  mqtt.setBufferSize(4096);
  mqtt.setKeepAlive(30);

  mqttTB.setServer(TB_HOST, TB_PORT);
  mqttTB.setBufferSize(4096);
  mqttTB.setKeepAlive(30);

  lirePotentiometre();
  lireCapteurs();
  majAlertes();
  connecterMqtt();
  connecterMqttTB();

  Serial.println("Emetteur clim pret");
}

// ------------------------------------------------------------------ Loop

void loop() {
  maintenirMqtt();
  maintenirMqttTB();
  unsigned long maintenant = millis();

  if (demandeMajAlertes) {
    demandeMajAlertes = false;
    majAlertes();
  }
  if (demandeTelemetryImmediate && mqtt.connected()) {
    demandeTelemetryImmediate = false;
    publierTelemetry();
    dernierTelemetry = maintenant;
  }

  // Capteurs + potentiometre : toutes les 250 ms.
  if (maintenant - dernierCapteur >= 250) {
    dernierCapteur = maintenant;
    lireCapteurs();
    lirePotentiometre();
    majAlertes();
    if (mqtt.connected() && consigne != dernierConsignePubliee) {
      publierTelemetry();
      dernierTelemetry = maintenant;
    }
  }

  gererIr();

  // Telemetrie : toutes les 2 s.
  if (maintenant - dernierTelemetry >= 2000) {
    dernierTelemetry = maintenant;
    publierTelemetry();
  }

  delay(5);
}
