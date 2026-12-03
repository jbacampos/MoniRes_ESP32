#include "sensor.h"

#include <Arduino.h>

#include <math.h>

#include "config.h"
#include "simulator.h"

// ============================================================================
//  Aquisicao do sensor de pressao QDY30A (ESP32, GPIO34)
//
//  Decisao D2:
//    - analogReadMilliVolts(GPIO34) com attenuacao de 6 dB no pino.
//    - contagem10 = round(mV * 1023 / 3300), limitada a 0..1023.
//  A fonte da leitura e' decidida em UM ponto (USE_SIMULATOR, config.h):
//    USE_SIMULATOR == true  -> leitura do simulador; analogRead* nao e emitido.
//    USE_SIMULATOR == false -> leitura exclusiva de analogReadMilliVolts(GPIO34).
//  Isso cobre dois modos de operacao: PRODUCTION e TEST_SENSOR (recalibracao).
// ============================================================================

namespace {

// Ultima tensao lida no pino, em mV (0 quando a fonte e' o simulador).
uint32_t g_lastMilliVolts = 0;

// Construido apenas quando usado: sem simulador esta funcao nunca e chamada,
// entao o simulador nao ocupa RAM nem e inicializado no boot.
[[maybe_unused]] Simulator &simulator() {
  static Simulator instance;
  return instance;
}

}  // namespace

namespace sensor {

void begin(uint32_t nowMs) {
  if constexpr (USE_SIMULATOR) {
    simulator().begin(nowMs);
  } else {
    (void)nowMs;
    // Attenuacao de 6 dB somente no pino do sensor (D2).
    analogSetPinAttenuation(PIN_SENSOR_ADC, ADC_6db);
    // Descarta a primeira conversao, que costuma ser instavel apos o boot.
    g_lastMilliVolts = analogReadMilliVolts(PIN_SENSOR_ADC);
  }
}

uint16_t read(uint32_t nowMs) {
  if constexpr (USE_SIMULATOR) {
    return simulator().sample(nowMs);
  } else {
    (void)nowMs;
    // Guarda o mV da MESMA amostra que gerou a contagem: e' o numero usado na
    // recalibracao de bancada (sensor::lastMilliVolts()).
    g_lastMilliVolts = analogReadMilliVolts(PIN_SENSOR_ADC);
    const long counts = static_cast<long>(
        lroundf(static_cast<float>(g_lastMilliVolts) * 1023.0f / 3300.0f));
    const long clamped =
        (counts < 0L) ? 0L : ((counts > 1023L) ? 1023L : counts);
    return static_cast<uint16_t>(clamped);
  }
}

uint32_t lastMilliVolts() { return g_lastMilliVolts; }

}  // namespace sensor
