#include "motion.h"

#include <AccelStepper.h>

namespace {

// Ligações em ../motores.md: dois MKS TMC2209 em modo STEP/DIR, 1/8 de micropasso, EN comum.
// Sentido conferido na montagem: com DIR em HIGH o carrinho se afasta da chave; no pan, DIR em HIGH
// gira no anti-horário, e o pan positivo (para +X da impressora) é horário, por isso o invertido.
constexpr bool kSliderReversed = false;
constexpr bool kPanReversed = true;
constexpr uint8_t kSliderStepPin = 16, kSliderDirPin = 17;
constexpr uint8_t kPanStepPin = 18, kPanDirPin = 19;
constexpr uint8_t kEnablePin = 4;  // LOW liga os dois drivers
constexpr uint8_t kEndstopPin = 27;  // NA da chave; COM no GND (LOW = apertada)
constexpr uint32_t kDebounceMs = 20;

// NEMA17 (200 passos) em 1/8. Carrinho: polia GT2 20 dentes = 40 mm por volta. Pan: direto no eixo.
constexpr float kStepsPerRev = 1600;
constexpr float kSliderStepsPerMm = kStepsPerRev / 40;
constexpr float kPanStepsPerDeg = kStepsPerRev / 360;

// Velocidades em passos/s (o limite da tarefa dos motores é 1000).
constexpr float kSliderMaxSpeed = 600;  // 15 mm/s
constexpr float kSliderAccel = 800;
constexpr float kPanMaxSpeed = 200;  // 45°/s
constexpr float kPanAccel = 200;
constexpr float kHomeSeekSpeed = 400;  // 10 mm/s
constexpr float kHomeSlowSpeed = 80;   // 2 mm/s
constexpr float kHomeBackoffMm = 5;
// Os drivers ficam ligados depois de um movimento (desligar solta o carrinho e o motor pula para o
// passo inteiro mais próximo, o que aparece no vídeo). Parados por este tempo, desligam.
constexpr uint32_t kIdleOffMs = 30UL * 60 * 1000;
// O homing desiste se andar mais que o perfil inteiro sem achar a chave.
constexpr float kHomeMaxMm = 520;
// Folga da correia e do eixo: o pré-movimento passa disto antes de chegar.
constexpr float kSliderBacklashMm = 1;
constexpr float kPanBacklashDeg = 1;

AccelStepper slider(AccelStepper::DRIVER, kSliderStepPin, kSliderDirPin, 0, 0, false);
AccelStepper pan(AccelStepper::DRIVER, kPanStepPin, kPanDirPin, 0, 0, false);

uint32_t lastActiveMs = 0;
bool driversOn = false;
bool releaseRequested = false;

void setDrivers(bool on) {
  driversOn = on;
  digitalWrite(kEnablePin, on ? LOW : HIGH);
}

long sliderSteps(float mm) { return lroundf(constrain(mm, 0.0f, Motion::kTravelMm) * kSliderStepsPerMm); }
long panSteps(float deg) { return lroundf(deg * kPanStepsPerDeg); }

// Pré-alvo que faz a chegada em [target] acontecer andando no sentido [approach]. Já parado no
// alvo não mexe (camadas paradas na virada do ida e volta): a folga saiu na chegada.
long preTarget(long current, long target, int approach, long backlash, long minSteps, long maxSteps) {
  if (current == target) return target;
  if (approach > 0 && current >= target) return max(minSteps, target - backlash);
  if (approach < 0 && current <= target) return min(maxSteps, target + backlash);
  return target;
}

// Mutex recursivo: métodos públicos chamam uns aos outros (moveTo -> homing).
SemaphoreHandle_t lock_;

struct Guard {
  Guard() { xSemaphoreTakeRecursive(lock_, portMAX_DELAY); }
  ~Guard() { xSemaphoreGiveRecursive(lock_); }
};

}  // namespace

void Motion::begin() {
  lock_ = xSemaphoreCreateRecursiveMutex();
  Guard g;
  pinMode(kEndstopPin, INPUT_PULLUP);
  endstopRaw_ = endstopPressed_ = digitalRead(kEndstopPin) == LOW;
  slider.setMaxSpeed(kSliderMaxSpeed);
  slider.setAcceleration(kSliderAccel);
  pan.setMaxSpeed(kPanMaxSpeed);
  pan.setAcceleration(kPanAccel);
  pinMode(kEnablePin, OUTPUT);
  setDrivers(false);
  for (AccelStepper *m : {&slider, &pan}) {
    m->enableOutputs();  // põe STEP e DIR como saída
    m->setMinPulseWidth(4);
  }
  slider.setPinsInverted(kSliderReversed);
  pan.setPinsInverted(kPanReversed);
  // Mesmo núcleo do loop() do Arduino, prioridade acima dele: quando o laço espera a rede, os
  // passos continuam. O vTaskDelay(1) devolve o núcleo a cada tique (1 ms), então a velocidade
  // máxima é 1000 passos/s por motor.
  xTaskCreatePinnedToCore(taskMain, "motores", 4096, this, 2, nullptr, ARDUINO_RUNNING_CORE);
}

void Motion::taskMain(void *self) {
  auto *m = static_cast<Motion *>(self);
  for (;;) {
    {
      Guard g;
      m->tick();
    }
    vTaskDelay(1);
  }
}

bool Motion::homed() const { Guard g; return homed_; }
bool Motion::homing() const { Guard g; return homingLocked(); }
bool Motion::busy() const { Guard g; return phase_ != Phase::Idle; }
String Motion::error() const { Guard g; return error_; }
bool Motion::endstopPressed() const { Guard g; return endstopPressed_; }
float Motion::sliderMm() const { Guard g; return fromSwitch(slider.currentPosition() / kSliderStepsPerMm); }
bool Motion::switchRight() const { Guard g; return switchRight_; }

void Motion::setSwitchRight(bool right) {
  Guard g;
  switchRight_ = right;
}
float Motion::panDeg() const { Guard g; return pan.currentPosition() / kPanStepsPerDeg; }

void Motion::readEndstop() {
  bool raw = digitalRead(kEndstopPin) == LOW;
  uint32_t now = millis();
  if (raw != endstopRaw_) {
    endstopRaw_ = raw;
    endstopChangedMs_ = now;
  } else if (raw != endstopPressed_ && now - endstopChangedMs_ >= kDebounceMs) {
    endstopPressed_ = raw;
  }
}

void Motion::home() {
  Guard g;
  error_ = "";
  homed_ = false;
  pan.setCurrentPosition(pan.currentPosition());
  releaseRequested = false;
  setDrivers(true);
  slider.setMaxSpeed(kHomeSeekSpeed);
  if (endstopPressed_) {
    // Já na chave: só recua e faz a volta lenta.
    slider.setCurrentPosition(0);
    slider.moveTo(lroundf(kHomeBackoffMm * kSliderStepsPerMm));
    phase_ = Phase::HomeBackoff;
  } else {
    slider.setCurrentPosition(lroundf(kHomeMaxMm * kSliderStepsPerMm));
    slider.moveTo(0);
    phase_ = Phase::HomeSeek;
  }
  Serial.println("[motor] homing do carrinho");
}

void Motion::finishHoming() {
  slider.setCurrentPosition(0);
  slider.setMaxSpeed(kSliderMaxSpeed);
  homed_ = true;
  phase_ = Phase::Idle;
  Serial.println("[motor] homing ok (X = 0)");
}

void Motion::moveTo(float mm, float deg, int approachSlider, int approachPan) {
  Guard g;
  if (homingLocked()) return;
  sliderTarget_ = homed_ ? sliderSteps(fromSwitch(mm)) : slider.currentPosition();
  if (switchRight_) approachSlider = -approachSlider;
  panTarget_ = panSteps(deg);
  sliderPre_ = preTarget(slider.currentPosition(), sliderTarget_, approachSlider, lroundf(kSliderBacklashMm * kSliderStepsPerMm),
                         0, sliderSteps(kTravelMm));
  panPre_ = preTarget(pan.currentPosition(), panTarget_, approachPan, lroundf(kPanBacklashDeg * kPanStepsPerDeg),
                      LONG_MIN, LONG_MAX);
  preDone_ = sliderPre_ == sliderTarget_ && panPre_ == panTarget_;
  startMove();
}

void Motion::startMove() {
  long s = preDone_ ? sliderTarget_ : sliderPre_;
  long p = preDone_ ? panTarget_ : panPre_;
  slider.moveTo(s);
  pan.moveTo(p);
  // Os dois eixos andam juntos, na mesma proporção do caminho: o que levaria mais tempo na
  // velocidade máxima (o líder) anda pela aceleração dele, e o outro vai sendo levado à mesma
  // fração do trecho a cada tique (ver tick). Cada alvo novo recomeça a proporção de onde está.
  sliderFrom_ = slider.currentPosition();
  panFrom_ = pan.currentPosition();
  sliderGoal_ = s;
  panGoal_ = p;
  sliderLeads_ = abs(s - sliderFrom_) / kSliderMaxSpeed >= abs(p - panFrom_) / kPanMaxSpeed;
  slider.setMaxSpeed(kSliderMaxSpeed);
  pan.setMaxSpeed(kPanMaxSpeed);
  releaseRequested = false;
  setDrivers(true);
  phase_ = Phase::Moving;
}

void Motion::release() {
  Guard g;
  releaseRequested = true;
}

void Motion::stop() {
  Guard g;
  slider.setCurrentPosition(slider.currentPosition());
  pan.setCurrentPosition(pan.currentPosition());
  if (homingLocked()) slider.setMaxSpeed(kSliderMaxSpeed);
  phase_ = Phase::Idle;
}

void Motion::setPanZero() {
  Guard g;
  if (phase_ != Phase::Idle) return;
  pan.setCurrentPosition(0);
}

void Motion::tick() {
  readEndstop();
  if (phase_ != Phase::Idle) lastActiveMs = millis();
  switch (phase_) {
    case Phase::Idle:
      // Solto, o carrinho pode ser empurrado: a posição deixa de valer e o próximo uso refaz o homing.
      if (driversOn && (releaseRequested || millis() - lastActiveMs >= kIdleOffMs)) {
        setDrivers(false);
        homed_ = false;
        releaseRequested = false;
        Serial.println("[motor] drivers desligados");
      }
      return;
    case Phase::HomeSeek:
      if (endstopPressed_) {
        slider.setCurrentPosition(0);
        slider.moveTo(lroundf(kHomeBackoffMm * kSliderStepsPerMm));
        phase_ = Phase::HomeBackoff;
      } else if (!slider.run()) {
        error_ = "fim de curso não encontrado";
        Serial.println("[motor] homing falhou: " + error_);
        stop();
      }
      return;
    case Phase::HomeBackoff:
      if (!slider.run()) {
        if (endstopPressed_) {
          error_ = "fim de curso continua apertado";
          Serial.println("[motor] homing falhou: " + error_);
          stop();
          return;
        }
        slider.setMaxSpeed(kHomeSlowSpeed);
        slider.moveTo(-lroundf((kHomeBackoffMm + 3) * kSliderStepsPerMm));
        phase_ = Phase::HomeSlow;
      }
      return;
    case Phase::HomeSlow:
      if (endstopPressed_) {
        finishHoming();
      } else if (!slider.run()) {
        error_ = "fim de curso não encontrado na volta lenta";
        Serial.println("[motor] homing falhou: " + error_);
        stop();
      }
      return;
    case Phase::Moving: {
      // Chave apertada andando para o zero: perdeu passo. Para ali e assume X = 0.
      if (endstopPressed_ && slider.distanceToGo() < 0) {
        Serial.printf("[motor] fim de curso em X = %.1f mm; corrigindo para 0\n", sliderMm());
        sliderFrom_ -= slider.currentPosition();
        slider.setCurrentPosition(0);
        slider.moveTo(sliderGoal_);
      }
      AccelStepper &lead = sliderLeads_ ? slider : pan;
      AccelStepper &follow = sliderLeads_ ? pan : slider;
      long leadFrom = sliderLeads_ ? sliderFrom_ : panFrom_, leadGoal = sliderLeads_ ? sliderGoal_ : panGoal_;
      long followFrom = sliderLeads_ ? panFrom_ : sliderFrom_, followGoal = sliderLeads_ ? panGoal_ : sliderGoal_;
      bool l = lead.run();
      float f = !l || leadGoal == leadFrom ? 1 : constrain(float(lead.currentPosition() - leadFrom) / (leadGoal - leadFrom), 0.0f, 1.0f);
      follow.moveTo(followFrom + lroundf((followGoal - followFrom) * f));
      bool fo = follow.run();
      if (l || fo) return;
      if (!preDone_) {
        preDone_ = true;
        startMove();
        return;
      }
      phase_ = Phase::Idle;
      return;
    }
  }
}
