// Scenario emetteur.
// Potentiometre 34 : luminosite 0-100 %.
// PIR 32 : mouvement.
// BME280 21/22 : temperature.
// Recepteur IR 27 : telecommande.
// Envoie ces valeurs a la carte recepteur.

#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <esp_now.h>
#include <Adafruit_BME280.h>

const int PIN_PIR = 32;
const int PIN_POT = 34;
const int PIN_IR = 27;

uint8_t adresseRecepteur[] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

struct Message {
  int luminosite;
  int mouvement;
  float temperature;
  int bmeOk;
  int consigne;
  uint32_t touche;
};

Adafruit_BME280 bme;
bool bmeOk = false;
unsigned long dernierEnvoi = 0;
unsigned long dernierIrMs = 0;
int derniereLuminosite = -1;
int dernierMouvement = -1;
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

  pinMode(PIN_PIR, INPUT_PULLDOWN);
  pinMode(PIN_POT, INPUT);
  pinMode(PIN_IR, INPUT);

  Wire.begin(21, 22);
  bmeOk = bme.begin(0x76);
  if (!bmeOk) bmeOk = bme.begin(0x77);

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
  int consigne = constrain(16 + (int)round(pot * 14.0 / 4095.0), 16, 30);
  int mouvement = digitalRead(PIN_PIR) == HIGH ? 1 : 0;
  float temperature = bmeOk ? bme.readTemperature() : NAN;

  Message message;
  message.luminosite = luminosite;
  message.mouvement = mouvement;
  message.temperature = temperature;
  message.bmeOk = bmeOk ? 1 : 0;
  message.consigne = consigne;
  message.touche = toucheAEnvoyer;

  bool change = luminosite != derniereLuminosite || mouvement != dernierMouvement || toucheAEnvoyer != 0;
  if (change || millis() - dernierEnvoi >= 80) {
    dernierEnvoi = millis();
    derniereLuminosite = luminosite;
    dernierMouvement = mouvement;
    envoyer(message);
    toucheAEnvoyer = 0;

    Serial.print("POT ");
    Serial.print(luminosite);
    Serial.print("% brut ");
    Serial.print(pot);
    Serial.print("  PIR ");
    Serial.print(mouvement ? "MOUVEMENT" : "calme");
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
