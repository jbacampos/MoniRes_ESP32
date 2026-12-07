#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "alerts.h"
#include "boot_reason.h"
#include "boot_record.h"
#include "rate.h"

// ---------------------------------------------------------------------------
//  Literais na FLASH (nao na DRAM)
//
//  No ESP8266 o .rodata vive na DRAM (ver o linker script do core): cada byte de
//  texto custa 1 byte de HEAP. As mensagens do Telegram sao a maior parte do
//  texto do firmware, entao elas vao para a flash com PSTR(), que o core coloca
//  em ".irom0.pstr.*" - uma regiao mapeada em memoria, lida como um ponteiro
//  normal. No host (espelhos em Python, sem Arduino) a macro nao existe e os
//  literais continuam comuns, preservando a "camada pura".
//
//  O QUE muda e apenas ONDE o texto mora: a formatacao continua sendo feita pelo
//  snprintf/Serial.printf de sempre (newlib), inclusive %f e %lu.
// ---------------------------------------------------------------------------
#if defined(ARDUINO)
#include <pgmspace.h>
#define TG_TEXT(s) PSTR(s)
#else
#define TG_TEXT(s) (s)
#endif

// ============================================================================
//  Telegram - camada de TEXTO pura (sem Arduino, sem rede, sem alocacao)
//
//  Concentra a classificacao de comandos e a construcao das mensagens, que sao
//  a unica parte testavel sem hardware. O modulo src/telegram.cpp cuida de TLS,
//  HTTP, JSON e das consultas ao historico; nada aqui conhece a rede.
//
//  Comandos: /help (/h), /status (/s), /warnings (/w), /reboot e /ota.
//  Comandos enderecados a um bot
//  ("/status@QualquerBot") nao existem neste projeto: qualquer texto com '@' e
//  recusado.
//
//  /reboot e /ota sao os unicos comandos SEM abreviacao e SEM argumentos:
//  reiniciar e instalar firmware sao irreversiveis, entao "/r", "/reboot agora",
//  "/reboot@Bot", "/ota agora" e "/ota@Bot" sao recusados pelo parser
//  (TgCommand::None) e nem chegam a answerCommand(). Comando que nao aparece
//  no /help nao existe para o operador: os dois constam la'. Com eles a lista
//  completa passou a ser a MAIOR mensagem do firmware
//  (~458 de 480 bytes de TG_MESSAGE_MAX, medido no teste de host), portanto
//  acrescentar linhas exige revisar esse limite e o kFormCapacity que o
//  acompanha.
//
//  As mensagens usam acentuacao em UTF-8 (o urlEncodeInto() de src/telegram.cpp
//  codifica byte a byte) e separador de milhar com ponto nos litros.
// ============================================================================
enum class TgCommand : uint8_t {
  None = 0,
  Help = 1,
  Status = 2,
  Warnings = 3,
  Reboot = 4,
  Ota = 5,
  OtaForce = 6,
  Reset = 7,
};

// Tamanho maximo de uma mensagem enviada (texto puro, antes do URL-encoding).
// 768 B cobre a MAIOR mensagem do firmware - o /help com a lista completa de
// comandos (~700 B, medido no teste de host, ja com os recuos em NBSP) - e o
// /status no pior caso (~495 B, ja com a linha de reinicios do D21/D24). Como o
// urlEncode() expande cada byte nao seguro em 3 (espaco -> %20), o formulario em
// src/telegram.cpp (kFormCapacity) e' dimensionado para 3 x este valor + o
// prefixo do chat_id.
constexpr size_t TG_MESSAGE_MAX = 768;

// ---------------------------------------------------------------------------
//  Comandos
// ---------------------------------------------------------------------------
inline bool tgIsSpace(char c) {
  return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

// Normaliza o texto recebido em `out` (obrigatorio):
//   - remove espacos/tabs/quebras nas duas pontas;
//   - converte para minusculas;
//   - RECUSA qualquer texto que contenha '@'. O MoniRes nao se endereca por
//     username: "/status@MoniResBot", "/help@OutroBot" e qualquer variacao sao
//     simplesmente ignorados, independentemente do nome informado.
// Depois compara com o PRIMEIRO token: "/help"/"/h"/"/status"/"/s" (sem nada
// depois) e "/w"/"/warnings" (com ou sem argumentos).
inline bool tgMatchCommand(const char *normalized, const char *name) {
  const size_t len = strlen(name);
  return strncmp(normalized, name, len) == 0 &&
         (normalized[len] == '\0' || tgIsSpace(normalized[len]));
}

// Argumentos de um comando que os aceita: aponta para dentro de `normalized`,
// ja sem os separadores entre o comando e o primeiro argumento.
inline const char *tgArgsOf(const char *normalized) {
  while (*normalized != '\0' && !tgIsSpace(*normalized)) {
    ++normalized;
  }
  while (*normalized != '\0' && tgIsSpace(*normalized)) {
    ++normalized;
  }
  return normalized;
}

inline TgCommand parseTgCommand(const char *text, char *out, size_t outSize) {
  if (out == nullptr || outSize == 0) {
    return TgCommand::None;
  }
  out[0] = '\0';
  if (text == nullptr) {
    return TgCommand::None;
  }

  const char *begin = text;
  while (*begin != '\0' && tgIsSpace(*begin)) {
    ++begin;
  }

  const char *end = begin + strlen(begin);
  while (end > begin && tgIsSpace(end[-1])) {
    --end;
  }

  // Enderecamento a bot: nao existe getMe, username nem configuracao de nome.
  for (const char *p = begin; p < end; ++p) {
    if (*p == '@') {
      return TgCommand::None;
    }
  }

  size_t len = 0;
  for (const char *p = begin; p < end; ++p) {
    if (len + 1 >= outSize) {
      return TgCommand::None;  // comando absurdo: nao trunca, ignora
    }
    char c = *p;
    if (c >= 'A' && c <= 'Z') {
      c = static_cast<char>(c - 'A' + 'a');
    }
    out[len++] = c;
  }
  out[len] = '\0';

  // O token e comparado por prefixo delimitado; o que vem depois fica em `out`
  // para o parser de argumentos (apenas /w usa).
  if (tgMatchCommand(out, "/help") || tgMatchCommand(out, "/h")) {
    return tgArgsOf(out)[0] == '\0' ? TgCommand::Help : TgCommand::None;
  }
  if (tgMatchCommand(out, "/status") || tgMatchCommand(out, "/s")) {
    return tgArgsOf(out)[0] == '\0' ? TgCommand::Status : TgCommand::None;
  }
  if (tgMatchCommand(out, "/w") || tgMatchCommand(out, "/warnings")) {
    return TgCommand::Warnings;
  }
  // /reboot: sem abreviacao e sem argumentos (ver a nota no topo do arquivo).
  if (tgMatchCommand(out, "/reboot")) {
    return tgArgsOf(out)[0] == '\0' ? TgCommand::Reboot : TgCommand::None;
  }
  // /ota: sem abreviacao. Aceita SO o argumento "force", que instala a release
  // publicada mesmo igual ou anterior a instalada; qualquer outro argumento
  // torna o comando invalido (nada de instalar por engano).
  if (tgMatchCommand(out, "/ota")) {
    const char *args = tgArgsOf(out);
    if (args[0] == '\0') {
      return TgCommand::Ota;
    }
    if (strcmp(args, "force") == 0) {
      return TgCommand::OtaForce;
    }
    return TgCommand::None;
  }
  // /reset: sem abreviacao. Os argumentos (vazio, "all", "ok") sao
  // interpretados por parseResetArgs(); um argumento desconhecido ainda vira
  // Reset, para o operador receber o USO em vez de silencio.
  if (tgMatchCommand(out, "/reset")) {
    return TgCommand::Reset;
  }
  return TgCommand::None;
}

// ---------------------------------------------------------------------------
//  Argumentos do /reset (dois passos)
// ---------------------------------------------------------------------------
enum class ResetParse : uint8_t {
  HIST = 0,    // "/reset"      -> arma o reset do historico
  ALL = 1,     // "/reset all"  -> arma o reset de fabrica (historico + alertas)
  CONFIRM = 2, // "/reset ok"   -> confirma o que estiver armado
  INVALID = 3, // qualquer outro argumento: nada e' armado nem apagado
};

// O texto ja chega normalizado (minusculas) de parseTgCommand, portanto "OK" e
// "OK ALL" caem aqui como "ok"/"all". Funcao pura: coberta pelos testes de host.
inline ResetParse parseResetArgs(const char *args) {
  if (args == nullptr || args[0] == '\0') {
    return ResetParse::HIST;
  }
  if (strcmp(args, "ok") == 0) {
    return ResetParse::CONFIRM;
  }
  if (strcmp(args, "all") == 0) {
    return ResetParse::ALL;
  }
  return ResetParse::INVALID;
}

// ---------------------------------------------------------------------------
//  Argumentos do /w
// ---------------------------------------------------------------------------
enum class WarningsParse : uint8_t {
  SHOW = 0,     // "/w" sozinho: mostrar os limites
  SET = 1,      // "/w lr lc hist": aplicar
  INVALID = 2,  // quantidade/formato invalidos
};

// Le tres inteiros separados por espacos. Devolve false em qualquer caractere
// fora de digito, argumento a mais ou valor fora de 1..100. A coerencia entre os
// tres (ordem e histerese) fica em alerts::validate(), para a mensagem de erro
// poder dizer exatamente o que esta errado.
inline bool parseWarningsTriple(const char *args, uint8_t &riskPct,
                                uint8_t &criticalPct, uint8_t &histPct) {
  if (args == nullptr || args[0] == '\0') {
    return false;
  }

  unsigned values[3] = {0, 0, 0};
  int index = 0;

  while (*args != '\0') {
    while (tgIsSpace(*args)) {
      ++args;
    }
    if (*args == '\0') {
      break;
    }
    if (index >= 3 || *args < '0' || *args > '9') {
      return false;
    }

    unsigned value = 0;
    while (*args >= '0' && *args <= '9') {
      value = value * 10u + static_cast<unsigned>(*args - '0');
      if (value > 100u) {
        return false;  // ja passou do maximo aceito
      }
      ++args;
    }
    if (*args != '\0' && !tgIsSpace(*args)) {
      return false;  // "20x", "20.5", ...
    }
    values[index++] = value;
  }

  if (index != 3) {
    return false;
  }
  if (values[0] == 0 || values[1] == 0 || values[2] == 0) {
    return false;  // 0 nao e percentual valido
  }

  riskPct = static_cast<uint8_t>(values[0]);
  criticalPct = static_cast<uint8_t>(values[1]);
  histPct = static_cast<uint8_t>(values[2]);
  return true;
}

inline WarningsParse parseWarnings(const char *args, alerts::Config &cfg) {
  if (args == nullptr || args[0] == '\0') {
    return WarningsParse::SHOW;
  }

  uint8_t riskPct = 0;
  uint8_t criticalPct = 0;
  uint8_t histPct = 0;
  if (!parseWarningsTriple(args, riskPct, criticalPct, histPct)) {
    return WarningsParse::INVALID;
  }

  cfg.riskPct = riskPct;
  cfg.criticalPct = criticalPct;
  cfg.histPct = histPct;
  return WarningsParse::SET;
}

// ---------------------------------------------------------------------------
//  Formatacao de valores
// ---------------------------------------------------------------------------

// Uptime em segundos acumulados -> "3d 4h 5m", "4h 5m" ou "5m" (unidades
// omitidas por magnitude, sem zeros a esquerda). O valor vem de UptimeCounter
// (include/uptime.h), que nao reinicia no rollover de millis(); nao tem relacao
// com hora civil.
inline void formatUptime(uint32_t uptimeS, char *out, size_t outSize) {
  const uint32_t days = uptimeS / 86400UL;
  const uint32_t hours = (uptimeS / 3600UL) % 24UL;
  const uint32_t minutes = (uptimeS / 60UL) % 60UL;

  if (days > 0) {
    snprintf(out, outSize, "%lud %luh %lum", static_cast<unsigned long>(days),
             static_cast<unsigned long>(hours),
             static_cast<unsigned long>(minutes));
  } else if (hours > 0) {
    snprintf(out, outSize, "%luh %lum", static_cast<unsigned long>(hours),
             static_cast<unsigned long>(minutes));
  } else {
    snprintf(out, outSize, "%lum", static_cast<unsigned long>(minutes));
  }
}

// Inteiro com separador de milhar por ponto ("830", "1.234", "116.651"). O ponto
// e "seguro" no URL-encoding, portanto nao encarece o POST.
inline void formatGroupedLong(long value, char *out, size_t outSize) {
  char digits[16];
  int count = 0;
  const bool negative = value < 0;
  unsigned long magnitude = negative ? static_cast<unsigned long>(-value)
                                     : static_cast<unsigned long>(value);

  do {
    digits[count++] = static_cast<char>('0' + (magnitude % 10UL));
    magnitude /= 10UL;
  } while (magnitude != 0 && count < 15);

  size_t written = 0;
  if (negative && written + 1 < outSize) {
    out[written++] = '-';
  }
  for (int i = count - 1; i >= 0; --i) {
    if (written + 1 >= outSize) {
      break;
    }
    out[written++] = digits[i];
    if (i > 0 && (i % 3) == 0 && written + 1 < outSize) {
      out[written++] = '.';
    }
  }
  out[written] = '\0';
}

// Litros inteiros SEM unidade ("1.234"), para frases que ja dizem "litros".
inline void formatLitersBare(float liters, char *out, size_t outSize) {
  const long value =
      static_cast<long>(liters < 0.0f ? liters - 0.5f : liters + 0.5f);
  formatGroupedLong(value, out, outSize);
}

// Litros em "digitos-emoji" (keycap): "1️⃣0️⃣3️⃣.5️⃣8️⃣7️⃣". Sem unidade, para o
// bloco de nivel das mensagens de boot e de alerta; o separador de milhar
// continua sendo o ponto. Cada digito vira ASCII + U+FE0F (seletor de variacao)
// + U+20E3 (keycap) = 7 bytes, montados byte a byte para nao gastar DRAM com
// uma tabela de literais. Buffer seguro: 48 B (pior caso "116.651" = 43 B).
inline void formatLitersKeycap(float liters, char *out, size_t outSize) {
  char grouped[12];
  formatLitersBare(liters, grouped, sizeof(grouped));

  size_t written = 0;
  for (const char *p = grouped; *p != '\0'; ++p) {
    if (*p >= '0' && *p <= '9') {
      if (written + 7 >= outSize) {
        break;
      }
      out[written++] = *p;
      out[written++] = static_cast<char>(0xEF);
      out[written++] = static_cast<char>(0xB8);
      out[written++] = static_cast<char>(0x8F);
      out[written++] = static_cast<char>(0xE2);
      out[written++] = static_cast<char>(0x83);
      out[written++] = static_cast<char>(0xA3);
    } else {
      if (written + 1 >= outSize) {
        break;
      }
      out[written++] = *p;
    }
  }
  out[written] = '\0';
}

// Taxa recente ("↑ 33 L/min", "↓ 16 L/min", "→ estável" ou "sem base"). O valor
// e arredondado a 1 L/min e o sinal vira seta: a mensagem nunca mostra "-".
// Dentro da banda estavel o que existe e a quantizacao do ADC (1 contagem =
// 116 L) na janela, nao movimento do tanque.
inline void formatRate(float litersPerMinute, bool hasRate, char *out,
                       size_t outSize) {
  if (!hasRate) {
    snprintf(out, outSize, TG_TEXT("sem base"));
    return;
  }
  if (litersPerMinute > -rate::RATE_STABLE_LPM &&
      litersPerMinute < rate::RATE_STABLE_LPM) {
    snprintf(out, outSize, TG_TEXT("→ estável"));
    return;
  }

  const float magnitude =
      (litersPerMinute < 0.0f) ? -litersPerMinute : litersPerMinute;
  const long rounded = static_cast<long>(magnitude + 0.5f);
  char grouped[16];
  formatGroupedLong(rounded, grouped, sizeof(grouped));
  snprintf(out, outSize, TG_TEXT("%s %s L/min"),
           (litersPerMinute > 0.0f) ? TG_TEXT("↑") : TG_TEXT("↓"), grouped);
}

// Nome do estado do nivel em texto puro ("Normal", "Atenção", "Crítico"), sem
// emoji e sem negrito. O aviso de boot e o /w usam alertLevelBadge(); este
// helper atende texto corrido (logs e futuras mensagens que citem o nivel).
inline const char *alertLevelName(alerts::Level level) {
  switch (level) {
    case alerts::Level::RISK:
      return TG_TEXT("Atenção");
    case alerts::Level::CRITICAL:
      return TG_TEXT("Crítico");
    case alerts::Level::NORMAL:
    default:
      return TG_TEXT("Normal");
  }
}

// Emblema do nível: emoji + nome em negrito (parse_mode=HTML). Fonte unica do
// NORMAL/ATENÇÃO/CRÍTICO do /status, do /w e das quatro mensagens de alerta.
inline const char *alertLevelBadge(alerts::Level level) {
  switch (level) {
    case alerts::Level::RISK:
      return TG_TEXT("⚠️ <b>ATENÇÃO</b>");
    case alerts::Level::CRITICAL:
      return TG_TEXT("‼️ <b>CRÍTICO</b>");
    case alerts::Level::NORMAL:
    default:
      return TG_TEXT("✅ <b>NORMAL</b>");
  }
}

// ---------------------------------------------------------------------------
//  /status
// ---------------------------------------------------------------------------
// Tudo o que a mensagem mostra, ja extraido do historico por quem chama. O
// modulo Telegram NAO recalcula agregados: apenas formata o que History devolve.
struct TelegramStatusData {
  bool hasVolume = false;  // ha leitura AGORA (context.sampleValid)
  float volumeL = 0.0f;    // volume filtrado, em litros
  // Estado de AGORA do tanque (o MESMO do /status): o emblema precisa do
  // volume filtrado E dos limites vigentes, por isso vem pronto do chamador.
  bool hasLevel = false;
  alerts::Level level = alerts::Level::NORMAL;
  // Taxa recente (include/rate.h), ja calculada pelo chamador.
  bool hasRate = false;
  float rateLpm = 0.0f;

  // Rede Wi-Fi no momento da consulta, preenchida pelo CHAMADOR: esta camada e'
  // pura e nao conhece a rede. SSID vazio = sem conexao (o RSSI entao nao tem
  // significado e nao e' mostrado).
  char wifiSsid[33] = {0};  // 32 caracteres (limite 802.11) + terminador
  int16_t wifiRssi = 0;     // dBm (negativo), quando conectado

  bool hasToday = false;
  float todayMinL = 0.0f;
  float todayMaxL = 0.0f;

  bool hasYesterday = false;
  float yesterdayMinL = 0.0f;
  float yesterdayMaxL = 0.0f;

  bool hasLast7 = false;
  float last7MinL = 0.0f;
  float last7MaxL = 0.0f;

  bool hasLast30 = false;
  float last30MinL = 0.0f;
  float last30MaxL = 0.0f;

  // Diagnostico de reinicios (include/boot_record.h). hasRebootInfo falso =
  // sem dados (chamadores antigos, testes e simulacao): a linha nao aparece.
  // Em reinicio comandado (/reboot, /ota) a linha tambem nao aparece - a regra
  // fica em formatRebootLine (D22/D24).
  bool hasRebootInfo = false;
  uint32_t bootCount = 0;  // quantos boots ate este
  uint8_t bootReason = 0;  // BOOT_REASON_*: por que a execucao anterior terminou
  LastRun previousRun;     // checkpoint da execucao anterior (pode ser !valid)
  RomResetCodes romReset;  // codigo cru do registro de reset do RTC (por CPU)
};

// Uma linha da tabela: rotulo a esquerda, valores a direita. Periodo sem dados
// mostra "-" (mantem as QUATRO linhas e o alinhamento). O rotulo fica a
// esquerda (nao muda); cada VALOR leva um ESPACO a direita, logo antes do "|",
// para nao encostar na barra.
//
// Larguras: rotulo com 8 colunas ("30 dias" e' o mais longo) e cada valor com 7.
// "Período" tem 7 caracteres mas 8 BYTES em UTF-8: por isso o rotulo do
// cabecalho leva um ESPACO no proprio literal (ver formatStatusTable) - com
// %-8s ele nao seria preenchido e a coluna sairia uma casa menor.
inline void formatStatusRow(const char *label, bool hasData, float minL,
                            float maxL, char *out, size_t outSize) {
  char low[12];
  char high[12];
  if (hasData) {
    const long lo = static_cast<long>(minL < 0.0f ? minL - 0.5f : minL + 0.5f);
    const long hi = static_cast<long>(maxL < 0.0f ? maxL - 0.5f : maxL + 0.5f);
    formatGroupedLong(lo, low, sizeof(low));
    formatGroupedLong(hi, high, sizeof(high));
  } else {
    snprintf(low, sizeof(low), TG_TEXT("-"));
    snprintf(high, sizeof(high), TG_TEXT("-"));
  }

  snprintf(out, outSize, TG_TEXT("%-8s|%7s |%7s |"), label, low, high);
}

// Bloco <pre> do /status. So dentro de <pre> o Telegram usa a fonte FIXA e
// preserva os espacos multiplos; fora dele a tabela colapsa e desalinha.
inline void formatStatusTable(const TelegramStatusData &data, char *out,
                              size_t outSize) {
  char today[40];
  char yesterday[40];
  char last7[40];
  char last30[40];
  formatStatusRow(TG_TEXT("Hoje"), data.hasToday, data.todayMinL,
                  data.todayMaxL, today, sizeof(today));
  formatStatusRow(TG_TEXT("Ontem"), data.hasYesterday, data.yesterdayMinL,
                  data.yesterdayMaxL, yesterday, sizeof(yesterday));
  formatStatusRow(TG_TEXT("7 dias"), data.hasLast7, data.last7MinL,
                  data.last7MaxL, last7, sizeof(last7));
  formatStatusRow(TG_TEXT("30 dias"), data.hasLast30, data.last30MinL,
                  data.last30MaxL, last30, sizeof(last30));

  snprintf(out, outSize,
           TG_TEXT("<pre>%-8s|%7s |%7s |\n"
                   "--------|--------|--------|\n"
                   "%s\n%s\n%s\n%s</pre>"),
           TG_TEXT("Período "), TG_TEXT("    Mín"), TG_TEXT("    Máx"), today,
           yesterday, last7, last30);
}

// Linha de rede do /status: "Rede wi-fi: <SSID> RSSI: -67 dBm". Sem conexao a
// linha continua existindo ("Rede wi-fi: sem conexão"), para o layout nao mudar
// entre os dois estados. O SSID vem do chamador como texto simples; "%s" e' o
// unico formato aplicado a ele, entao um '%' na rede nao tem efeito.
inline void formatWifiLine(const TelegramStatusData &data, char *out,
                           size_t outSize) {
  if (data.wifiSsid[0] == '\0') {
    snprintf(out, outSize, TG_TEXT("\nRede wi-fi: sem conexão"));
    return;
  }
  snprintf(out, outSize, TG_TEXT("\nRede wi-fi: %s   RSSI: %d dBm"), data.wifiSsid,
           static_cast<int>(data.wifiRssi));
}

// Heap em KB arredondado ("84k"), para as linhas de diagnostico. O valor cheio
// (bytes) fica no log serial.
inline void formatHeapK(uint32_t bytes, char *out, size_t outSize) {
  snprintf(out, outSize, "%luk",
           static_cast<unsigned long>((bytes + 512UL) / 1024UL));
}

// Linha de diagnostico de reinicios do /status:
//   "Reinícios: 12 | último: Watchdog de tarefa, 4h 12m, heap 84k/21k | RTC 16/16"
// Sem checkpoint da execucao anterior (primeiro boot apos gravar a imagem) a
// linha mostra so o contador, a causa e o codigo do RTC. O RSSI NAO entra aqui:
// a linha de rede acima ja mostra o sinal de agora.
//
// A linha NAO aparece em reinicio comandado (/reboot, /ota): o operador sabe o
// que aconteceu e o diagnostico so poluiria - mesma regra do aviso de boot
// (D22/D24).
inline void formatRebootLine(const TelegramStatusData &data, char *out,
                             size_t outSize) {
  if (!data.hasRebootInfo || bootReasonIsExpected(data.bootReason)) {
    out[0] = '\0';
    return;
  }

  if (!data.previousRun.valid) {
    snprintf(out, outSize,
             TG_TEXT("Reinícios: %lu | último: %s | RTC %u/%u"),
             static_cast<unsigned long>(data.bootCount),
             bootReasonDescription(data.bootReason),
             static_cast<unsigned>(data.romReset.cpu0),
             static_cast<unsigned>(data.romReset.cpu1));
    return;
  }

  char uptime[32];
  char heap[12];
  char minHeap[12];
  formatUptime(data.previousRun.uptimeS, uptime, sizeof(uptime));
  formatHeapK(data.previousRun.freeHeap, heap, sizeof(heap));
  formatHeapK(data.previousRun.minFreeHeap, minHeap, sizeof(minHeap));
  snprintf(out, outSize,
           TG_TEXT("Reinícios: %lu | último: %s, %s, heap %s/%s | RTC %u/%u"),
           static_cast<unsigned long>(data.bootCount),
           bootReasonDescription(data.bootReason), uptime, heap, minHeap,
           static_cast<unsigned>(data.romReset.cpu0),
           static_cast<unsigned>(data.romReset.cpu1));
}

// Mensagem do /status: o estado de AGORA (mesmo padrao das mensagens de alerta:
// emblema, linha em branco, litros em digitos-emoji, linha em branco), a taxa
// recente, a tabela de minimos e maximos, a REDE WI-FI (SSID e RSSI), a versao e
// o uptime.
inline void buildStatusMessage(const TelegramStatusData &data,
                               const char *version, uint32_t uptimeS, char *out,
                               size_t outSize) {
  char uptime[32];
  formatUptime(uptimeS, uptime, sizeof(uptime));

  char table[224];
  formatStatusTable(data, table, sizeof(table));

  char rateText[24];
  formatRate(data.rateLpm, data.hasRate, rateText, sizeof(rateText));

  char wifi[80];
  formatWifiLine(data, wifi, sizeof(wifi));

  // Diagnostico de reinicios: entra como ULTIMA linha e so quando ha dados (o
  // sufixo ja leva a quebra de linha, para nao deixar linha vazia sobrando).
  char reboot[128];
  reboot[0] = '\0';
  if (data.hasRebootInfo) {
    char rebootLine[112];
    formatRebootLine(data, rebootLine, sizeof(rebootLine));
    snprintf(reboot, sizeof(reboot), "\n%s", rebootLine);
  }

  if (!data.hasLevel) {
    snprintf(out, outSize,
             TG_TEXT("Volume atual: sem leitura\n"
                     "\n"
                     "Tendência (5 min): %s\n"
                     "\n"
                     "%s\n"
                     "%s\n"
                     "Versão: %s\n"
                     "Uptime: %s%s"),
             rateText, table, wifi, version, uptime, reboot);
    return;
  }

  char liters[48];
  formatLitersKeycap(data.volumeL, liters, sizeof(liters));
  snprintf(out, outSize,
           TG_TEXT("Volume atual: %s\n"
                   "\n"
                   "%s\n"
                   "\n"
                   "Tendência (5 min): %s\n"
                   "\n"
                   "%s\n"
                   "%s\n"
                   "Versão: %s\n"
                   "Uptime: %s%s"),
           alertLevelBadge(data.level), liters, rateText, table, wifi, version,
           uptime, reboot);
}

// Mensagem do /help: titulo em negrito, dois blocos (operacionais e
// administrativos) com o subtitulo sublinhado, nomes separados por "|" e as
// sub-linhas recuadas.
//
// RECUO: fora de <pre> o Telegram colapsa espacos ASCII (foi por isso que a
// tabela do /status precisou de <pre>), entao o recuo usa ESPACO NAO SEPARAVEL
// (U+00A0, 2 bytes em UTF-8 -> %C2%A0 no URL-encoding). Assim o /h mantem o
// negrito e o sublinhado, que <pre> nao permitiria.
inline void fillNbsp(char *out, size_t outSize, size_t count) {
  size_t pos = 0;
  for (size_t i = 0; i < count && pos + 2 < outSize; ++i) {
    out[pos++] = '\xC2';
    out[pos++] = '\xA0';
  }
  out[pos] = '\0';
}

inline void buildHelpMessage(char *out, size_t outSize) {
  // 4 colunas para as sub-linhas do /w; 15 para as continuacoes de /ota e
  // /reset, alinhadas sob a descricao ("/ota [force] - " e "/reset [all] - "
  // tem a mesma largura).
  char indent4[11];
  char indent15[33];
  fillNbsp(indent4, sizeof(indent4), 4);
  fillNbsp(indent15, sizeof(indent15), 15);

  snprintf(out, outSize,
           TG_TEXT("<b>Comandos disponíveis</b>\n"
                   "\n"
                   "<u>Operacionais:</u>\n"
                   "/help | /h - lista os comandos\n"
                   "/status | /s – mostra a situação atual\n"
                   "/warnings | /w – lista os limites de alertas de nível\n"
                   "/w [a] [c] [m] – define os limites percentuais de atenção, "
                   "crítico e margem de retorno\n"
                   "%s[a] = atenção (1 a 100)\n"
                   "%s[c] = crítico (1 a 100)\n"
                   "%s[m] = margem de retorno (1 a 100)\n"
                   "%sex.: /w 30 20 5\n"
                   "\n"
                   "<u>Administrativos:</u>\n"
                   "/reboot - reinicia o dispositivo\n"
                   "/ota [force] - instala uma nova versão (se disponível)\n"
                   "%sou a que estiver publicada (com a opção force)\n"
                   "/reset [all] - apaga mínimos e máximos\n"
                   "%sou todos os dados (com a opção all)"),
           indent4, indent4, indent4, indent4, indent15, indent15);
}

// ---------------------------------------------------------------------------
//  /reboot
// ---------------------------------------------------------------------------
// Confirmacao enviada ANTES da reinicializacao. Se este envio falhar o
// dispositivo NAO reinicia (ver Telegram::handleReboot): um reboot silencioso
// deixaria o operador sem saber se o comando foi aceito.
inline void buildRebootMessage(char *out, size_t outSize) {
  snprintf(out, outSize,
           TG_TEXT("Reinicialização solicitada. O dispositivo "
                   "será reiniciado."));
}

// /reboot recusado: o offset do update nao pode ser persistido, portanto o
// mesmo comando voltaria depois do boot. Recusar e mais seguro do que arriscar
// um ciclo de reinicializacoes.
inline void buildRebootAbortMessage(char *out, size_t outSize) {
  snprintf(out, outSize,
           TG_TEXT("Reinicialização cancelada: não foi possível registrar o "
                   "comando. O dispositivo continua em operação."));
}

// ---------------------------------------------------------------------------
//  /ota
// ---------------------------------------------------------------------------
// Sequencia do comando:
//   1. consulta a release (github_ota::check()) com o Telegram ainda atendendo
//      o comando;
//   2. sem versao posterior -> buildOtaUpToDateMessage(), SEM reboot;
//   3. consulta impossivel   -> buildOtaCheckFailedMessage(), SEM reboot;
//   4. versao posterior      -> buildOtaFoundMessage() e reboot; o download e a
//      gravacao acontecem no boot, nunca durante o atendimento do comando.
inline void buildOtaUpToDateMessage(const char *publishedTag,
                                    const char *version, const char *reason,
                                    char *out, size_t outSize) {
  snprintf(out, outSize,
           TG_TEXT("Nenhuma atualização a instalar.\n"
                   "Instalada: %s\n"
                   "Publicada: %s\n"
                   "Motivo: %s\n"
                   "O dispositivo continua em operação."),
           version,
           (publishedTag != nullptr && publishedTag[0] != '\0') ? publishedTag
                                                               : "-",
           reason);
}

// Versao posterior encontrada: diz qual e, e que o reboot vai instala-la.
inline void buildOtaFoundMessage(const char *publishedTag, const char *version,
                                 uint32_t bytes, char *out, size_t outSize) {
  snprintf(out, outSize,
           TG_TEXT("Nova versão disponível: %s\n"
                   "Instalada: %s\n"
                   "Imagem: %lu B\n"
                   "Reiniciando para instalar."),
           publishedTag, version, static_cast<unsigned long>(bytes));
}

// /ota force aceito: a versao publicada sera instalada mesmo sendo igual ou
// anterior a instalada. O texto deixa isso explicito - e' a diferenca entre os
// dois comandos.
inline void buildOtaForcedMessage(const char *publishedTag, const char *version,
                                  uint32_t bytes, char *out, size_t outSize) {
  snprintf(out, outSize,
           TG_TEXT("Instalação forçada: %s\n"
                   "Instalada: %s\n"
                   "Imagem: %lu B\n"
                   "Reiniciando para instalar."),
           publishedTag, version, static_cast<unsigned long>(bytes));
}

// /ota force recusado na consulta: a unica recusa que o force NAO derruba e' a
// release ser rascunho ou pre-lancamento (nao publicada de fato).
inline void buildOtaForceRefusedMessage(char *out, size_t outSize) {
  snprintf(out, outSize,
           TG_TEXT("Instalação forçada recusada: a release publicada é rascunho "
                   "ou pré-lançamento.\n"
                   "O dispositivo continua em operação."));
}

// A consulta ao GitHub nao pode ser concluida: nada e alterado e o dispositivo
// continua em operacao.
inline void buildOtaCheckFailedMessage(const char *reason, char *out,
                                       size_t outSize) {
  snprintf(out, outSize,
           TG_TEXT("Verificação OTA não concluída: %s.\n"
                   "O dispositivo continua em operação."),
           reason);
}

// /ota recusado ANTES do reboot (offset ou marcador NVS nao gravado, ou
// confirmacao nao enviada). O dispositivo continua na versao atual.
inline void buildOtaAbortMessage(char *out, size_t outSize) {
  snprintf(out, outSize,
           TG_TEXT("Solicitação OTA cancelada: não foi possível registrar o "
                   "pedido. O dispositivo continua em operação."));
}

// ---------------------------------------------------------------------------
//  /reset (dois passos)
// ---------------------------------------------------------------------------
// /reset arma, /reset ok confirma. Dois escopos:
//   /reset      -> historico de minimos e maximos (tabela dos 30 dias + snapshot
//                  do dia corrente);
//   /reset all  -> historico + ESTADO dos alertas (volta a NORMAL).
// Os LIMITES configurados e a fila de publicacoes offline sao PRESERVADOS nos
// dois casos: o reset nao devolve 60/30/5 nem joga fora medicao que ainda nao foi
// publicada (D25).
//
// O pedido armado vive em RAM e expira em TELEGRAM_RESET_CONFIRM_MS: as
// mensagens dizem o prazo para o operador nao ficar no escuro.
// O prazo (TELEGRAM_RESET_CONFIRM_MS, em config.h) aparece no texto como "2
// min": este modulo e' puro (sem Arduino) e nao pode incluir config.h, entao o
// vinculo entre os dois e' garantido por static_assert la' (o texto e' a unica
// fonte da verdade visivel ao operador).
inline void buildResetAskMessage(bool all, char *out, size_t outSize) {
  if (!all) {
    snprintf(out, outSize,
             TG_TEXT("Confirmar o reset do histórico?\n"
                     "Serão apagados os mínimos e máximos de hoje, ontem, 7 e 30 "
                     "dias.\n"
                     "Responda /reset ok em até 2 min para confirmar."));
    return;
  }
  snprintf(out, outSize,
           TG_TEXT("Confirmar o reset de fábrica?\n"
                   "Serão apagados o histórico (mínimos e máximos) e o estado "
                   "dos alertas, que volta a NORMAL.\n"
                   "Os limites configurados e a fila de publicações são "
                   "mantidos.\n"
                   "Responda /reset ok em até 2 min para confirmar."));
}

// Reset executado. `days` = dias de historico que existiam antes de apagar.
inline void buildResetDoneMessage(bool all, uint16_t days, char *out,
                                 size_t outSize) {
  if (!all) {
    snprintf(out, outSize,
             TG_TEXT("Histórico apagado (%u dias).\n"
                     "Mínimos e máximos voltam a ser medidos a partir de "
                     "agora."),
             static_cast<unsigned>(days));
    return;
  }
  snprintf(out, outSize,
           TG_TEXT("Reset de fábrica concluído (%u dias de histórico).\n"
                   "Alertas voltaram a NORMAL; mínimos e máximos recomeçam "
                   "agora."),
           static_cast<unsigned>(days));
}

// /reset ok sem pedido armado (ou depois do prazo): nada foi apagado.
inline void buildResetExpiredMessage(char *out, size_t outSize) {
  snprintf(out, outSize,
           TG_TEXT("Nenhum reset aguardando confirmação.\n"
                   "Envie /reset (histórico) ou /reset all (histórico + "
                   "alertas) e depois /reset ok."));
}

// Argumento desconhecido em /reset.
inline void buildResetUsageMessage(char *out, size_t outSize) {
  snprintf(out, outSize,
           TG_TEXT("Uso: /reset (histórico) ou /reset all (histórico + "
                   "alertas).\n"
                   "A confirmação é feita com /reset ok."));
}

// Falha no reset. `reason` e' um literal do proprio chamador (nunca conteudo de
// mensagem), entao "%s" e' o unico formato aplicado a ele.
inline void buildResetFailedMessage(const char *reason, char *out,
                                   size_t outSize) {
  snprintf(out, outSize,
           TG_TEXT("Falha ao apagar o histórico: %s.\n"
                   "O aparelho continua operando normalmente."),
           reason);
}

// ---------------------------------------------------------------------------
//  Aviso de boot
// ---------------------------------------------------------------------------
// Tres linhas fixas, SEM volume, mais o diagnostico da execucao anterior quando
// ele faz sentido:
//
//   Reiniciado.
//   Motivo: Watchdog de hardware
//   Versão: 1.0.0
//
//   <blockquote>Rodou 4h 12m | heap 84k (mín 21k) | RSSI -67 dBm</blockquote>
//
// O texto usa acentuacao (UTF-8) como todas as mensagens do MoniRes; o motivo
// vem da tabela unica de include/boot_reason.h.
//
// Por que nao ha volume aqui: o aviso sai na primeira consulta (~1 s apos o
// boot), quando a media movel tem poucas amostras da fase de energizacao. Esse
// numero nao e' o volume do tanque - pode sair instavel e, com o tanque no topo,
// cair no teto operacional (30.000 L) por um viés de poucos mV. O volume de
// AGORA e' o do /status, que responde com a janela do filtro cheia; as mensagens
// de alerta trazem o volume do instante da transicao.
//
// Bloco de diagnostico (D21/D22/D24):
//  - so aparece em reinicio NAO esperado. Em /reboot e /ota (bootReasonIsExpected)
//    o operador ja sabe o que aconteceu e a informacao so poluiria o aviso;
//  - vem ao FINAL, depois de uma linha em branco, dentro de <blockquote>: a Bot
//    API do Telegram nao tem tamanho de fonte (so b/i/u/s/spoiler/a/code/pre/
//    blockquote), entao o bloco recuado com barra e' o que existe de mais
//    parecido com "letra miuda"/nota de rodape num mensagem de bot. Trocar por
//    <pre> (monoespaçado) e' uma palavra nesta funcao;
//  - a segunda linha do bloco traz o codigo CRU do registro de reset do RTC
//    ("RTC 15/14"), que separa queda de tensao (15) de watchdog do RTC (16) e de
//    power-on (1) - o esp_reset_reason() usado no "Motivo:" colapsa esses casos
//    (tabela completa em include/boot_reason.h);
//  - sem checkpoint (primeiro boot depois de gravar a imagem) o bloco fica so
//    com a linha do RTC.
//
// `note` (opcional) entra como linha extra logo depois de "Versão:". O /ota usa
// essa linha quando a verificacao rodou e nao instalou nada, para o operador nao
// confundir a tentativa com um reinicio comum. Vazia ou nullptr = sem nota.
inline void buildBootMessage(uint8_t bootReason, const char *version,
                             const LastRun &previousRun, RomResetCodes romReset,
                             char *out, size_t outSize,
                             const char *note = nullptr) {
  const bool hasNote = note != nullptr && note[0] != '\0';

  char ran[96];
  ran[0] = '\0';
  if (previousRun.valid) {
    char uptime[32];
    char heap[12];
    char minHeap[12];
    formatUptime(previousRun.uptimeS, uptime, sizeof(uptime));
    formatHeapK(previousRun.freeHeap, heap, sizeof(heap));
    formatHeapK(previousRun.minFreeHeap, minHeap, sizeof(minHeap));
    if (previousRun.rssi < 0) {
      snprintf(ran, sizeof(ran),
               TG_TEXT("Rodou %s | heap %s (mín %s) | RSSI %d dBm"), uptime,
               heap, minHeap, static_cast<int>(previousRun.rssi));
    } else {
      snprintf(ran, sizeof(ran), TG_TEXT("Rodou %s | heap %s (mín %s)"), uptime,
               heap, minHeap);
    }
  }

  char detail[160];
  detail[0] = '\0';
  if (!bootReasonIsExpected(bootReason)) {
    if (ran[0] != '\0') {
      snprintf(detail, sizeof(detail),
               TG_TEXT("\n\n<blockquote>%s\nRTC %u/%u</blockquote>"), ran,
               static_cast<unsigned>(romReset.cpu0),
               static_cast<unsigned>(romReset.cpu1));
    } else {
      snprintf(detail, sizeof(detail),
               TG_TEXT("\n\n<blockquote>RTC %u/%u</blockquote>"),
               static_cast<unsigned>(romReset.cpu0),
               static_cast<unsigned>(romReset.cpu1));
    }
  }

  snprintf(out, outSize,
           TG_TEXT("Reiniciado.\n"
                   "Motivo: %s\n"
                   "Versão: %s%s%s%s"),
           bootReasonDescription(bootReason), version, hasNote ? "\n" : "",
           hasNote ? note : "", detail);
}

// ---------------------------------------------------------------------------
//  /warnings - limites
// ---------------------------------------------------------------------------
// Motivo, em portugues, de uma configuracao recusada.
inline const char *warningsErrorText(alerts::ConfigError error) {
  switch (error) {
    case alerts::ConfigError::RISK_RANGE:
      return TG_TEXT("a atenção deve ficar entre 1 e 100");
    case alerts::ConfigError::CRITICAL_RANGE:
      return TG_TEXT("o crítico deve ficar entre 1 e 100");
    case alerts::ConfigError::HIST_RANGE:
      return TG_TEXT("a histerese deve ficar entre 1 e 100");
    case alerts::ConfigError::ORDER:
      return TG_TEXT("o crítico deve ser menor que a atenção");
    case alerts::ConfigError::HIST_OVERFLOW:
      return TG_TEXT("atenção + histerese não pode passar de 100");
    case alerts::ConfigError::OK:
    default:
      return TG_TEXT("limites válidos");
  }
}

// Bloco comum aos modos do /w: referencia de 100%, os dois limites (percentual e
// litros), a margem de retorno, o estado atual e o volume do instante em
// digitos-emoji.
//
// Alinhamento por ESPACOS, sem <pre>: aqui nao ha tabela de colunas, e a fonte
// proporcional das mensagens preserva os espacos digitados. O volume fecha a
// mensagem no mesmo bloco de digitos-emoji do /status e das mensagens de alerta.
inline void buildWarningsLimits(alerts::Config cfg, alerts::Level level,
                                float volumeL, bool hasVolume, char *out,
                                size_t outSize) {
  char reference[24];
  char risk[24];
  char critical[24];
  formatGroupedLong(static_cast<long>(alerts::maxReferenceLiters() + 0.5f),
                    reference, sizeof(reference));
  formatGroupedLong(static_cast<long>(alerts::enterRiskLiters(cfg) + 0.5f),
                    risk, sizeof(risk));
  formatGroupedLong(
      static_cast<long>(alerts::enterCriticalLiters(cfg) + 0.5f), critical,
      sizeof(critical));

  // Sem leitura nao existe volume para converter em digitos: a ultima linha
  // fica so com o aviso e nao abre bloco nenhum.
  if (!hasVolume) {
    snprintf(out, outSize,
             TG_TEXT("Referência:  100%% = %s L\n"
                     "Atenção: ⚠️ %u%% = %s L\n"
                     "Crítico:    ‼️  %u%% = %s L\n"
                     "Margem retorno: %u pontos %%\n"
                     "Volume atual:  sem leitura"),
             reference, static_cast<unsigned>(cfg.riskPct), risk,
             static_cast<unsigned>(cfg.criticalPct), critical,
             static_cast<unsigned>(cfg.histPct));
    return;
  }

  char liters[48];
  formatLitersKeycap(volumeL, liters, sizeof(liters));
  snprintf(out, outSize,
           TG_TEXT("Referência:  100%% = %s L\n"
                   "Atenção: ⚠️ %u%% = %s L\n"
                   "Crítico:    ‼️  %u%% = %s L\n"
                   "Margem retorno: %u pontos %%\n"
                   "Volume atual:  %s\n"
                   "\n"
                   "%s"),
           reference, static_cast<unsigned>(cfg.riskPct), risk,
           static_cast<unsigned>(cfg.criticalPct), critical,
           static_cast<unsigned>(cfg.histPct), alertLevelBadge(level), liters);
}

// "/w" (sem argumentos): titulo em negrito + o bloco acima.
inline void buildWarningsMessage(alerts::Config cfg, alerts::Level level,
                                 float volumeL, bool hasVolume, char *out,
                                 size_t outSize) {
  char limits[240];
  buildWarningsLimits(cfg, level, volumeL, hasVolume, limits, sizeof(limits));

  snprintf(out, outSize, TG_TEXT("<b>Alertas de nível</b>\n%s"), limits);
}

// "/w lr lc hist" aceito.
inline void buildWarningsAppliedMessage(alerts::Config cfg, alerts::Level level,
                                        float volumeL, bool hasVolume, char *out,
                                        size_t outSize) {
  char limits[240];
  buildWarningsLimits(cfg, level, volumeL, hasVolume, limits, sizeof(limits));

  snprintf(out, outSize, TG_TEXT("Limites atualizados.\n%s"), limits);
}

// "/w ..." recusado: motivo + uso + limites vigentes (que NAO mudaram).
inline void buildWarningsErrorMessage(const char *reason, alerts::Config cfg,
                                      char *out, size_t outSize) {
  snprintf(out, outSize,
           TG_TEXT("Limites não alterados: %s\n"
                   "Uso: /w lr lc hist (percentuais de 1 a 100)\n"
                   "Atuais: atenção %u%%, crítico %u%%, histerese %u%%"),
           reason, static_cast<unsigned>(cfg.riskPct),
           static_cast<unsigned>(cfg.criticalPct),
           static_cast<unsigned>(cfg.histPct));
}

// ---------------------------------------------------------------------------
//  Alertas enviados pelo firmware (nao sao resposta a comando)
// ---------------------------------------------------------------------------
// As quatro mensagens: ALERTA ao piorar o nível, RECUPERAÇÃO ao melhorar, sempre
// com o cabeçalho padrao, o nível resultante (emoji + nome em negrito), os litros
// do instante da transicao em digitos-emoji e - quando ha base - a taxa recente.
inline void buildAlertMessage(alerts::Event event, float volumeL, float rateLpm,
                              bool hasRate, char *out, size_t outSize) {
  char liters[48];
  formatLitersKeycap(volumeL, liters, sizeof(liters));

  // A taxa entra como ultima linha; sem base a mensagem fica exatamente como era.
  char tail[40];
  tail[0] = '\0';
  if (hasRate) {
    char rateText[24];
    formatRate(rateLpm, true, rateText, sizeof(rateText));
    snprintf(tail, sizeof(tail), TG_TEXT("\n\nTendência (5 min): %s"), rateText);
  }

  switch (event) {
    case alerts::Event::RISK_ENTERED:
      snprintf(out, outSize,
               TG_TEXT("***** ALERTA *****\n\nVolume atual: %s\n\n%s%s"),
               alertLevelBadge(alerts::Level::RISK), liters, tail);
      break;
    case alerts::Event::CRITICAL_ENTERED:
      snprintf(out, outSize,
               TG_TEXT("***** ALERTA *****\n\nVolume atual: %s\n\n%s%s"),
               alertLevelBadge(alerts::Level::CRITICAL), liters, tail);
      break;
    case alerts::Event::CRITICAL_RECOVERED:
      snprintf(out, outSize,
               TG_TEXT("***** RECUPERAÇÃO *****\n\nVolume atual: %s\n\n%s%s"),
               alertLevelBadge(alerts::Level::RISK), liters, tail);
      break;
    case alerts::Event::RISK_RECOVERED:
      snprintf(out, outSize,
               TG_TEXT("***** RECUPERAÇÃO *****\n\nVolume atual: %s\n\n%s%s"),
               alertLevelBadge(alerts::Level::NORMAL), liters, tail);
      break;
    case alerts::Event::NONE:
    default:
      out[0] = '\0';
      break;
  }
}
