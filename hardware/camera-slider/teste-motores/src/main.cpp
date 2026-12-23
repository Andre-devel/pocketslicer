// Teste do slider: NEMA17 + MKS TMC2209 (STEP/DIR) + ESP32 DevKit. Serial 115200, uma letra por vez.
//   e  liga/desliga os motores      k  estado da chave KW12
//   s  slider +10 mm                S  slider -10 mm (lado do motor)
//   p  pan +10 graus                P  pan -10 graus
//   h  homing: vai para o lado do motor ate a KW12
// Os motores comecam DESLIGADOS.
#include <Arduino.h>

const int STEP_S = 16, DIR_S = 17;  // slider
const int STEP_P = 18, DIR_P = 19;  // pan
const int EN_PIN = 4;               // LOW liga os dois drivers
const int KW12 = 27;                // LOW = apertada

const long PASSOS_10MM = 400;       // 40 passos/mm
const long PASSOS_10GRAUS = 44;     // 1600 passos por volta

bool ligado = false;

bool chaveApertada() { return digitalRead(KW12) == LOW; }

// Rampa simples: comeca 4x mais devagar, acelera e desacelera no fim.
void mover(int pinStep, int pinDir, bool frente, long passos, unsigned int usRapido, bool paraNaChave) {
  if (!ligado) { Serial.println("Motores desligados. Mande 'e' primeiro."); return; }
  digitalWrite(pinDir, frente ? HIGH : LOW);
  delayMicroseconds(20);
  long rampa = min(passos / 3, 400L);
  for (long i = 0; i < passos; i++) {
    if (paraNaChave && chaveApertada()) { Serial.println("Parou: chave apertada."); return; }
    unsigned int us = usRapido;
    long borda = min(i, passos - i);
    if (borda < rampa) us = usRapido * 4 - usRapido * 3 * borda / rampa;
    digitalWrite(pinStep, HIGH); delayMicroseconds(4);
    digitalWrite(pinStep, LOW);  delayMicroseconds(us);
  }
  Serial.println("ok");
}

// Anda no sentido do motor ate a chave, no maximo `maxPassos`.
bool buscaChave(long maxPassos, unsigned int us) {
  digitalWrite(DIR_S, LOW);
  delayMicroseconds(20);
  for (long i = 0; i < maxPassos; i++) {
    if (chaveApertada()) return true;
    digitalWrite(STEP_S, HIGH); delayMicroseconds(4);
    digitalWrite(STEP_S, LOW);  delayMicroseconds(us);
  }
  return chaveApertada();
}

void homing() {
  if (!ligado) { Serial.println("Motores desligados. Mande 'e' primeiro."); return; }
  Serial.println("Homing: procurando a chave (ate 300 mm)...");
  if (!buscaChave(300 * 40, 2500)) { Serial.println("Nao achou a chave."); return; }
  Serial.println("Chave achada. Recuando 5 mm.");
  delay(500);
  mover(STEP_S, DIR_S, true, 200, 2500, false);
  delay(1500);  // tempo de soltar a chave quando o teste e com o dedo
  Serial.println("Encostando devagar (ate 30 mm)...");
  if (!buscaChave(30 * 40, 12000)) { Serial.println("Nao achou a chave na segunda vez."); return; }
  Serial.println("Homing ok.");
}

void setup() {
  Serial.begin(115200);
  pinMode(EN_PIN, OUTPUT); digitalWrite(EN_PIN, HIGH);
  pinMode(STEP_S, OUTPUT); pinMode(DIR_S, OUTPUT);
  pinMode(STEP_P, OUTPUT); pinMode(DIR_P, OUTPUT);
  pinMode(KW12, INPUT_PULLUP);
  delay(500);
  Serial.println("Teste dos motores pronto: e, s, S, p, P, h, k");
}

void loop() {
  if (!Serial.available()) return;
  switch (Serial.read()) {
    case 'e':
      ligado = !ligado;
      digitalWrite(EN_PIN, ligado ? LOW : HIGH);
      Serial.println(ligado ? "Motores LIGADOS" : "Motores desligados");
      break;
    case 's': Serial.println("Slider +10 mm"); mover(STEP_S, DIR_S, true, PASSOS_10MM, 1250, false); break;
    case 'S': Serial.println("Slider -10 mm"); mover(STEP_S, DIR_S, false, PASSOS_10MM, 1250, true); break;
    case 'p': Serial.println("Pan +10 graus"); mover(STEP_P, DIR_P, true, PASSOS_10GRAUS, 6000, false); break;
    case 'P': Serial.println("Pan -10 graus"); mover(STEP_P, DIR_P, false, PASSOS_10GRAUS, 6000, false); break;
    case 'h': homing(); break;
    case 'k': Serial.println(chaveApertada() ? "Chave APERTADA" : "Chave solta"); break;
  }
}
