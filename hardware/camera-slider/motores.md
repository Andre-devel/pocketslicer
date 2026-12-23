# Motores do slider — notas para discussão

Status (2026-11-09): código dos motores no firmware (`firmware/src/motion.*` e `timelapse.*`), compilado mas ainda não testado no slider montado. Já funcionavam antes: comunicação com o ESP32, disparo da foto no time-lapse e os motores e a chave em sketches de bancada.

## Firmware (2026-11-09, falta testar)

- `motion.*`: AccelStepper sem bloquear; homing (busca a 700 meios-passos/s, ~1 min no curso inteiro, recua 2 mm, volta a 120/s); limite 0 a 440 mm no carrinho (pan sem limite); pré-movimento de 2 mm / 3° para chegar sempre no sentido da sequência; bobinas desligadas com o motor parado; chave apertada andando para o zero corrige X para 0.
- `timelapse.*`: plano do app (`POST /plano`, salvo na placa). Quando `print_stats.state` muda para `printing` (e não volta de `paused`), vai à camada 0 (carrinho e pan), com homing antes só se ainda não foi feito. O app pede o homing (`GET /home`) antes de enviar o G-code, e ele corre junto com o upload e a calibração da impressora. O app manda o plano logo depois de a impressão ser aceita; se ele chega antes da primeira foto, a ida à camada 0 é refeita com ele. A cada TIMELAPSE_FOTO: foto, espera `pauseMs`, vai à próxima camada. Se o motor ainda estiver andando, a foto sai quando ele parar. Placa religada no meio da impressão: só tira fotos (camada desconhecida). Se a conexão cai e outra impressão começa antes de voltar, a duração (`print_stats.total_duration`) menor na reconexão faz o ESP32 tratar como impressão nova.
- Página: posição, homing, mover, parar, zero do pan. Serial: `h` = homing.
- `GET /mover` sem homing feito: faz o homing e depois vai à posição (os botões "Ir ao início"/"Ir ao fim" da aba Slider do app usam isso para conferir o enquadramento). Recusado (409) durante a impressão.
- Plano (JSON): `layers`, `start`, `end` (mm do trilho), `panMode` (`FOLLOW`/`FIXED`/`SWEEP`), `fixedAngle`, `sweepStart`, `sweepEnd`, `targetX` (mm a partir do zero do trilho), `targetDistance` (mm da linha do trilho até o objeto), `pauseMs`, `passes`, `dwellLayers`.
- Primeiro teste no slider montado: conferir o sentido de cada motor (`kSliderReversed`/`kPanReversed` em `motion.cpp`), o homing devagar com a mão perto da chave e a velocidade (`kSliderMaxSpeed` 700 meios-passos/s ≈ 6,9 mm/s). Os passos saem de uma tarefa própria do FreeRTOS (2026-11-09): com a impressora desligada, a reconexão do websocket travava o laço ~5 s a cada tentativa e o motor parava. Sentido do carrinho já invertido (`kSliderReversed = true`); homing a 700 meios-passos/s (o 200 era tentativa contra os travamentos).

## Hardware (desde 2026-12-22)

Os trechos de status acima falam dos motores antigos (28BYJ-48 com ULN2003); o que vale é isto.

- 2x NEMA17 17HS4401 (1,8°, 1,5 A), cada um com um MKS TMC2209 V2.0 em modo STEP/DIR, sem UART.
- 12 V 2 A só no VM dos drivers, com 100 µF em cada um; ESP32 e VDD dos drivers pela USB 5 V / 3V3. GND comum.
- MS1 e MS2 em GND (1/8 de micropasso). Motor: 1B vermelho, 1A azul, 2A verde, 2B preto. Não conectar motor com os 12 V ligados.

| Função | GPIO |
|---|---|
| Slider STEP / DIR | 16 / 17 |
| Pan STEP / DIR | 18 / 19 |
| EN dos dois drivers (LOW liga) | 4 |
| KW12, NA (COM no GND) | 27 |

- Carrinho: GT2 20 dentes, 40 passos/mm. Pan: direto no eixo, 4,444 passos/grau.
- Os drivers ficam ligados depois de um movimento e desligam após 30 min parados (o próximo uso refaz o homing).
- O carrinho espera pelo menos 5 s depois de cada foto, para a câmera terminar de capturar.
- Teste de bancada: `teste-motores/` (serial: `e`, `s`/`S`, `p`/`P`, `h`, `k`).

## Limites e coordenadas

- Slider: X de 0 a 440 mm; X = 0 na chave. Limite por software em 0 e 440.
- Pan: 0° = celular perpendicular ao trilho, olhando a impressora. Sem limite por software.
- Pan sem chave: zero = posição ao ligar, mais comando "definir zero aqui".

## Velocidade

- Máximo prático ~15 rpm: ~10 mm/s no slider, ~90°/s no pan. Filmagem bem abaixo disso, sempre com aceleração e desaceleração.

## Homing do slider

- Devagar rumo a X = 0 até a chave fechar, recuar 2 mm, voltar mais devagar até fechar de novo, definir X = 0.
- Homing antes de cada impressão (sem realimentação, pode perder passo).

## Cuidados

- `disableOutputs` com o motor parado: o 28BYJ esquenta e a redução segura a posição.
- Folga da redução ~1 a 2°. No time-lapse andar sempre no mesmo sentido; no pan, inverter no meio do movimento mostra a folga no vídeo.
- Motores parados durante a foto: mover, esperar ~400 ms, só então disparar.

## Modos que o app vai configurar

- Por camada: carrinho anda de X_inicio a X_fim distribuído pelo total de camadas.
- Ida e volta (2026-11-09): `passes` idas e voltas ao longo da impressão, cada trecho com aceleração e desaceleração em cosseno, e `dwellLayers` camadas paradas em cada virada (no máximo metade da impressão). A mesma conta no app (`sliderFraction`) e no firmware (`slider_math.h`, teste no PC em `firmware/test/slider_math_test.cpp`). A folga da redução aparece só na primeira chegada e em cada virada.
- Pan "seguir": ângulo = atan2(X_peça - X_carrinho, Z_peça). A peça seguida é escolhida no app quando houver mais de uma; a posição vem do fatiamento. "Montagem" informa onde o trilho fica: distância do trilho ao centro da mesa (~510 mm) e deslocamento lateral (0 = trilho centrado).
- Pan "fixo" (ângulo constante) e "varredura" (ângulo inicial a final ao longo da impressão).

## Decisões (2026-11-06)

1. Total de camadas: o app já sabe (aparece na interface) e manda junto com a configuração.
2. Homing: o ESP32 faz sozinho quando `print_stats.state` virar `printing` (já escuta o websocket; sem macro nova nem mudança no G-code inicial). Confirmado.
3. Ordem por camada: foto, pausa curta para não borrar, e então move para a posição da próxima camada. O carrinho já chega parado na foto seguinte.
5. Pré-movimento no sentido certo depois do homing/zero, para tirar a folga antes da primeira foto.
6. Configuração: o app manda para o ESP32 junto com o envio da impressão para a K2 (perfil de time-lapse).

## Tela no app

- Painel "Slider" no Visualizar; o seletor de camadas move carrinho e pan na cena.
- 3D nativo (renderizador OpenGL do app): G-code real até a camada, slider e celular simplificados, e um quadro com a visão do celular (≈ quadro do time-lapse).
- Design primeiro no Claude Design, depois porta para Compose.
- Referência visual: animação three.js "Slider Dimension Lab" (zip em ~/Downloads).
- Canvas do Claude Design: https://claude.ai/artifact/8JNjAVuWNEcW5ngxwEX6XW (1a tablet 1280×800, 1b celular 390×844; interativos).
- Aba "Slider" só com o perfil de time-lapse (confirmado).
- Suposições do canvas: aba "Slider" ao lado de "Resumo" no painel do Visualizar; pausa após a foto configurável (padrão 300 ms); trilho centrado na frente da mesa; lente ~220 mm acima do perfil; status do ESP32 (conectado / não encontrado) no topo do painel.
