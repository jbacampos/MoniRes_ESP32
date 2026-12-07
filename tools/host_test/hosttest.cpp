// Teste de host (fora do firmware) dos modulos puros: MovingAverage, a curva de
// calibracao (volume), os alertas de nivel (referencia de 100% e percentuais) e o
// texto do Telegram (/status com a linha de rede).
// Compilado com clang++/g++ junto com src/moving_average.cpp e src/volume.cpp.
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>

#include "alerts.h"
#include "moving_average.h"
#include "ota_version.h"
#include "publish_policy.h"
#include "telegram_text.h"
#include "volume.h"

namespace {

int g_failures = 0;

void check(bool ok, const char *label) {
  std::printf("%s %s\n", ok ? "[ok]   " : "[FALHA]", label);
  if (!ok) {
    ++g_failures;
  }
}

bool near(double a, double b, double tol) { return std::fabs(a - b) <= tol; }

// Cadeia do programa original, com os tipos inteiros que ele usava.
// Serve apenas como referencia para medir a diferenca de arredondamento.
long originalLiters(int adc) {
  const double tensao = adc * (3.3 / 1023.0);
  const long leitura = static_cast<long>(tensao / 1.1 * 1000.0);
  long nivel = static_cast<long>((leitura - 50) / 1.05);
  if (nivel < 0) {
    nivel = 0;
  }
  return static_cast<long>(nivel * 41.52);
}

// Pre-visualizacao do display: mesma sequencia da biblioteca
// (showNumberBaseEx com leading_zero=false + showDots sobre 6 digitos).
void preview(long value, uint8_t dots, char *out) {
  uint8_t digits[6] = {0, 0, 0, 0, 0, 0};
  long v = value;
  for (int i = 5; i >= 0; --i) {
    digits[i] = (uint8_t)(v % 10);
    v /= 10;
  }
  bool blank = true;
  for (int i = 0; i < 6; ++i) {
    if (digits[i] != 0) {
      blank = false;
    }
    if (blank) {
      digits[i] = 0xFF;  // marcador de digito apagado
    }
  }
  bool dp[6] = {false, false, false, false, false, false};
  uint8_t d = dots;
  for (int i = 0; i < 6; ++i) {
    dp[i] = (d & 0x80) != 0;
    d <<= 1;
  }
  int n = 0;
  for (int i = 0; i < 6; ++i) {
    if (digits[i] != 0xFF) {
      out[n++] = (char)('0' + digits[i]);
    }
    if (dp[i]) {
      out[n++] = '.';
    }
  }
  if (n == 0) {
    out[n++] = '0';
  }
  out[n] = '\0';
}

// Espelho da resolucao de ThingsBoard::update()/enqueue(): a decisao nunca
// depende do transporte e o baseline da politica so avanca depois de a
// gravacao ser confirmada na fila.
struct Gate {
  bool hasPublished = false;
  bool publishAfterReconnect = false;
  bool appendOk = true;
  float lastPublishedL = 0.0f;
  uint32_t lastPublishMs = 0;
  uint32_t pending = 0;
  uint32_t published = 0;

  void registerPublished(uint32_t nowMs, float volumeL) {
    hasPublished = true;
    lastPublishedL = volumeL;
    lastPublishMs = nowMs;
  }

  bool enqueue(uint32_t nowMs, float volumeL) {
    if (!appendOk) {
      return false;  // gravacao nao confirmada: nada avanca
    }
    registerPublished(nowMs, volumeL);
    publishAfterReconnect = false;
    ++pending;
    return true;
  }

  publish_policy::Reason step(uint32_t nowMs, float volumeL, bool online) {
    publish_policy::Input in;
    in.sampleValid = true;
    in.hasPublished = hasPublished;
    in.publishAfterReconnect = publishAfterReconnect;
    in.volumeL = volumeL;
    in.lastPublishedL = lastPublishedL;
    in.nowMs = nowMs;
    in.lastPublishMs = lastPublishMs;
    in.deltaLiters = 100.0f;  // espelho de config.h (TB_PUBLISH_DELTA_LITERS, D27)
    in.heartbeatMs = 3600000UL;
    in.minIntervalMs = 10000UL;

    const publish_policy::Reason reason = publish_policy::decide(in);
    if (reason == publish_policy::Reason::NONE) {
      return reason;
    }
    if (online && pending == 0) {
      registerPublished(nowMs, volumeL);
      publishAfterReconnect = false;
      ++published;
      return reason;
    }
    enqueue(nowMs, volumeL);
    return reason;
  }
};

}  // namespace
int main() {
  std::printf("== MovingAverage ==\n");

  MovingAverage mv(50);
  check(mv.sampleCount() == 0 && mv.average() == 0.0f,
        "buffer zerado: contagem 0 e media 0");

  mv.add(10.0f);
  check(near(mv.average(), 10.0, 1e-6) && mv.sampleCount() == 1,
        "1 amostra: media = 10 (posicoes nao preenchidas ignoradas)");

  mv.add(20.0f);
  check(near(mv.average(), 15.0, 1e-6), "2 amostras: media = 15");

  MovingAverage full(50);
  for (int i = 1; i <= 50; ++i) {
    full.add((float)i);
  }
  check(full.full() && full.sampleCount() == 50 && near(full.average(), 25.5, 1e-5),
        "50 amostras 1..50: media = 25,5 e janela cheia");

  full.add(100.0f);
  check(near(full.average(), (1275.0 - 1.0 + 100.0) / 50.0, 1e-5),
        "janela cheia: descarta a mais antiga (media = 27,48)");

  // Equivalencia com a media ingenua das ultimas 50 amostras.
  MovingAverage cont(50);
  float history[50] = {0};
  size_t idx = 0;
  size_t seen = 0;
  uint32_t rng = 0x12345678u;
  double worst = 0.0;
  for (int step = 0; step < 20000; ++step) {
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    const float value = (float)(rng % 100000u) + 0.5f;
    cont.add(value);
    history[idx] = value;
    idx = (idx + 1) % 50;
    if (seen < 50) {
      ++seen;
    }
    double sum = 0.0;
    for (size_t i = 0; i < seen; ++i) {
      sum += history[i];
    }
    const double delta = std::fabs(sum / (double)seen - (double)cont.average());
    if (delta > worst) {
      worst = delta;
    }
  }
  std::printf("        maior desvio vs media ingenua em 20000 passos: %.6f L\n",
              worst);
  check(worst < 0.02,
        "soma acumulada equivale a media ingenua (O(1) por amostra)");

  cont.reset();
  check(cont.sampleCount() == 0 && cont.average() == 0.0f,
        "reset(): contagem e media voltam a zero");

  MovingAverage small(5);
  for (int i = 1; i <= 9; ++i) {
    small.add((float)i);
  }
  check(small.sampleCount() == 5 && near(small.average(), 7.0, 1e-6),
        "janela de 5 amostras (5..9 apos descartar 1..4)");

  std::printf("\n== volume: curva mV -> L ==\n");

  // 1) Os 11 pontos do ensaio: cada tensao devolve exatamente o volume de
  //    referencia (a interpolacao nao altera os nos da tabela).
  bool pointsOk = (volume::kCalPointCount == 11);
  for (size_t i = 0; i < volume::kCalPointCount; ++i) {
    const volume::CalPoint &p = volume::kCalPoints[i];
    const float got = volume::litersForMilliVolts(p.mv);
    if (!near(got, p.liters, 0.01)) {
      pointsOk = false;
      std::printf("        ponto %2zu: %.2f mV -> %.1f L (esperado %.1f L)\n",
                  i, (double)p.mv, (double)got, (double)p.liters);
    }
  }
  check(pointsOk, "11 pontos de calibracao devolvem o volume de referencia");

  // 2) Interpolacao linear entre pontos adjacentes: no meio do trecho, a media.
  bool interpOk = true;
  for (size_t i = 1; i < volume::kCalPointCount; ++i) {
    const volume::CalPoint &a = volume::kCalPoints[i - 1];
    const volume::CalPoint &b = volume::kCalPoints[i];
    const float midMv = 0.5f * (a.mv + b.mv);
    const float midLiters = 0.5f * (a.liters + b.liters);
    const float got = volume::litersForMilliVolts(midMv);
    if (!near(got, midLiters, 0.05)) {
      interpOk = false;
      std::printf("        meio do trecho %zu: %.2f mV -> %.1f L (esperado %.1f L)\n",
                  i, (double)midMv, (double)got, (double)midLiters);
    }
  }
  check(interpOk, "interpolacao linear por trechos entre pontos adjacentes");

  // 3) Trecho 0..200 mm: usa os TRES pontos reais, sem piso artificial.
  check(near(volume::litersForMilliVolts(114.0f), 4152.0, 0.01) &&
            near(volume::litersForMilliVolts(117.0f),
                 (117.0 - 106.46) / (114.00 - 106.46) * 4152.0, 0.5),
        "trecho 0..200 mm interpolado com 0/100/200 mm (sem volume minimo fixo)");

  // 4) Abaixo do primeiro ponto -> zero (fundo da curva).
  check(volume::litersForMilliVolts(0.0f) == 0.0f &&
            volume::litersForMilliVolts(50.0f) == 0.0f &&
            volume::litersFromMilliVolts(106.0f) == 0.0f &&
            volume::compute(0, 0.0f).liters == 0.0f,
        "abaixo de 106,46 mV: volume limitado a zero");

  // 5) Acima do ultimo ponto: a CURVA nao extrapola (41150/41520 mantidos).
  check(near(volume::litersForMilliVolts(1100.0), 41520.0, 0.01) &&
            near(volume::litersForMilliVolts(3300.0), 41520.0, 0.01),
        "acima de 1092,52 mV: curva satura em 41.520 L, sem extrapolacao");

  // 6) Limite OPERACIONAL de 30.000 L aplicado sobre a curva.
  check(near(volume::litersFromMilliVolts(1092.52), 30000.0, 0.01) &&
            near(volume::litersFromMilliVolts(3300.0), 30000.0, 0.01),
        "limite operacional de 30.000 L (a curva continua em 41.520 L)");
  check(volume::litersFromMilliVolts(1000.0f) < volume::kMaxOperationalLiters &&
            near(volume::litersFromMilliVolts(1000.0f),
                 volume::litersForMilliVolts(1000.0f), 0.01),
        "abaixo do teto o volume passa sem corte (curva = operacional)");
  // O teto entra em vigor na tensao em que a curva alcanca o limite operacional
  // (30.000 L = ~785,8 mV, ~722 mm): abaixo dela o volume passa, acima satura.
  const float capMv = volume::milliVoltsForLiters(volume::kMaxOperationalLiters);
  check(volume::litersFromMilliVolts(capMv - 2.0f) < volume::kMaxOperationalLiters &&
            volume::litersFromMilliVolts(capMv + 2.0f) == volume::kMaxOperationalLiters,
        "o teto entra em vigor em ~785,8 mV (~722 mm)");

  // 7) Inverso da curva (usado pelo simulador) nos 11 pontos.
  bool inverseOk = true;
  for (size_t i = 0; i < volume::kCalPointCount; ++i) {
    const volume::CalPoint &p = volume::kCalPoints[i];
    const float got = volume::milliVoltsForLiters(p.liters);
    if (!near(got, p.mv, 0.01)) {
      inverseOk = false;
      std::printf("        inverso do ponto %2zu: %.1f L -> %.2f mV (esperado %.2f mV)\n",
                  i, (double)p.liters, (double)got, (double)p.mv);
    }
  }
  check(inverseOk, "milliVoltsForLiters e' o inverso da curva nos 11 pontos");

  // 8) Simulador: nivel geometrico -> contagem do ADC -> mV -> litros.
  //    O erro e' o de quantizacao do ADC de 10 bits (1 contagem = 3,23 mV), que
  //    na faixa de 0..100 mm vale ~1.780 L por contagem - o pior caso da curva.
  std::printf("        nivel -> ADC -> litros (erro de quantizacao do ADC)\n");
  bool simOk = true;
  double worstSim = 0.0;
  for (int level = 0; level <= 1000; level += 100) {
    const float adc = volume::levelMmToAdc((float)level);
    const uint16_t counts = static_cast<uint16_t>(adc + 0.5f);
    const volume::Measurement m =
        volume::compute(counts, volume::milliVoltsFromAdc(counts));
    // Acima do teto o volume satura DE PROPOSITO: o esperado geometrico e
    // limitado ao teto, senao o erro mediria o clamp e nao o ADC.
    const double expected = std::fmin((double)level * 41.52,
                                      (double)volume::kMaxOperationalLiters);
    const double error = (double)m.liters - expected;
    if (std::fabs(error) > worstSim) {
      worstSim = std::fabs(error);
    }
    if (std::fabs(error) > 1900.0) {
      simOk = false;
    }
    std::printf("        %4d mm -> ADC %3u -> %8.1f L (esperado %8.1f L, dif %+7.1f L)\n",
                level, static_cast<unsigned>(counts), (double)m.liters,
                expected, error);
  }
  std::printf("        maior erro de quantizacao: %.1f L\n", worstSim);
  check(simOk, "simulador reproduz o nivel dentro do erro do ADC (< 1.900 L)");

  std::printf("\n== referencia historica: cadeia antiga no mesmo ponto de tensao ==\n");
  std::printf("        (a cadeia linear antiga nao participa da conversao; a comparacao\n");
  std::printf("         documenta o tamanho da correcao aplicada pela curva nova)\n");
  double worstCurve = 0.0;
  for (size_t i = 0; i < volume::kCalPointCount; ++i) {
    const volume::CalPoint &p = volume::kCalPoints[i];
    const int adc =
        static_cast<int>(p.mv * (volume::kAdcMaxCounts / (volume::kAdcReferenceV * 1000.0f)) + 0.5f);
    const long legacy = originalLiters(adc);
    const double delta = (double)p.liters - (double)legacy;
    if (std::fabs(delta) > worstCurve) {
      worstCurve = std::fabs(delta);
    }
    std::printf("        %7.2f mV (ADC %3d): curva=%8.1f L   antiga=%8ld L   dif=%+8.1f L\n",
                (double)p.mv, adc, (double)p.liters, legacy, delta);
  }
  std::printf("        maior correcao: %.1f L\n", worstCurve);

  // -------------------------------------------------------------------------
  //  Alertas: referencia de 100% e percentuais configurados (Etapa 7)
  // -------------------------------------------------------------------------
  std::printf("\n== alertas: referencia de 100%% e percentuais ==\n");

  check(near(alerts::maxReferenceLiters(), 30000.0, 1e-3),
        "referencia de 100% = 30.000 L (volume maximo do reservatorio, D28)");

  alerts::Config cfg;
  cfg.riskPct = 60;
  cfg.criticalPct = 30;
  cfg.histPct = 5;
  check(alerts::validate(cfg) == alerts::ConfigError::OK,
        "limites de fabrica 60/30/5 continuam validos");
  check(near(alerts::enterRiskLiters(cfg), 18000.0, 1e-3) &&
            near(alerts::enterCriticalLiters(cfg), 9000.0, 1e-3),
        "atencao 60% -> 18.000 L | critico 30% -> 9.000 L");
  check(near(alerts::recoverRiskLiters(cfg), 19500.0, 1e-3) &&
            near(alerts::recoverCriticalLiters(cfg), 10500.0, 1e-3),
        "recuperacao: 65% -> 19.500 L | 35% -> 10.500 L");

  // Percentuais preservados na persistencia (registro WCFG de 32 B).
  uint8_t raw[alerts::RECORD_SIZE] = {0};
  alerts::Persisted saved;
  saved.config = cfg;
  saved.level = alerts::Level::RISK;
  saved.pendingCount = 1;
  saved.pendingEvent[0] = alerts::Event::RISK_ENTERED;
  saved.pendingVolumeL[0] = 23456.0f;
  alerts::encodeRecord(raw, saved, 42u);

  alerts::Persisted loaded;
  const bool decoded = alerts::decodeRecord(raw, loaded);
  check(decoded && alerts::sameConfig(loaded.config, cfg) &&
            loaded.level == alerts::Level::RISK,
        "percentuais 60/30/5 sobrevivem ao registro persistido, intactos");
  check(near(alerts::enterRiskLiters(loaded.config), 18000.0, 1e-3) &&
            near(alerts::enterCriticalLiters(loaded.config), 9000.0, 1e-3),
        "litros recalculados com a referencia nova usando os percentuais lidos");

  // Outro conjunto: os litros acompanham o percentual configurado.
  alerts::Config other;
  other.riskPct = 50;
  other.criticalPct = 25;
  other.histPct = 10;
  check(alerts::validate(other) == alerts::ConfigError::OK &&
            near(alerts::enterRiskLiters(other), 15000.0, 1e-3) &&
            near(alerts::enterCriticalLiters(other), 7500.0, 1e-3) &&
            near(alerts::recoverRiskLiters(other), 18000.0, 1e-3) &&
            other.riskPct == 50 && other.criticalPct == 25 && other.histPct == 10,
        "50/25/10 -> 15.000/7.500/18.000 L, percentuais preservados");

  // Transicoes com a referencia de 30.000 L (mesmas regras de histerese).
  alerts::Level level = alerts::Level::NORMAL;
  check(alerts::step(level, cfg, 18001.0f) == alerts::Event::NONE &&
            level == alerts::Level::NORMAL,
        "18.001 L: continua NORMAL");
  check(alerts::step(level, cfg, 18000.0f) == alerts::Event::RISK_ENTERED,
        "18.000 L (60%): atinge a atencao");
  check(alerts::step(level, cfg, 9000.0f) == alerts::Event::CRITICAL_ENTERED,
        "9.000 L (30%): atinge o critico");
  check(alerts::step(level, cfg, 10500.0f) == alerts::Event::CRITICAL_RECOVERED,
        "10.500 L (35%): recupera do critico");
  check(alerts::step(level, cfg, 19500.0f) == alerts::Event::RISK_RECOVERED,
        "19.500 L (65%): recupera da atencao");
  check(level == alerts::Level::NORMAL, "estado volta a NORMAL no fim do ciclo");

  // -------------------------------------------------------------------------
  //  /status: linha de rede Wi-Fi imediatamente antes da versao
  // -------------------------------------------------------------------------
  std::printf("\n== /status: linha de rede wi-fi ==\n");

  TelegramStatusData status;
  status.hasVolume = true;
  status.volumeL = 37368.0f;
  status.hasLevel = true;
  status.level = alerts::Level::NORMAL;
  status.hasRate = true;
  status.rateLpm = -1234.0f;
  status.hasToday = true;
  status.todayMinL = 29064.0f;
  status.todayMaxL = 41520.0f;
  status.hasYesterday = true;
  status.hasLast7 = true;
  status.hasLast30 = true;
  status.yesterdayMinL = 29064.0f;
  status.yesterdayMaxL = 41520.0f;
  status.last7MinL = 29064.0f;
  status.last7MaxL = 41520.0f;
  status.last30MinL = 29064.0f;
  status.last30MaxL = 41520.0f;
  std::snprintf(status.wifiSsid, sizeof(status.wifiSsid), "%s", "Bavi_NET_2G");
  status.wifiRssi = -67;

  char wifi[80];
  formatWifiLine(status, wifi, sizeof(wifi));
  check(std::strcmp(wifi, "\nRede wi-fi: Bavi_NET_2G   RSSI: -67 dBm") == 0,
        "conectado: \"\\nRede wi-fi: <SSID>   RSSI: -yy dBm\"");

  TelegramStatusData noWifi;
  formatWifiLine(noWifi, wifi, sizeof(wifi));
  check(std::strcmp(wifi, "\nRede wi-fi: sem conex\u00e3o") == 0 ||
            std::strcmp(wifi, "\nRede wi-fi: sem conexao") == 0,
        "sem conexao: linha fixa, sem RSSI");

  char message[TG_MESSAGE_MAX];
  buildStatusMessage(status, "2.1.4", 3u * 86400u + 4u * 3600u + 5u * 60u, message,
                     sizeof(message));
  check(std::strstr(message, "RSSI: -67 dBm\nVers\u00e3o: 2.1.4") != nullptr,
        "a linha de rede fica imediatamente antes da linha de versao");
  check(std::strstr(message, "Firmware") == nullptr,
        "o termo antigo (Firmware) nao aparece mais no /status");

  // Pior caso: quatro periodos com 5 digitos, volume maximo, taxa de 4 digitos,
  // SSID de 32 caracteres, RSSI -100, uptime maximo E a linha de reinicios com
  // contador de 5 digitos, a causa mais longa e heap de 3 digitos. O espelho em
  // Python mede o mesmo cenario contra TG_MESSAGE_MAX.
  TelegramStatusData widest = status;
  widest.volumeL = 41520.0f;
  widest.level = alerts::Level::CRITICAL;
  widest.rateLpm = -9999.0f;
  std::snprintf(widest.wifiSsid, sizeof(widest.wifiSsid), "%s",
                "ABCDEFGHIJKLMNOPQRSTUVWXYZ012345");
  widest.wifiRssi = -100;
  widest.hasRebootInfo = true;
  widest.bootCount = 99999;
  widest.bootReason = BOOT_REASON_INT_WATCHDOG;
  widest.previousRun.valid = true;
  widest.previousRun.uptimeS = 0xFFFFFFFFu;
  widest.previousRun.freeHeap = 131072;     // 128k
  widest.previousRun.minFreeHeap = 131072;  // 128k
  widest.romReset.cpu0 = 255;
  widest.romReset.cpu1 = 255;
  char widestMessage[TG_MESSAGE_MAX];
  buildStatusMessage(widest, "9.9.9", 0xFFFFFFFFu, widestMessage,
                     sizeof(widestMessage));
  std::printf("        /status no pior caso: %u de %u bytes\n",
              static_cast<unsigned>(std::strlen(widestMessage)),
              static_cast<unsigned>(TG_MESSAGE_MAX));
  check(std::strlen(widestMessage) < TG_MESSAGE_MAX,
        "/status do pior caso cabe em TG_MESSAGE_MAX");

  TelegramStatusData empty;
  char emptyMessage[TG_MESSAGE_MAX];
  buildStatusMessage(empty, "9.9.9", 60u, emptyMessage, sizeof(emptyMessage));
  check(std::strstr(emptyMessage,
                    "Rede wi-fi: sem conex\u00e3o\nVers\u00e3o: 9.9.9") != nullptr,
        "sem conexao e sem leitura: a linha continua antes da versao");

  // Tabela de periodos: rotulo com 8 colunas. "Período" tem 7 caracteres mas 8
  // bytes em UTF-8 - por isso o literal do cabecalho leva um espaco proprio.
  char row[40];
  formatStatusRow("Hoje", true, 21047.0f, 30000.0f, row, sizeof(row));
  check(std::strcmp(row, "Hoje    | 21.047 | 30.000 |") == 0,
        "tabela: rotulo com 8 colunas e valores com 7");
  formatStatusRow("30 dias", true, 1850.0f, 41520.0f, row, sizeof(row));
  check(std::strcmp(row, "30 dias |  1.850 | 41.520 |") == 0,
        "tabela: '30 dias' alinhado e o maior volume da curva (41.520 L)");

  TelegramStatusData tableData;
  tableData.hasToday = true;
  tableData.todayMinL = 21047.0f;
  tableData.todayMaxL = 30000.0f;
  tableData.hasYesterday = true;
  tableData.yesterdayMinL = 1850.0f;
  tableData.yesterdayMaxL = 37383.0f;
  tableData.hasLast7 = true;
  tableData.last7MinL = 1850.0f;
  tableData.last7MaxL = 41520.0f;
  tableData.hasLast30 = true;
  tableData.last30MinL = 1850.0f;
  tableData.last30MaxL = 41520.0f;
  char table[224];
  formatStatusTable(tableData, table, sizeof(table));
  check(std::strstr(table,
                    "<pre>Per\u00edodo |    M\u00edn |    M\u00e1x |\n"
                    "--------|--------|--------|\n") == table,
        "tabela: cabecalho e separador com 8+8+8 colunas");
  check(std::strstr(table, "\n30 dias |  1.850 | 41.520 |</pre>") != nullptr,
        "tabela: ultima linha alinhada");
  std::printf("        tabela: %u de %u bytes\n",
              static_cast<unsigned>(std::strlen(table)), 224u);

  // -------------------------------------------------------------------------
  //  /w: limites vigentes (titulo em negrito, alinhamento por espacos e o
  //  volume em digitos-emoji no fim)
  // -------------------------------------------------------------------------
  std::printf("\n== /w: limites e estado ==\n");

  char warnings[TG_MESSAGE_MAX];
  buildWarningsMessage(cfg, alerts::Level::NORMAL, 29998.0f, true, warnings,
                       sizeof(warnings));
  check(std::strstr(warnings, "<b>Alertas de n\u00edvel</b>\n") == warnings,
        "/w comeca com o titulo em negrito");
  check(std::strstr(warnings, "Refer\u00eancia:  100% = 30.000 L\n") != nullptr,
        "/w: referencia com dois espacos (100% = 30.000 L)");
  check(std::strstr(warnings, "Aten\u00e7\u00e3o: \u26a0\ufe0f 60% = 18.000 L\n") != nullptr,
        "/w: linha de atencao (emoji + percentual + litros)");
  check(std::strstr(warnings,
                    "Cr\u00edtico:    \u203c\ufe0f  30% = 9.000 L\n") != nullptr,
        "/w: linha critica alinhada por espacos");
  check(std::strstr(warnings, "Margem retorno: 5 pontos %\n") != nullptr,
        "/w: margem de retorno em pontos percentuais");
  check(std::strstr(warnings, "Volume atual:  \u2705 <b>NORMAL</b>\n\n") != nullptr,
        "/w: estado atual seguido da linha em branco");
  std::printf("        /w: %u de %u bytes\n",
              static_cast<unsigned>(std::strlen(warnings)),
              static_cast<unsigned>(TG_MESSAGE_MAX));
  check(std::strlen(warnings) < TG_MESSAGE_MAX, "/w cabe em TG_MESSAGE_MAX");

  char warningsSemLeitura[TG_MESSAGE_MAX];
  buildWarningsMessage(cfg, alerts::Level::NORMAL, 0.0f, false,
                       warningsSemLeitura, sizeof(warningsSemLeitura));
  check(std::strstr(warningsSemLeitura, "Volume atual:  sem leitura") != nullptr &&
            std::strstr(warningsSemLeitura, "\n\n") == nullptr,
        "/w sem leitura: linha final unica, sem bloco de digitos");

  char warningsApplied[TG_MESSAGE_MAX];
  buildWarningsAppliedMessage(cfg, alerts::Level::NORMAL, 29998.0f, true,
                              warningsApplied, sizeof(warningsApplied));
  check(std::strstr(warningsApplied, "Limites atualizados.\n") == warningsApplied &&
            std::strstr(warningsApplied, "Alertas de n\u00edvel") == nullptr,
        "/w a c m: mesmo bloco de limites, sem o titulo");

  // -------------------------------------------------------------------------
  //  /h: a lista tem TODOS os comandos, inclusive os irreversiveis
  // -------------------------------------------------------------------------
  std::printf("\n== /h: lista de comandos ==\n");

  char help[TG_MESSAGE_MAX];
  buildHelpMessage(help, sizeof(help));
  check(std::strstr(help, "<b>Comandos dispon\u00edveis</b>\n"
                          "\n"
                          "<u>Operacionais:</u>\n") == help,
        "/h: titulo em negrito e subtitulo Operacionais sublinhado");
  check(std::strstr(help, "\n\n<u>Administrativos:</u>\n") != nullptr,
        "/h: Administrativos em bloco proprio, sublinhado");
  check(std::strstr(help, "\n/reboot - ") != nullptr,
        "/h: /reboot em linha propria, com descricao");
  check(std::strstr(help, "\n/ota [force] - instala uma nova vers\u00e3o") !=
            nullptr,
        "/h: /ota com a opcao force na propria linha");

  const char *helpCommands[] = {"/help", "/status", "/warnings", "/reboot",
                                "/ota", "/reset"};
  bool helpOk = true;
  for (const char *command : helpCommands) {
    if (std::strstr(help, command) == nullptr) {
      helpOk = false;
      std::printf("        faltou no /h: %s\n", command);
    }
  }
  check(helpOk, "/h lista os seis comandos (com /h, /s e /w como abreviacoes)");
  check(std::strstr(help, "com a op\u00e7\u00e3o force") != nullptr &&
            std::strstr(help, "com a op\u00e7\u00e3o all") != nullptr,
        "/h documenta /ota force e /reset all nas continuacoes");

  // Recuo: o Telegram colapsa espacos ASCII fora de <pre>, entao o /h usa NBSP.
  // Confere a CONTAGEM de NBSP antes de cada linha recuada.
  auto nbspIndent = [&help](const char *line) {
    const char *found = std::strstr(help, line);
    if (found == nullptr || found == help) {
      return -1;
    }
    int count = 0;
    const char *p = found - 1;
    while (p >= help && static_cast<unsigned char>(*p) == 0xA0) {
      ++count;
      --p;
    }
    return count;
  };
  check(nbspIndent("[a] = aten\u00e7\u00e3o (1 a 100)") == 4 &&
            nbspIndent("[c] = cr\u00edtico (1 a 100)") == 4 &&
            nbspIndent("[m] = margem de retorno (1 a 100)") == 4 &&
            nbspIndent("ex.: /w 30 20 5") == 4,
        "/h: sub-linhas do /w recuadas em 4 NBSP (recuo sobrevive ao Telegram)");
  check(nbspIndent("ou a que estiver publicada (com a op\u00e7\u00e3o force)") ==
                15 &&
            nbspIndent("ou todos os dados (com a op\u00e7\u00e3o all)") == 15,
        "/h: continuacoes de /ota e /reset recuadas em 15 NBSP");
  std::printf("        /h: %u de %u bytes\n",
              static_cast<unsigned>(std::strlen(help)),
              static_cast<unsigned>(TG_MESSAGE_MAX));
  check(std::strlen(help) < TG_MESSAGE_MAX, "/h cabe em TG_MESSAGE_MAX");

  // -------------------------------------------------------------------------
  //  /ota force: parser, regra de aceitacao e mensagens
  // -------------------------------------------------------------------------
  std::printf("\n== /ota force ==\n");

  char normalized[64];
  check(parseTgCommand("/ota", normalized, sizeof(normalized)) ==
            TgCommand::Ota,
        "parser: /ota continua sendo o comando normal");
  check(parseTgCommand("/ota force", normalized, sizeof(normalized)) ==
            TgCommand::OtaForce,
        "parser: /ota force e' aceito");
  check(parseTgCommand("/OTA FORCE", normalized, sizeof(normalized)) ==
            TgCommand::OtaForce,
        "parser: /OTA FORCE (maiusculas) tambem e' aceito");
  check(parseTgCommand("/ota forc", normalized, sizeof(normalized)) ==
                TgCommand::None &&
            parseTgCommand("/ota force 2", normalized, sizeof(normalized)) ==
                TgCommand::None &&
            parseTgCommand("/ota 1", normalized, sizeof(normalized)) ==
                TgCommand::None,
        "parser: argumento diferente de force invalida o comando");

  check(ota_version::shouldInstall("2.2.7", "2.2.6", false) &&
            !ota_version::shouldInstall("2.2.6", "2.2.6", false) &&
            !ota_version::shouldInstall("2.2.5", "2.2.6", false),
        "sem force: so' a versao estritamente posterior e' instalada");
  check(ota_version::shouldInstall("2.2.6", "2.2.6", true) &&
            ota_version::shouldInstall("2.2.5", "2.2.6", true) &&
            ota_version::shouldInstall("2.2.7", "2.2.6", true),
        "com force: igual, anterior ou posterior sao instaladas");
  check(!ota_version::shouldInstall("2.2", "2.2.6", true) &&
            !ota_version::shouldInstall("v2.2.6-rc1", "2.2.6", true) &&
            !ota_version::shouldInstall("", "2.2.6", true),
        "force nao aceita tag invalida (formato/sufixo)");

  char forced[TG_MESSAGE_MAX];
  buildOtaForcedMessage("2.2.7", "2.2.6", 1057789u, forced, sizeof(forced));
  check(std::strstr(forced, "Instala\u00e7\u00e3o for\u00e7ada: 2.2.7\n") ==
                forced &&
            std::strstr(forced, "Instalada: 2.2.6") != nullptr &&
            std::strstr(forced, "Reiniciando para instalar.") != nullptr,
        "/ota force: a mensagem diz que a instalacao e' forcada");
  std::printf("        /ota force: %u de %u bytes\n",
              static_cast<unsigned>(std::strlen(forced)),
              static_cast<unsigned>(TG_MESSAGE_MAX));
  check(std::strlen(forced) < TG_MESSAGE_MAX,
        "/ota force cabe em TG_MESSAGE_MAX");

  buildOtaForceRefusedMessage(forced, sizeof(forced));
  check(std::strstr(forced, "Instala\u00e7\u00e3o for\u00e7ada recusada") ==
                forced &&
            std::strstr(forced, "continua em opera") != nullptr,
        "/ota force: recusa por rascunho/pre-lancamento tem texto proprio");

  // -------------------------------------------------------------------------
  //  /reset: dois passos, dois escopos
  // -------------------------------------------------------------------------
  std::printf("\n== /reset ==\n");

  check(parseTgCommand("/reset", normalized, sizeof(normalized)) ==
            TgCommand::Reset,
        "parser: /reset e' aceito");
  check(parseTgCommand("/reset all", normalized, sizeof(normalized)) ==
                TgCommand::Reset &&
            std::strcmp(tgArgsOf(normalized), "all") == 0,
        "parser: /reset all chega como comando Reset com argumento \"all\"");
  check(parseTgCommand("/reset ok", normalized, sizeof(normalized)) ==
                TgCommand::Reset &&
            std::strcmp(tgArgsOf(normalized), "ok") == 0,
        "parser: /reset ok chega como comando Reset com argumento \"ok\"");
  check(parseTgCommand("/RESET OK", normalized, sizeof(normalized)) ==
                TgCommand::Reset &&
            std::strcmp(tgArgsOf(normalized), "ok") == 0,
        "parser: /RESET OK (maiusculas) tambem e' aceito");

  check(parseResetArgs("") == ResetParse::HIST &&
            parseResetArgs("all") == ResetParse::ALL &&
            parseResetArgs("ok") == ResetParse::CONFIRM,
        "argumentos: vazio = historico, all = fabrica, ok = confirma");
  check(parseResetArgs("tudo") == ResetParse::INVALID &&
            parseResetArgs("all ok") == ResetParse::INVALID &&
            parseResetArgs("okay") == ResetParse::INVALID,
        "argumentos desconhecidos nao armam nem confirmam nada");

  char resetMessage[TG_MESSAGE_MAX];
  buildResetAskMessage(false, resetMessage, sizeof(resetMessage));
  check(std::strstr(resetMessage, "Confirmar o reset do hist\u00f3rico?") ==
                resetMessage &&
            std::strstr(resetMessage, "/reset ok em at\u00e9 2 min") != nullptr &&
            std::strstr(resetMessage, "7 e 30 dias") != nullptr,
        "/reset: pedido de confirmacao (historico) com prazo de 2 min");
  buildResetAskMessage(true, resetMessage, sizeof(resetMessage));
  check(std::strstr(resetMessage, "reset de f\u00e1brica") != nullptr &&
            std::strstr(resetMessage, "volta a NORMAL") != nullptr &&
            std::strstr(resetMessage, "limites configurados") != nullptr,
        "/reset all: confirma que limites e fila sao mantidos");

  buildResetDoneMessage(false, 12, resetMessage, sizeof(resetMessage));
  check(std::strstr(resetMessage, "Hist\u00f3rico apagado (12 dias)") ==
                resetMessage,
        "/reset: resposta informa quantos dias foram apagados");
  buildResetDoneMessage(true, 0, resetMessage, sizeof(resetMessage));
  check(std::strstr(resetMessage, "Reset de f\u00e1brica conclu\u00eddo") ==
                resetMessage &&
            std::strstr(resetMessage, "Alertas voltaram a NORMAL") != nullptr,
        "/reset all: resposta propria, citando os alertas");

  buildResetExpiredMessage(resetMessage, sizeof(resetMessage));
  check(std::strstr(resetMessage,
                    "Nenhum reset aguardando confirma\u00e7\u00e3o") ==
                resetMessage &&
            std::strstr(resetMessage, "/reset ok") != nullptr,
        "/reset ok sem pedido: nada e' apagado e o uso e' explicado");
  buildResetUsageMessage(resetMessage, sizeof(resetMessage));
  check(std::strstr(resetMessage, "Uso: /reset") == resetMessage,
        "/reset com argumento invalido: mensagem de uso");
  buildResetFailedMessage("LittleFS indispon\u00edvel", resetMessage,
                          sizeof(resetMessage));
  check(std::strstr(resetMessage, "Falha ao apagar o hist\u00f3rico: ") ==
                resetMessage &&
            std::strstr(resetMessage, "LittleFS indispon\u00edvel") != nullptr,
        "/reset com LittleFS fora: falha explicita, sem reboot");
  std::printf("        /reset: %u de %u bytes (pedido de fabrica)\n",
              static_cast<unsigned>(std::strlen(resetMessage)),
              static_cast<unsigned>(TG_MESSAGE_MAX));
  check(std::strlen(resetMessage) < TG_MESSAGE_MAX,
        "/reset cabe em TG_MESSAGE_MAX");

  check(std::strstr(help, "\n/reset [all] - apaga m\u00ednimos e m\u00e1ximos") !=
            nullptr,
        "/h documenta o /reset com a opcao all");

  // -------------------------------------------------------------------------
  //  Aviso de boot: tres linhas, sem volume
  // -------------------------------------------------------------------------
  std::printf("\n== aviso de boot ==\n");

  // Codigo cru do RTC usado nos testes: 15 = RTCWDT_BROWN_OUT_RESET no CPU0 e
  // 14 = EXT_CPU_RESET no CPU1 (o par tipico de um corte de energia).
  RomResetCodes rom;
  rom.cpu0 = 15;
  rom.cpu1 = 14;

  char bootNotice[TG_MESSAGE_MAX];
  buildBootMessage(BOOT_REASON_SOFTWARE_RESTART, "2.2.2", LastRun(), rom,
                   bootNotice, sizeof(bootNotice));
  check(std::strstr(bootNotice, "Reiniciado.\nMotivo: ") == bootNotice,
        "/boot: Reiniciado. e o motivo nas duas primeiras linhas");
  check(std::strstr(bootNotice, "\nVersão: 2.2.2") != nullptr,
        "/boot: versao na terceira linha");
  check(std::strstr(bootNotice, "Volume") == nullptr,
        "/boot: sem linha de volume");
  check(std::strstr(bootNotice, "\n\n") == nullptr,
        "/boot: sem bloco de digitos");
  std::printf("        /boot: %u de %u bytes\n",
              static_cast<unsigned>(std::strlen(bootNotice)),
              static_cast<unsigned>(TG_MESSAGE_MAX));

  char bootNote[TG_MESSAGE_MAX];
  buildBootMessage(BOOT_REASON_SOFTWARE_RESTART, "2.2.2", LastRun(), rom,
                   bootNote, sizeof(bootNote), "OTA: não atualizado (x)");
  check(std::strstr(bootNote, "\nOTA: não atualizado") != nullptr,
        "/boot: nota do /ota entra depois da versao");

  // -------------------------------------------------------------------------
  //  Diagnostico de reinicios: causa do reset (D20) e execucao anterior (D21)
  // -------------------------------------------------------------------------
  std::printf("\n== diagnostico de reinicios ==\n");

  check(classifyResetCause(ResetCause::POWER_ON, false) ==
                BOOT_REASON_POWER_ON &&
            classifyResetCause(ResetCause::EXT_PIN, false) ==
                BOOT_REASON_EXTERNAL_SYSTEM &&
            classifyResetCause(ResetCause::SOFTWARE, false) ==
                BOOT_REASON_SOFTWARE_RESTART &&
            classifyResetCause(ResetCause::PANIC, false) ==
                BOOT_REASON_EXCEPTION &&
            classifyResetCause(ResetCause::DEEP_SLEEP, false) ==
                BOOT_REASON_DEEP_SLEEP,
        "causas basicas do reset classificadas pela tabela pura");

  check(classifyResetCause(ResetCause::TASK_WDT, false) ==
                BOOT_REASON_TASK_WATCHDOG &&
            classifyResetCause(ResetCause::INT_WDT, false) ==
                BOOT_REASON_INT_WATCHDOG &&
            classifyResetCause(ResetCause::WDT, false) ==
                BOOT_REASON_HARDWARE_WATCHDOG,
        "os tres watchdogs tem motivos distintos (D20)");
  check(std::strcmp(bootReasonDescription(BOOT_REASON_TASK_WATCHDOG),
                    "Watchdog de tarefa") == 0 &&
            std::strcmp(bootReasonDescription(BOOT_REASON_INT_WATCHDOG),
                        "Watchdog de interrup\u00e7\u00e3o") == 0 &&
            std::strcmp(bootReasonDescription(BOOT_REASON_HARDWARE_WATCHDOG),
                        "Watchdog de hardware") == 0,
        "textos dos tres watchdogs tambem distintos");
  check(classifyResetCause(ResetCause::BROWNOUT, false) ==
                BOOT_REASON_BROWNOUT &&
            std::strcmp(bootReasonDescription(BOOT_REASON_BROWNOUT),
                        "Queda de tens\u00e3o") == 0,
        "brownout deixa de cair em \"Desconhecido\" (D8)");
  check(classifyResetCause(ResetCause::UNKNOWN, false) ==
                BOOT_REASON_UNKNOWN &&
            classifyResetCause(ResetCause::SDIO, false) == BOOT_REASON_UNKNOWN,
        "SDIO/desconhecido nao recebem rotulo inventado");

  bool otaWins = true;
  for (uint8_t raw = 0; raw <= 10; ++raw) {
    if (classifyResetCause(static_cast<ResetCause>(raw), true) !=
        BOOT_REASON_OTA) {
      otaWins = false;
    }
  }
  check(otaWins, "marca de OTA tem prioridade sobre qualquer causa do reset");

  LastRun ran;
  ran.valid = true;
  ran.uptimeS = 4u * 3600u + 12u * 60u;
  ran.freeHeap = 86016;     // 84k
  ran.minFreeHeap = 21504;  // 21k
  ran.rssi = -67;

  char bootWithRun[TG_MESSAGE_MAX];
  buildBootMessage(BOOT_REASON_TASK_WATCHDOG, "2.2.2", ran, rom, bootWithRun,
                   sizeof(bootWithRun));
  check(std::strstr(bootWithRun,
                    "Motivo: Watchdog de tarefa\n"
                    "Vers\u00e3o: 2.2.2\n"
                    "\n"
                    "<blockquote>Rodou 4h 12m | heap 84k (m\u00edn 21k) | "
                    "RSSI -67 dBm\n"
                    "RTC 15/14</blockquote>") != nullptr,
        "/boot: diagnostico ao final, em bloco, com o codigo cru do RTC");
  check(std::strstr(bootWithRun, "Volume") == nullptr,
        "/boot: o diagnostico nao trouxe o volume de volta");
  std::printf("        /boot com diagnostico: %u de %u bytes\n",
              static_cast<unsigned>(std::strlen(bootWithRun)),
              static_cast<unsigned>(TG_MESSAGE_MAX));

  LastRun noRssi = ran;
  noRssi.rssi = 0;
  char bootNoRssi[TG_MESSAGE_MAX];
  buildBootMessage(BOOT_REASON_POWER_ON, "2.2.2", noRssi, rom, bootNoRssi,
                   sizeof(bootNoRssi));
  check(std::strstr(bootNoRssi, "Rodou 4h 12m | heap 84k (m\u00edn 21k)\n"
                                "RTC 15/14</blockquote>") != nullptr &&
            std::strstr(bootNoRssi, "RSSI") == nullptr,
        "/boot: sem Wi-Fi no checkpoint o bloco termina no heap + RTC");

  // Sem checkpoint (primeiro boot depois de gravar a imagem) o bloco fica so
  // com o codigo do RTC - o diagnostico continua existindo.
  char bootNoRun[TG_MESSAGE_MAX];
  buildBootMessage(BOOT_REASON_HARDWARE_WATCHDOG, "2.2.2", LastRun(), rom,
                   bootNoRun, sizeof(bootNoRun));
  check(std::strstr(bootNoRun, "\n\n<blockquote>RTC 15/14</blockquote>") !=
            nullptr,
        "/boot: sem checkpoint o bloco traz so o codigo do RTC");

  // D22: reinicio pedido pelo operador nao leva diagnostico.
  check(bootReasonIsExpected(BOOT_REASON_SOFTWARE_RESTART) &&
            bootReasonIsExpected(BOOT_REASON_OTA) &&
            !bootReasonIsExpected(BOOT_REASON_POWER_ON) &&
            !bootReasonIsExpected(BOOT_REASON_HARDWARE_WATCHDOG) &&
            !bootReasonIsExpected(BOOT_REASON_TASK_WATCHDOG) &&
            !bootReasonIsExpected(BOOT_REASON_INT_WATCHDOG) &&
            !bootReasonIsExpected(BOOT_REASON_BROWNOUT) &&
            !bootReasonIsExpected(BOOT_REASON_EXCEPTION),
        "so /reboot e /ota sao reinicios esperados");

  char bootRequested[TG_MESSAGE_MAX];
  buildBootMessage(BOOT_REASON_SOFTWARE_RESTART, "2.2.2", ran, rom,
                   bootRequested, sizeof(bootRequested));
  check(std::strcmp(bootRequested,
                    "Reiniciado.\n"
                    "Motivo: Rein\u00edcio (/reboot)\n"
                    "Vers\u00e3o: 2.2.2") == 0,
        "/reboot: o aviso termina na versao, sem diagnostico");
  buildBootMessage(BOOT_REASON_OTA, "2.2.2", ran, rom, bootRequested,
                   sizeof(bootRequested));
  check(std::strstr(bootRequested, "blockquote") == nullptr &&
            std::strstr(bootRequested, "Rodou") == nullptr &&
            std::strstr(bootRequested, "RTC") == nullptr,
        "/ota: o aviso nao leva diagnostico");

  TelegramStatusData rebootData;
  rebootData.hasRebootInfo = true;
  rebootData.bootCount = 7;
  rebootData.bootReason = BOOT_REASON_TASK_WATCHDOG;
  rebootData.previousRun = ran;
  rebootData.romReset = rom;
  char rebootLine[112];
  formatRebootLine(rebootData, rebootLine, sizeof(rebootLine));
  check(std::strcmp(rebootLine,
                    "Rein\u00edcios: 7 | \u00faltimo: Watchdog de tarefa, "
                    "4h 12m, heap 84k/21k | RTC 15/14") == 0,
        "/status: linha de reinicios com contador, causa, uptime, heap e RTC");

  char statusWithReboot[TG_MESSAGE_MAX];
  buildStatusMessage(rebootData, "2.2.2", 60u, statusWithReboot,
                     sizeof(statusWithReboot));
  check(std::strstr(statusWithReboot, "Uptime: 1m\nRein\u00edcios: 7 | ") !=
            nullptr,
        "/status: a linha de reinicios fecha a mensagem");

  TelegramStatusData rebootNoRun;
  rebootNoRun.hasRebootInfo = true;
  rebootNoRun.bootCount = 1;
  rebootNoRun.bootReason = BOOT_REASON_POWER_ON;
  rebootNoRun.romReset = rom;
  formatRebootLine(rebootNoRun, rebootLine, sizeof(rebootLine));
  check(std::strcmp(rebootLine,
                    "Rein\u00edcios: 1 | \u00faltimo: Energiza\u00e7\u00e3o | "
                    "RTC 15/14") == 0,
        "/status: sem checkpoint a linha traz contador, causa e RTC");

  // D24: em reinicio comandado a linha do /status tambem nao aparece.
  TelegramStatusData requestedData = rebootData;
  requestedData.bootReason = BOOT_REASON_SOFTWARE_RESTART;
  formatRebootLine(requestedData, rebootLine, sizeof(rebootLine));
  check(rebootLine[0] == '\0', "/status: /reboot nao gera linha de reinicios");
  requestedData.bootReason = BOOT_REASON_OTA;
  formatRebootLine(requestedData, rebootLine, sizeof(rebootLine));
  check(rebootLine[0] == '\0', "/status: /ota nao gera linha de reinicios");

  char statusNoReboot[TG_MESSAGE_MAX];
  buildStatusMessage(empty, "9.9.9", 60u, statusNoReboot,
                     sizeof(statusNoReboot));
  check(std::strstr(statusNoReboot, "Rein\u00edcios") == nullptr,
        "/status: sem dados de reinicio nenhuma linha extra aparece");

  std::printf("\n== formato do display (showNumberDec + ponto de milhar) ==\n");
  struct Case {
    long value;
    const char *expected;
  };
  const Case cases[] = {
      {830, "830"},   {1234, "1.234"},   {12345, "12.345"},
      {123456, "123.456"}, {0, "0"},
  };
  bool formatOk = true;
  for (const Case &c : cases) {
    char text[16];
    const uint8_t dots = (c.value < 1000) ? 0 : 0b00100000;
    preview(c.value, dots, text);
    bool same = true;
    for (int i = 0;; ++i) {
      if (c.expected[i] != text[i]) {
        same = (c.expected[i] == '\0' && text[i] == '\0');
        if (same) {
          break;
        }
        formatOk = false;
        break;
      }
      if (c.expected[i] == '\0') {
        break;
      }
    }
    std::printf("        %7ld -> \"%s\" (esperado \"%s\")\n", c.value, text,
                c.expected);
  }
  check(formatOk, "ponto de milhar apenas a partir de 1000 L");

  // -------------------------------------------------------------------------
  //  Politica de publicacao (Etapa 2)
  // -------------------------------------------------------------------------
  std::printf("\n== publish_policy::decide ==\n");

  publish_policy::Input in;
  in.deltaLiters = 100.0f;  // espelho de config.h (TB_PUBLISH_DELTA_LITERS, D27)
  in.heartbeatMs = 3600000UL;
  in.minIntervalMs = 10000UL;
  in.lastPublishMs = 1000;
  in.nowMs = 2000;
  in.lastPublishedL = 1000.0f;
  in.volumeL = 1000.0f;
  in.hasPublished = false;
  in.publishAfterReconnect = false;
  in.sampleValid = false;

  check(publish_policy::decide(in) == publish_policy::Reason::NONE,
        "sem leitura valida: nao publica");

  in.sampleValid = true;
  check(publish_policy::decide(in) == publish_policy::Reason::FIRST,
        "primeira leitura valida: publica (motivo FIRST)");

  in.hasPublished = true;
  check(publish_policy::decide(in) == publish_policy::Reason::NONE,
        "volume igual e heartbeat distante: nao publica");

  in.volumeL = 1099.0f;  // +99 L
  check(publish_policy::decide(in) == publish_policy::Reason::NONE,
        "variacao abaixo do delta (99 L): nao publica");

  in.volumeL = 1100.0f;  // +100 L, mas so 1 s desde a ultima publicacao
  check(publish_policy::decide(in) == publish_policy::Reason::NONE,
        "delta atingido antes do intervalo minimo: espera");

  in.nowMs = 11000;  // 10 s desde a ultima publicacao
  check(publish_policy::decide(in) == publish_policy::Reason::DELTA,
        "delta de 100 L apos o intervalo minimo: publica (motivo DELTA)");

  in.nowMs = 1000UL + 3600000UL;
  in.volumeL = 1000.0f;
  check(publish_policy::decide(in) == publish_policy::Reason::HEARTBEAT,
        "60 min sem mudanca: publica (motivo HEARTBEAT)");

  in.nowMs = 2000;
  in.publishAfterReconnect = true;
  check(publish_policy::decide(in) == publish_policy::Reason::RECONNECT,
        "reconexao: publica imediatamente mesmo sem mudanca");

  // -------------------------------------------------------------------------
  //  Offline: decisao independente do transporte (fila preserva a amostra)
  // -------------------------------------------------------------------------
  std::printf("\n== offline: decisao independente do transporte ==\n");

  Gate gate;
  gate.step(1000, 1000.0f, true);
  check(gate.published == 1 && gate.pending == 0,
        "online: FIRST publica e a fila fica vazia");

  gate.publishAfterReconnect = true;
  check(gate.step(2000, 1000.0f, false) == publish_policy::Reason::RECONNECT,
        "offline: politica decide RECONNECT");
  check(gate.pending == 1 && !gate.publishAfterReconnect,
        "offline: RECONNECT vira 1 registro e nao fica pendente");

  for (int step = 0; step < 39; ++step) {
    gate.step(2250 + 250 * (uint32_t)step, (step % 2) ? 1005.0f : 1000.0f, false);
  }
  check(gate.pending == 1,
        "offline ~10 s sem variacao: nada entra por ciclo de 250 ms");

  gate.step(12000, 1100.0f, false);
  check(gate.pending == 2, "offline: DELTA apos o intervalo minimo enfileira");
  gate.step(12250, 1220.0f, false);
  check(gate.pending == 2, "offline: DELTA antes do intervalo minimo espera");
  gate.step(22000, 1220.0f, false);
  check(gate.pending == 3, "offline: DELTA apos o intervalo enfileira de novo");

  Gate hb;
  hb.step(1000, 500.0f, true);
  hb.publishAfterReconnect = true;
  hb.step(2000, 500.0f, false);
  hb.step(2000UL + 3600000UL, 500.0f, false);
  check(hb.pending == 2 && hb.step(2000UL + 3600000UL, 500.0f, false) ==
                               publish_policy::Reason::NONE,
        "offline: heartbeat enfileira uma vez, sem repetir no ciclo seguinte");

  Gate bad;
  bad.step(1000, 500.0f, true);
  bad.publishAfterReconnect = true;
  bad.appendOk = false;
  bad.step(2000, 500.0f, false);
  check(bad.pending == 0 && bad.publishAfterReconnect && bad.lastPublishMs == 1000,
        "falha de gravacao: nada e criado e o baseline nao avanca");
  bad.appendOk = true;
  bad.step(2250, 500.0f, false);
  check(bad.pending == 1 && !bad.publishAfterReconnect,
        "retentativa: grava uma unica vez e libera o RECONNECT");

  Gate backlog;
  backlog.step(1000, 500.0f, true);
  backlog.publishAfterReconnect = true;
  backlog.step(2000, 500.0f, false);
  backlog.step(22000, 600.0f, false);
  backlog.step(33000, 700.0f, true);
  check(backlog.pending == 3 && backlog.published == 1,
        "reconexao com backlog: leitura nova entra na fila (ordem preservada)");
  backlog.pending = 0;
  backlog.step(45000, 800.0f, true);
  check(backlog.published == 2, "fila vazia: volta a publicar direto");

  Gate boot;
  boot.step(1000, 400.0f, false);
  check(boot.pending == 1 && boot.published == 0,
        "primeira leitura sem conexao: vai para a fila (FIRST)");

  std::printf("\n%s (%d falha(s))\n",
              g_failures == 0 ? "TODOS OS TESTES PASSARAM" : "HOUVE FALHAS",
              g_failures);
  return g_failures == 0 ? 0 : 1;
}

