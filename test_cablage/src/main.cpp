// Scenario climatiseur.
// La telecommande commande la clim. Le potentiometre varie la temperature (consigne).
//
// Servo par defaut : 0 degres (clim fermee).
// 1 : ouvrir clim, servo a 90 degres et reste fixe.
// 2 : fermer clim, servo reprend la valeur initiale 0 degres.
// Potentiometre : varie la temperature (16-30 C) affichee sur le LCD.
// LED verte (D25) : allumee si la clim est ouverte.
// LED rouge (D26) : allumee si la clim est fermee.
// LCD : etat de la clim, angle du servo, temperature consigne.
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
volatile int consigneRecue = 24;
volatile bool consigneMaj = false;
volatile float temperature = NAN;
volatile int bmeOk = 0;
volatile uint32_t toucheRecue = 0;
volatile unsigned long dernierMessage = 0;

bool climOn = false;
int consigne = 24;
int affichage = 0;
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

#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
void onReceive(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
#else
void onReceive(const uint8_t* mac, const uint8_t* data, int len) {
#endif
  if (len != sizeof(Message)) return;
  Message message;
  memcpy(&message, data, sizeof(message));
  int nouvelleConsigne = constrain(message.consigne, 16, 30);
  if (nouvelleConsigne != consigneRecue) {
    consigneRecue = nouvelleConsigne;
    consigneMaj = true;
  }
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

void bip() {
  digitalWrite(PIN_BUZZER, HIGH);
  buzzerJusqu = millis() + 100;
}

void appliquerSorties() {
  // LED verte allumee si clim ouverte, LED rouge allumee si clim fermee.
  digitalWrite(PIN_LED_VERTE, climOn ? HIGH : LOW);
  digitalWrite(PIN_LED_ROUGE, climOn ? LOW : HIGH);

  if (buzzerJusqu != 0 && millis() < buzzerJusqu) {
    digitalWrite(PIN_BUZZER, HIGH);
  } else {
    buzzerJusqu = 0;
    digitalWrite(PIN_BUZZER, LOW);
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

void appliquer(uint32_t code) {
  Serial.print("CODE ");
  Serial.println(code, HEX);
  bip();

  switch (code) {
    // Bouton 1 : Elegoo 17-key (0xBA45FF00), Car MP3 (0xF30CFF00), Wokwi (0xCF30FF00 / 0xFF30CF)
    case 0xBA45FF00:
    case 0xF30CFF00:
    case 0xCF30FF00:
    case 0xFF30CF:
      climOn = true;
      definirServo(90);
      affichage = 0;
      Serial.println("Touche 1 / Clim OPEN / Servo 90 fixe");
      break;
    // Bouton 2 : Elegoo 17-key (0xB946FF00), Car MP3 & Wokwi (0xE718FF00 / 0xFF18E7)
    case 0xB946FF00:
    case 0xE718FF00:
    case 0xFF18E7:
      climOn = false;
      definirServo(0);
      affichage = 0;
      Serial.println("Touche 2 / Clim CLOSED / Servo 0");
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
    case 0xE916FF00:
      affichage = 3;
      Serial.println("Etat");
      break;
    case 0xEA15FF00:
      climOn = true;
      definirServo(90);
      affichage = 0;
      Serial.println("Volet ouvert");
      break;
    case 0xF609FF00:
      climOn = false;
      definirServo(0);
      affichage = 0;
      Serial.println("Volet ferme");
      break;
    case 0xE619FF00:
      buzzerJusqu = 0;
      digitalWrite(PIN_BUZZER, LOW);
      Serial.println("Silence");
      break;
    default:
      affichage = 0;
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

  pinMode(PIN_IR, INPUT_PULLUP);
  pinMode(PIN_BUZZER, OUTPUT);
  pinMode(PIN_LED_VERTE, OUTPUT);
  pinMode(PIN_LED_ROUGE, OUTPUT);
  digitalWrite(PIN_BUZZER, LOW);
  digitalWrite(PIN_LED_VERTE, LOW);
  digitalWrite(PIN_LED_ROUGE, LOW);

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

  appliquerSorties();
  afficher();
  Serial.println("Climatiseur pret");
}

void loop() {
  if (consigneMaj) {
    consigneMaj = false;
    consigne = consigneRecue;
    afficher();
    dernierLcd = millis();
  }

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
