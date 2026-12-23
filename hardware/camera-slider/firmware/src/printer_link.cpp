#include "printer_link.h"

#include <ArduinoJson.h>
#include <WebSocketsClient.h>

namespace {

constexpr const char *kMacroObject = "gcode_macro TIMELAPSE_FOTO";
constexpr const char *kStatsObject = "print_stats";
// Resposta de "RESPOND PREFIX=TIMELAPSE_FOTO MSG=<camada>" no G-code sem a macro.
constexpr const char *kRespondPrefix = "TIMELAPSE_FOTO ";
constexpr const char *kGcodeResponse = "\"notify_gcode_response\"";
constexpr uint32_t kReconnectMs = 5000;

WebSocketsClient socket;
PrinterLink *active = nullptr;

}  // namespace

void PrinterLink::stop() {
  if (started_) socket.disconnect();
  started_ = connected_ = subscribed_ = false;
}

void PrinterLink::begin(const String &host, uint16_t port, ShotCallback onShot, StateCallback onState, LayerCallback onLayer) {
  stop();
  host_ = host;
  onShot_ = std::move(onShot);
  onState_ = std::move(onState);
  onLayer_ = std::move(onLayer);
  printState_ = "";
  duration_ = 0;
  connected_ = subscribed_ = haveShots_ = hasMacro_ = false;
  started_ = host_.length() > 0;
  if (!started_) {
    Serial.println("[impressora] sem endereço; ligação desligada");
    return;
  }
  active = this;
  socket.begin(host_.c_str(), port, "/websocket");
  // A biblioteca manda "Origin: file://" por padrão e o Moonraker recusa (403); a origem da
  // própria impressora passa na checagem.
  socket.setExtraHeaders(("Origin: http://" + host_ + ":" + String(port)).c_str());
  socket.setReconnectInterval(kReconnectMs);
  // Detecta queda de Wi-Fi ou impressora desligada sem esperar o TCP.
  socket.enableHeartbeat(15000, 3000, 2);
  socket.onEvent([](WStype_t type, uint8_t *payload, size_t length) {
    if (!active) return;
    switch (type) {
      case WStype_CONNECTED:
        active->connected_ = true;
        Serial.printf("[impressora] conectado a %s\n", active->host_.c_str());
        active->subscribe();
        break;
      case WStype_DISCONNECTED:
        if (active->connected_) Serial.println("[impressora] desconectado");
        else Serial.println("[impressora] sem conexão; tentando de novo em 5 s");
        active->connected_ = active->subscribed_ = false;
        break;
      case WStype_TEXT:
        active->handleMessage(payload, length);
        break;
      case WStype_ERROR:
        Serial.printf("[impressora] erro no websocket: %.*s\n", (int)length, (const char *)payload);
        break;
      default:
        break;
    }
  });
  Serial.printf("[impressora] conectando a ws://%s:%u/websocket\n", host_.c_str(), port);
}

void PrinterLink::loop() {
  if (started_) socket.loop();
}

void PrinterLink::ack() {
  if (!connected_ || !subscribed_ || !macroHasAck_) return;
  JsonDocument doc;
  doc["jsonrpc"] = "2.0";
  doc["method"] = "printer.gcode.script";
  doc["params"]["script"] = String("SET_GCODE_VARIABLE MACRO=TIMELAPSE_FOTO VARIABLE=ack VALUE=") + shots_;
  // A resposta só chega quando o Klipper roda o comando (depois da macro); não é esperada.
  doc["id"] = nextId_++;
  String text;
  serializeJson(doc, text);
  socket.sendTXT(text);
}

void PrinterLink::subscribe() {
  subscribeId_ = nextId_++;
  JsonDocument doc;
  doc["jsonrpc"] = "2.0";
  doc["method"] = "printer.objects.subscribe";
  doc["params"]["objects"][kMacroObject].add("shots");
  doc["params"]["objects"][kMacroObject].add("ack");
  doc["params"]["objects"][kStatsObject].add("state");
  doc["params"]["objects"][kStatsObject].add("total_duration");
  doc["params"]["objects"][kStatsObject].add("info");
  doc["id"] = subscribeId_;
  String text;
  serializeJson(doc, text);
  socket.sendTXT(text);
}

void PrinterLink::handleMessage(const uint8_t *payload, size_t length) {
  // Respostas do G-code: params é uma lista de textos, que o filtro de baixo (feito para os
  // objetos do status) descartaria.
  if (memmem(payload, length, kGcodeResponse, strlen(kGcodeResponse))) {
    JsonDocument doc;
    if (deserializeJson(doc, payload, length)) return;
    const char *line = doc["params"][0] | "";
    if (!hasMacro_ && subscribed_ && strncmp(line, kRespondPrefix, strlen(kRespondPrefix)) == 0) {
      Serial.printf("[impressora] %s\n", line);
      updateShots(shots_ + 1, false);
    }
    return;
  }
  // O Moonraker manda muita coisa a todos os clientes (proc_stat a cada segundo); só interessa
  // a resposta da assinatura, as mudanças da macro e o aviso de Klipper pronto.
  JsonDocument filter;
  filter["id"] = true;
  filter["method"] = true;
  filter["error"]["message"] = true;
  filter["result"]["status"][kMacroObject]["shots"] = true;
  filter["result"]["status"][kMacroObject]["ack"] = true;
  filter["result"]["status"][kStatsObject]["state"] = true;
  filter["result"]["status"][kStatsObject]["total_duration"] = true;
  filter["result"]["status"][kStatsObject]["info"]["current_layer"] = true;
  filter["params"][0][kMacroObject]["shots"] = true;
  filter["params"][0][kStatsObject]["state"] = true;
  filter["params"][0][kStatsObject]["total_duration"] = true;
  JsonDocument doc;
  if (deserializeJson(doc, payload, length, DeserializationOption::Filter(filter))) return;

  const char *method = doc["method"] | "";
  if (strcmp(method, "notify_klippy_ready") == 0) {
    // Klipper reiniciou (por exemplo depois de incluir slider_cam.cfg): assina de novo.
    Serial.println("[impressora] Klipper pronto; assinando de novo");
    subscribe();
    return;
  }
  if (strcmp(method, "notify_klippy_shutdown") == 0 || strcmp(method, "notify_klippy_disconnected") == 0) {
    subscribed_ = false;
    return;
  }
  if (strcmp(method, "notify_status_update") == 0) {
    JsonVariant shots = doc["params"][0][kMacroObject]["shots"];
    if (!shots.isNull()) updateShots(shots.as<uint32_t>(), false);
    JsonVariant duration = doc["params"][0][kStatsObject]["total_duration"];
    if (!duration.isNull()) updateDuration(duration.as<float>(), false);
    const char *state = doc["params"][0][kStatsObject]["state"];
    if (state) updateState(state, false);
    return;
  }
  if (doc["id"] == subscribeId_) {
    if (!doc["error"].isNull()) {
      subscribed_ = false;
      Serial.printf("[impressora] assinatura recusada: %s\n", doc["error"]["message"] | "?");
      return;
    }
    JsonVariant duration = doc["result"]["status"][kStatsObject]["total_duration"];
    if (!duration.isNull()) updateDuration(duration.as<float>(), true);
    const char *state = doc["result"]["status"][kStatsObject]["state"];
    if (state) updateState(state, true);
    // Depois do estado: o time-lapse já sabe se há impressão em andamento.
    JsonVariant layer = doc["result"]["status"][kStatsObject]["info"]["current_layer"];
    if (layer.is<int>() && onLayer_) onLayer_(layer.as<int>());
    JsonVariant shots = doc["result"]["status"][kMacroObject]["shots"];
    subscribed_ = true;
    hasMacro_ = !shots.isNull();
    // Macro antiga (sem "ack"): sem confirmação, senão cada foto vira erro no console.
    macroHasAck_ = !doc["result"]["status"][kMacroObject]["ack"].isNull();
    if (hasMacro_) {
      updateShots(shots.as<uint32_t>(), true);
      Serial.printf("[impressora] macro TIMELAPSE_FOTO encontrada (shots=%u)\n", shots_);
    } else {
      // Sem a macro o Moonraker não devolve o objeto (ela aparece depois do include + restart):
      // as fotos vêm do RESPOND do G-code.
      haveShots_ = true;
      Serial.println("[impressora] sem a macro TIMELAPSE_FOTO; fotos pelo RESPOND do G-code");
    }
  }
}

void PrinterLink::updateShots(uint32_t value, bool initial) {
  // Só um aumento dispara: o valor inicial e uma volta a zero (início de impressão, restart)
  // apenas sincronizam.
  bool fire = !initial && haveShots_ && value > shots_;
  shots_ = value;
  haveShots_ = true;
  if (fire && onShot_) onShot_(value);
}

void PrinterLink::updateDuration(float seconds, bool initial) {
  // Na reconexão, duração menor que a última vista = outra impressão (ou a mesma recomeçada).
  restartedWhileAway_ = initial && seconds + 1 < duration_;
  duration_ = seconds;
}

void PrinterLink::updateState(const char *state, bool initial) {
  if (restartedWhileAway_) {
    restartedWhileAway_ = false;
    if (strcmp(state, "printing") == 0 && printState_ == "printing") {
      // Passa pelo fim da impressão anterior para quem acompanha ver o começo da nova.
      Serial.println("[impressora] outra impressão começou enquanto a conexão estava fora");
      printState_ = "complete";
      if (onState_) onState_(printState_, false);
      initial = false;
    }
  }
  if (printState_ == state) return;
  printState_ = state;
  Serial.printf("[impressora] estado: %s\n", state);
  if (onState_) onState_(printState_, initial);
}
