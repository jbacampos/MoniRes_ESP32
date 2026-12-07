#pragma once

#include <stddef.h>
#include <stdint.h>

// ============================================================================
//  Calibracao e calculo de volume - curva TENSAO (mV) -> LITROS
//
//  A cadeia anterior (contagem do ADC -> tensao -> mm do sensor -> offset de
//  50 mm -> ganho de 1,05 -> 41,52 L/mm) foi SUBSTITUIDA. A tensao medida pelo
//  ESP32 entra diretamente na curva experimental e sai o volume em litros:
//
//      analogReadMilliVolts()  ->  litersFromMilliVolts()  ->  litros
//
//  Nao existe mais etapa intermediaria de nivel nem segunda correcao: quem
//  consome o volume (display, ThingsBoard, fila offline, historico, taxa,
//  alertas e Telegram) NAO ajusta nada.
//
//  RESSALVA SOBRE OS DADOS (obrigatoria ao ler esta tabela): as tensoes de
//  kCalPoints NAO foram medidas com multimetro durante o ensaio. Elas foram
//  RECONSTRUIDAS MATEMATICAMENTE invertendo a formula antiga do firmware a
//  partir dos volumes que ele reportava no ensaio de nivel (simulador de tubo
//  de PVC, degraus de 100 mm). A curva e' uma reconstrucao coerente com o
//  ensaio, e nao uma medicao independente de tensao. Ver
//  docs/CALIBRATION_QDY30A.md.
//
//  As constantes vivem AQUI (e nao em volume.cpp) porque sao constexpr e
//  servem tambem a quem precisa da referencia de 100% em tempo de compilacao:
//  include/config.h valida o teto com static_assert e include/alerts.h
//  converte os percentuais de alerta em litros.
// ============================================================================
namespace volume {

constexpr float kAdcReferenceV = 3.3f;    // tensao de referencia do ADC
constexpr float kAdcMaxCounts  = 1023.0f; // resolucao de 10 bits
constexpr float kLitersPerMm   = 41.52f;  // geometria do reservatorio (41,52 L/mm)

// ---------------------------------------------------------------------------
//  Curva de calibracao - fonte UNICA da conversao
//
//  Um ponto por degrau do ensaio: tensao equivalente (mV) e volume geometrico
//  de referencia (nivel real x 41,52 L/mm). Os pontos estao em ordem CRESCENTE
//  de mV, e a interpolacao depende disso.
//
//  O ultimo ponto (1092,52 mV = 41.520 L) e' o teto da CURVA e permanece como
//  esta: o limite operacional de kMaxOperationalLiters e' aplicado DEPOIS da
//  interpolacao, sem encurtar a tabela.
// ---------------------------------------------------------------------------
struct CalPoint {
  float mv;      // tensao efetivamente medida pelo ESP32
  float liters;  // volume geometrico de referencia do ensaio
};

extern const CalPoint kCalPoints[];
extern const size_t kCalPointCount;

// ---------------------------------------------------------------------------
//  Limite operacional - UNICO ponto de configuracao do teto
//
//  Definido pelo responsavel do projeto em 2026-12-07: o reservatorio tem
//  30.000 L de volume maximo (D28, docs/MIGRATION_DECISIONS.md). Substitui os
//  40.000 L provisorios do D13. Tem duas funcoes inseparaveis:
//    - limita o volume publicado/apresentado (display, ThingsBoard, fila
//      offline, historico, taxa, alertas e Telegram);
//    - e' a referencia de 100% dos percentuais de alerta
//      (ver alerts::maxReferenceLiters()).
//  Trocar este valor basta: nenhum outro arquivo o duplica. Consequencia
//  aceita: a curva sobe ate 41.520 L (1000 mm), entao acima de ~785,8 mV
//  (~722 mm) o volume lido fica preso no teto.
// ---------------------------------------------------------------------------
constexpr float kMaxOperationalLiters = 30000.0f;

struct Measurement {
  uint16_t adc = 0;         // contagem bruta do ADC (diagnostico/simulador)
  float milliVolts = 0.0f;  // tensao da amostra, usada na curva
  float levelMm = 0.0f;     // nivel geometrico equivalente = litros / 41,52
  float liters = 0.0f;      // volume operacional (curva + teto)
};

// Tensao que a aquisicao entrega para uma contagem do ADC (o inverso exato do
// que src/sensor.cpp faz ao quantizar a amostra).
constexpr float milliVoltsFromAdc(uint16_t adc) {
  return static_cast<float>(adc) * (kAdcReferenceV * 1000.0f) / kAdcMaxCounts;
}

// Curva experimental, SEM o teto operacional: interpolacao linear por trechos
// entre os pontos do ensaio. Abaixo do primeiro ponto devolve 0 L; acima do
// ultimo devolve o volume do ultimo ponto, sem extrapolar para uma faixa onde
// nao existe calibracao.
float litersForMilliVolts(float milliVolts);

// Conversao OPERACIONAL usada pelo firmware: a curva limitada ao teto.
float litersFromMilliVolts(float milliVolts);

// Inverso da curva (volume -> mV saturado nas extremidades). Usado apenas pelo
// simulador, para que os cenarios gerem tensoes coerentes com a calibracao.
float milliVoltsForLiters(float liters);

// Cadeia completa de uma amostra: ADC (diagnostico) + tensao -> volume.
Measurement compute(uint16_t adc, float milliVolts);

// Contagem do ADC que o sensor produziria para um nivel geometrico (simulador).
float levelMmToAdc(float levelMm);

}  // namespace volume
