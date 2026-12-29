// Scenario emetteur.
// Potentiometre 34 : temperature consigne (16-30 C), envoyee au recepteur pour l'afficheur LCD.
// BME280 21/22 : temperature ambiante (SDA 21, SCL 22, adresses 0x76 / 0x77).
// Recepteur IR 27 : telecommande (bouton 1 = ouvrir clim, bouton 2 = fermer clim).
// Envoie ces valeurs a la carte recepteur via ESP-NOW.

#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <esp_now.h>
#if __has_include(<Adafruit_BME280.h>)
#include <Adafruit_BME280.h>
#define HAS_BME_LIB 1
#else
#define HAS_BME_LIB 0
#endif

const int PIN_POT = 34;
const int PIN_IR = 27;

uint8_t adresseRecepteur[] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

struct Message {
  int luminosite;
  float temperature;
  int bmeOk;
  int consigne;
  uint32_t touche;
};

#if HAS_BME_LIB
Adafruit_BME280 bme;
#endif
bool bmeOk = false;
bool bmeWireOk = false;
uint8_t bmeWireAddr = 0;
uint16_t digT1 = 0;
int16_t digT2 = 0;
int16_t digT3 = 0;
unsigned long dernierEssaiBme = 0;
unsigned long dernierEnvoi = 0;
unsigned long dernierLog = 0;
unsigned long dernierIrMs = 0;
int derniereConsigne = -1;
int derniereConsigneEnvoyee = -1;
int dernierPotBrut = -1;
uint32_t toucheAEnvoyer = 0;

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

void envoyer(const Message& message) {
  esp_now_send(adresseRecepteur, (uint8_t*)&message, sizeof(message));
}

void setup() {
  Serial.begin(115200);
  delay(300);

  pinMode(PIN_POT, INPUT);
  pinMode(PIN_IR, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(PIN_IR), onIrEdge, CHANGE);

  Wire.begin(21, 22);
  initialiserCapteurTemp();

  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  if (esp_now_init() != ESP_OK) {
    Serial.println("ESP-NOW echec");
  }

  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, adresseRecepteur, 6);
  peer.channel = 0;
  peer.encrypt = false;
  esp_now_add_peer(&peer);

  Serial.println("Emetteur pret");
  Serial.print("BME280: ");
  Serial.println((bmeOk || bmeWireOk) ? "oui" : "NON");
}

void loop() {
  uint32_t edges = irEdgeCount;
  if (edges != lastIrEdgeSeen) {
    lastIrEdgeSeen = edges;
    lastIrActivityMs = millis();
    irRawReported = false;
  }

  uint32_t code = 0;
  if (lireNec(code) && code != 0 && code != 0xFFFFFFFF && millis() - dernierIrMs >= 350) {
    dernierIrMs = millis();
    toucheAEnvoyer = code;
    irReportBaseEdges = edges;
    irRawReported = true;
    Serial.print("CODE ");
    Serial.println(code, HEX);
  } else if (!irRawReported && (edges - irReportBaseEdges) >= 8 && lastIrActivityMs != 0 && millis() - lastIrActivityMs > 120) {
    irReportBaseEdges = edges;
    irRawReported = true;
    Serial.print("IR signal recu (non-NEC), edges=");
    Serial.println(edges);
  }

  int pot = 0;
  for (int i = 0; i < 8; i++) pot += analogRead(PIN_POT);
  pot /= 8;
  int luminosite = constrain((int)round(pot * 100.0 / 4095.0), 0, 100);
  int consigneCalc = constrain(16 + (int)round(pot * 14.0 / 4095.0), 16, 30);
  if (derniereConsigne == -1 || (consigneCalc != derniereConsigne && abs(pot - dernierPotBrut) >= 60)) {
    derniereConsigne = consigneCalc;
    dernierPotBrut = pot;
  }
  int consigne = derniereConsigne;
  if (!bmeOk && !bmeWireOk && millis() - dernierEssaiBme >= 2000) {
    dernierEssaiBme = millis();
    initialiserCapteurTemp();
    if (bmeOk || bmeWireOk) Serial.println("BME280: oui");
  }

  float temperature = NAN;
#if HAS_BME_LIB
  if (bmeOk) temperature = bme.readTemperature();
#endif
  if (isnan(temperature) && bmeWireOk) temperature = lireTempWire();

  bool tempValide = !isnan(temperature) && temperature > -40.0f && temperature < 85.0f;
  if ((bmeOk || bmeWireOk) && !tempValide) {
    bmeOk = false;
    bmeWireOk = false;
  }

  Message message;
  message.luminosite = luminosite;
  message.temperature = tempValide ? temperature : NAN;
  message.bmeOk = tempValide ? 1 : 0;
  message.consigne = consigne;
  message.touche = toucheAEnvoyer;

  bool consigneChange = consigne != derniereConsigneEnvoyee;
  bool toucheChange = toucheAEnvoyer != 0;
  if (consigneChange || toucheChange || millis() - dernierEnvoi >= 150) {
    dernierEnvoi = millis();
    derniereConsigneEnvoyee = consigne;
    envoyer(message);
    toucheAEnvoyer = 0;

    if (consigneChange || toucheChange || millis() - dernierLog >= 1000) {
      dernierLog = millis();
      Serial.print("CONS ");
      Serial.print(consigne);
      Serial.print("C  POT ");
      Serial.print(luminosite);
      Serial.print("% brut ");
      Serial.print(pot);
      Serial.print("  TEMP ");
      if (tempValide) {
        Serial.print(temperature, 1);
        Serial.println(" C");
      } else {
        Serial.println("ABSENTE");
      }
    }
  }

  delay(5);
}
