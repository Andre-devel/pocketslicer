#include "bambu_link.h"

#include <ArduinoJson.h>
#include <PubSubClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>

namespace {

constexpr uint16_t kPort = 8883;
constexpr const char *kUser = "bblp";
constexpr uint32_t kReconnectMs = 5000;
// O relatório completo (pushall) da A1 parada tem uns 4 KB; com AMS e impressão em andamento
// passa disso. Mensagem maior que o buffer é descartada inteira pelo PubSubClient.
constexpr uint16_t kBufferBytes = 20 * 1024;

WiFiClientSecure tls;
PubSubClient mqtt(tls);
BambuLink *active = nullptr;

// gcode_state da Bambu com os nomes do print_stats do Klipper, que o time-lapse usa. PREPARE
// (aquecendo, nivelando) já conta como impressão: o homing do slider corre junto.
const char *klipperState(const char *gcodeState) {
  if (!strcmp(gcodeState, "RUNNING") || !strcmp(gcodeState, "PREPARE")) return "printing";
  if (!strcmp(gcodeState, "PAUSE")) return "paused";
  if (!strcmp(gcodeState, "FINISH")) return "complete";
  if (!strcmp(gcodeState, "FAILED")) return "cancelled";
  return "standby";  // IDLE, SLICING, INIT...
}

}  // namespace

void BambuLink::stop() {
  if (started_) mqtt.disconnect();
  started_ = subscribed_ = awaitingInitial_ = false;
}

void BambuLink::begin(const String &host, const String &serial, const String &accessCode, ShotCallback onShot,
                      StateCallback onState, LayerCallback onLayer) {
  stop();
  host_ = host;
  serial_ = serial;
  accessCode_ = accessCode;
  onShot_ = std::move(onShot);
  onState_ = std::move(onState);
  onLayer_ = std::move(onLayer);
  printState_ = "";
  layer_ = -1;
  started_ = host_.length() > 0 && serial_.length() > 0;
  if (!started_) {
    Serial.println("[bambu] sem endereço ou serial; ligação desligada");
    return;
  }
  active = this;
  // O certificado da impressora é assinado pela própria Bambu; o código de acesso é a proteção.
  tls.setInsecure();
  // Impressora desligada: o laço fica preso no máximo isso a cada tentativa (os motores andam
  // numa tarefa própria, ver motion.h).
  tls.setHandshakeTimeout(5);
  if (!mqtt.setBufferSize(kBufferBytes)) Serial.println("[bambu] sem memória para o buffer do MQTT");
  // setServer guarda o ponteiro: host_ não muda até o próximo begin().
  mqtt.setServer(host_.c_str(), kPort);
  mqtt.setKeepAlive(30);
  mqtt.setCallback([](char *, uint8_t *payload, unsigned int length) {
    if (active) active->handleMessage(payload, length);
  });
  lastAttemptMs_ = millis() - kReconnectMs;
  Serial.printf("[bambu] impressora %s (%s)\n", host_.c_str(), serial_.c_str());
}

bool BambuLink::connected() const { return started_ && mqtt.connected(); }

void BambuLink::connect() {
  lastAttemptMs_ = millis();
  String clientId = "slider-cam-" + WiFi.macAddress();
  clientId.replace(":", "");
  Serial.printf("[bambu] conectando a mqtts://%s:%u\n", host_.c_str(), kPort);
  if (!mqtt.connect(clientId.c_str(), kUser, accessCode_.c_str())) {
    // 4 ou 5: código de acesso errado (ou modo Somente LAN desligado).
    Serial.printf("[bambu] sem conexão (estado %d); tentando de novo em 5 s\n", mqtt.state());
    return;
  }
  String report = "device/" + serial_ + "/report";
  mqtt.subscribe(report.c_str());
  awaitingInitial_ = true;
  // Estado completo uma vez; depois a A1 manda só o que muda.
  String request = "device/" + serial_ + "/request";
  mqtt.publish(request.c_str(), "{\"pushing\":{\"sequence_id\":\"0\",\"command\":\"pushall\"}}");
  Serial.printf("[bambu] conectado; memória livre %u bytes\n", ESP.getFreeHeap());
}

void BambuLink::loop() {
  if (!started_) return;
  if (mqtt.connected()) {
    mqtt.loop();
    return;
  }
  if (subscribed_ || awaitingInitial_) {
    Serial.println("[bambu] desconectado");
    subscribed_ = awaitingInitial_ = false;
  }
  if (millis() - lastAttemptMs_ >= kReconnectMs && WiFi.isConnected()) connect();
}

void BambuLink::handleMessage(const uint8_t *payload, size_t length) {
  JsonDocument filter;
  filter["print"]["gcode_state"] = true;
  filter["print"]["layer_num"] = true;
  JsonDocument doc;
  if (deserializeJson(doc, payload, length, DeserializationOption::Filter(filter))) return;
  JsonVariant print = doc["print"];
  const char *gcodeState = print["gcode_state"];
  JsonVariant layer = print["layer_num"];

  if (awaitingInitial_) {
    // Só os relatórios parciais chegam antes da resposta ao pushall: espera um com o estado.
    if (!gcodeState || !layer.is<int>()) return;
    awaitingInitial_ = false;
    subscribed_ = true;
    const char *state = klipperState(gcodeState);
    int current = layer.as<int>();
    if (!strcmp(state, "printing") && printState_ == "printing" && layer_ >= 0 && current < layer_) {
      // Passa pelo fim da impressão anterior para quem acompanha ver o começo da nova.
      Serial.println("[bambu] outra impressão começou enquanto a conexão estava fora");
      printState_ = "complete";
      if (onState_) onState_(printState_, false);
      updateState(gcodeState, false);
    } else {
      updateState(gcodeState, true);
    }
    layer_ = current;
    Serial.printf("[bambu] pronta: %s, camada %d\n", gcodeState, current);
    if (current > 0 && onLayer_) onLayer_(current);
    return;
  }
  if (!subscribed_) return;
  // Estado antes da camada: numa impressão nova, o time-lapse começa antes da primeira foto.
  if (gcodeState) updateState(gcodeState, false);
  if (layer.is<int>()) updateLayer(layer.as<int>(), false);
}

void BambuLink::updateLayer(int layer, bool initial) {
  // Só um aumento dispara: a volta a zero numa impressão nova apenas sincroniza.
  bool fire = !initial && layer_ >= 0 && layer > layer_;
  layer_ = layer;
  if (!fire) return;
  shots_++;
  Serial.printf("[bambu] camada %d: foto\n", layer);
  if (onShot_) onShot_(shots_);
}

void BambuLink::updateState(const char *gcodeState, bool initial) {
  const char *state = klipperState(gcodeState);
  if (printState_ == state) return;
  printState_ = state;
  Serial.printf("[bambu] estado: %s (%s)\n", state, gcodeState);
  if (onState_) onState_(printState_, initial);
}
