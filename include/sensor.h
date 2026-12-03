#pragma once

#include <stdint.h>

#include "config.h"

// ============================================================================
//  Aquisicao do sensor de pressao QDY30A
//
//  Sensor real (PRODUCTION e TEST_SENSOR): leitura de
//  analogReadMilliVolts(GPIO34), convertida para a contagem equivalente de
//  10 bits (0..1023), conforme decisao D2.
//  Simulador (TEST_SIMULATOR): leitura do simulador; analogRead* nao e
//  referenciado.
//  A fonte e' decidida em um unico ponto: USE_SIMULATOR (config.h).
// ============================================================================
namespace sensor {

void begin(uint32_t nowMs);
uint16_t read(uint32_t nowMs);

// Ultima tensao entregue pelo ADC no pino do sensor, em mV, ANTES do
// arredondamento para a contagem de 10 bits. Existe para a recalibracao de
// bancada: a contagem quantiza a leitura em passos de ~3,23 mV, grosseiro
// demais para ajustar offset e ganho em include/volume.h. Vale 0 quando a
// fonte e' o simulador (nenhum ADC envolvido).
uint32_t lastMilliVolts();

}  // namespace sensor
