#include "volume.h"

// ============================================================================
//  Implementacao da curva tensao -> volume
//
//  As constantes de calibracao vivem em volume.h (constexpr, compartilhadas com
//  include/alerts.h e include/config.h). Aqui fica a aplicacao da curva:
//  interpolacao linear por trechos, saturada nas duas extremidades, com o teto
//  operacional aplicado por cima do resultado - sem alterar a tabela.
// ============================================================================
namespace volume {

// Pontos do ensaio de nivel (degraus de 100 mm). A coluna de volume e' o
// volume geometrico de referencia (nivel real x 41,52 L/mm); a coluna de tensao
// e' a equivalente reconstruida pela inversao da formula antiga (ver a ressalva
// em volume.h). Ordem CRESCENTE de mV: a busca por trecho depende disso.
const CalPoint kCalPoints[] = {
    {106.46f,     0.0f},   //    0 mm reais -> tanque vazio
    {114.00f,  4152.0f},   //  100 mm
    {221.21f,  8304.0f},   //  200 mm
    {326.98f, 12456.0f},   //  300 mm
    {435.99f, 16608.0f},   //  400 mm
    {541.03f, 20760.0f},   //  500 mm
    {650.14f, 24912.0f},   //  600 mm
    {761.24f, 29064.0f},   //  700 mm
    {870.20f, 33216.0f},   //  800 mm
    {975.55f, 37368.0f},   //  900 mm
    {1092.52f, 41520.0f},  // 1000 mm -> teto da curva (o teto operacional e' 40.000 L)
};

const size_t kCalPointCount = sizeof(kCalPoints) / sizeof(kCalPoints[0]);

float litersForMilliVolts(float milliVolts) {
  // Abaixo do primeiro ponto o tanque esta no fundo da curva. A comparacao
  // negada tambem absorve NaN (nenhuma leitura valida passa daqui para cima).
  if (!(milliVolts > kCalPoints[0].mv)) {
    return kCalPoints[0].liters;
  }

  for (size_t i = 1; i < kCalPointCount; ++i) {
    if (milliVolts <= kCalPoints[i].mv) {
      const float x0 = kCalPoints[i - 1].mv;
      const float y0 = kCalPoints[i - 1].liters;
      const float x1 = kCalPoints[i].mv;
      const float y1 = kCalPoints[i].liters;
      // Interpolacao linear entre os dois pontos adjacentes do ensaio.
      return y0 + (y1 - y0) * (milliVolts - x0) / (x1 - x0);
    }
  }

  // Acima do ultimo ponto: NAO extrapola. Acima de 1000 mm o ensaio nao tem
  // calibracao, e inventar uma inclinacao ali seria criar dados.
  return kCalPoints[kCalPointCount - 1].liters;
}

float litersFromMilliVolts(float milliVolts) {
  const float liters = litersForMilliVolts(milliVolts);
  return (liters > kMaxOperationalLiters) ? kMaxOperationalLiters : liters;
}

float milliVoltsForLiters(float liters) {
  if (!(liters > kCalPoints[0].liters)) {
    return kCalPoints[0].mv;
  }

  for (size_t i = 1; i < kCalPointCount; ++i) {
    if (liters <= kCalPoints[i].liters) {
      const float y0 = kCalPoints[i - 1].liters;
      const float x0 = kCalPoints[i - 1].mv;
      const float y1 = kCalPoints[i].liters;
      const float x1 = kCalPoints[i].mv;
      return x0 + (x1 - x0) * (liters - y0) / (y1 - y0);
    }
  }

  return kCalPoints[kCalPointCount - 1].mv;
}

Measurement compute(uint16_t adc, float milliVolts) {
  Measurement result;
  result.adc = adc;
  result.milliVolts = milliVolts;
  result.liters = litersFromMilliVolts(milliVolts);
  result.levelMm = result.liters / kLitersPerMm;
  return result;
}

float levelMmToAdc(float levelMm) {
  if (levelMm < 0.0f) {
    levelMm = 0.0f;
  }

  // Nivel geometrico -> volume -> tensao (curva inversa) -> contagens.
  const float liters = levelMm * kLitersPerMm;
  const float milliVolts = milliVoltsForLiters(liters);
  return milliVolts * (kAdcMaxCounts / (kAdcReferenceV * 1000.0f));
}

}  // namespace volume
