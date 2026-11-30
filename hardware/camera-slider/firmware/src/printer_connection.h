// O que main.cpp e o time-lapse precisam de uma impressora, qualquer que seja o protocolo:
// Klipper pelo websocket do Moonraker (printer_link.h) ou Bambu Lab pelo MQTT da rede local
// (bambu_link.h).
#pragma once

#include <Arduino.h>
#include <functional>

class PrinterConnection {
 public:
  // Mais uma posição de foto (cabeçote estacionado); [shots] conta as fotos.
  using ShotCallback = std::function<void(uint32_t shots)>;
  // Estados com os nomes do print_stats do Klipper: standby, printing, paused, complete,
  // cancelled, error. [initial]: valor lido ao (re)conectar, não uma mudança vista acontecer.
  using StateCallback = std::function<void(const String &state, bool initial)>;
  // Camada atual da impressora (1 = primeira) lida ao (re)conectar, depois do estado; serve para
  // recuperar as camadas perdidas com a conexão fora.
  using LayerCallback = std::function<void(int currentLayer)>;

  virtual ~PrinterConnection() = default;

  virtual void stop() = 0;
  virtual void loop() = 0;
  // Foto disparada: avisa a impressora que pausa sem o slider. Nada onde não existe.
  virtual void ack() {}

  // "moonraker" ou "bambu", para o /status.
  virtual const char *kind() const = 0;
  virtual const String &host() const = 0;
  virtual bool connected() const = 0;
  // Pronta para avisar as fotos (Klipper pronto, assinatura do MQTT aceita).
  virtual bool subscribed() const = 0;
  // A macro TIMELAPSE_FOTO do Klipper existe; sempre falso nas outras.
  virtual bool hasMacro() const { return false; }
  virtual uint32_t shots() const = 0;
  virtual const String &printState() const = 0;
};
