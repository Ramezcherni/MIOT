// SmartSense AI — Subscriber (noeud actionneurs + afficheur, ESP32, PlatformIO + Wokwi)
//
// Actionneurs : LED verte = lampe intelligente (PWM), LED rouge = alerte,
//               servo = porte automatique, buzzer = alarme.
// Afficheur   : LCD1602 I2C (0x27)
//
// Flux MQTT (Mosquitto local sur le PC, via la passerelle Wokwi) :
//   ecoute  smartsense/device01/telemetry   capteurs du Publisher (toutes les 2 s)
//   ecoute  smartsense/device01/command     ordres du dashboard / MQTT
//   publie  smartsense/device01/status      etat complet (retained + LWT offline)
//
// Scenarios :
//   1. Clim (IR)      : bouton 1 ouvre la clim (servo 90 deg fixe, LED verte ON, LED rouge OFF),
//                       bouton 2 ferme la clim (servo 0 deg, LED verte OFF, LED rouge ON).
//   2. Consigne (pot) : potentiometre du Publisher -> temperature consigne affichee sur LCD.
//   3. Combined ctrl  : dashboard + MQTT, LCD statut, status MQTT complet.

#include <WiFi.h>
#include <PubSubClient.h>
#include <Wire.h>
#include <ArduinoJson.h>
#include <LiquidCrystal_I2C.h>

// ------------------------------------------------------------------ Reseau
// Maquette reelle : le PC et les deux ESP32 doivent etre sur le meme Wi-Fi.
// A remplir quand les cartes seront branchees.
const char* WIFI_SSID = "NOM_DU_WIFI";
const char* WIFI_PASS = "MOT_DE_PASSE_WIFI";
// IP du PC sur ce Wi-Fi. Mosquitto doit ecouter sur le port 1883.
const char* MQTT_HOST = "IP_DU_PC";
const uint16_t MQTT_PORT = 1883;
const char* DEVICE_ID = "device01";
const char* CLIENT_ID = "smartsense-subscriber";

// ------------------------------------------------------------------ Topics
const char* TOPIC_TELEMETRY = "smartsense/device01/telemetry";
const char* TOPIC_COMMAND   = "smartsense/device01/command";
const char* TOPIC_STATUS    = "smartsense/device01/status";

const char* PAYLOAD_OFFLINE = "{\"device\":\"device01\",\"node\":\"subscriber\",\"status\":\"offline\"}";

// ------------------------------------------------------------------ Broches
const int PIN_SERVO     = 14;
const int PIN_BUZZER    = 13;
const int PIN_LED_GREEN = 25;   // lampe intelligente (PWM)
const int PIN_LED_RED   = 26;   // alerte
const int PIN_I2C_SDA   = 21;
const int PIN_I2C_SCL   = 22;

// Servo 360 deg (calibre : 600 us x 150 ms ouvre 90 deg, 2400 us x 150 ms revient a 0 deg)
const int ANGLE_CLIM_OUVERTE = 90;
const int SERVO_US_STOP = 1500;
const int SERVO_US_OUVRIR = 600;
const int SERVO_US_FERMER = 2400;
const unsigned long SERVO_DUREE_90_MS = 150;

const unsigned long STATUS_PERIODE_MS = 5000;
const unsigned long LCD_PERIODE_MS = 3000;
const unsigned long LCD_RAFRAICHIR_MS = 500;
const int LCD_PAGES = 2;

// ------------------------------------------------------------------ Objets
WiFiClient net;
PubSubClient mqtt(net);
LiquidCrystal_I2C lcd27(0x27, 16, 2);
LiquidCrystal_I2C lcd3F(0x3F, 16, 2);
LiquidCrystal_I2C* lcd = &lcd27;
bool lcdPresent = false;

// ------------------------------------------------------------------ Etat recu du Publisher
float temperature = 0;
float humidite = 0;
float pression = 0;
float seuil = 24.0f;
bool telemetrieRecue = false;
int luminositePot = 0;             // 0-100 % (potentiometre du Publisher)
bool aiAnomalie = false;
String aiActivite = "inconnue";
String alerteActive = "";

// ------------------------------------------------------------------ Etat local
bool modeAuto = true;              // conserve pour compatibilite status MQTT
bool climOn = false;               // false = fermee (defaut), true = ouverte
int servoAngle = 0;                // defaut : 0 deg, bouton 1 : 90 deg fixe

bool lampeAllumee = false;
int luminosite = 0;                // 0 ou 100 % selon etat clim

// Buzzer
unsigned long buzzerJusqu = 0;     // bip manuel / commande
bool buzzerEtat = false;           // etat physique courant

// Status / LCD
bool statusSale = false;
unsigned long dernierStatus = 0;
unsigned long dernierEssaiMqtt = 0;
unsigned long dernierLcd = 0;
unsigned long dernierLcdRafraichir = 0;
unsigned long forcerPageJusqu = 0;
int pageLcd = 0;

// ------------------------------------------------------------------ Outils

uint32_t usToDuty12(int pulseUs) {
  pulseUs = constrain(pulseUs, 400, 2600);
  return (uint32_t)(((unsigned long)pulseUs * 4096UL + 10000UL) / 20000UL);
}

void setServo(int angle) {
  angle = constrain(angle, 0, 180);
  if (angle == servoAngle) return;
  int delta = angle - servoAngle;
  unsigned long duree = (unsigned long)(abs(delta) * (long)SERVO_DUREE_90_MS / 90L);
  if (duree > 0) {
    int pulseUs = delta > 0 ? SERVO_US_OUVRIR : SERVO_US_FERMER;
    ledcAttach(PIN_SERVO, 50, 12);
    ledcWrite(PIN_SERVO, usToDuty12(pulseUs));
    delay(duree);
    ledcWrite(PIN_SERVO, 0);
    ledcDetach(PIN_SERVO);
    pinMode(PIN_SERVO, OUTPUT);
    digitalWrite(PIN_SERVO, LOW);
  }
  servoAngle = angle;
  statusSale = true;
}

void bipBuzzer(unsigned long dureeMs) {
  digitalWrite(PIN_BUZZER, HIGH);
  buzzerEtat = true;
  buzzerJusqu = millis() + dureeMs;
  statusSale = true;
}

bool alerteCourante() {
  return ((alerteActive.length() > 0 && alerteActive != "cleared") || aiAnomalie);
}

void majLeds() {
  // LED verte allumee si clim ouverte, LED rouge allumee si clim fermee.
  ledcWrite(PIN_LED_GREEN, climOn ? 255 : 0);
  digitalWrite(PIN_LED_RED, climOn ? LOW : HIGH);
}

void setClim(bool ouverte, int angle = -1) {
  climOn = ouverte;
  int cible = ouverte ? (angle > 0 ? angle : ANGLE_CLIM_OUVERTE) : 0;
  setServo(cible);
  lampeAllumee = climOn;
  luminosite = climOn ? 100 : 0;
  majLeds();
  statusSale = true;
}

void montrerPage(int page, unsigned long dureeMs) {
  pageLcd = constrain(page, 0, LCD_PAGES - 1);
  forcerPageJusqu = millis() + dureeMs;
}

bool lireBooleen(JsonDocument& doc) {
  if (!doc["value"].isNull()) {
    if (doc["value"].is<bool>()) return doc["value"].as<bool>();
    if (doc["value"].is<long>()) return doc["value"].as<long>() != 0;
    if (doc["value"].is<const char*>()) {
      String s = doc["value"].as<const char*>();
      s.toLowerCase();
      return s == "1" || s == "true" || s == "on" || s == "oui";
    }
  }
  if (!doc["valeur"].isNull()) {
    if (doc["valeur"].is<bool>()) return doc["valeur"].as<bool>();
    if (doc["valeur"].is<long>()) return doc["valeur"].as<long>() != 0;
    if (doc["valeur"].is<const char*>()) {
      String s = doc["valeur"].as<const char*>();
      s.toLowerCase();
      return s == "1" || s == "true" || s == "on" || s == "oui";
    }
  }
  if (!doc["on"].isNull()) {
    if (doc["on"].is<bool>()) return doc["on"].as<bool>();
    if (doc["on"].is<long>()) return doc["on"].as<long>() != 0;
  }
  return false;
}

void publierStatus() {
  if (!mqtt.connected()) return;
  JsonDocument doc;
  doc["device"] = DEVICE_ID;
  doc["node"] = "subscriber";
  doc["status"] = "online";
  doc["mode"] = modeAuto ? "auto" : "manual";
  doc["servo"] = servoAngle;
  doc["door"] = servoAngle > 0 ? "OPEN" : "CLOSED";
  doc["light"] = lampeAllumee;
  doc["brightness"] = luminosite;
  doc["pot_brightness"] = luminositePot;
  bool buzzerLogique = alerteCourante() || (buzzerJusqu != 0 && millis() < buzzerJusqu);
  doc["buzzer"] = buzzerLogique;
  doc["alert"] = alerteActive.length() ? alerteActive.c_str() : nullptr;
  doc["threshold"] = seuil;
  doc["clim"] = climOn;
  doc["led"] = climOn ? "green" : "red";
  doc["uptime"] = millis() / 1000;
  char buf[400];
  serializeJson(doc, buf);
  mqtt.publish(TOPIC_STATUS, buf, true);
  dernierStatus = millis();
  statusSale = false;
}

// ------------------------------------------------------------------ LCD

void ecrireLigneLcd(int ligne, const char* texte) {
  if (!lcdPresent) return;
  char buf[17];
  snprintf(buf, sizeof(buf), "%-16.16s", texte);
  lcd->setCursor(0, ligne);
  lcd->print(buf);
}

void afficherLcd() {
  char l0[24];
  char l1[24];

  // Affiche toujours l'etat de la clim, l'angle du servo, la consigne et la temperature.
  if (pageLcd == 1) {
    snprintf(l0, sizeof(l0), "Servo:%3d deg", servoAngle);
    snprintf(l1, sizeof(l1), "LED:%s", climOn ? "VERTE (ON)" : "ROUGE (OFF)");
  } else {
    snprintf(l0, sizeof(l0), "Clim:%-6s%3dd", climOn ? "OPEN" : "CLOSED", servoAngle);
    if (telemetrieRecue) snprintf(l1, sizeof(l1), "C:%2.0fC T:%4.1fC", seuil, temperature);
    else snprintf(l1, sizeof(l1), "Consigne:%4.1f C", seuil);
  }

  ecrireLigneLcd(0, l0);
  ecrireLigneLcd(1, l1);
}

// ------------------------------------------------------------------ Automatismes

void appliquerAutomatismes(unsigned long maintenant) {
  // LEDs strictement pilotees par l'etat de la clim (ouverte = verte, fermee = rouge).
  majLeds();

  // Buzzer : uniquement sur bip manuel commande (pas de sirene auto sur temperature).
  bool sortie = (buzzerJusqu != 0 && maintenant < buzzerJusqu);
  if (buzzerJusqu != 0 && maintenant >= buzzerJusqu) buzzerJusqu = 0;
  if (sortie != buzzerEtat) {
    buzzerEtat = sortie;
    digitalWrite(PIN_BUZZER, buzzerEtat ? HIGH : LOW);
  }
}

// ------------------------------------------------------------------ MQTT

void onMessage(char* topic, byte* payload, unsigned int length) {
  JsonDocument doc;
  if (deserializeJson(doc, payload, length)) {
    Serial.println("JSON invalide");
    return;
  }

  if (!strcmp(topic, TOPIC_TELEMETRY)) {
    bool change = false;
    float nouvelleTemp = doc["temperature"] | 0.0f;
    if (fabs(nouvelleTemp - temperature) > 0.05f) { temperature = nouvelleTemp; change = true; }
    humidite = doc["humidity"] | 0.0f;
    pression = doc["pressure"] | 0.0f;
    float nouveauSeuil = doc["threshold"] | seuil;
    if (fabs(nouveauSeuil - seuil) > 0.01f) { seuil = nouveauSeuil; change = true; }

    int potB = doc["brightness"] | -1;
    if (potB >= 0) {
      luminositePot = constrain(potB, 0, 100);
    }

    aiAnomalie = doc["ai_anomaly"] | false;
    const char* act = doc["ai_activity"] | "";
    if (strlen(act)) aiActivite = act;
    const char* a = doc["alert"] | "";
    String nouvelleAlerte = String(a);
    if (nouvelleAlerte == "cleared") nouvelleAlerte = "";
    if (nouvelleAlerte != alerteActive) { alerteActive = nouvelleAlerte; change = true; }

    telemetrieRecue = true;
    if (change) statusSale = true;
    return;
  }

  if (strcmp(topic, TOPIC_COMMAND)) return;

  const char* action = doc["action"] | "";
  if (!strlen(action)) return;

  Serial.print("Ordre recu : ");
  Serial.println(action);

  if (!strcmp(action, "clim")) {
    bool open = lireBooleen(doc);
    int angle = doc["angle"] | (open ? ANGLE_CLIM_OUVERTE : 0);
    setClim(open, angle);
    montrerPage(0, 4000);
  } else if (!strcmp(action, "servo") || !strcmp(action, "door") || !strcmp(action, "porte")) {
    float angle = doc["angle"] | doc["value"] | doc["valeur"] | 0.0f;
    int cible = constrain((int)round(angle), 0, 180);
    setClim(cible > 0, cible);
    montrerPage(0, 4000);
  } else if (!strcmp(action, "buzzer")) {
    bipBuzzer(300);
    statusSale = true;
  } else if (!strcmp(action, "mode")) {
    const char* m = doc["mode"] | doc["valeur"] | "auto";
    modeAuto = strcmp(m, "manual") != 0;
    statusSale = true;
  } else if (!strcmp(action, "set_threshold")) {
    // Le seuil est gere par le Publisher (il repond via telemetry.threshold).
    return;
  }

  majLeds();
  afficherLcd();
  dernierLcdRafraichir = millis();
}

void souscrire() {
  mqtt.subscribe(TOPIC_TELEMETRY);
  mqtt.subscribe(TOPIC_COMMAND);
  Serial.println("Abonne a telemetry et command");
}

void connecterMqtt() {
  Serial.print("Connexion MQTT ");
  Serial.print(MQTT_HOST);
  Serial.println("...");

  bool ok = mqtt.connect(
      CLIENT_ID,
      TOPIC_STATUS, 0, true, PAYLOAD_OFFLINE
  );
  if (ok) {
    Serial.println("MQTT connecte");
    souscrire();
    publierStatus();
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

// ------------------------------------------------------------------ Setup

void setup() {
  // Prioritaire des le demarrage : couper tout signal sur le servo (D14 = LOW).
  pinMode(PIN_SERVO, OUTPUT);
  digitalWrite(PIN_SERVO, LOW);
  servoAngle = 0;

  Serial.begin(115200);
  delay(200);

  pinMode(PIN_BUZZER, OUTPUT);
  pinMode(PIN_LED_RED, OUTPUT);
  digitalWrite(PIN_BUZZER, LOW);
  digitalWrite(PIN_LED_RED, LOW);

  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
  Wire.beginTransmission(0x27);
  if (Wire.endTransmission() == 0) {
    lcd = &lcd27;
    lcdPresent = true;
  } else {
    Wire.beginTransmission(0x3F);
    if (Wire.endTransmission() == 0) {
      lcd = &lcd3F;
      lcdPresent = true;
    }
  }
  if (lcdPresent) {
    lcd->init();
    lcd->backlight();
    lcd->setCursor(0, 0);
    lcd->print("SmartSense AI   ");
    lcd->setCursor(0, 1);
    lcd->print("Subscriber...   ");
  } else {
    Serial.println("LCD absent sur 21/22 (0x27 / 0x3F)");
  }

  // LED verte en PWM (0 ou 255) et LED rouge opposee (clim fermee = rouge ON).
  ledcAttach(PIN_LED_GREEN, 5000, 8);
  climOn = false;
  majLeds();
  afficherLcd();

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
  mqtt.setBufferSize(512);
  mqtt.setKeepAlive(30);

  connecterMqtt();
}

// ------------------------------------------------------------------ Loop

void loop() {
  maintenirMqtt();
  unsigned long maintenant = millis();

  appliquerAutomatismes(maintenant);

  // LCD : rafraichissement 2x/s (affiche etat clim + angle + consigne).
  if (maintenant >= forcerPageJusqu && maintenant - dernierLcd >= LCD_PERIODE_MS) {
    dernierLcd = maintenant;
    pageLcd = (pageLcd + 1) % 2;
    afficherLcd();
    dernierLcdRafraichir = maintenant;
  } else if (maintenant - dernierLcdRafraichir >= LCD_RAFRAICHIR_MS) {
    dernierLcdRafraichir = maintenant;
    afficherLcd();
  }

  // Status MQTT : apres chaque changement, et toutes les 5 s.
  if (mqtt.connected() && (statusSale || maintenant - dernierStatus >= STATUS_PERIODE_MS)) {
    publierStatus();
  }

  delay(10);
}
