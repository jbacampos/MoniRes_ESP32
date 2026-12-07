# Calibracao do QDY30A por tensao (mV) - registro da implementacao

**Status: IMPLEMENTADO** (2026-12-03). A conversao antiga (ADC -> tensao -> mm do
sensor -> offset 50 mm -> ganho 1,05 -> 41,52 L/mm) foi substituida pela curva
`volume::litersFromMilliVolts()`, com limite operacional de 30.000 L (D28).

As secoes 1 a 4 preservam a analise que motivou a mudanca e explicam de onde
saem as tensoes da tabela. As secoes 5 a 7 registram os dados adotados, o codigo
e a validacao.

**RESSALVA**: as tensoes da curva foram RECONSTRUIDAS pela inversao da formula
antiga (a coluna de volume do ensaio era m3 x 1000) e confirmadas pelo operador;
nao foram medidas com multimetro. Ver a secao 5.2 para o que ainda vale conferir.

---

## 1. Cadeia de conversao ANTIGA (substituida pela curva)

Aquisicao (`src/sensor.cpp:38-64`):

```text
sensores reais (PRODUCTION e TEST_SENSOR)
  analogReadMilliVolts(GPIO34)            -> g_lastMilliVolts  (mV, inteiro)
  contagem10 = round(mV * 1023 / 3300)    -> 0..1023           (D2)
simulador (TEST_SIMULATOR)
  Simulator::sample()                     -> contagem direta   (sem ADC)
```

Conversao (`src/volume.cpp:12-29`, constantes em `include/volume.h:18-24`):

| Etapa | Formula | Valor de referencia |
|---|---|---|
| tensao | `voltageV = adc * 3,3 / 1023` | 1 contagem = 3,2258 mV |
| leitura do sensor | `sensorMm = voltageV / 1,1 * 1000` | 1,1 V = 1000 mm |
| nivel | `levelMm = max(0, (sensorMm - 50) / 1,05)` | offset 50 mm, ganho 1,05 |
| volume | `liters = levelMm * 41,52` | geometria do reservatorio |

Resolucao da cadeia atual: **1 contagem = 115,9 L**. O menor volume nao nulo
que ela consegue produzir e **110,2 L** (adc = 18); adc = 0..17 devolvem 0 L.
ADC 1023 -> 116.651,4 L (esse era o valor usado como referencia de 100% dos
alertas na cadeia antiga).

### Quem consome o volume

Todos recebem o MESMO valor filtrado (`src/main.cpp:64-69`, media movel de 50
amostras): display TM1637, telemetria ThingsBoard, fila offline, historico
(24 h / 7 d / 30 d), taxa recente, alertas e comandos do Telegram. Nenhum deles
aplica segunda correcao - trocar a conversao no ponto de aquisicao basta.

### O mV ja existe no firmware (e ja vai para o log)

* `sensor::lastMilliVolts()` (`include/sensor.h:22-27`) devolve o mV da MESMA
  amostra que gerou a contagem; vale 0 no simulador.
* O diagnostico periodico imprime `adc_mv=` a cada 5 s (`src/main.cpp:92-96`).

Ou seja: **coletar a tabela mV x nivel nao exige nenhuma alteracao de codigo**.

---

## 2. Existem registros das tensoes do ensaio?

**Nao.** Verificado em:

* `docs/MIGRATION_DECISIONS.md` - item 1 de "Pendencias de medicao": *"Atenuacao
  definitiva do ADC e curva de calibracao em bancada (D2)"*, ainda aberta;
* `docs/TRACEABILITY.md`, `README.md`, `tools/host_test/*` - so os vetores
  sinteticos da cadeia linear;
* historico do Git (todos os commits e arquivos removidos) - nenhum log, CSV ou
  nota com `adc_mv=` ou tensao de bancada;
* projeto original `..\Monitora_Reserv` (ESP8266) - `volume.h`/`volume.cpp`
  identicos, sem dados de ensaio.

O ensaio registrou apenas **nivel real x volume relatado pelo firmware**. A
coluna de tensao (mV) que a nova funcao exige **nao foi anotada**.

---

## 3. Os dados disponiveis permitem reconstruir o mV?

A cadeia atual e algebricamente invertivel (litros -> nivel -> sensorMm -> mV),
mas a inversao **nao da um resultado unico** para os dados do ensaio, por dois
motivos independentes:

### 3.1 Os volumes relatados nao sao reproduziveis em litros

O firmware atual so produz 0 L ou multiplos de 115,9 L (110,2 L; 226,1 L;
342,1 L; ...). Os valores anotados (1,850 / 2,121 / 5,975 / ...) tem passo de
~3,9 unidades - **impossivel** para essa cadeia. A coluna nao pode ser "litros
desta cadeia".

### 3.2 As duas leituras possiveis da coluna dao tensoes incompativeis

| Nivel real | Coluna anotada | (A) lida como **L** -> mV implicito | (B) lida como **m3** (x1000) -> mV implicito |
|---:|---:|---:|---:|
| 0 | 1,850 | 55,05 | 106,46 |
| 100 | 2,121 | 55,06 | 114,00 |
| 200 | 5,975 | 55,17 | 221,21 |
| 300 | 9,777 | 55,27 | 326,98 |
| 400 | 13,696 | 55,38 | 435,99 |
| 500 | 17,472 | 55,49 | 541,03 |
| 600 | 21,394 | 55,60 | 650,14 |
| 700 | 25,388 | 55,71 | 761,24 |
| 800 | 29,305 | 55,82 | 870,20 |
| 900 | 33,092 | 55,92 | 975,55 |
| 1000 | 37,297 | 56,04 | 1092,52 |

* **(A)** implica 1,0 mV para os 1000 mm inteiros - **menos de meia contagem**
  do ADC (3,23 mV). Nenhum QDY30A se comporta assim; os 11 pontos cairiam
  dentro de uma unica contagem.
* **(B)** implica ~1,07 mV/mm (107 mV por 100 mm, exceto o primeiro trecho),
  coerente com o datasheet do QDY30A (**1,1 V = 1000 mm**). A coluna fica
  identica ao volume em m3 (= kL), algo que um dashboard do ThingsBoard
  dividindo por 1000 produz.

Conclusao: **(B) e' a leitura fisicamente coerente**. Ela foi confirmada pelo
operador (a coluna do ensaio era volume em m3 x 1000), e por isso a curva foi
implementada com as tensoes reconstruidas - registradas como reconstrucao, nao
como medicao. A confirmacao direta, quando convier, e' uma leitura de `adc_mv=`:
106 mV contra 55 mV decide entre (A) e (B).

---

## 4. Achado colateral: os alertas nunca saiam de RISCO/CRITICO

Com a calibracao antiga, `alerts::maxReferenceLiters()` devolvia 116.651,4 L
(o `maxMeasurableLiters()` da cadeia removida). Com os limites de fabrica
(atencao 60 %, critico 30 %) os
limiares ficavam em 69.990,9 L e 34.995,4 L. O reservatorio real cheio (1000 mm)
tem 41.520 L = 35,6 % dessa referencia - ou seja, **o nivel nunca saia de
RISCO/CRITICO**.

A curva nova resolve isso sem tocar na logica dos alertas: a referencia de 100 %
passou a ser o limite operacional (`volume::kMaxOperationalLiters`). Com o teto
provisorio de 40.000 L os limiares ficaram em 24.000 L (atencao) e 12.000 L
(critico); com o teto definitivo de 30.000 L (D28) ficam em 18.000 L e 9.000 L.

---

## 5. Dados adotados

### 5.1 Tabela definitiva - fonte unica da conversao (`src/volume.cpp`)

| Nivel real (mm) | Tensao reconstruida (mV) | Volume geometrico (L) |
|---:|---:|---:|
| 0 | 106,46 | 0 |
| 100 | 114,00 | 4.152 |
| 200 | 221,21 | 8.304 |
| 300 | 326,98 | 12.456 |
| 400 | 435,99 | 16.608 |
| 500 | 541,03 | 20.760 |
| 600 | 650,14 | 24.912 |
| 700 | 761,24 | 29.064 |
| 800 | 870,20 | 33.216 |
| 900 | 975,55 | 37.368 |
| 1.000 | 1.092,52 | 41.520 (topo da curva) |

O limite operacional de 30.000 L (D28) e' aplicado DEPOIS da interpolacao: a tabela
continua terminando em 41.520 L, como o pedido exige.

### 5.2 Conferencia na bancada (opcional - nao e' mais bloqueante)

Quando convier, o ensaio pode ser repetido em `TEST_SENSOR`
(`include/config.h:52`, ja assim na copia de trabalho) para confirmar as tensoes
reconstruidas. Em cada nivel: aguardar ~2 min (a media movel e de 50 amostras =
12,5 s) e tirar a media de **10 linhas** de `adc_mv=` (50 s). O diagnostico ja
imprime o campo: nao ha nada para alterar no firmware.

Esperado em 0 mm: ~106 mV (a alternativa de 55 mV indicaria outra escala). Em
1000 mm: ~1093 mV.

| Nivel real (mm) | `adc_mv` medio | `vol_filt` (L) | Observacao |
|---:|---:|---:|---|
| 0 | | | tubo vazio / nivel de referencia |
| 25 | | | trecho nao linear - densificar |
| 50 | | | trecho nao linear - densificar |
| 75 | | | trecho nao linear - densificar |
| 100 | | | |
| 150 | | | trecho nao linear - densificar |
| 200 | | | |
| 300 | | | |
| 400 | | | |
| 500 | | | |
| 600 | | | |
| 700 | | | |
| 800 | | | |
| 900 | | | |
| 1000 | | | |
| 1100 | | | so se o tubo permitir (extensao da curva) |
| 1200 | | | so se o tubo permitir (extensao da curva) |

Linha de diagnostico a observar (o campo `sensor=` deixou de existir; `nivel`
agora e' o equivalente geometrico do volume):

```text
adc=... | tensao=...V | nivel=...mm | vol_inst=...L | vol_filt=...L ... | adc_mv=...
```

Anotar tambem a temperatura, se variar durante o ensaio (o QDY30A e um sensor de
pressao e deriva com a temperatura).

### 5.3 Observacoes da curva adotada

* 100 mm de nivel -> ~107 mV em todos os trechos, **exceto 0..100 mm (7,5 mV)**.
  Ali a inclinacao e' ~551 L/mV (1 contagem do ADC = ~1.780 L), contra
  ~35,5 L/mV no trecho alto (1 contagem = 114,5 L). E' a limitacao fisica da
  faixa baixa: se ela incomodar em campo, vale densificar 0..200 mm com passos
  de 25 mm.
* 1 contagem do ADC = 3,2258 mV. Nos 11 pontos a curva reproduz o nivel com erro
  de quantizacao de no maximo 1.520 L (medido no teste de host).
* 1000 mm -> 1092,5 mV = **33 % do fundo de escala do ADC** (3300 mV): sobra
  faixa para estender a curva se o tubo permitir.
* Acima de 1000 mm **nao existe calibracao** e a curva nao extrapola: acima de
  1092,52 mV o valor fica no topo da tabela (41.520 L) e, na pratica, no teto
  operacional de 30.000 L (que entra em vigor em ~785,8 mV, ~722 mm).

---


## 6. Implementacao

### 6.1 Arquivos alterados

| Arquivo | O que mudou |
|---|---|
| `include/volume.h` | curva `kCalPoints` (11 pontos), `kMaxOperationalLiters` (30.000 L), `CalPoint`, `litersForMilliVolts()`, `litersFromMilliVolts()`, `milliVoltsForLiters()`, `milliVoltsFromAdc()`, `compute(adc, mV)` |
| `src/volume.cpp` | interpolacao linear por trechos, saturacao nas extremidades, teto operacional e inverso da curva |
| `src/main.cpp` | conversao no ponto central (`sampleAndProcess`), diagnostico e log de boot da nova calibracao |
| `include/alerts.h` | referencia de 100% = `volume::kMaxOperationalLiters` (comentarios e `maxReferenceLiters()`) |
| `include/config.h` | limites de alerta documentados sobre 30.000 L, `static_assert` do teto e faixa dos cenarios do simulador (0..1000 mm) |
| `tools/host_test/hosttest.cpp` | testes da curva, do teto, do inverso, da simulacao e dos alertas |
| `tools/host_test/check_logic.py` | espelho numerico dos mesmos vetores, lendo os headers reais |

`src/sensor.cpp` **nao** mudou: aquisicao, atenuacao, filtragem e
`sensor::lastMilliVolts()` continuam iguais.

### 6.2 Onde a conversao acontece

`src/main.cpp` (`sampleAndProcess`), imediatamente depois de `sensor::read()`:

```cpp
float milliVolts = 0.0f;
if constexpr (USE_SIMULATOR) {
  milliVolts = volume::milliVoltsFromAdc(adc);   // o simulador entrega contagens
} else {
  milliVolts = static_cast<float>(sensor::lastMilliVolts());
}
g_lastMeasurement = volume::compute(adc, milliVolts);
```

O volume sai daqui ja corrigido e filtrado, e segue para display, ThingsBoard,
fila offline, historico, taxa, alertas e Telegram. Nenhum consumidor aplica
segunda correcao.

### 6.3 Como o teto de 30.000 L e' aplicado

```cpp
constexpr float kMaxOperationalLiters = 30000.0f;   // volume.h - UNICA definicao

float litersFromMilliVolts(float milliVolts) {
  const float liters = litersForMilliVolts(milliVolts);
  return (liters > kMaxOperationalLiters) ? kMaxOperationalLiters : liters;
}
```

`litersForMilliVolts()` e' a curva pura (termina em 1.092,52 mV = 41.520 L);
`litersFromMilliVolts()` e' o valor operacional. O teto entra em vigor em
~785,8 mV (722 mm). Como o limite e a referencia de alerta sao a MESMA
constante, os dois nao podem divergir.

### 6.4 Percentuais dos alertas

`alerts::maxReferenceLiters()` devolve `volume::kMaxOperationalLiters`
(30.000 L), e `litersForPct()` continua sendo `referencia * pct / 100`:

| Percentual | Litros | Recuperacao (+5 p.p.) |
|---:|---:|---:|
| Atencao 60% | 18.000 L | 19.500 L (65%) |
| Critico 30% | 9.000 L | 10.500 L (35%) |

Os percentuais seguem sendo a unica coisa persistida (registro `WCFG` de 32 B,
inalterado): nenhum limite em litros e' gravado, e ao trocar o teto os litros
sao recalculados no boot com os mesmos percentuais.

### 6.5 Simulador

`volume::levelMmToAdc()` virou o inverso da curva
(nivel -> volume -> `milliVoltsForLiters()` -> contagens), sem a escala antiga.
Os cenarios foram trazidos para a faixa calibrada (0..1000 mm): antes chegavam a
2500 mm, valor que so existia na escala linear antiga e que hoje produziria
tensao saturada e volume preso no teto.


---

## 7. Validacao

### 7.1 Testes de host

`tools/host_test/check_logic.py` (executado com o Python do PlatformIO - nao ha
outro nesta maquina): **TODOS OS TESTES PASSARAM (0 falha(s))**. Cobre os 11
pontos, a interpolacao, as duas extremidades, o teto de 30.000 L, o inverso usado
pelo simulador, os limiares de alerta (18.000/9.000 L), a preservacao dos
percentuais no registro `WCFG` e os cenarios (CYCLE com os quatro avisos em
76/105/141/170 s; OSCILLATING cruzando so a atencao).

`tools/host_test/hosttest.cpp` foi atualizado com os mesmos vetores, mas **nao
pode ser compilado para o host nesta maquina**: ha clang++ sem biblioteca padrao
e nao ha MSVC/MinGW (mesma limitacao registrada em `docs/STAGE1_REPORT.md`). Ele
foi verificado com o cross-compiler do ESP32 em modo `-fsyntax-only -Wall
-Wextra`: sem erros e sem avisos.

### 7.2 Compilacao do firmware

`pio run` compila e liga o firmware com a curva nova (ver o relatorio da
entrega para os numeros de RAM/Flash).

---

## 8. Limitacoes conhecidas

1. **Tensoes reconstruidas, nao medidas** (secao 5.2). A curva e' coerente com o
   ensaio; a confirmacao por multimetro fica pendente.
2. **Faixa 0..100 mm**: 1 contagem do ADC vale ~1.780 L nesse trecho. O filtro de
   50 amostras suaviza, mas a resolucao fisica e' baixa.
3. **Acima de ~722 mm o volume fica no teto**: a curva nao extrapola e, com o teto
   em 30.000 L, a faixa 722..1000 mm (ate 41.520 L) nao pode ser distinguida. Nao
   afeta a operacao enquanto o reservatorio nao passar de 30.000 L.
4. **Teto DEFINIDO** em 2026-12-07: 30.000 L, o volume maximo do reservatorio
   (D28), abaixo dos 41.520 L do topo da curva (`kMaxOperationalLiters`, um
   unico ponto).

