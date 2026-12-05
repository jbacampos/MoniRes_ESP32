#pragma once

#include <stdint.h>
#include <string.h>

// ============================================================================
//  Motivo do boot - tabela UNICA de descricao
//
//  Mesmo padrao do Monitora_DG: o CODIGO e o valor estavel; a tabela abaixo e a
//  unica fonte do texto humano, usada pelo aviso de boot do Telegram e pelo log
//  serial. Nada mais no projeto repete essas descricoes.
//
//   1  Power On                  "Energização"
//   2  Watchdog (RTC/outros)     "Watchdog de hardware"
//   3  Exception                 "Exceção de software"
//   4  Software Watchdog         "Watchdog de software"   (reservado; nao ocorre no ESP32)
//   5  Software/System reset     "Reinício (/reboot)"
//   6  Deep-Sleep Wake           "Retorno de deep sleep"
//   7  External System           "Reset externo"
//   8  Unknown                   "Desconhecido"
//   9  OTA                       "Atualização OTA (/ota)"
//  10  Brownout                  "Queda de tensão"        (D8)
//  11  Task watchdog (IDLE)      "Watchdog de tarefa"     (D20)
//  12  Interrupt watchdog        "Watchdog de interrupção" (D20)
//
//  Os tres watchdogs do ESP32 tem causas MUITO diferentes - IDLE0 sem rodar por
//  5 s, interrupcoes desligadas por 300 ms e o watchdog de RTC/outros - e por
//  isso ganharam textos distintos (D20). Antes os tres apareciam como
//  "Watchdog de hardware", o que apagava justamente a informacao que interessa
//  quando se investiga um reinicio isolado.
//
//  Sem Arduino e sem alocacao: testavel no host (tools/host_test).
// ============================================================================
enum BootReason : uint8_t {
  BOOT_REASON_NONE = 0,
  BOOT_REASON_POWER_ON = 1,
  BOOT_REASON_HARDWARE_WATCHDOG = 2,
  BOOT_REASON_EXCEPTION = 3,
  BOOT_REASON_SOFTWARE_WATCHDOG = 4,
  BOOT_REASON_SOFTWARE_RESTART = 5,
  BOOT_REASON_DEEP_SLEEP = 6,
  BOOT_REASON_EXTERNAL_SYSTEM = 7,
  BOOT_REASON_UNKNOWN = 8,
  BOOT_REASON_OTA = 9,
  BOOT_REASON_BROWNOUT = 10,
  BOOT_REASON_TASK_WATCHDOG = 11,
  BOOT_REASON_INT_WATCHDOG = 12,
};

// Causa crua do reset, com os MESMOS valores numericos de `esp_reset_reason_t`
// (ESP-IDF). Existe para que a classificacao seja PURA - testavel no host e
// utilizavel pela camada de texto - sem arrastar <esp_system.h> para dentro
// dela; src/telegram.cpp garante por static_assert que os valores continuam
// iguais aos do SDK.
//
// EXT_PIN e nao "EXTERNAL" porque Arduino.h define `#define EXTERNAL 0`.
enum class ResetCause : uint8_t {
  UNKNOWN = 0,     // ESP_RST_UNKNOWN
  POWER_ON = 1,    // ESP_RST_POWERON
  EXT_PIN = 2,     // ESP_RST_EXT (pino de reset)
  SOFTWARE = 3,    // ESP_RST_SW
  PANIC = 4,       // ESP_RST_PANIC
  INT_WDT = 5,     // ESP_RST_INT_WDT
  TASK_WDT = 6,    // ESP_RST_TASK_WDT
  WDT = 7,         // ESP_RST_WDT
  DEEP_SLEEP = 8,  // ESP_RST_DEEPSLEEP
  BROWNOUT = 9,    // ESP_RST_BROWNOUT
  SDIO = 10,       // ESP_RST_SDIO (nao usado nesta placa)
};

// Descricao em portugues. NONE nunca deveria chegar aqui (o classificador
// devolve UNKNOWN no pior caso), mas devolve "Desconhecido" para que o aviso de
// boot jamais imprima "Motivo:" vazio.
inline const char *bootReasonDescription(uint8_t code) {
  switch (code) {
    case BOOT_REASON_POWER_ON:
      return "Energização";
    case BOOT_REASON_HARDWARE_WATCHDOG:
      return "Watchdog de hardware";
    case BOOT_REASON_EXCEPTION:
      return "Exceção de software";
    case BOOT_REASON_SOFTWARE_WATCHDOG:
      return "Watchdog de software";
    case BOOT_REASON_SOFTWARE_RESTART:
      return "Reinício (/reboot)";
    case BOOT_REASON_DEEP_SLEEP:
      return "Retorno de deep sleep";
    case BOOT_REASON_EXTERNAL_SYSTEM:
      return "Reset externo";
    case BOOT_REASON_OTA:
      return "Atualização OTA (/ota)";
    case BOOT_REASON_BROWNOUT:
      return "Queda de tensão";
    case BOOT_REASON_TASK_WATCHDOG:
      return "Watchdog de tarefa";
    case BOOT_REASON_INT_WATCHDOG:
      return "Watchdog de interrupção";
    case BOOT_REASON_UNKNOWN:
    default:
      return "Desconhecido";
  }
}

// Classificacao PURA (testavel no host): o marcador de OTA tem PRIORIDADE sobre
// a causa do reset - os dois reiniciam por software e so a marca distingue uma
// atualizacao de um /reboot.
inline uint8_t classifyResetCause(ResetCause cause, bool otaMarker) {
  if (otaMarker) {
    return BOOT_REASON_OTA;
  }

  switch (cause) {
    case ResetCause::POWER_ON:
      return BOOT_REASON_POWER_ON;
    case ResetCause::EXT_PIN:
      return BOOT_REASON_EXTERNAL_SYSTEM;
    case ResetCause::SOFTWARE:
      return BOOT_REASON_SOFTWARE_RESTART;
    case ResetCause::PANIC:
      return BOOT_REASON_EXCEPTION;
    case ResetCause::INT_WDT:
      return BOOT_REASON_INT_WATCHDOG;
    case ResetCause::TASK_WDT:
      return BOOT_REASON_TASK_WATCHDOG;
    case ResetCause::WDT:
      return BOOT_REASON_HARDWARE_WATCHDOG;
    case ResetCause::DEEP_SLEEP:
      return BOOT_REASON_DEEP_SLEEP;
    case ResetCause::BROWNOUT:
      return BOOT_REASON_BROWNOUT;
    case ResetCause::SDIO:
    case ResetCause::UNKNOWN:
    default:
      // SDIO nao e' usado nesta placa; tratar como desconhecido e' mais honesto
      // do que rotular como "reset externo".
      return BOOT_REASON_UNKNOWN;
  }
}

// Reinicio PEDIDO pelo operador (ou consequencia direta de um pedido dele):
// /reboot e /ota. Nesses dois casos ele ja sabe o que aconteceu, e o diagnostico
// da execucao anterior (uptime, heap, RSSI) so atrapalha a leitura do aviso de
// boot - por isso nao entra na mensagem (D22). Vale para o aviso de boot E para
// a linha de reinicios do /status (D24).
inline bool bootReasonIsExpected(uint8_t code) {
  return code == BOOT_REASON_SOFTWARE_RESTART || code == BOOT_REASON_OTA;
}

// ============================================================================
//  Codigo CRU do registro de reset do RTC (por CPU)
//
//  `esp_reset_reason()` colapsa causas diferentes no mesmo valor: os tres
//  watchdogs caem em ESP_RST_WDT e um corte de energia pode sair como WDT. O
//  registro do RTC distingue o que interessa:
//
//    0  NO_MEAN                 8  TG1WDT_SYS_RESET
//    1  POWERON_RESET           9  RTCWDT_SYS_RESET
//    3  SW_RESET               10  INTRUSION_RESET
//    4  OWDT_RESET             11  TGWDT_CPU_RESET
//    5  DEEPSLEEP_RESET        12  SW_CPU_RESET
//    6  SDIO_RESET             13  RTCWDT_CPU_RESET
//    7  TG0WDT_SYS_RESET       14  EXT_CPU_RESET (CPU1 reiniciada pela CPU0)
//                              15  RTCWDT_BROWN_OUT_RESET  <- queda de tensao
//                              16  RTCWDT_RTC_RESET
//
//  Ler 15 no CPU0 e' a assinatura de "a alimentacao caiu"; 16 aponta o watchdog
//  do RTC. Nao muda durante a execucao: e' lido UMA vez, no boot.
// ============================================================================
struct RomResetCodes {
  uint8_t cpu0 = 0;
  uint8_t cpu1 = 0;
};
