// Ligação com uma Bambu Lab (A1...) pelo MQTT da rede local: TLS na porta 8883, usuário "bblp",
// código de acesso como senha, estado em device/<serial>/report. Precisa do modo "Somente LAN"
// na impressora (no firmware de 2025+, também do "Modo de desenvolvedor").
//
// A Bambu não tem como avisar um cliente no meio do G-code (não há RESPOND). O perfil "(time-lapse
// slider)" da A1 (native/src/engine.cpp) estaciona o cabeçote, dispara o kit de time-lapse
// CyberBrick (M1004, que tira a foto no celular) e só então marca a camada com "M73 L<camada>";
// cada aumento do print.layer_num conta como uma foto. O relatório chega segundos depois, já com
// o cabeçote de volta à peça: aqui a foto não sai do ESP32 (main.cpp), só a ida do carrinho à
// próxima camada.
#pragma once

#include "printer_connection.h"

class BambuLink : public PrinterConnection {
 public:
  // host vazio = desligado. Pode ser chamado de novo para trocar de impressora.
  void begin(const String &host, const String &serial, const String &accessCode, ShotCallback onShot,
             StateCallback onState, LayerCallback onLayer);
  void stop() override;
  void loop() override;

  const char *kind() const override { return "bambu"; }
  const String &host() const override { return host_; }
  const String &serial() const { return serial_; }
  bool connected() const override;
  bool subscribed() const override { return subscribed_; }
  uint32_t shots() const override { return shots_; }
  const String &printState() const override { return printState_; }

 private:
  void connect();
  void handleMessage(const uint8_t *payload, size_t length);
  void updateLayer(int layer, bool initial);
  void updateState(const char *gcodeState, bool initial);

  String host_, serial_, accessCode_;
  ShotCallback onShot_;
  StateCallback onState_;
  LayerCallback onLayer_;
  String printState_;
  bool started_ = false;
  bool subscribed_ = false;
  // Primeiro relatório depois de (re)conectar ainda não chegou: o que vier nele só sincroniza.
  bool awaitingInitial_ = false;
  // Camada vista na conexão anterior: na reconexão, uma menor com a impressora imprimindo é outra
  // impressão (ou a mesma recomeçada).
  int layer_ = -1;
  uint32_t shots_ = 0;
  uint32_t lastAttemptMs_ = 0;
};
