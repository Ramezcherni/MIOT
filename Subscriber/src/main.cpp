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
//   1. Smart lighting   : pot (telemetry.brightness) + dashboard -> LED verte PWM,
//                         LCD affiche luminosite + etat.
//   2. Motion lighting  : PIR (telemetry.motion) allume la lampe, LCD motion + lampe.
//   3. Automatic door   : PIR ouvre le servo, fermeture apres 5 s, LCD etat porte.
//   4. Temperature      : BME280 + seuil -> buzzer + LED rouge + alerte,
//                         LCD temperature + alerte.
//   5. Combined control : dashboard + MQTT, LCD statut, status MQTT complet.
//
// Mode auto : PIR allume la lampe et ouvre la porte. Mode manuel : les
// actionneurs obeissent seulement aux commandes.
// L'alerte temperature active toujours la LED rouge et le buzzer.

#include <WiFi.h>
#include <PubSubClient.h>
#include <Wire.h>
#include <ArduinoJson.h>
#include <ESP32Servo.h>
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

const unsigned long DELAI_PORTE_MS = 5000;        // porte : fermeture apres 5 s sans mouvement
const unsigned long DELAI_LUMIERE_MS = 5000;      // lampe : extinction apres 5 s sans mouvement
const unsigned long TELEMETRIE_PERDUE_MS = 15000;
const unsigned long STATUS_PERIODE_MS = 5000;
const unsigned long LCD_PERIODE_MS = 3000;
const unsigned long LCD_RAFRAICHIR_MS = 500;
const int LCD_PAGES = 4;

// ------------------------------------------------------------------ Objets
WiFiClient net;
PubSubClient mqtt(net);
Servo volet;
LiquidCrystal_I2C lcd(0x27, 16, 2);

// ------------------------------------------------------------------ Etat recu du Publisher
float temperature = 0;
float humidite = 0;
float pression = 0;
float seuil = 30.0f;
bool mouvement = false;
int luminositePot = 0;             // 0-100 % (potentiometre du Publisher)
bool potInitialise = false;        // 1re valeur = calibration, pas un reglage
bool fanAuto = false;              // ventilateur (servo) actif par temperature
bool aiAnomalie = false;
String aiActivite = "inconnue";
String alerteActive = "";
unsigned long derniereTelemetryMs = 0;
bool telemetrieRecue = false;

// ------------------------------------------------------------------ Etat local
bool modeAuto = true;              // true = automatique, false = manuel
int servoAngle = 0;                // porte : 0 = fermee, 90 = ouverte

bool lampeAllumee = false;
int luminosite = 0;                // 0-100 % appliquee a la LED verte
int luminositeForcee = -1;         // >= 0 : valeur choisie via dashboard/MQTT
bool lampeAuto = false;            // lampe allumee par le PIR
bool porteAutoOuverte = false;     // porte ouverte par le PIR

bool mouvementPrecedent = false;
unsigned long finMouvementMs = 0;

bool alerteActivee = false;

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

void setServo(int angle) {
  angle = constrain(angle, 0, 180);
  if (angle == servoAngle) return;
  volet.write(angle);
  servoAngle = angle;
  statusSale = true;
}

void appliquerLampe() {
  int duty = lampeAllumee ? (luminosite * 255) / 100 : 0;
  duty = constrain(duty, 0, 255);
  ledcWrite(PIN_LED_GREEN, duty);
}

void setLampe(bool on) {
  if (lampeAllumee == on) return;
  lampeAllumee = on;
  appliquerLampe();
  statusSale = true;
}

void setLuminosite(int valeur) {
  valeur = constrain(valeur, 0, 100);
  if (luminosite == valeur) return;
  luminosite = valeur;
  appliquerLampe();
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
  bool alerte = alerteCourante();
  digitalWrite(PIN_LED_RED, alerte ? HIGH : LOW);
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

float lireNombre(JsonDocument& doc, const char* cle, float defaut) {
  if (!doc[cle].isNull()) return doc[cle].as<float>();
  return defaut;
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
  doc["motion"] = mouvement;
  doc["alert"] = alerteActive.length() ? alerteActive.c_str() : nullptr;
  doc["threshold"] = seuil;
  doc["led"] = alerteCourante() ? "red" : "green";
  doc["uptime"] = millis() / 1000;
  char buf[400];
  serializeJson(doc, buf);
  mqtt.publish(TOPIC_STATUS, buf, true);
  dernierStatus = millis();
  statusSale = false;
}

// ------------------------------------------------------------------ LCD

void ecrireLigneLcd(int ligne, const char* texte) {
  char buf[17];
  snprintf(buf, sizeof(buf), "%-16.16s", texte);
  lcd.setCursor(0, ligne);
  lcd.print(buf);
}

void afficherLcd() {
  char l0[24];
  char l1[24];

  // Scenario 4 / 5 : plus de telemetrie depuis 15 s.
  if (!telemetrieRecue || millis() - derniereTelemetryMs > TELEMETRIE_PERDUE_MS) {
    ecrireLigneLcd(0, "NO DATA");
    ecrireLigneLcd(1, "Wait Publisher");
    return;
  }

  if (pageLcd == 0) {
    // Scenarios 1 et 2 : luminosite, etat de la lampe et mouvement.
    snprintf(l0, sizeof(l0), "Light:%-3s %3d%%", lampeAllumee ? "ON" : "OFF", luminosite);
    snprintf(l1, sizeof(l1), "Motion:%-3s", mouvement ? "YES" : "NO");
  } else if (pageLcd == 1) {
    // Scenario 3 : etat de la porte automatique.
    snprintf(l0, sizeof(l0), "Door: %s", servoAngle > 0 ? "OPEN" : "CLOSED");
    snprintf(l1, sizeof(l1), "Angle:%3d deg", servoAngle);
  } else if (pageLcd == 2) {
    // Scenario 4 : temperature et alerte (buzzer + LED rouge).
    snprintf(l0, sizeof(l0), "Temp:%5.1fC", temperature);
    snprintf(l1, sizeof(l1), "Alert: %s", alerteCourante() ? "ON" : "OFF");
  } else {
    // Scenario 5 : statut combine.
    if (alerteCourante()) {
      snprintf(l0, sizeof(l0), "%s",
               alerteActive == "high_temperature" ? "ALERT:HIGH TEMP" : "ALERT:AI ANOM");
    } else {
      snprintf(l0, sizeof(l0), "Status: OK");
    }
    snprintf(l1, sizeof(l1), "M:%c L:%c D:%c A:%c",
             mouvement ? 'Y' : 'N',
             lampeAllumee ? 'Y' : 'N',
             servoAngle > 0 ? 'Y' : 'N',
             alerteCourante() ? 'Y' : 'N');
  }

  ecrireLigneLcd(0, l0);
  ecrireLigneLcd(1, l1);
}

// ------------------------------------------------------------------ Automatismes

void appliquerAutomatismes(unsigned long maintenant) {
  bool alerte = alerteCourante();

  // Alerte active -> LED rouge + buzzer (toujours, meme en mode manuel).
  if (alerte != alerteActivee) {
    alerteActivee = alerte;
    if (alerte) montrerPage(2, 5000);   // montre immediatement la page temperature
    statusSale = true;
  }
  majLeds();

  // Buzzer : bip manuel prioritaire, sinon bip intermittent pendant l'alerte.
  bool bipManuel = (buzzerJusqu != 0 && maintenant < buzzerJusqu);
  if (buzzerJusqu != 0 && maintenant >= buzzerJusqu) buzzerJusqu = 0;
  bool sortie = bipManuel ? true : (alerte ? ((maintenant % 800) < 400) : false);
  if (sortie != buzzerEtat) {
    buzzerEtat = sortie;
    digitalWrite(PIN_BUZZER, buzzerEtat ? HIGH : LOW);
  }

  // Front du PIR (scenarios 2 et 3) : allume la lampe et ouvre la porte.
  if (mouvement != mouvementPrecedent) {
    mouvementPrecedent = mouvement;
    if (mouvement) {
      if (modeAuto) {
        // Scenario 2 : le PIR allume la lampe (meme si elle etait deja allumee)
        // et elle s'eteint 5 s apres la fin du mouvement.
        if (!lampeAllumee) setLampe(true);
        lampeAuto = true;
        if (servoAngle < 90) {
          setServo(90);
          porteAutoOuverte = true;
        }
        montrerPage(0, 4000);
      }
      statusSale = true;
    } else {
      finMouvementMs = maintenant;
      statusSale = true;
    }
  }

  bool telemetriePerdue =
      !telemetrieRecue || maintenant - derniereTelemetryMs > TELEMETRIE_PERDUE_MS;
  if (telemetriePerdue) {
    // Publisher muet : on efface l'alerte pour arreter le buzzer et la LED rouge.
    if (alerteActive.length() > 0 || aiAnomalie) {
      alerteActive = "";
      aiAnomalie = false;
      statusSale = true;
    }
  }

  // Ventilateur (servo) si temperature > seuil.
  if (alerteActive == "high_temperature") {
    if (!fanAuto) {
      setServo(90);
      fanAuto = true;
      statusSale = true;
    }
  } else if (fanAuto) {
    fanAuto = false;
    if (!porteAutoOuverte) {
      setServo(0);
      statusSale = true;
    }
  }

  if (!modeAuto) return;

  // Securite : plus de telemetrie depuis 15 s -> etat sur.
  if (telemetriePerdue) {
    setServo(0);
    setLampe(false);
    lampeAuto = false;
    porteAutoOuverte = false;
    fanAuto = false;
    return;
  }


  // Lampe et porte : retour a l'etat repos apres le delai sans mouvement.
  if (!mouvement) {
    if (lampeAuto && lampeAllumee && maintenant - finMouvementMs >= DELAI_LUMIERE_MS) {
      lampeAuto = false;
      setLampe(false);
    }
    if (porteAutoOuverte && maintenant - finMouvementMs >= DELAI_PORTE_MS) {
      porteAutoOuverte = false;
      setServo(0);
    }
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
    float nouveauSeuil = doc["threshold"] | 30.0f;
    if (fabs(nouveauSeuil - seuil) > 0.01f) { seuil = nouveauSeuil; change = true; }

    bool m = doc["motion"] | false;
    if (m != mouvement) { mouvement = m; change = true; }

    int potB = doc["brightness"] | -1;
    bool potBouge = false;
    if (potB >= 0) {
      potB = constrain(potB, 0, 100);
      if (!potInitialise) {
        // Premiere valeur recue : on synchronise le pot sans allumer la lampe.
        potInitialise = true;
        luminositePot = potB;
        change = true;
      } else if (potB != luminositePot) {
        // Le potentiometre a bouge : il reprend la main sur la luminosite.
        luminositePot = potB;
        luminositeForcee = -1;
        potBouge = true;
        change = true;
      }
    }
    int nouvelleLuminosite = (luminositeForcee >= 0) ? luminositeForcee : luminositePot;
    if (nouvelleLuminosite != luminosite) {
      luminosite = nouvelleLuminosite;
      appliquerLampe();
      change = true;
    }
    if (potBouge && modeAuto) {
      // Scenario 1 : tourner le potentiometre allume/eteint la lampe (0 % = OFF).
      lampeAuto = false;
      setLampe(luminosite > 0);
    }

    aiAnomalie = doc["ai_anomaly"] | false;
    const char* act = doc["ai_activity"] | "";
    if (strlen(act)) aiActivite = act;
    const char* a = doc["alert"] | "";
    String nouvelleAlerte = String(a);
    if (nouvelleAlerte == "cleared") nouvelleAlerte = "";
    if (nouvelleAlerte != alerteActive) { alerteActive = nouvelleAlerte; change = true; }

    derniereTelemetryMs = millis();
    telemetrieRecue = true;
    if (change) statusSale = true;
    return;
  }

  if (strcmp(topic, TOPIC_COMMAND)) return;

  const char* action = doc["action"] | "";
  if (!strlen(action)) return;

  Serial.print("Ordre recu : ");
  Serial.println(action);

  if (!strcmp(action, "servo") || !strcmp(action, "door") || !strcmp(action, "porte")) {
    float angle = doc["angle"] | doc["value"] | doc["valeur"] | 0.0f;
    setServo((int)round(angle));
    porteAutoOuverte = false;
    montrerPage(1, 4000);
    statusSale = true;
  } else if (!strcmp(action, "light") || !strcmp(action, "lampe") || !strcmp(action, "led")) {
    bool on = lireBooleen(doc);
    lampeAuto = false;
    if (on && luminosite <= 0) {
      // Allumer sans luminosite connue : on reprend le pot, sinon 100 %.
      // On force la valeur pour qu'elle ne soit pas ecrasee par la telemetrie.
      int cible = luminositePot > 0 ? luminositePot : 100;
      luminositeForcee = cible;
      setLuminosite(cible);
    }
    setLampe(on);
    montrerPage(0, 4000);
    statusSale = true;
  } else if (!strcmp(action, "brightness") || !strcmp(action, "luminosite") || !strcmp(action, "bright")) {
    float v = lireNombre(doc, "value", lireNombre(doc, "valeur", -1.0f));
    if (v >= 0) {
      int b = constrain((int)round(v), 0, 100);
      luminositeForcee = b;
      lampeAuto = false;
      setLuminosite(b);
      setLampe(b > 0);
      montrerPage(0, 4000);
      statusSale = true;
    }
  } else if (!strcmp(action, "brightness_pot") || !strcmp(action, "light_pot")) {
    luminositeForcee = -1;
    lampeAuto = false;
    setLuminosite(luminositePot);
    if (modeAuto) setLampe(luminositePot > 0);
    montrerPage(0, 4000);
    statusSale = true;
  } else if (!strcmp(action, "buzzer")) {
    bipBuzzer(300);
    statusSale = true;
  } else if (!strcmp(action, "mode")) {
    const char* m = doc["mode"] | doc["valeur"] | "auto";
    modeAuto = strcmp(m, "manual") != 0;
    lampeAuto = false;
    porteAutoOuverte = false;
    if (modeAuto && mouvement) {
      // Si du mouvement est deja detecte, applique l'automatisme tout de suite.
      setLampe(true);
      lampeAuto = true;
      if (servoAngle < 90) setServo(90);
      porteAutoOuverte = true;
    }
    montrerPage(3, 4000);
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
  Serial.begin(115200);
  delay(200);

  pinMode(PIN_BUZZER, OUTPUT);
  pinMode(PIN_LED_RED, OUTPUT);
  digitalWrite(PIN_BUZZER, LOW);
  digitalWrite(PIN_LED_RED, LOW);

  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
  lcd.init();
  lcd.backlight();
  lcd.setCursor(0, 0);
  lcd.print("SmartSense AI   ");
  lcd.setCursor(0, 1);
  lcd.print("Subscriber...   ");

  volet.setPeriodHertz(50);
  volet.attach(PIN_SERVO, 500, 2400);
  volet.write(0);
  servoAngle = 0;

  // Lampe intelligente en PWM (0-100 % -> duty 0-255) sur la LED verte.
  ledcAttach(PIN_LED_GREEN, 5000, 8);
  ledcWrite(PIN_LED_GREEN, 0);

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

  // LCD : rotation des 4 pages toutes les 3 s + rafraichissement 2x/s.
  if (maintenant >= forcerPageJusqu && maintenant - dernierLcd >= LCD_PERIODE_MS) {
    dernierLcd = maintenant;
    pageLcd = (pageLcd + 1) % LCD_PAGES;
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
