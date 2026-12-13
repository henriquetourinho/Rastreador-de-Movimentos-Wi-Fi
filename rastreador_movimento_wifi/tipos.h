/*********************************************************************************
 * Rastreador de Movimento Wi-Fi - Tipos compartilhados
 * (em header separado para os protótipos gerados pela IDE Arduino enxergarem)
 *********************************************************************************/
#pragma once
#include <Arduino.h>

// Configuração em tempo de execução (salva na NVS, editável no painel/Telegram)
struct Config {
  String   tgToken;
  String   tgChat;
  String   local;
  bool     notify;      // envia alertas de movimento no Telegram
  uint32_t cooldown;    // segundos mínimos entre dois alertas
  float    sens;        // K do limiar (menor = mais sensível)
};

struct CsiFrame { int8_t buf[128]; int8_t rssi; };   // um pacote CSI (LLTF)
struct OutMsg   { char text[512]; };                 // mensagem na fila do Telegram
