#pragma once

#include <stdint.h>

// ============================================================================
//  Registro de reinicios em NVS (diagnostico sem serial monitor)
//
//  O que fica gravado (namespace proprio, poucos bytes):
//    cnt  - quantos boots o aparelho ja deu (contador persistente);
//    ck   - CHECKPOINT da execucao em andamento: uptime, heap livre, heap
//           minimo e RSSI no ultimo instante conhecido.
//
//  No boot o firmware le o checkpoint da execucao ANTERIOR (quanto ela rodou e
//  como estava a saude por ultimo) e o substitui por um checkpoint zerado da
//  execucao que comeca. Assim:
//    - o aviso de boot mostra "Rodou 4h 12m | heap 84k (min 21k) | RSSI -67";
//    - o /status mostra o contador de reinicios e a causa do ultimo.
//  Um evento isolado (sem PC por perto) passa a ser diagnosticavel pelo proprio
//  Telegram, que e' como este firmware ja avisa o operador.
//
//  POR QUE NVS E NAO LittleFS: cada checkpoint e' um commit de ~20 B, enquanto
//  o LittleFS apagaria um bloco de 4 KiB por gravacao - desgaste ~200x maior.
//  A gravacao periodica (BOOT_RECORD_CHECKPOINT_MS) fica alinhada ao snapshot
//  do historico e custa 288 commits por dia.
// ============================================================================
struct LastRun {
  bool valid = false;        // havia checkpoint de uma execucao anterior
  uint32_t uptimeS = 0;      // quanto ela rodou ate o ultimo checkpoint
  uint32_t freeHeap = 0;     // heap livre no ultimo checkpoint
  uint32_t minFreeHeap = 0;  // menor heap livre observado ate ali
  int16_t rssi = 0;          // sinal no ultimo checkpoint (0 = sem Wi-Fi)
};

namespace boot_record {

// Le o checkpoint da execucao anterior, incrementa o contador de boots e grava
// o checkpoint zerado desta execucao. Chamar UMA vez no setup, antes dos
// servicos (Telegram/ThingsBoard) usarem a NVS.
// Devolve false quando a NVS nao esta disponivel: o firmware segue normalmente,
// apenas sem diagnostico persistido.
bool begin(uint32_t freeHeap, uint32_t minFreeHeap, LastRun &previous,
           uint32_t &bootCount);

// Regrava o checkpoint com o estado ATUAL (chamado a cada
// BOOT_RECORD_CHECKPOINT_MS).
void checkpoint(uint32_t uptimeS, uint32_t freeHeap, uint32_t minFreeHeap,
                int16_t rssi);

}  // namespace boot_record
