// Scenario climatiseur.
// La telecommande commande la clim. Le potentiometre varie la temperature (consigne).
//
// Servo par defaut : arrete a 0 degres (ne tourne pas au demarrage).
// 1 : ouvrir clim, servo tourne 90 degres et s'arrete (reste fixe).
// 2 : fermer clim, servo revient a 0 degres et s'arrete.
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

const int PIN_IR = 27;
const int PIN_SERVO = 14;
const int PIN_BUZZER = 13;
const int PIN_LED_VERTE = 25;
const int PIN_LED_ROUGE = 26;
const int PIN_VENTILO = 32; // relais / transistor pour ventilateur 5V (HIGH = ON, LOW = OFF)

const unsigned long BUZZER_CLIM_ON_MS = 2000;
const float TEMP_MIN_NORME = 22.0f;

// Servo 360 deg (calibre : 600 us x 150 ms ouvre 90 deg, 2400 us x 150 ms revient a 0 deg)
const int ANGLE_CLIM_OUVERTE = 90;
const int SERVO_US_STOP = 1500;
const int SERVO_US_OUVRIR = 600;
const int SERVO_US_FERMER = 2400;
const unsigned long SERVO_DUREE_90_MS = 150;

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
float derniereTempLog = NAN;
int dernierBmeOkLog = -1;
int affichage = 0;
unsigned long dernierIrMs = 0;
unsigned long dernierLcd = 0;
unsigned long buzzerJusqu = 0;
uint32_t dernierCode = 0;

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
  Serial.print("Servo360 D14 -> ");
  Serial.print(angle);
  Serial.print(" deg (");
  Serial.print(duree);
  Serial.println(" ms)");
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

bool alerteTempBasse() {
  return climOn && (consigne < (int)TEMP_MIN_NORME);
}

void bip(unsigned long dureeMs = 100) {
  digitalWrite(PIN_BUZZER, HIGH);
  buzzerJusqu = millis() + dureeMs;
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
    // Normal : LED rouge allumee si clim fermee, buzzer actif uniquement 2s sur bouton 1.
    digitalWrite(PIN_LED_ROUGE, climOn ? LOW : HIGH);
    digitalWrite(PIN_BUZZER, bipOn ? HIGH : LOW);
  }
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

void appliquer(uint32_t code) {
  Serial.print("CODE ");
  Serial.println(code, HEX);

  uint8_t cmd = (uint8_t)((code >> 16) & 0xFF);
  uint8_t invCmd = (uint8_t)((code >> 24) & 0xFF);
  bool necCmdOk = ((uint8_t)(cmd ^ invCmd) == 0xFF);

  if ((necCmdOk && (cmd == 0x45 || cmd == 0x0C || cmd == 0x30)) ||
      code == 0xBA45FF00 || code == 0xF30CFF00 || code == 0xCF30FF00 || code == 0xFF30CF) {
    climOn = true;
    bip(BUZZER_CLIM_ON_MS);
    definirServo(ANGLE_CLIM_OUVERTE);
    affichage = 0;
    Serial.println("Touche 1 / Clim OPEN / Servo 90 / Buzzer 2s / Ventilo ON");
  } else if ((necCmdOk && (cmd == 0x46 || cmd == 0x18)) ||
             code == 0xB946FF00 || code == 0xE718FF00 || code == 0xFF18E7) {
    climOn = false;
    buzzerJusqu = 0;
    digitalWrite(PIN_BUZZER, LOW);
    definirServo(0);
    affichage = 0;
    Serial.println("Touche 2 / Clim CLOSED / Servo 0 / Ventilo OFF");
  } else if ((necCmdOk && cmd == 0x40) || code == 0xBF40FF00) {
    affichage = 1;
    Serial.println("Temperature");
  } else if ((necCmdOk && cmd == 0x43) || code == 0xBC43FF00) {
    affichage = 2;
    Serial.println("Consigne");
  } else if ((necCmdOk && (cmd == 0x07 || cmd == 0x0D || cmd == 0x16)) ||
             code == 0xF807FF00 || code == 0xF20DFF00 || code == 0xE916FF00) {
    affichage = 3;
    Serial.println("Etat");
  } else if ((necCmdOk && cmd == 0x15) || code == 0xEA15FF00) {
    climOn = true;
    definirServo(ANGLE_CLIM_OUVERTE);
    affichage = 0;
    Serial.println("Volet ouvert");
  } else if ((necCmdOk && cmd == 0x09) || code == 0xF609FF00) {
    climOn = false;
    definirServo(0);
    affichage = 0;
    Serial.println("Volet ferme");
  } else if ((necCmdOk && cmd == 0x19) || code == 0xE619FF00) {
    buzzerJusqu = 0;
    digitalWrite(PIN_BUZZER, LOW);
    Serial.println("Silence");
  } else {
    affichage = 0;
    Serial.print("Code inconnu cmd=0x");
    Serial.println(cmd, HEX);
  }

  appliquerSorties();
  afficher();
  dernierLcd = millis();
}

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

  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  if (esp_now_init() != ESP_OK) Serial.println("ESP-NOW echec");
  esp_now_register_recv_cb(onReceive);

  appliquerSorties();
  afficher();

  // Petit test au demarrage (aller-retour court) pour verifier le cablage du servo.
  Serial.println("Test servo (flick)...");
  pulseServoUs(SERVO_US_OUVRIR, 60);
  delay(150);
  pulseServoUs(SERVO_US_FERMER, 60);
  Serial.println("Test servo OK");

  Serial.println("Climatiseur pret");
}

void loop() {
  if (consigneMaj) {
    consigneMaj = false;
    consigne = consigneRecue;
    Serial.print("Consigne -> ");
    Serial.print(consigne);
    Serial.println(" C");
    afficher();
    dernierLcd = millis();
  }

  int bmeEtat = bmeOk;
  float tempCourante = temperature;
  if (bmeEtat != dernierBmeOkLog ||
      (bmeEtat && !isnan(tempCourante) && (isnan(derniereTempLog) || fabs(tempCourante - derniereTempLog) >= 0.5f))) {
    dernierBmeOkLog = bmeEtat;
    if (bmeEtat && !isnan(tempCourante)) {
      derniereTempLog = tempCourante;
      Serial.print("Temperature -> ");
      Serial.print(tempCourante, 1);
      Serial.println(" C");
    }
  }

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
      appliquer(codeLocal);
    }
  } else if (!irRawReported && (edges - irReportBaseEdges) >= 8 && lastIrActivityMs != 0 && millis() - lastIrActivityMs > 120) {
    irReportBaseEdges = edges;
    irRawReported = true;
    Serial.print("IR signal recu sur recepteur (non-NEC), edges=");
    Serial.println(edges);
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

  if (Serial.available()) {
    char c = (char)Serial.peek();
    if (c == '1') {
      Serial.read();
      appliquer(0xBA45FF00);
    } else if (c == '2') {
      Serial.read();
      appliquer(0xB946FF00);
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

  if (millis() - dernierLcd >= 500) {
    dernierLcd = millis();
    afficher();
  }

  delay(5);
}
