#include "boot_record.h"

#include <Arduino.h>
#include <Preferences.h>

// ============================================================================
//  Registro de reinicios - implementacao (NVS/Preferences)
//
//  Mesmo padrao de src/ota_marker.cpp: o namespace e' aberto e fechado em cada
//  chamada (nada fica aberto entre uma gravacao e outra) e as escritas acontecem
//  somente no boot e no checkpoint periodico - nunca no caminho quente do loop.
// ============================================================================
namespace {

constexpr char kNamespace[] = "monrst";
constexpr uint8_t kLayoutVersion = 1;

constexpr char kVersionKey[] = "ver";
constexpr char kCountKey[] = "cnt";
constexpr char kUptimeKey[] = "up";
constexpr char kFreeHeapKey[] = "fh";
constexpr char kMinHeapKey[] = "mh";
constexpr char kRssiKey[] = "rs";

}  // namespace

bool boot_record::begin(uint32_t freeHeap, uint32_t minFreeHeap,
                        LastRun &previous, uint32_t &bootCount) {
  previous = LastRun();
  bootCount = 0;

  Preferences prefs;
  if (!prefs.begin(kNamespace, false)) {
    Serial.println("Boot: NVS indisponivel; registro de reinicios desativado.");
    return false;
  }

  const uint8_t version = prefs.getUChar(kVersionKey, 0);
  const uint32_t storedCount = prefs.getULong(kCountKey, 0);
  bootCount = storedCount + 1;

  // O checkpoint descreve a execucao que acabou de terminar. Sem versao
  // conhecida (primeira gravacao depois do upload da imagem) ele e' ignorado.
  if (version == kLayoutVersion && prefs.isKey(kUptimeKey)) {
    previous.valid = true;
    previous.uptimeS = prefs.getULong(kUptimeKey, 0);
    previous.freeHeap = prefs.getULong(kFreeHeapKey, 0);
    previous.minFreeHeap = prefs.getULong(kMinHeapKey, 0);
    previous.rssi = prefs.getShort(kRssiKey, 0);
  }

  // Contador e checkpoint DESTE boot. Se esta execucao nao chegar ao primeiro
  // checkpoint periodico, o proximo boot relata corretamente "rodou ~0 s".
  prefs.putUChar(kVersionKey, kLayoutVersion);
  prefs.putULong(kCountKey, bootCount);
  prefs.putULong(kUptimeKey, 0UL);
  prefs.putULong(kFreeHeapKey, freeHeap);
  prefs.putULong(kMinHeapKey, minFreeHeap);
  prefs.putShort(kRssiKey, 0);
  prefs.end();
  return true;
}

void boot_record::checkpoint(uint32_t uptimeS, uint32_t freeHeap,
                             uint32_t minFreeHeap, int16_t rssi) {
  Preferences prefs;
  if (!prefs.begin(kNamespace, false)) {
    return;
  }
  prefs.putULong(kUptimeKey, uptimeS);
  prefs.putULong(kFreeHeapKey, freeHeap);
  prefs.putULong(kMinHeapKey, minFreeHeap);
  prefs.putShort(kRssiKey, rssi);
  prefs.end();
}
