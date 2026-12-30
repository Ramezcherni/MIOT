// SmartSense AI — Clim Recepteur (actionneurs + afficheur, ESP32, PlatformIO)
//
// Scenario climatiseur. La telecommande (IR) et le dashboard commandent la clim.
// Le potentiometre de l'emetteur regle la temperature de consigne (16-30 C).
//
// Servo 360 (D14) : arrete a 0 deg par defaut.
//   Touche 1 / commande clim true  : ouvre la clim, servo 90 deg fixe, buzzer 2 s,
//                                    LED verte ON, ventilateur D32 ON.
//   Touche 2 / commande clim false : ferme la clim, servo 0 deg, LED rouge ON, ventilo OFF.
// Potentiometre (emis par l'emetteur) : consigne 16-30 C affichee sur le LCD.
// LED verte (D25) : allumee si clim ouverte. LED rouge (D26) : allumee si clim fermee
//                   ou clignote si alerte consigne < 22 C clim ouverte.
// Ventilateur (D32) : relais/transistor 5 V (HIGH = ON) quand la clim est ouverte.
// LCD1602 I2C (0x27 / 0x3F) : etat clim, angle servo, temperature, consigne.
//
// Flux MQTT (Mosquitto local sur le PC) :
//   ecoute  smartsense/device01/telemetry   capteurs de l'emetteur
//   ecoute  smartsense/device01/command     ordres du dashboard / MQTT / IR
//   publie  smartsense/device01/status      etat complet (retained + LWT offline)
//   publie  smartsense/device01/alert       alerte locale low_temperature / cleared

#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <LiquidCrystal_I2C.h>

// ------------------------------------------------------------------ Reseau
// Configuration Wi-Fi / MQTT. Modifiez ces 3 lignes pour votre materiel :
//   - WIFI_SSID : nom de votre reseau Wi-Fi
//   - WIFI_PASS : mot de passe Wi-Fi (laisser "" si reseau ouvert)
//   - MQTT_HOST : adresse IP du PC qui fait tourner Mosquitto (ex: "192.168.1.10")
// Simulation Wokwi : garder "Wokwi-GUEST" / "" / "host.wokwi.internal".
const char* WIFI_SSID = "adel";
const char* WIFI_PASS = "98765431";
const char* MQTT_HOST = "172.14.5.4";
const uint16_t MQTT_PORT = 1883;
const char* DEVICE_ID = "device01";
const char* CLIENT_ID = "smartsense-clim-recepteur";

// ------------------------------------------------------------------ Topics
const char* TOPIC_TELEMETRY = "smartsense/device01/telemetry";
const char* TOPIC_COMMAND   = "smartsense/device01/command";
const char* TOPIC_STATUS    = "smartsense/device01/status";
const char* TOPIC_ALERT     = "smartsense/device01/alert";

const char* PAYLOAD_OFFLINE = "{\"device\":\"device01\",\"node\":\"recepteur\",\"status\":\"offline\"}";

// ------------------------------------------------------------------ Broches
const int PIN_IR = 27;
const int PIN_SERVO = 14;
const int PIN_BUZZER = 13;
const int PIN_LED_VERTE = 25;
const int PIN_LED_ROUGE = 26;
const int PIN_VENTILO = 32; // relais / transistor pour ventilateur 5V (HIGH = ON, LOW = OFF)
const int PIN_I2C_SDA = 21;
const int PIN_I2C_SCL = 22;

const unsigned long BUZZER_CLIM_ON_MS = 2000;
const float TEMP_MIN_NORME = 22.0f;

// Servo 360 deg (calibre : 600 us x 150 ms ouvre 90 deg, 2400 us x 150 ms revient a 0 deg)
const int ANGLE_CLIM_OUVERTE = 90;
const int SERVO_US_STOP = 1500;
const int SERVO_US_OUVRIR = 600;
const int SERVO_US_FERMER = 2400;
const unsigned long SERVO_DUREE_90_MS = 150;

const unsigned long STATUS_PERIODE_MS = 5000;

// ------------------------------------------------------------------ Objets
WiFiClient net;
PubSubClient mqtt(net);
LiquidCrystal_I2C lcd27(0x27, 16, 2);
LiquidCrystal_I2C lcd3F(0x3F, 16, 2);
LiquidCrystal_I2C* lcd = &lcd27;
bool lcdPresent = false;

// ------------------------------------------------------------------ Etat recu de l'emetteur
float temperature = NAN;
bool bmeOk = false;
bool telemetrieRecue = false;
int consigne = 24;
int luminositePot = 0;
String alerteDistante = "";

// ------------------------------------------------------------------ Etat local
bool climOn = false;
bool modeAuto = true;
int angleVolet = 0;
int affichage = 0;

unsigned long buzzerJusqu = 0;
unsigned long dernierIrMs = 0;
unsigned long dernierLcd = 0;
unsigned long dernierStatus = 0;
unsigned long dernierEssaiMqtt = 0;
uint32_t dernierCode = 0;
bool statusSale = false;
bool alerteBassePubliee = false;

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
    if (dur >= 7000 && dur <= 11500) {
      irState = 1;
      return;
    }
    if (irState == 2 && (dur < 200 || dur > 1200)) {
      irState = 0;
    }
  } else {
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

// ------------------------------------------------------------------ Servo / buzzer

uint32_t usToDuty12(int pulseUs) {
  pulseUs = constrain(pulseUs, 400, 2600);
  return (uint32_t)(((unsigned long)pulseUs * 4096UL + 10000UL) / 20000UL);
}

void pulseServoUs(int pulseUs, unsigned long dureeMs) {
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcAttach(PIN_SERVO, 50, 12);
  ledcWrite(PIN_SERVO, usToDuty12(pulseUs));
  delay(dureeMs);
  ledcWrite(PIN_SERVO, 0);
  ledcDetach(PIN_SERVO);
#else
  ledcSetup(4, 50, 12);
  ledcAttachPin(PIN_SERVO, 4);
  ledcWrite(4, usToDuty12(pulseUs));
  delay(dureeMs);
  ledcWrite(4, 0);
  ledcDetachPin(PIN_SERVO);
#endif
  pinMode(PIN_SERVO, OUTPUT);
  digitalWrite(PIN_SERVO, LOW);
}

void definirServo(int angle) {
  angle = constrain(angle, 0, 180);
  if (angle == angleVolet) return;
  int delta = angle - angleVolet;
  unsigned long duree = (unsigned long)(abs(delta) * (long)SERVO_DUREE_90_MS / 90L);
  if (duree > 0) {
    pulseServoUs(delta > 0 ? SERVO_US_OUVRIR : SERVO_US_FERMER, duree);
  }
  angleVolet = angle;
  statusSale = true;
  Serial.print("Servo360 D14 -> ");
  Serial.print(angle);
  Serial.print(" deg (");
  Serial.print(duree);
  Serial.println(" ms)");
}

void bip(unsigned long dureeMs = 100) {
  digitalWrite(PIN_BUZZER, HIGH);
  buzzerJusqu = millis() + dureeMs;
  statusSale = true;
}

void silencieux() {
  buzzerJusqu = 0;
  digitalWrite(PIN_BUZZER, LOW);
  statusSale = true;
}

bool temperatureOk() {
  return telemetrieRecue && bmeOk && !isnan(temperature);
}

bool alerteTempBasse() {
  return climOn && (consigne < (int)TEMP_MIN_NORME);
}

void appliquerSorties() {
  // LED verte allumee si clim ouverte.
  digitalWrite(PIN_LED_VERTE, climOn ? HIGH : LOW);
  // Ventilateur : commande via relais/transistor sur D32 (HIGH = ON, LOW = OFF).
  digitalWrite(PIN_VENTILO, climOn ? HIGH : LOW);

  bool bipOn = (buzzerJusqu != 0 && (long)(millis() - buzzerJusqu) < 0);
  if (!bipOn) buzzerJusqu = 0;

  if (alerteTempBasse()) {
    // Alerte temperature < 22 C : LED rouge clignote et buzzer sonne.
    bool pulse = ((millis() % 600) < 300);
    digitalWrite(PIN_LED_ROUGE, pulse ? HIGH : LOW);
    digitalWrite(PIN_BUZZER, (bipOn || pulse) ? HIGH : LOW);
  } else {
    // Normal : LED rouge allumee si clim fermee, buzzer actif uniquement sur bip.
    digitalWrite(PIN_LED_ROUGE, climOn ? LOW : HIGH);
    digitalWrite(PIN_BUZZER, bipOn ? HIGH : LOW);
  }
}

// ------------------------------------------------------------------ LCD

void ecrire(int ligne, const char* texte) {
  if (!lcdPresent) return;
  char buf[17];
  snprintf(buf, sizeof(buf), "%-16.16s", texte);
  lcd->setCursor(0, ligne);
  lcd->print(buf);
}

void afficher() {
  char l0[17];
  char l1[17];

  if (alerteTempBasse()) {
    snprintf(l0, sizeof(l0), "Temp:%2dC ALERTE", consigne);
    snprintf(l1, sizeof(l1), "depasse la norme");
  } else if (affichage == 1) {
    snprintf(l0, sizeof(l0), "Temperature");
    if (temperatureOk()) snprintf(l1, sizeof(l1), "%5.1f C", (float)temperature);
    else snprintf(l1, sizeof(l1), "Capteur absent");
  } else if (affichage == 2) {
    snprintf(l0, sizeof(l0), "Temp Consigne");
    snprintf(l1, sizeof(l1), "%d C", consigne);
  } else if (affichage == 3) {
    snprintf(l0, sizeof(l0), "Clim: %s", climOn ? "OPEN" : "CLOSED");
    snprintf(l1, sizeof(l1), "Servo:%3d LED:%c", angleVolet, climOn ? 'V' : 'R');
  } else {
    snprintf(l0, sizeof(l0), "Clim:%-6s%3dd", climOn ? "OPEN" : "CLOSED", angleVolet);
    if (temperatureOk()) snprintf(l1, sizeof(l1), "C:%2dC  T:%4.1fC", consigne, (float)temperature);
    else snprintf(l1, sizeof(l1), "TempCons: %2d C", consigne);
  }

  ecrire(0, l0);
  ecrire(1, l1);
}

// ------------------------------------------------------------------ Commandes locales

void setClim(bool ouverte, int angle = -1, bool avecBip = false) {
  climOn = ouverte;
  int cible = ouverte ? (angle > 0 ? angle : ANGLE_CLIM_OUVERTE) : 0;
  definirServo(cible);
  if (ouverte) {
    if (avecBip) bip(BUZZER_CLIM_ON_MS);
  } else {
    silencieux();
  }
  affichage = 0;
  statusSale = true;
}

bool lireBooleen(JsonDocument& doc) {
  if (!doc["value"].isNull()) {
    if (doc["value"].is<bool>()) return doc["value"].as<bool>();
    if (doc["value"].is<long>()) return doc["value"].as<long>() != 0;
    if (doc["value"].is<const char*>()) {
      String s = doc["value"].as<const char*>();
      s.toLowerCase();
      return s == "1" || s == "true" || s == "on" || s == "oui" || s == "open" || s == "ouvrir";
    }
  }
  if (!doc["valeur"].isNull()) {
    if (doc["valeur"].is<bool>()) return doc["valeur"].as<bool>();
    if (doc["valeur"].is<long>()) return doc["valeur"].as<long>() != 0;
    if (doc["valeur"].is<const char*>()) {
      String s = doc["valeur"].as<const char*>();
      s.toLowerCase();
      return s == "1" || s == "true" || s == "on" || s == "oui" || s == "open" || s == "ouvrir";
    }
  }
  if (!doc["on"].isNull()) {
    if (doc["on"].is<bool>()) return doc["on"].as<bool>();
    if (doc["on"].is<long>()) return doc["on"].as<long>() != 0;
  }
  return false;
}

void appliquerCodeIr(uint32_t code) {
  Serial.print("CODE ");
  Serial.println(code, HEX);

  uint8_t cmd = (uint8_t)((code >> 16) & 0xFF);
  uint8_t invCmd = (uint8_t)((code >> 24) & 0xFF);
  bool necCmdOk = ((uint8_t)(cmd ^ invCmd) == 0xFF);

  if ((necCmdOk && (cmd == 0x45 || cmd == 0x0C || cmd == 0x30)) ||
      code == 0xBA45FF00 || code == 0xF30CFF00 || code == 0xCF30FF00 || code == 0xFF30CF) {
    setClim(true, ANGLE_CLIM_OUVERTE, true);
    Serial.println("Touche 1 / Clim OPEN / Servo 90 / Buzzer 2s / Ventilo ON");
  } else if ((necCmdOk && (cmd == 0x46 || cmd == 0x18)) ||
             code == 0xB946FF00 || code == 0xE718FF00 || code == 0xFF18E7) {
    setClim(false);
    Serial.println("Touche 2 / Clim CLOSED / Servo 0 / Ventilo OFF");
  } else if ((necCmdOk && cmd == 0x15) || code == 0xEA15FF00) {
    setClim(true, ANGLE_CLIM_OUVERTE, false);
    Serial.println("Volet ouvert");
  } else if ((necCmdOk && cmd == 0x09) || code == 0xF609FF00) {
    setClim(false);
    Serial.println("Volet ferme");
  } else if ((necCmdOk && cmd == 0x40) || code == 0xBF40FF00) {
    affichage = 1;
  } else if ((necCmdOk && cmd == 0x43) || code == 0xBC43FF00) {
    affichage = 2;
  } else if ((necCmdOk && (cmd == 0x07 || cmd == 0x0D || cmd == 0x16)) ||
             code == 0xF807FF00 || code == 0xF20DFF00 || code == 0xE916FF00) {
    affichage = 3;
  } else if ((necCmdOk && cmd == 0x19) || code == 0xE619FF00) {
    silencieux();
    Serial.println("Silence");
  } else {
    affichage = 0;
    Serial.print("Code IR inconnu cmd=0x");
    Serial.println(cmd, HEX);
  }
}

// ------------------------------------------------------------------ Alertes locales (consigne < 22 C clim ouverte)

bool publierAlerte(const String& type, const String& message) {
  if (!mqtt.connected()) return false;
  JsonDocument doc;
  doc["device"] = DEVICE_ID;
  doc["alert"] = type;
  doc["message"] = message;
  doc["temperature"] = temperatureOk() ? round(temperature * 10.0f) / 10.0f : 0.0f;
  doc["threshold"] = consigne;
  if (type != "cleared") doc["source"] = "device";
  char buf[240];
  serializeJson(doc, buf);
  bool ok = mqtt.publish(TOPIC_ALERT, buf);
  if (ok) {
    Serial.print("ALERTE : ");
    Serial.println(message);
  }
  return ok;
}

void majAlerteLocale() {
  bool active = alerteTempBasse();
  if (active && !alerteBassePubliee) {
    if (publierAlerte(
            "low_temperature",
            "Clim ouverte avec consigne " + String(consigne) + " C < 22 C")) {
      alerteBassePubliee = true;
      statusSale = true;
    }
  } else if (!active && alerteBassePubliee) {
    if (publierAlerte("cleared", "Retour a la normale")) {
      alerteBassePubliee = false;
      statusSale = true;
    }
  }
}

// ------------------------------------------------------------------ MQTT

void publierStatus() {
  if (!mqtt.connected()) return;
  JsonDocument doc;
  doc["device"] = DEVICE_ID;
  doc["node"] = "recepteur";
  doc["status"] = "online";
  doc["mode"] = modeAuto ? "auto" : "manual";
  bool basse = alerteTempBasse();
  String alerteStatus = basse ? String("low_temperature") : alerteDistante;
  if (alerteStatus == "cleared") alerteStatus = "";
  doc["clim"] = climOn;
  doc["fan"] = climOn;
  doc["ventilo"] = climOn;
  doc["consigne"] = consigne;
  doc["servo"] = angleVolet;
  doc["door"] = angleVolet > 0 ? "OPEN" : "CLOSED";
  doc["light"] = climOn;
  doc["brightness"] = climOn ? 100 : 0;
  doc["pot_brightness"] = luminositePot;
  bool buzzerLogique = basse || (buzzerJusqu != 0 && (long)(millis() - buzzerJusqu) < 0);
  doc["buzzer"] = buzzerLogique;
  doc["alert"] = alerteStatus.length() ? alerteStatus.c_str() : nullptr;
  doc["threshold"] = consigne;
  doc["led"] = climOn ? "green" : "red";
  if (temperatureOk()) doc["temperature"] = round(temperature * 10.0f) / 10.0f;
  doc["uptime"] = millis() / 1000;
  char buf[640];
  serializeJson(doc, buf);
  mqtt.publish(TOPIC_STATUS, buf, true);
  dernierStatus = millis();
  statusSale = false;
}

void onMessage(char* topic, byte* payload, unsigned int length) {
  JsonDocument doc;
  if (deserializeJson(doc, payload, length)) {
    Serial.println("JSON invalide");
    return;
  }

  if (!strcmp(topic, TOPIC_TELEMETRY)) {
    bool change = false;
    bool bme = doc["bme_ok"] | true;
    float nouvelleTemp = doc["temperature"] | (bmeOk ? temperature : 0.0f);
    if (bme != bmeOk || (bme && fabs(nouvelleTemp - temperature) > 0.05f)) change = true;
    bmeOk = bme;
    temperature = bme ? nouvelleTemp : NAN;

    float seuil = doc["threshold"] | (float)consigne;
    int nouvelleConsigne = constrain((int)round(seuil), 16, 30);
    if (nouvelleConsigne != consigne) {
      consigne = nouvelleConsigne;
      change = true;
    }

    int potB = doc["brightness"] | -1;
    if (potB >= 0) luminositePot = constrain(potB, 0, 100);

    const char* a = doc["alert"] | "";
    String nouvelleAlerte = String(a);
    if (nouvelleAlerte == "cleared") nouvelleAlerte = "";
    if (nouvelleAlerte != alerteDistante) {
      alerteDistante = nouvelleAlerte;
      change = true;
    }

    telemetrieRecue = true;
    if (change) statusSale = true;
    return;
  }

  if (strcmp(topic, TOPIC_COMMAND)) return;

  const char* action = doc["action"] | "";
  if (!strlen(action)) return;

  Serial.print("Ordre recu : ");
  Serial.println(action);

  if (!strcmp(action, "clim") || !strcmp(action, "climatiseur")) {
    bool open = lireBooleen(doc);
    int angle = doc["angle"] | (open ? ANGLE_CLIM_OUVERTE : 0);
    setClim(open, angle, open);
  } else if (!strcmp(action, "servo") || !strcmp(action, "door") || !strcmp(action, "porte")) {
    float angle = doc["angle"] | doc["value"] | doc["valeur"] | 0.0f;
    int cible = constrain((int)round(angle), 0, 180);
    setClim(cible > 0, cible, false);
  } else if (!strcmp(action, "buzzer")) {
    bip(300);
  } else if (!strcmp(action, "silence") || !strcmp(action, "mute")) {
    silencieux();
  } else if (!strcmp(action, "display")) {
    int page = doc["page"] | doc["value"] | 0;
    affichage = constrain(page, 0, 3);
  } else if (!strcmp(action, "mode")) {
    const char* m = doc["mode"] | doc["valeur"] | "auto";
    modeAuto = strcmp(m, "manual") != 0;
    statusSale = true;
  } else if (!strcmp(action, "set_threshold")) {
    // La consigne est geree par l'emetteur (il repond via telemetry.threshold).
    return;
  }

  appliquerSorties();
  afficher();
  dernierLcd = millis();
  statusSale = true;
  majAlerteLocale();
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
  bool ok = mqtt.connect(CLIENT_ID, TOPIC_STATUS, 0, true, PAYLOAD_OFFLINE);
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
  angleVolet = 0;

  Serial.begin(115200);
  Serial.setTimeout(30);
  delay(300);

  pinMode(PIN_IR, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(PIN_IR), onIrEdge, CHANGE);
  pinMode(PIN_BUZZER, OUTPUT);
  pinMode(PIN_LED_VERTE, OUTPUT);
  pinMode(PIN_LED_ROUGE, OUTPUT);
  pinMode(PIN_VENTILO, OUTPUT);
  digitalWrite(PIN_BUZZER, LOW);
  digitalWrite(PIN_LED_VERTE, LOW);
  digitalWrite(PIN_LED_ROUGE, LOW);
  digitalWrite(PIN_VENTILO, LOW);

  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
  Wire.setClock(100000);
  delay(100);

  lcdPresent = false;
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
    lcd->clear();
  } else {
    Serial.println("LCD absent sur 21/22 (0x27 / 0x3F)");
  }

  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print("WiFi");
  unsigned long wifiDebut = millis();
  while (WiFi.status() != WL_CONNECTED) {
    delay(400);
    Serial.print(".");
    if (millis() - wifiDebut > 20000) {
      Serial.println();
      Serial.println("WiFi non connecte. Verifiez WIFI_SSID / WIFI_PASS.");
      wifiDebut = millis();
    }
  }
  Serial.println();
  Serial.print("IP : ");
  Serial.println(WiFi.localIP());

  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCallback(onMessage);
  mqtt.setBufferSize(1024);
  mqtt.setKeepAlive(30);

  appliquerSorties();
  afficher();
  connecterMqtt();

  // Petit test au demarrage (aller-retour court) pour verifier le cablage du servo.
  Serial.println("Test servo (flick)...");
  pulseServoUs(SERVO_US_OUVRIR, 60);
  delay(150);
  pulseServoUs(SERVO_US_FERMER, 60);
  Serial.println("Test servo OK");
  Serial.println("Recepteur clim pret");
}

// ------------------------------------------------------------------ Loop

void loop() {
  maintenirMqtt();

  uint32_t edges = irEdgeCount;
  if (edges != lastIrEdgeSeen) {
    lastIrEdgeSeen = edges;
    lastIrActivityMs = millis();
    irRawReported = false;
  }

  uint32_t codeLocal = 0;
  if (lireNec(codeLocal) && codeLocal != 0 && codeLocal != 0xFFFFFFFF) {
    irReportBaseEdges = edges;
    irRawReported = true;
    if (codeLocal != dernierCode || millis() - dernierIrMs >= 400) {
      dernierIrMs = millis();
      dernierCode = codeLocal;
      appliquerCodeIr(codeLocal);
      dernierLcd = millis();
    }
  } else if (!irRawReported && (edges - irReportBaseEdges) >= 8 &&
             lastIrActivityMs != 0 && millis() - lastIrActivityMs > 120) {
    irReportBaseEdges = edges;
    irRawReported = true;
    Serial.print("IR signal recu sur recepteur (non-NEC), edges=");
    Serial.println(edges);
  }

  // Commandes serie locales : '1' ouvre, '2' ferme, 'p<us> <ms>' calibre le servo.
  if (Serial.available()) {
    char c = (char)Serial.peek();
    if (c == '1') {
      Serial.read();
      appliquerCodeIr(0xBA45FF00);
    } else if (c == '2') {
      Serial.read();
      appliquerCodeIr(0xB946FF00);
    } else if (c == 'p' || c == 'P') {
      Serial.read();
      int us = Serial.parseInt();
      int ms = Serial.parseInt();
      if (us >= 400 && us <= 2600 && ms >= 20 && ms <= 2000) {
        pulseServoUs(us, (unsigned long)ms);
        Serial.print("CAL pulse ");
        Serial.print(us);
        Serial.print(" us x ");
        Serial.print(ms);
        Serial.println(" ms");
      }
    } else {
      Serial.read();
    }
  }

  appliquerSorties();
  majAlerteLocale();

  if (millis() - dernierLcd >= 500) {
    dernierLcd = millis();
    afficher();
  }

  if (mqtt.connected() && (statusSale || millis() - dernierStatus >= STATUS_PERIODE_MS)) {
    publierStatus();
  }

  delay(5);
}
