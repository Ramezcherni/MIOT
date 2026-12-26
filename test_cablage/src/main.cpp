// Scenario climatiseur.
// La telecommande commande la clim. Le potentiometre commande le volet.
//
// 1 allumer, servo a 30 degres
// 2 eteindre, servo a 0
// 3 consigne -1      4 consigne +1
// 5 temperature      6 consigne
// 7 etat complet
// 8 volet ouvert     9 volet ferme
// 0 silence
// OK mode auto
// haut/bas consigne  gauche/droite ventilateur
//
// Apres la touche 1, tourner le potentiometre fait tourner le servo
// du meme mouvement.
// LED verte : clim en train de refroidir.
// LED rouge : temperature au-dessus de la consigne.
// Buzzer : bip a chaque touche, alarme si trop chaud et clim eteinte.
// LCD : etat de la clim.
// Servo : fil jaune sur D14.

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
  float temperature;
  int bmeOk;
  int consigne;
  uint32_t touche;
};

LiquidCrystal_I2C lcd27(0x27, 16, 2);
LiquidCrystal_I2C lcd3F(0x3F, 16, 2);
LiquidCrystal_I2C* lcd = &lcd27;
Servo volet;
bool lcdPresent = false;
int angleVolet = 0;

volatile bool messageRecu = false;
volatile int potPourcent = 0;
volatile float temperature = NAN;
volatile int bmeOk = 0;
volatile uint32_t toucheRecue = 0;
volatile unsigned long dernierMessage = 0;

bool climOn = false;
bool modeAuto = true;
bool silence = false;
bool suiviPot = false;
int consigne = 24;
int ventilateur = 50;
int affichage = 0;
int potReference = 0;
int dernierPot = -1;
unsigned long dernierIrMs = 0;
unsigned long dernierLcd = 0;
unsigned long buzzerJusqu = 0;
uint32_t dernierCode = 0;

void definirServo(int angle) {
  angle = constrain(angle, 0, 180);
  if (!volet.attached()) {
    volet.setPeriodHertz(50);
    volet.attach(PIN_SERVO, 500, 2400);
  }
  if (angle == angleVolet) return;
  volet.write(angle);
  angleVolet = angle;
  Serial.print("Servo D14 -> ");
  Serial.print(angle);
  Serial.println(" deg");
}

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
  potPourcent = constrain(message.luminosite, 0, 100);
  temperature = message.temperature;
  bmeOk = message.bmeOk;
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
  if (lien) dernierPot = potPourcent;

  if (suiviPot && lien && dernierPot >= 0) {
    int cible = constrain(30 + (dernierPot - potReference) * 150 / 100, 0, 180);
    definirServo(cible);
  }

  bool froid = doitRefroidir();
  int duty = 0;
  if (froid) duty = map(constrain(ventilateur, 0, 100), 0, 100, 15, 255);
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
    snprintf(l1, sizeof(l1), "V:%d A:%3d", ventilateur, angleVolet);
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
      suiviPot = true;
      potReference = dernierPot >= 0 ? dernierPot : potPourcent;
      definirServo(30);
      affichage = 0;
      Serial.println("Touche 1 / Clim ON / Servo 30");
      break;
    case 0xB946FF00:
    case 0xFF18E7:
      climOn = false;
      suiviPot = false;
      definirServo(0);
      affichage = 0;
      Serial.println("Touche 2 / Clim OFF / Servo 0");
      break;
    case 0xB847FF00:
    case 0xAD52FF00:
      consigne = constrain(consigne - 1, 16, 30);
      affichage = 2;
      Serial.println("Consigne -");
      break;
    case 0xBB44FF00:
    case 0xE718FF00:
      consigne = constrain(consigne + 1, 16, 30);
      affichage = 2;
      Serial.println("Consigne +");
      break;
    case 0xBF40FF00:
      affichage = 1;
      Serial.println("Temperature");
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
      suiviPot = false;
      modeAuto = false;
      definirServo(90);
      affichage = 0;
      Serial.println("Volet ouvert");
      break;
    case 0xF609FF00:
      suiviPot = false;
      modeAuto = false;
      definirServo(0);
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
      affichage = 0;
      Serial.println("Mode auto");
      break;
    case 0xE916FF00:
      affichage = 3;
      Serial.println("Etat");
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
    Serial.println("LCD absent sur 21/22");
  }

  volet.setPeriodHertz(50);
  volet.attach(PIN_SERVO, 500, 2400);
  volet.write(0);
  angleVolet = 0;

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
