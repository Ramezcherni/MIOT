// Scenario reel : climatiseur de la piece.
// La telecommande commande la clim. Les capteurs decident du refroidissement.
//
// 1 allumer          2 eteindre
// 3 consigne -1      4 consigne +1
// 5 temperature      6 consigne
// 7 etat complet
// 8 volet ouvert     9 volet ferme
// 0 silence
// OK mode auto       * mode eco
// haut/bas consigne  gauche/droite ventilateur
//
// LED verte : clim en train de refroidir, luminosite = ventilateur.
// LED rouge : temperature au-dessus de la consigne.
// Servo : volet ouvert pendant le refroidissement.
// Buzzer : bip a chaque touche, alarme si trop chaud et clim eteinte.
// PIR : en mode eco, sans presence, le refroidissement baisse.
// Potentiometre : angle du servo, de 0 a 180 degres.
// LCD : etat de la clim.

#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <esp_now.h>
#include <LiquidCrystal_I2C.h>
#include <ESP32Servo.h>

const int PIN_IR = 27;
const int PIN_SERVO = 14;
const int PIN_BUZZER = 13;
const int PIN_LED_VERTE = 25;
const int PIN_LED_ROUGE = 26;

struct Message {
  int luminosite;
  int mouvement;
  float temperature;
  int bmeOk;
  int consigne;
  uint32_t touche;
};

LiquidCrystal_I2C lcd27(0x27, 16, 2);
LiquidCrystal_I2C lcd3F(0x3F, 16, 2);
LiquidCrystal_I2C lcd20(0x20, 16, 2);
LiquidCrystal_I2C lcd38(0x38, 16, 2);
LiquidCrystal_I2C* lcd = &lcd27;
Servo volet;
bool lcdPresent = false;

void definirServo(int angle) {
  angle = constrain(angle, 0, 180);
  if (!volet.attached()) {
    volet.setPeriodHertz(50);
    volet.attach(PIN_SERVO, 500, 2400);
  }
  for (int i = 0; i < 3; i++) {
    volet.write(angle);
    delay(120);
  }
  Serial.print("PWM servo D14 -> ");
  Serial.print(angle);
  Serial.println(" deg");
  delay(300);
}

volatile bool messageRecu = false;
volatile int ventilateurPot = 50;
volatile int mouvement = 0;
volatile float temperature = NAN;
volatile int bmeOk = 0;
volatile uint32_t toucheRecue = 0;
volatile unsigned long dernierMessage = 0;

bool climOn = false;
bool modeAuto = true;
bool modeEco = false;
bool silence = false;
bool voletManuel = false;
int consigne = 24;
int ventilateur = 50;
int angleVolet = 0;
int affichage = 0;
unsigned long dernierIrMs = 0;
unsigned long dernierLcd = 0;
unsigned long buzzerJusqu = 0;
unsigned long dernierMouvementMs = 0;
uint32_t dernierCode = 0;
int dernierPot = -1;
int potReference = 0;
bool suiviPot = false;

bool lireNec(uint32_t& code) {
  if (digitalRead(PIN_IR) == HIGH) return false;

  unsigned long debut = micros();
  while (digitalRead(PIN_IR) == LOW) {
    if (micros() - debut > 12000) return false;
  }
  if (micros() - debut < 7000 || micros() - debut > 11000) return false;

  debut = micros();
  while (digitalRead(PIN_IR) == HIGH) {
    if (micros() - debut > 6000) return false;
  }
  unsigned long dureeHaut = micros() - debut;
  if (dureeHaut < 3500 || dureeHaut > 5500) return false;

  uint32_t valeur = 0;
  for (int i = 0; i < 32; i++) {
    debut = micros();
    while (digitalRead(PIN_IR) == LOW) {
      if (micros() - debut > 1200) return false;
    }
    debut = micros();
    while (digitalRead(PIN_IR) == HIGH) {
      if (micros() - debut > 2500) return false;
    }
    valeur >>= 1;
    if (micros() - debut > 1100) valeur |= 0x80000000;
  }
  code = valeur;
  return true;
}

void onReceive(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
  if (len != sizeof(Message)) return;
  Message message;
  memcpy(&message, data, sizeof(message));
  if (message.touche != 0) {
    Serial.print("ESP-NOW code ");
    Serial.println(message.touche, HEX);
  }
  ventilateurPot = constrain(message.luminosite, 0, 100);
  mouvement = message.mouvement ? 1 : 0;
  temperature = message.temperature;
  bmeOk = message.bmeOk;
  consigne = constrain(message.consigne, 16, 30);
  if (message.touche != 0) toucheRecue = message.touche;
  dernierMessage = millis();
  messageRecu = true;
}

void ecrire(int ligne, const char* texte) {
  if (!lcdPresent) return;
  char buf[17];
  snprintf(buf, sizeof(buf), "%-16.16s", texte);
  lcd->setCursor(0, ligne);
  lcd->print(buf);
}

bool temperatureOk() {
  return bmeOk && !isnan(temperature);
}

bool tropChaud() {
  return temperatureOk() && temperature > (float)consigne;
}

bool presence() {
  if (mouvement) dernierMouvementMs = millis();
  return mouvement || (dernierMouvementMs != 0 && millis() - dernierMouvementMs < 10000);
}

bool doitRefroidir() {
  if (!climOn) return false;
  if (!modeAuto) return true;
  if (!temperatureOk()) return true;
  return tropChaud();
}

void bip() {
  digitalWrite(PIN_BUZZER, HIGH);
  buzzerJusqu = millis() + 100;
}

void appliquerSorties() {
  bool lien = messageRecu && millis() - dernierMessage < 2000;
  if (lien) dernierPot = ventilateurPot;

  if (suiviPot && lien) {
    int cible = constrain(30 + (ventilateurPot - potReference) * 180 / 100, 0, 180);
    if (cible != angleVolet) {
      angleVolet = cible;
      volet.write(angleVolet);
      Serial.print("Pot ");
      Serial.print(ventilateurPot);
      Serial.print("% -> Volet ");
      Serial.print(angleVolet);
      Serial.println(" deg");
    }
  }

  bool eco = modeEco && lien && !presence();
  bool froid = doitRefroidir();

  int duty = 0;
  if (froid) duty = eco ? 25 : map(constrain(ventilateur, 0, 100), 0, 100, 15, 255);
  ledcWrite(PIN_LED_VERTE, duty);

  digitalWrite(PIN_LED_ROUGE, tropChaud() ? HIGH : LOW);

  if (buzzerJusqu != 0 && millis() < buzzerJusqu) {
    digitalWrite(PIN_BUZZER, HIGH);
  } else {
    buzzerJusqu = 0;
    bool alarme = tropChaud() && !climOn && !silence;
    digitalWrite(PIN_BUZZER, alarme && ((millis() % 1000) < 180) ? HIGH : LOW);
  }
}

void afficher() {
  char l0[17];
  char l1[17];

  if (affichage == 1) {
    snprintf(l0, sizeof(l0), "Temperature");
    if (temperatureOk()) snprintf(l1, sizeof(l1), "%5.1f C", (float)temperature);
    else snprintf(l1, sizeof(l1), "Capteur absent");
  } else if (affichage == 2) {
    snprintf(l0, sizeof(l0), "Consigne");
    snprintf(l1, sizeof(l1), "%d C", consigne);
  } else if (affichage == 3) {
    snprintf(l0, sizeof(l0), "%s %s", climOn ? "ON" : "OFF", modeAuto ? "AUTO" : "MANU");
    snprintf(l1, sizeof(l1), "V:%d P:%s", ventilateur, mouvement ? "OUI" : "NON");
  } else {
    snprintf(l0, sizeof(l0), "Clim:%s %2dC", climOn ? "ON " : "OFF", consigne);
    if (temperatureOk()) snprintf(l1, sizeof(l1), "T:%4.1f A:%3d", (float)temperature, angleVolet);
    else snprintf(l1, sizeof(l1), "T:--.- A:%3d", angleVolet);
  }

  ecrire(0, l0);
  ecrire(1, l1);
}

void appliquer(uint32_t code) {
  Serial.print("CODE ");
  Serial.println(code, HEX);
  bip();

  switch (code) {
    case 0xBA45FF00:
    case 0xFF30CF:
      climOn = true;
      voletManuel = false;
      suiviPot = false;
      definirServo(90);
      affichage = 0;
      Serial.println("Clim ON");
      Serial.println("Volet 90 deg");
      break;
    case 0xB946FF00:
    case 0xFF18E7:
      climOn = false;
      suiviPot = false;
      voletManuel = false;
      definirServo(0);
      affichage = 0;
      Serial.println("Clim OFF");
      break;
    case 0xB847FF00:
    case 0xAD52FF00:
      consigne = constrain(consigne - 1, 16, 30);
      affichage = 2;
      Serial.println("Consigne -");
      break;
    case 0xBB44FF00:
    case 0xE718FF00:
      affichage = 1;
      Serial.println("Temperature");
      break;
    case 0xBF40FF00:
      affichage = 2;
      Serial.println("Consigne");
      break;
    case 0xBC43FF00:
      affichage = 2;
      Serial.println("Consigne");
      break;
    case 0xF807FF00:
    case 0xF20DFF00:
      affichage = 3;
      Serial.println("Etat");
      break;
    case 0xEA15FF00:
      voletManuel = true;
      modeAuto = false;
      angleVolet = 90;
      volet.write(90);
      affichage = 0;
      Serial.println("Volet ouvert");
      break;
    case 0xF609FF00:
      voletManuel = true;
      modeAuto = false;
      angleVolet = 0;
      volet.write(0);
      affichage = 0;
      Serial.println("Volet ferme");
      break;
    case 0xE619FF00:
      silence = true;
      buzzerJusqu = 0;
      digitalWrite(PIN_BUZZER, LOW);
      Serial.println("Silence");
      break;
    case 0xE31CFF00:
      modeAuto = true;
      voletManuel = false;
      affichage = 0;
      Serial.println("Mode auto");
      break;
    case 0xE916FF00:
      modeEco = !modeEco;
      affichage = 3;
      Serial.println(modeEco ? "Eco ON" : "Eco OFF");
      break;
    case 0xF708FF00:
      ventilateur = constrain(ventilateur - 10, 0, 100);
      affichage = 0;
      Serial.println("Ventilateur -");
      break;
    case 0xA55AFF00:
      ventilateur = constrain(ventilateur + 10, 0, 100);
      affichage = 0;
      Serial.println("Ventilateur +");
      break;
    default:
      affichage = 3;
      Serial.println("Code inconnu");
      break;
  }

  appliquerSorties();
  afficher();
  dernierLcd = millis();
}

void setup() {
  Serial.begin(115200);
  delay(300);

  pinMode(PIN_IR, INPUT);
  pinMode(PIN_BUZZER, OUTPUT);
  pinMode(PIN_LED_ROUGE, OUTPUT);
  digitalWrite(PIN_BUZZER, LOW);
  digitalWrite(PIN_LED_ROUGE, LOW);

  ledcAttach(PIN_LED_VERTE, 5000, 8);
  ledcWrite(PIN_LED_VERTE, 0);

  Wire.begin(21, 22);
  Wire.setClock(10000);
  delay(100);
  lcdPresent = false;
  Serial.println("Scan I2C LCD:");
  for (uint8_t adresse = 1; adresse < 127; adresse++) {
    Wire.beginTransmission(adresse);
    if (Wire.endTransmission() == 0) {
      Serial.print("I2C trouve: 0x");
      Serial.println(adresse, HEX);
      if (adresse == 0x27) {
        lcd = &lcd27;
        lcdPresent = true;
      } else if (adresse == 0x3F) {
        lcd = &lcd3F;
        lcdPresent = true;
      } else if (adresse == 0x20) {
        lcd = &lcd20;
        lcdPresent = true;
      } else if (adresse == 0x38) {
        lcd = &lcd38;
        lcdPresent = true;
      }
    }
  }
  if (lcdPresent) {
    lcd->init();
    lcd->backlight();
    lcd->clear();
  } else {
    Serial.println("LCD absent sur 21/22");
  }

  volet.setPeriodHertz(50);
  volet.attach(PIN_SERVO, 500, 2400);
  volet.write(0);
  delay(500);
  Serial.println("Test servo: 0 -> 90 -> 180 -> 0");
  volet.write(0);
  delay(500);
  volet.write(90);
  delay(500);
  volet.write(180);
  delay(500);
  volet.write(0);

  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  if (esp_now_init() != ESP_OK) Serial.println("ESP-NOW echec");
  esp_now_register_recv_cb(onReceive);

  afficher();
  Serial.println("Climatiseur pret");
}

void loop() {
  uint32_t codeLocal = 0;
  if (lireNec(codeLocal) && codeLocal != 0 && codeLocal != 0xFFFFFFFF) {
    if (codeLocal != dernierCode || millis() - dernierIrMs >= 400) {
      dernierIrMs = millis();
      dernierCode = codeLocal;
      appliquer(codeLocal);
    }
  }

  if (toucheRecue != 0) {
    uint32_t code = toucheRecue;
    toucheRecue = 0;
    if (code != dernierCode || millis() - dernierIrMs >= 400) {
      dernierIrMs = millis();
      dernierCode = code;
      appliquer(code);
    }
  }

  appliquerSorties();

  if (millis() - dernierLcd >= 500) {
    dernierLcd = millis();
    afficher();
  }

  delay(5);
}
