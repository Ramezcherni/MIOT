// Scenario emetteur.
// Potentiometre 34 : temperature consigne (16-30 C), envoyee au recepteur pour l'afficheur LCD.
// BME280 21/22 : temperature ambiante (optionnel).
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
unsigned long dernierEnvoi = 0;
unsigned long dernierIrMs = 0;
int derniereLuminosite = -1;
int derniereConsigne = -1;
int derniereConsigneEnvoyee = -1;
int dernierPotBrut = -1;
uint32_t toucheAEnvoyer = 0;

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

void envoyer(const Message& message) {
  esp_now_send(adresseRecepteur, (uint8_t*)&message, sizeof(message));
}

void setup() {
  Serial.begin(115200);
  delay(300);

  pinMode(PIN_POT, INPUT);
  pinMode(PIN_IR, INPUT_PULLUP);

#if HAS_BME_LIB
  Wire.begin(21, 22);
  bmeOk = bme.begin(0x76);
  if (!bmeOk) bmeOk = bme.begin(0x77);
#else
  bmeOk = false;
#endif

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
  Serial.println(bmeOk ? "oui" : "NON");
}

void loop() {
  uint32_t code = 0;
  if (lireNec(code) && code != 0 && code != 0xFFFFFFFF && millis() - dernierIrMs >= 350) {
    dernierIrMs = millis();
    toucheAEnvoyer = code;
    Serial.print("CODE ");
    Serial.println(code, HEX);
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
#if HAS_BME_LIB
  float temperature = bmeOk ? bme.readTemperature() : NAN;
#else
  float temperature = NAN;
#endif

  Message message;
  message.luminosite = luminosite;
  message.temperature = temperature;
  message.bmeOk = bmeOk ? 1 : 0;
  message.consigne = consigne;
  message.touche = toucheAEnvoyer;

  bool change = luminosite != derniereLuminosite || consigne != derniereConsigneEnvoyee || toucheAEnvoyer != 0;
  if (change || millis() - dernierEnvoi >= 80) {
    dernierEnvoi = millis();
    derniereLuminosite = luminosite;
    derniereConsigneEnvoyee = consigne;
    envoyer(message);
    toucheAEnvoyer = 0;

    Serial.print("CONS ");
    Serial.print(consigne);
    Serial.print("C  POT ");
    Serial.print(luminosite);
    Serial.print("% brut ");
    Serial.print(pot);
    Serial.print("  TEMP ");
    if (bmeOk && !isnan(temperature)) {
      Serial.print(temperature, 1);
      Serial.println(" C");
    } else {
      Serial.println("ABSENTE");
    }
  }

  delay(20);
}
