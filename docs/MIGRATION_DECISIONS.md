# Decisoes da migracao MoniRes_ESP32

- **Data:** 2026-11-23
- **Base:** relatorio de auditoria do projeto `Monitora_Reserv` (ESP8266 / NodeMCU ESP-12E) apresentado e aprovado.
- **Projeto original:** `d:\João\OneDrive\Documentos\Arduino\Monitora_Reserv` (ESP8266). Permanece **absolutamente intocado**.
- **Novo projeto:** `d:\João\OneDrive\Documentos\Arduino\MoniRes_ESP32` (ESP32 DevKit V1 30 pinos, ESP32-WROOM-32, CH340), com repositorio Git independente.
- **Placa e pinagem aprovadas:** QDY30A em **GPIO34**; TM1637 **CLK=GPIO22**, **DIO=GPIO23**; botao **GPIO16** (ativo em nivel ALTO).

## Regras inviolaveis

1. Nao alterar formulas fisicas, calibracao, temporizacoes, comandos, mensagens, formatos persistidos ou comportamentos funcionais sem justificativa previa e aprovacao.
2. `OPERATION_MODE` existe **somente** em `include/config.h`; nenhum `-D` de modo no `platformio.ini` ou em qualquer outro arquivo. O modo e' um `enum class OperationMode` (ver D12), e os modulos consultam apenas `USE_SIMULATOR` / `USE_TEST_ENDPOINTS`, derivadas no mesmo ponto.
3. O firmware **nunca** formata o LittleFS automaticamente. Em placa nova, a imagem e enviada uma vez com `pio run -t uploadfs`.
4. Nunca usar `setInsecure()` nem reduzir a validacao TLS (CA + hostname/SNI).
5. Nao criar camada de compatibilidade ESP8266/ESP32: o projeto novo e ESP32 puro.
6. O cliente HTTP/1.1 proprio do Telegram sera preservado; nao sera substituido por biblioteca de Telegram.
7. Toda etapa termina com compilacao, revisao de warnings, testes e registro de arquivos/alteracoes/pendencias.
8. O projeto original nunca e copiado por cima, editado ou reformatado.

## D1 - Local do projeto

**Decisao:** criar `MoniRes_ESP32` em diretorio **irmao** ao `Monitora_Reserv`, com repositorio Git independente.

**Consequencias:** nenhum arquivo do projeto original e tocado; o novo projeto tem `.gitignore`, `include/secrets.h` local e historico proprios. Nao ha aninhamento de projetos PlatformIO.

## D2 - ADC e calibracao

**Decisao:** usar `analogReadMilliVolts()` no GPIO34, com atenuacao inicial de **6 dB**, e converter a tensao medida para a **contagem equivalente de 10 bits** do contrato original:

```text
contagem10 = round(mV * 1023 / 3300), limitada a 0..1023
```

`include/volume.h` e `src/volume.cpp` permanecem **integralmente inalterados** (3,3 V, 1023 contagens, 1,1 V = 1000 mm, offset 50 mm, correcao 1,05, 41,52 L/mm).

**Consequencias:** a cadeia de volume recebe a mesma contagem que receberia no ESP8266 para a mesma tensao; a resolucao de 1 contagem continua ~2,93 mm (~116 L). A atenuacao definitiva (6 dB x 11 dB) e a calibracao serao validadas em bancada antes da aprovacao final.

**Validacao:** comparar mV/counts/volume com multimetro em 0,2/0,5/0,8/1,1 V e contra o firmware ESP8266 no mesmo sinal; criterio: sem offset sistematico e diferenca <= 1 contagem. No modo TESTE, os volumes e os tempos de alerta devem ser identicos aos vetores do original.

## D3 - Particionamento

**Decisao:** usar `no_ota.csv`: **2 MB** para a aplicacao e **1,875 MB** para o LittleFS.

**Consequencias:** ha espaco folgado para 128 segmentos (~406 KB), historico, alertas e o binario. OTA nao esta implementado; se virar requisito, uma tabela customizada sera avaliada (com aviso de que reparticionar pode apagar o LittleFS).

## D4 - LittleFS e truncamento

**Decisao:** usar `ftruncate()` POSIX via VFS `/littlefs` para remover cauda parcial de segmento, mantendo o plano B de **arquivo temporario + verificacao + rename** se a bancada reprovar.

**Consequencias:** a operacao de truncamento preserva a semantica de recuperacao do original (nao e "apagar e recriar sem verificar"). Antes de concluir a etapa de persistencia: testes de integridade, truncamento de cauda parcial e interrupcao de energia. O firmware nunca chama `format()`; `LittleFS.begin(false, ...)` e obrigatorio.

## D5 - TLS e heap

**Decisao:** migrar de BearSSL para **mbedTLS** (`WiFiClientSecure`), removendo mecanismos especificos do BearSSL (`setBufferSizes`, `setTrustAnchors`, `setX509Time`, `getLastSSLError`, `BR_ERR_TOO_LARGE`), mas preservando a logica de protecao, os gates e o diagnostico de falhas.

**Consequencias:** CA validada por `setCACert()` em cada nova sessao; hostname/SNI e `VERIFY_REQUIRED` mantidos; **nunca** `setInsecure()`. Todos os limites de heap (`TELEGRAM_*`, `STALL_GUARD_MAX_BLOCK_FLOOR`) serao recalibrados com medicoes reais no ESP32, nao copiados do ESP8266. Buffers TLS passam a ser os fixos do core (16 KB + 16 KB); a capacidade sera comprovada com as cadeias reais.

## D6 - Timeout do MQTT

**Decisao:** aceitar condicionalmente a mudanca de orcamento da tentativa MQTT (TCP 1 s + handshake 2 s + CONNACK 1 s, ~3-4 s no pior caso).

**Consequencias:** a etapa MQTT **nao sera considerada concluida** sem medir o bloqueio efetivo do `loop()` e demonstrar que a aquisicao de 250 ms, o filtro de 50 amostras, o display e as temporizacoes de historico/alertas nao foram comprometidos. Se houver regressao, o desenho sera revisto antes de seguir.

## D7 - DNS

**Decisao:** usar resolvedor **lwIP com deadline de 1.500 ms**, preservando hostname, SNI e validacao TLS.

**Consequencias:** nao depender de `WiFi.hostByName` sem timeout nem do DNS interno do `connect()`. A conexao usa o IP resolvido, mas o hostname continua sendo passado ao TLS para SNI/validacao. O resolvedor sera um helper pequeno, testado com host valido, invalido e timeout.

## D8 - Motivo do boot (brownout)

**Decisao:** acrescentar o codigo **10** com o texto **"Queda de tensao"**, preservando os codigos 1..9 e os textos existentes.

**Consequencias:** `ESP_RST_BROWNOUT` passa a ser distinguivel de `ESP_RST_UNKNOWN`. O marcador de OTA continua tendo prioridade. A tabela de textos permanece com fonte unica em `include/boot_reason.h`.

## D9 - Watchdog e stack

**Decisao:** manter inicialmente a configuracao **padrao do core** (sem inscrever o `loopTask` no Task WDT). Medir comportamento e stack antes de decidir sobre WDT explicito.

**Consequencias:** medir `uxTaskGetStackHighWaterMark`, o pior bloqueio de DNS/TCP/TLS e o comportamento em campo. Se necessario, avaliar WDT explicito com feed nos pontos longos e/ou `-DARDUINO_LOOP_STACK_SIZE=12288`, sem alterar temporizacoes funcionais.

## D10 - Credenciais

**Decisao:** corrigir os placeholders de `include/secrets.h.example` para o prefixo **`COLOQUE_...`**, sem modificar o projeto original e mantendo `include/secrets.h` fora do Git.

**Consequencias:** o detector de "credenciais pendentes" de `credentials.h` passa a reconhecer o exemplo copiado sem edicao. Nenhum valor real sera impresso em log, documento ou teste.

## D11 - Testes de host

**Decisao:** atualizar `check_telegram.py` para verificar as APIs e os mecanismos de seguranca do **ESP32**.

**Consequencias:** as assercoes deixam de exigir `setTrustAnchors`, `setBufferSizes`, `setX509Time`, `getLastSSLError`, `getMaxFreeBlockSize` e `getResetInfoPtr`, e passam a exigir `setCACert`, ausencia de `setInsecure`, timeouts em segundos, `esp_reset_reason`, `getMaxAllocHeap`, `ftruncate` e C++17. Os espelhos numericos dos demais modulos permanecem inalterados.

## D12 - Modo de operacao com tres valores

**Decisao:** substituir a constante booleana `TEST_MODE` por um `enum class` de tres valores, com definicao unica em `include/config.h`:

```cpp
enum class OperationMode : uint8_t { PRODUCTION, TEST_SIMULATOR, TEST_SENSOR };
constexpr OperationMode OPERATION_MODE = OperationMode::TEST_SIMULATOR;
```

- `PRODUCTION`: sensor real (ADC GPIO34) + credenciais/destinos de producao;
- `TEST_SIMULATOR`: simulador + credenciais/destinos de teste (comportamento anterior de `TEST_MODE = true`);
- `TEST_SENSOR`: sensor real + credenciais/destinos de teste (bancada de recalibracao).

Os modulos consomem apenas as derivadas `USE_SIMULATOR` e `USE_TEST_ENDPOINTS`, definidas no mesmo ponto do enum. Nenhum arquivo compara `OPERATION_MODE` diretamente e `TEST_MODE` deixou de existir (uso residual falha na compilacao).

**Consequencias:** a mudanca foi motivada pela recalibracao do sensor de nivel depois de alteracoes no circuito - era preciso ler o QDY30A real sem publicar nos destinos de producao. Dois booleanos independentes permitiriam a combinacao sem sentido "producao + simulador"; o enum torna essa combinacao **nao representavel**, e um `static_assert` registra a invariante. A calibracao continua com fonte unica em `include/volume.h` e **nao** depende do modo: o que se ajusta em `TEST_SENSOR` vale igualmente em `PRODUCTION`.

Para a bancada, `sensor::lastMilliVolts()` passa a expor o mV bruto da amostra (antes so a contagem de 10 bits era visivel, em passos de ~3,23 mV) e o log de boot registra a calibracao em vigor sempre que a fonte e' o sensor real; o diagnostico periodico imprime `adc_mv=`. Os textos acima so aparecem fora do simulador, portanto o log de `TEST_SIMULATOR` permanece identico ao anterior.

## D13 - Calibracao por tensao (mV) com teto operacional provisorio de 40.000 L

> **Atualizado pelo D28 (2026-12-07):** o teto passou a **30.000 L**, o volume
> maximo do reservatorio. Os numeros de 40.000 L desta decisao ficam como
> registro historico.

**Decisao:** a conversao do sensor passou a ser uma **curva tensao -> litros**
(`volume::litersFromMilliVolts()`), aplicada imediatamente depois da aquisicao. A
cadeia antiga (contagem do ADC -> tensao -> mm do sensor -> offset 50 mm -> ganho
1,05 -> 41,52 L/mm) foi removida do firmware.

```text
analogReadMilliVolts(GPIO34)  ->  litersFromMilliVolts()  ->  litros
```

A curva tem 11 pontos (`volume::kCalPoints`), um por degrau do ensaio de nivel de
100 mm em tubo de PVC, com interpolacao linear entre pontos adjacentes. Abaixo do
primeiro ponto o volume e' 0 L; acima do ultimo (1092,52 mV = 41.520 L) a curva
**nao extrapola**.

**Origem dos dados:** o ensaio registrou nivel real x volume **em m3**; as tensoes
foram reconstruidas pela inversao da formula antiga (deterministica) e conferidas
pelo operador. Nao houve medicao direta de tensao - a ressalva esta no codigo
(`include/volume.h`) e em `docs/CALIBRATION_QDY30A.md`, junto com o procedimento
de conferencia (`adc_mv=` no diagnostico, modo `TEST_SENSOR`).

**Limite operacional:** `volume::kMaxOperationalLiters = 40000.0f`, provisorio,
definido em um unico ponto. Ele limita o volume publicado/apresentado **e** e' a
referencia de 100% dos alertas (`alerts::maxReferenceLiters()`), de modo que os
dois usos nao podem divergir. Os percentuais configurados por `/w` continuam
persistidos como percentuais (registro `WCFG` inalterado): os litros derivados sao
recalculados no boot.

**Consequencias:**
- a referencia de alerta deixou de ser 116.651 L: com 100% = 40.000 L, os limites
  de fabrica passam a 24.000 L (atencao) e 12.000 L (critico). Antes eram
  69.991 L e 34.995 L, inalcancaveis para um tanque de ~41.520 L - o nivel ficava
  preso em RISCO/CRITICO;
- `volume::levelMmToAdc()` passou a ser o inverso da curva e os cenarios do
  simulador foram trazidos para 0..1000 mm (faixa calibrada), porque acima disso
  nao ha calibracao e o volume saturaria no teto;
- nenhuma constante de calibracao ficou duplicada: `include/volume.h` e' a fonte
  unica, e `include/config.h` valida o teto com `static_assert`.

## D14 - Linha de rede Wi-Fi no /status do Telegram

**Decisao:** o `/status` (`/s`) passou a mostrar a rede Wi-Fi e o sinal,
imediatamente ANTES da linha de versao:

```text
...tabela de minimos e maximos...</pre>
Rede wi-fi: Bavi_NET_2G RSSI: -67 dBm
Versão: 2.1.4
Uptime: 3d 1h 0m
```

Sem conexao a linha continua existindo, sem RSSI (`Rede wi-fi: sem conexão`), para
o layout nao mudar entre os dois estados.

**De onde vem:** `WiFiManager::ssid()` (novo) devolve `ACTIVE_WIFI_SSID` de
`credentials.h` quando ha conexao e `""` quando nao ha; `WiFiManager::rssi()` ja
existia. `main.cpp` passa os dois no `TelegramContext` e `src/telegram.cpp`
(`buildStatusData`) copia para o `TelegramStatusData` com `snprintf` limitado. A
camada de texto (`telegram_text.h`) continua pura: nao conhece `WiFi` e nao aloca
`String` - importante porque o Telegram roda sob o gate de heap.

**Consequencias nos limites de buffer** (os dois tem de andar juntos):
- `TG_MESSAGE_MAX` 384 -> **448**. O pior caso do `/status` medido no espelho de
  host passou a 386 B (385 B depois do termo unico "Versão", D18); com 384 o
  `snprintf` truncaria o fim da mensagem (uptime).
- `kFormCapacity` (src/telegram.cpp) 1280 -> **1536**, porque o `urlEncode()`
  gasta ate 3 B por byte (espaco -> `%20`): 3 x 448 + 42 de prefixo = 1386. Um
  `static_assert` amarra os dois valores, para que aumentar a mensagem sem o
  formulario falhe na compilacao em vez de falhar em silencio no envio.
- Pior caso depois do URL-encoding: 735 de 1536 B (medido no teste de host).

## D15 - Layout do /w (limites de alerta)

**Decisao:** o `/w` passou a usar o layout da referencia aprovada: titulo em
negrito, referencia de 100% na primeira linha, os dois limites com o emoji do
nivel, a margem de retorno em pontos percentuais, o estado atual e o volume do
instante em digitos-emoji depois de uma linha em branco.

```text
<b>Alertas de nível</b>
Referência:  100% = 30.000 L
Atenção: ⚠️ 60% = 18.000 L
Crítico:    ‼️  30% = 9.000 L
Margem retorno: 5 pontos %
Volume atual:  ✅ NORMAL

2️⃣9️⃣.9️⃣9️⃣8️⃣
```

**Alinhamento por ESPACOS, sem `<pre>`:** o /w nao tem colunas (nao e' a tabela
de minimos e maximos do /status), e a fonte proporcional preserva os espacos e a
linha em branco digitados. O bloco final usa o MESMO `formatLitersKeycap()` do
aviso de boot.

**Sem leitura:** a ultima linha fica `Volume atual:  sem leitura` e nao abre o
bloco de digitos (nao ha numero para converter).

**Reuso:** `/w lr lc hist` (limites aceitos) continua usando o MESMO bloco
(`buildWarningsLimits()`), apenas com `Limites atualizados.` no lugar do titulo -
fonte unica do formato. `alertLevelName()` deixou de ser usado pelo /w (o layout
usa o emblema), mas permanece como o nome em texto puro do nivel.

**Tamanho:** 220 bytes no caso de referencia e 229 no pior caso, dentro de
`TG_MESSAGE_MAX` (448). O layout e' conferido caractere a caractere no espelho de
host (`tools/host_test/check_logic.py`).

## D16 - /reboot e /ota na lista do /h

**Decisao:** o `/h` passou a listar os dois comandos irreversiveis, no mesmo
padrao sucinto das demais linhas (uma linha por comando, sem abreviacao porque
nao existe):

```text
Comandos disponíveis:
/help ou /h - lista de comandos disponíveis
/status ou /s - situação atual do reservatório
/reboot - reinicia o dispositivo
/ota - verifica e instala nova versão (se disponível)
/warnings ou /w - limites e alertas de nível
  /w [a] [c] [m] - aplica limites percentuais de atenção, crítico e margem de retorno
    [a] = atenção (1 a 100)
    [c] = crítico (1 a 100)
    [m] = margem de retorno (1 a 100)
    ex.: /w 30 20 5
```

Um comando que nao aparece no `/h` nao existe para o operador: por isso os dois
entram na lista, e os textos dizem o efeito real (`/ota` so reinicia quando ha
versao a instalar; sem versao nova o dispositivo continua em operacao).

**Consequencia no limite de mensagem:** o `/h` completo passou a ser a MAIOR
mensagem do firmware (~458 B), acima dos 448 B anteriores, entao
`TG_MESSAGE_MAX` 448 -> **480**. O `kFormCapacity` de `src/telegram.cpp` (1536)
continua satisfazendo o `static_assert` de 3 x o limite + prefixo
(3 x 480 + 64 = 1504), sem precisar crescer.

**Teste:** `tools/host_test/check_logic.py` le os literais do `/h` e os tokens
aceitos em `parseTgCommand()` do proprio header e falha se algum comando ficar
fora da lista, se `/reboot` ou `/ota` perderem a linha com descricao ou se a
mensagem passar do limite (459 de 480 bytes; 823 de 1536 depois do
URL-encoding). Os testes comparam estrutura, nao a redacao de cada descricao.

## D17 - Aviso de boot sem o volume atual

**Decisao:** o aviso enviado depois de cada reboot passou a ter apenas tres
linhas (mais a nota opcional do `/ota`):

```text
Reiniciado.
Motivo: Reinício (/reboot)
Versão: 2.2.2
```

**Motivo:** o aviso sai na primeira consulta (`TELEGRAM_FIRST_POLL_DELAY_MS`,
1 s apos o boot), quando a media movel tem poucas amostras da fase de
energizacao. O numero que aparecia ali nao era o volume do tanque: podia sair
instavel e, com o tanque no topo, cair no teto operacional de 40.000 L por um
viés de fracao de mV (observado em campo: o aviso mostrou 40.000 L e o `/status`,
um minuto depois, 39.981 L - 19 L = 0,46 mm de nivel, menos que um LSB do ADC).
Atrasar o aviso em 12 s ou publicar um numero provisorio seriam piores do que
omitir a informacao.

**Consequencias:**
- `buildBootMessage()` perdeu os parametros `level`/`hasVolume`/`volumeL` e
  `sendBootNotice()` deixou de receber o `TelegramContext`: nao ha mais como o
  volume voltar por engano a essa mensagem;
- o volume de AGORA continua no `/status` (janela do filtro cheia) e as mensagens
  de alerta continuam trazendo o volume do instante da transicao;
- o aviso ficou ~44 B menor (nao afeta nenhum limite).

**Teste:** `check_logic.py` le o formato do `buildBootMessage()` no header e falha
se a linha de volume ou o bloco de digitos voltarem; `hosttest.cpp` confere as
tres linhas e a nota opcional do `/ota`.

## D18 - Termo unico para a versao: "Versão"

**Decisao:** as mensagens do Telegram passaram a usar **"Versão"** como unico
rotulo da versao instalada. O aviso de boot ja usava `Versão: 2.2.2`; o
`/status`, que usava `Firmware: 2.2.2`, foi alinhado:

```text
...tabela de minimos e maximos...</pre>
Rede wi-fi: Bavi_NET_2G RSSI: -67 dBm
Versão: 2.2.2
Uptime: 0m
```

**Consequencias:**
- `/status` no pior caso: 386 -> **391 B** de `TG_MESSAGE_MAX` (751 de 1536 B
  depois do URL-encoding), ja com a coluna de periodo alargada do D19;
- `FIRMWARE_VERSION` (`include/config.h`) continua sendo o nome INTERNO da
  constante - mudou apenas o texto mostrado;
- com o `/h` dizendo "/ota - verifica e instala nova versão", a palavra
  "firmware" nao aparece mais em NENHUMA mensagem do Telegram (so em
  comentarios do codigo).

**Teste:** `check_logic.py` e `hosttest.cpp` passaram a exigir `Versão:` no
`/status` **e** a ausencia de `Firmware` na mensagem, para o termo antigo nao
voltar.

## D19 - Coluna de periodo do /status com 8 colunas

**Decisao:** a primeira coluna da tabela de minimos e maximos foi alargada de 7
para 8 colunas, para "30 dias" respirar:

```text
Período |    Mín |    Máx |
--------|--------|--------|
Hoje    | 21.047 | 30.000 |
Ontem   |  1.850 | 37.383 |
7 dias  |  1.850 | 41.520 |
30 dias |  1.850 | 41.520 |
```

**Detalhe do UTF-8:** `%-8s` preenche por BYTES, e "Período" tem 7 caracteres
mas 8 bytes. Sem cuidado, o cabecalho sairia uma casa menor que as linhas; por
isso o rotulo do cabecalho e' o literal `"Período "` (com o espaco junto) e o
separador passou a `--------|`. As colunas de valor continuam com 7 (o maior
volume da curva, `41.520`, cabe com folga - e valores gravados antes do D28, de
ate 40.000 L, tambem).

**Custo:** +6 B no `/status` (1 por linha, 1 no cabecalho e 1 no separador):
385 -> **391 B** de 480. A tabela inteira (com as tags `<pre>`) fica em **181 de
224 B** do buffer do bloco.

**Teste:** `check_logic.py` compara a tabela caractere a caractere e
`hosttest.cpp` confere as linhas de 8 colunas, o cabecalho e o separador.

## D20 - Motivos de reset separados e brownout mapeado

**Decisao:** os tres watchdogs do ESP32 deixaram de compartilhar um unico texto e
o brownout passou a ter motivo proprio (fecha a pendencia D8):

| codigo | causa (ESP-IDF) | texto no Telegram |
|--------|-----------------|-------------------|
| 2 | `ESP_RST_WDT` (RTC/outros) | Watchdog de hardware |
| 10 | `ESP_RST_BROWNOUT` | Queda de tensao |
| 11 | `ESP_RST_TASK_WDT` (IDLE0) | Watchdog de tarefa |
| 12 | `ESP_RST_INT_WDT` (300 ms) | Watchdog de interrupcao |

Antes, um reinicio por task WDT e um por brownout chegavam ao operador como
"Watchdog de hardware" ou "Desconhecido" - justamente a informacao que se precisa
quando o aparelho reinicia sozinho no meio do dia, sem serial monitor. Os codigos
1..9 permanecem com o mesmo significado (a tabela e' estavel).

**Implementacao:** `include/boot_reason.h` ganhou o enum `ResetCause`, com os
MESMOS valores de `esp_reset_reason_t`, e a funcao pura
`classifyResetCause(ResetCause, bool otaMarker)` - antes a traducao era um
`switch` dentro de `src/telegram.cpp`, sem teste. `currentBootReason()` passou a
ser uma linha: consome a marca de OTA e delega a classificacao. Um bloco de
`static_assert` compara cada valor de `ResetCause` com o do SDK dentro de
`currentBootReason()`: se o ESP-IDF renumerar as causas, a compilacao quebra em
vez de trocar os motivos em silencio.

Detalhes: `ResetCause::EXT_PIN` (e nao `EXTERNAL`) porque `Arduino.h` define
`#define EXTERNAL 0`; `ESP_RST_SDIO` e' classificado como "Desconhecido" (a placa
nao usa SDIO) em vez de receber um rotulo inventado; a marca de OTA continua
tendo prioridade sobre qualquer causa.

**Custo:** nenhum em RAM/flash relevante - so textos e uma tabela `switch`.
**Teste:** `hosttest.cpp` percorre as causas, exige textos distintos para os tres
watchdogs, cobre o brownout e verifica a prioridade da marca de OTA sobre as 11
causas.

## D21 - Registro de reinicios em NVS (diagnostico sem serial)

**Decisao:** cada boot grava na NVS o contador de reinicios e o checkpoint da
execucao em andamento, para que o reinicio seguinte seja diagnosticavel pelo
proprio Telegram.

```text
namespace monrst (+ ~20 B):
  ver = 1        layout do registro
  cnt            quantos boots o aparelho ja deu
  up, fh, mh, rs uptime, heap livre, heap minimo e RSSI do ULTIMO checkpoint
```

**Fluxo:**
1. `boot_record::begin()` roda no comeco do `setup()`, antes dos servicos: le
   `cnt` e o checkpoint da execucao ANTERIOR, incrementa o contador e regrava o
   checkpoint zerado (`up = 0`). Se esta execucao nao chegar ao primeiro
   checkpoint periodico, o proximo boot relata "rodou ~0 s" - correto.
2. `boot_record::checkpoint()` roda a cada `BOOT_RECORD_CHECKPOINT_MS` (5 min,
   alinhado ao snapshot do historico) com uptime, `ESP.getFreeHeap()`,
   `ESP.getMinFreeHeap()` e o RSSI do Wi-Fi (0 = sem conexao).
3. O aviso de boot ganhou um bloco de diagnostico (`Rodou 4h 12m | heap 84k
   (min 21k) | RSSI -67 dBm`) e o `/status` ganhou uma linha (`Reinicios: 12 |
   ultimo: Watchdog de tarefa, 4h 12m, heap 84k/21k`), sempre como ULTIMA linha.
   O bloco do aviso de boot so entra em reinicio NAO esperado, ao final e dentro
   de `<blockquote>` (D22).

**Por que NVS:** o checkpoint e' um commit de ~20 B; no LittleFS cada gravacao
custaria um bloco de 4 KiB (200x mais desgaste) para o mesmo conteudo. 288
commits por dia ficam muito abaixo do limite da flash.

**Granularidade:** o uptime da execucao anterior e' o do ultimo checkpoint
(+-5 min). RSSI zero significa "sem Wi-Fi no checkpoint", nao sinal 0 dBm. A
linha so aparece no aviso de boot quando existe checkpoint (o primeiro boot
depois de gravar a imagem nao tem).

**Custo:** `TG_MESSAGE_MAX` 480 -> **512** e `kFormCapacity` 1536 -> **1664**:
com a linha de reinicios o `/status` no pior caso passou de 391 para **480 B** -
encostava no limite antigo e nao sobrava margem. O aviso de boot vai de ~70 para
~140 B. Em RAM sao **+96 B** (32 do buffer da mensagem, 128 do formulario).
**Teste:** `hosttest.cpp` cobre a classificacao, a linha do aviso de boot com e
sem RSSI, a linha do `/status` com e sem checkpoint e o pior caso de tamanho;
`check_logic.py` mede o mesmo cenario no espelho (480 de 512 bytes).


## D22 - Diagnostico de reinicio: so quando interessa, em bloco no fim

**Decisao:** o diagnostico da execucao anterior (uptime, heap, RSSI) deixou de
aparecer em todo boot:

1. **Reinicio esperado nao leva diagnostico.** `bootReasonIsExpected()` (puro,
   em `include/boot_reason.h`) cobre `/reboot` (`BOOT_REASON_SOFTWARE_RESTART`)
   e `/ota` (`BOOT_REASON_OTA`): nesses dois o operador sabe o que aconteceu e a
   informacao so competia com o que interessa. Todo o resto - energizacao,
   brownout, os tres watchdogs, excecao - continua mostrando.

2. **O bloco vai para o fim, depois de uma linha em branco e dentro de
   `<blockquote>`:**

```text
Reiniciado.
Motivo: Watchdog de hardware
Versão: 2.2.4

<blockquote>Rodou 4h 12m | heap 84k (mín 21k) | RSSI -67 dBm</blockquote>
```

**Por que nao "letra menor":** a Bot API do Telegram nao tem tamanho de fonte.
A lista de tags suportadas em `parse_mode=HTML` e' fechada -
`b`, `i`, `u`, `s`, `span class="tg-spoiler"`, `a`, `code`, `pre`, `blockquote`
(e `blockquote expandable`) - e a documentacao diz que "only the tags mentioned
above are currently supported". Nao existe `<small>`, `<font size>` nem
`<span style>`. O `<blockquote>` e' o unico formato que a cliente desenha como
texto secundario (recuado, com barra na lateral), que e' o efeito pedido. Se a
preferencia for monoespaçado, trocar `blockquote` por `pre` nesta funcao resolve
- o custo em bytes e' o mesmo (11 B de tag).

**Custo:** o aviso de boot em reinicio inesperado vai de ~120 para ~150 B (as
tags custam 27 B); em `/reboot` e `/ota` ele fica MENOR do que era antes do D21
(so as tres linhas). Nada muda em RAM.
**Teste:** `hosttest.cpp` e `check_logic.py` conferem o bloco ao final, a linha
em branco, a ausencia do diagnostico em `/reboot` e `/ota` e a presenca nos
watchdogs/brownout; o teste em Python tambem le `bootReasonIsExpected()` do
header para garantir que so' esses dois codigos estao na lista.


## D23 - "/ota force": instalar a release publicada mesmo igual ou anterior

**Decisao:** o `/ota` continua instalando somente versao **estritamente
posterior** a instalada. O novo argumento `force` dispensa essa comparacao e
instala a release publicada mesmo sendo igual ou anterior - serve para
reinstalar a imagem do GitHub (recuperar uma gravacao suspeita) e para voltar a
uma versao anterior.

```text
/ota          -> so instala se a publicada for mais nova
/ota force    -> instala a publicada (igual, anterior ou posterior)
```

**O que o force NAO afrouxa:** rascunho, pre-lancamento e tag com formato
invalido (`2.2`, `v2.2.6-rc1`) continuam recusados; e todo o resto do caminho -
asset `MoniRes.bin`, tamanho, SHA-256 publicado, particao de destino - e' o
mesmo. O `force` muda UMA regra (a de aceitacao da tag), nao o caminho de
gravacao.

**Implementacao:**
- `ota_version::shouldInstall(published, installed, force)` - regra pura, ao
  lado de `isNewer()`, testada no host;
- `github_ota::check(Release&, bool force)` e
  `github_ota::attempt(bootMs, wifi, bool force)`: `fetchLatestRelease` passa a
  usar `shouldInstall` em vez de `isNewer`;
- `ota_marker::setRequest(bool force)` / `consumeRequest(bool *forceOut)`: o
  modo forcado viaja para o boot seguinte numa segunda chave NVS (`reqf`),
  sempre regravada junto com o pedido - um `/ota` normal depois de um
  `/ota force` nao herda o force;
- parser: `/ota` aceita **apenas** o argumento `force` (qualquer outro invalida
  o comando), com `TgCommand::OtaForce` proprio;
- respostas: `/ota force` responde `Instalação forçada: <tag>` e, se a consulta
  recusar por rascunho/pre-lancamento, `Instalação forçada recusada: ...` - os
  dois textos existem para o operador nunca confundir os dois comandos.

**Custo:** `/h` passa de 458 para **498 B** de `TG_MESSAGE_MAX` (512) com a
sub-linha `  /ota force - instala mesmo igual ou anterior`; duas funcoes novas
de texto (~200 B de flash) e uma chave NVS extra de 1 byte. RAM: inalterada.
**Teste:** `hosttest.cpp` cobre o parser (`/ota`, `/ota force`, `/OTA FORCE`,
argumento invalido), a tabela de `shouldInstall` (igual/anterior/posterior e tag
invalida com e sem force) e as duas mensagens; `check_logic.py` confere a
sub-linha no `/h` e o novo tamanho.


## D24 - Reinicio comandado nao gera diagnostico (nem no /status) + codigo cru do RTC

**Decisao (duas partes):**

1. **A regra de "reinicio esperado" vale para TODAS as superficies.** Em `/reboot`
   e `/ota` nao aparece o bloco do aviso de boot (D22) **nem** a linha
   `Reinícios: ...` do `/status`: o operador pediu o reinicio, e diagnostico de
   execucao anterior ali e' ruido. A regra continua em um lugar so'
   (`bootReasonIsExpected`, `include/boot_reason.h`) e agora e' aplicada por
   `formatRebootLine()` alem de `buildBootMessage()`.

2. **O bloco de diagnostico passou a mostrar o codigo CRU do registro de reset do
   RTC**, por CPU, numa segunda linha dentro do mesmo `<blockquote>`:

```text
Reiniciado.
Motivo: Watchdog de hardware
Versão: 2.2.6

▌Rodou 7h 25m | heap 144k (mín 122k) | RSSI -65 dBm
▌RTC 16/16
```

**Por que:** `esp_reset_reason()` (que gera o `Motivo:`) colapsa causas
diferentes no mesmo valor - os tres watchdogs caem em `ESP_RST_WDT` e um corte de
energia pode sair como WDT. O registro do RTC distingue o que interessa:

| RTC | significado |
|-----|-------------|
| 1 | `POWERON_RESET` - energizacao limpa |
| 3 / 12 | `SW_RESET` / `SW_CPU_RESET` - reinicio por software |
| 4 | `OWDT_RESET` - watchdog legado |
| 7 / 8 | `TG0WDT_SYS_RESET` / `TG1WDT_SYS_RESET` - watchdog de timer |
| 9 / 13 | `RTCWDT_SYS_RESET` / `RTCWDT_CPU_RESET` - watchdog do RTC |
| 11 | `TGWDT_CPU_RESET` - watchdog de timer na CPU |
| 14 | `EXT_CPU_RESET` - CPU1 reiniciada pela CPU0 (normal) |
| **15** | **`RTCWDT_BROWN_OUT_RESET`** - a alimentacao caiu (queda de tensao) |
| **16** | **`RTCWDT_RTC_RESET`** - watchdog do RTC (travamento, nao queda) |

Na pratica: **15** confirma a hipotese de alimentacao (H1) e **16** aponta
travamento com o rail estavel - a leitura do CPU0 e' a que vale. O CPU1 mostra 14
quase sempre, porque e' reiniciada pela CPU0.

**Implementacao:** `RomResetCodes` (`include/boot_reason.h`, campos `cpu0`/`cpu1`);
`Telegram::begin()` le `esp_rom_get_reset_reason(0/1)` uma vez (`m_romReset`) e
registra no serial (`TG: boot=<motivo> | reset RTC 15/14`); `buildBootMessage`
recebe o par; `TelegramStatusData::romReset` alimenta a linha do `/status`.

**Sem checkpoint** (primeiro boot depois de gravar a imagem) o bloco fica so' com
a linha do RTC - o diagnostico nao desaparece.

**Custo:** `/status` no pior caso 480 -> **494 B** de `TG_MESSAGE_MAX` (512);
aviso de boot +1 linha (~14 B). RAM: 2 bytes no objeto do Telegram. Nenhum aviso
novo de compilacao (o buffer de `Rodou` foi a 96 B para o `-Wformat-truncation`
nao acusar o intervalo do RSSI).
**Teste:** `hosttest.cpp` confere o bloco com `RTC 15/14`, o par sem RSSI, o caso
sem checkpoint, a linha do `/status` com RTC e a ausencia dela em `/reboot` e
`/ota`; `check_logic.py` mede o pior caso e repete os mesmos cenarios.


## D25 - "/reset" em dois passos (zerar mínimos e máximos sem PC)

**Decisao:** comando novo do Telegram, em DOIS passos, para colocar o aparelho em
producao sem ligar no PC:

```text
/reset       -> arma o reset do historico (minimos e maximos)
/reset all   -> arma o reset de fabrica (historico + estado dos alertas)
/reset ok    -> confirma o que estiver armado
```

O pedido armado vive so' em RAM (um reboot desarma) e vale
`TELEGRAM_RESET_CONFIRM_MS` = **2 min**: um `/reset` seguido de silencio nao apaga
nada depois. `/reset ok` sem pedido valido responde "Nenhum reset aguardando
confirmacao" e nao toca em nada. Argumento diferente de `all`/`ok` devolve o uso
(o comando nunca e' ignorado em silencio).

**O que o `/reset` apaga** (`History::reset`): `/h-days-a.dat`,
`/h-days-b.dat` (anel de 30 dias), `/h-cur-a.dat`, `/h-cur-b.dat` (snapshot do
dia) - e zera o estado em RAM (`m_acc`, `m_snap`, `m_haveTable`,
`m_haveSnapshot`, `m_dayStarted`, `m_pending`, geracoes). O `/status` passa a
mostrar `-` nas quatro linhas imediatamente; a primeira amostra valida comeca um
dia novo e o proximo snapshot (ate 5 min) recria o arquivo. Os cronometros de
`millis()` NAO sao zerados, para o snapshot nao disparar com o dia ainda vazio.

**O que ele NAO apaga (de proposito):**

| dado | onde | por que fica |
|---|---|---|
| limites de alerta (percentuais) | `/w-alerts-*.dat` | sao configuracao do operador, nao historico |
| fila de publicacoes pendentes | `/queue*` | sao medicoes reais ainda nao publicadas |
| offset do Telegram, marcadores OTA, contador de reinicios | NVS | nao tem relacao com minimos e maximos |

**`/reset all`** acrescenta `AlertMonitor::resetLevel()`: nivel volta a NORMAL e a
fila de alertas pendentes e' descartada - a configuracao continua igual. O
`m_rebaselined` e' ligado de proposito, para o rebaseline pos-reboot nao desfazer
o NORMAL em silencio; assim, se o tanque estiver REALMENTE em atencao/critico, o
alerta correspondente e' emitido na avaliacao seguinte (o operador pediu para
nascer limpo, nao para ignorar o estado real).

**Sem reboot:** o efeito e' imediato e a resposta do comando ja informa quantos
dias foram apagados. Falha de LittleFS nao e' escondida: a resposta diz
`Falha ao apagar o histórico: <motivo>` e o aparelho segue operando.

**Implementacao:** `TgCommand::Reset` + `parseResetArgs()` (puro) no parser;
`Telegram::answerReset()` arma/confirma e preenche a mensagem, que sai pelo
caminho comum de `answerCommand` (o `/reset` nunca reinicia);
`TelegramContext::history` passou a `History *` (nao-const) para o reset;
mensagens em `include/telegram_text.h` (pedido, conclusao, expirado, uso, falha);
`/h` ganhou as duas sub-linhas.

**Custo:** `TG_MESSAGE_MAX` 512 -> **640** e `kFormCapacity` 1664 -> **2048**
(+128 B no buffer da mensagem, +384 B no formulario: **+512 B de RAM**, agora
16,5%); `/h` 498 -> **610 B** de 640; flash +~2,4 KB. O prazo de 2 min aparece no
texto como literal porque `telegram_text.h` e' puro (nao inclui `config.h`, que
depende de `Arduino.h`): um `static_assert` em `config.h` amarra
`TELEGRAM_RESET_CONFIRM_MS` ao texto.
**Teste:** `hosttest.cpp` cobre o parser (`/reset`, `all`, `ok`, maiusculas,
argumento invalido), `parseResetArgs`, as cinco mensagens, os tamanhos e a
presenca no `/h`; `check_logic.py` confere os 9 tokens, as sub-linhas do `/h`, o
prazo de 2 min e os limites de tamanho.


## D26 - Layout do /help: titulo, blocos e recuos

**Decisao:** o `/help` passou a ter a forma aprovada (imagem de referencia):

```text
<b>Comandos disponíveis</b>

<u>Operacionais:</u>
/help | /h - lista os comandos
/status | /s – mostra a situação atual
/warnings | /w – lista os limites de alertas de nível
/w [a] [c] [m] – define os limites percentuais de atenção, crítico e margem de retorno
····[a] = atenção (1 a 100)
····[c] = crítico (1 a 100)
····[m] = margem de retorno (1 a 100)
····ex.: /w 30 20 5

<u>Administrativos:</u>
/reboot - reinicia o dispositivo
/ota [force] - instala uma nova versão (se disponível)
···············ou a que estiver publicada (com a opção force)
/reset [all] - apaga mínimos e máximos
···············ou todos os dados (com a opção all)
```

(`·` = espaco NAO separavel; as tags aparecem cruas aqui so' para documentacao.)

**O que mudou:** titulo em negrito **sem dois-pontos**, dois blocos com subtitulo
sublinhado (`<u>`), nomes separados por `|`, descricao com o mesmo separador da
imagem (hifen em `/help` e nos administrativos, travessao nos demais), sub-linhas
do `/w` recuadas em 4 colunas e as continuacoes de `/ota` e `/reset` recuadas em
15 colunas (alinhadas sob a descricao - as duas tem a mesma largura de prefixo).
`/reset ok` (confirmacao) continua documentado nas mensagens do proprio comando,
nao no `/h`.

**Por que NBSP e nao espacos:** fora de `<pre>` o Telegram colapsa espacos ASCII -
foi exatamente o motivo pelo qual a tabela do `/status` precisou de `<pre>`. Como
`<pre>` nao admite negrito nem sublinhado, o recuo usa **U+00A0 (2 bytes em
UTF-8)**, montado por `fillNbsp()`; o `urlEncode()` o envia como `%C2%A0`.

**Custo:** `TG_MESSAGE_MAX` 640 -> **768** e `kFormCapacity` 2048 -> **2432**
(+128 B no buffer da mensagem e +384 B no formulario: **+512 B de RAM**). O `/h`
renderizado mede **709 dos 768 B** (o `/status` no pior caso continua em 494).
Flash: +~0,2 KB.
**Teste:** `hosttest.cpp` confere o titulo em negrito, os dois subtitulos
sublinhados, `/ota [force]`/`/reset [all]` nas proprias linhas, as continuacoes
documentadas e a **contagem** de NBSP antes de cada linha recuada;
`check_logic.py` monta o `/h` renderizado (substituindo os seis `%s` pelos
recuos), mede os 709 B e valida o mesmo recuo.


## D27 - Variacao minima de publicacao no ThingsBoard: 100 L

**Decisao:** o delta que justifica uma publicacao por mudanca significativa passa
de **50 L para 100 L** (`TB_PUBLISH_DELTA_LITERS`, `include/config.h`). Ele continua
sendo o UNICO ponto de configuracao: `src/thingsboard_manager.cpp` apenas repassa a
constante para `publish_policy::decide()`.

**Por que:** 100 L sao ~2,4 mm de nivel (100 / 41,52 L/mm) e ~0,25% do teto
operacional de 30.000 L (D28). Filtra a ondulacao natural do reservatorio sem
esconder uma mudanca real de volume, e a publicacao por mudanca deixa de gastar
uma mensagem a cada 50 L.

**O que NAO muda:**

- `FIRST` (primeira leitura valida do boot), `RECONNECT` (primeira publicacao
  depois de reconectar ao MQTT) e `HEARTBEAT` (1 h) nao dependem do delta;
- `TB_MIN_PUBLISH_INTERVAL_MS` (10 s) continua valendo: o delta so publica
  depois do intervalo minimo;
- a fila offline continua recebendo toda amostra que a politica aprova - o delta
  decide quando publicar, nao o que guardar;
- formato persistido, historico, alertas e textos do Telegram: intocados.

**Custo:** nenhum em RAM, flash ou formato persistido. So a frequencia de
mensagens MQTT cai quando o nivel varia lentamente. Versao do firmware: **2.4.2**.

**Teste:** `hosttest.cpp` cobre a fronteira 99 L/100 L, o intervalo minimo e os
cenarios offline. `check_logic.py` LE `TB_PUBLISH_DELTA_LITERS` de
`include/config.h` (em vez de repetir o numero), usa o valor nas fronteiras e
confere que ele vale 100 L, para o espelho nunca divergir do firmware.

## D28 - Teto operacional (100% dos alertas) = 30.000 L

**Decisao:** o limite operacional de volume passa de **40.000 L para 30.000 L**
(`volume::kMaxOperationalLiters`, `include/volume.h`), que e o volume maximo do
reservatorio. Continua sendo o UNICO ponto de configuracao: ele limita o volume
publicado/apresentado (display, ThingsBoard, fila offline, historico, taxa,
alertas e Telegram) **e** e a referencia de 100% dos percentuais de alerta
(`alerts::maxReferenceLiters()`), de modo que os dois usos nao podem divergir.

**O que o firmware NAO precisou mudar:** nenhum consumidor recalcula o teto.
`src/volume.cpp` (clamp), `alerts.h` (percentual -> litros), `telegram_text.h`
(`/w` e `/status`) e `src/main.cpp` (log de boot) leem a constante. Os
percentuais configurados por `/w` continuam persistidos como percentuais
(registro `WCFG` de 32 B, inalterado): os litros derivados sao recalculados no
boot. Nenhum formato persistido mudou.

**Numeros com os limites de fabrica (60/30/5):**

| | Antes (40.000 L) | Agora (30.000 L) |
|---|---:|---:|
| Referencia de 100% | 40.000 L | **30.000 L** |
| Atencao 60% | 24.000 L | **18.000 L** |
| Critico 30% | 12.000 L | **9.000 L** |
| Recuperacao do critico 35% | 14.000 L | **10.500 L** |
| Recuperacao da atencao 65% | 26.000 L | **19.500 L** |

Em nivel: os quatro limiares caem de 578/289/337/626 mm para
**434/217/253/470 mm**. O CYCLE do simulador continua cruzando os quatro avisos,
agora em ~76/105/141/170 s de um ciclo de 240 s.

**Consequencias aceitas:**

- a curva continua subindo ate 41.520 L (1000 mm): acima de **~785,8 mV
  (~722 mm)** o volume lido fica PRESO em 30.000 L. Enquanto o reservatorio nao
  passar de 30.000 L, a faixa 722..1000 mm nao e usada;
- o `/status` pode mostrar maximos acima de 30.000 L por ate 30 dias: sao linhas
  do anel de historico gravadas por um firmware anterior (teto de 40.000 L) que
  nao sao reescritas - o painel continua fiel ao que foi medido;
- o `/w` passa a mostrar `100% = 30.000 L`, `60% = 18.000 L` e `30% = 9.000 L`
  (mesmos percentuais, litros recalculados);
- o aviso de alerta no Telegram continua mostrando o volume da transicao, que
  agora nunca passa de 30.000 L.

**Custo:** nenhum em RAM, flash ou formato. O `/w` fica 1 byte menor (**220 B**) e
o `/status` no pior caso continua em 494 B de `TG_MESSAGE_MAX` (768). Versao do
firmware: **2.4.3**.

**Teste:** `hosttest.cpp` e `check_logic.py` passaram a exigir 30.000 L de
referencia, os limiares 18.000/9.000 L (entrada) e 19.500/10.500 L (recuperacao),
as fronteiras 18.001/18.000/9.000/10.500/19.500 L, a tensao de entrada do teto
(`milliVoltsForLiters(30000)` mais/menos 2 mV) e o texto do `/w`. O teste do
simulador passou a limitar o esperado geometrico ao teto, para o clamp nao ser
lido como erro de ADC. `check_logic.py` tambem confere que a constante lida de
`volume.h` vale 30.000 L.

## Pendencias de medicao (nao decididas por suposicao)

1. Atenuacao definitiva do ADC (D2). Curva de calibracao por mV: **implementada**
   (D13) com tensoes reconstruidas; falta apenas a conferencia direta com
   multimetro ou pela media de `adc_mv=` no modo `TEST_SENSOR`.
2. Pisos de heap do Telegram, pico de sessao e recuperacao, medidos no ESP32 (D5).
3. Bloqueio efetivo do `loop()` no MQTT e no Telegram e efeito na aquisicao de 250 ms (D6).
4. Stack high-water do `loopTask` e decisao sobre WDT explicito (D9).
5. Confirmacao de que `ftruncate()` funciona no VFS do LittleFS instalado (D4).
6. Tabela de particoes customizada somente se OTA for requisito futuro (D3).
7. ~~Revisao do teto operacional de 40.000 L~~ **resolvida no D28** (2026-12-07): o teto passou a 30.000 L, o volume maximo do reservatorio.

## Criterio de conclusao da Etapa 1

- Estrutura independente criada, sem qualquer alteracao no projeto original.
- Modulos puros copiados byte a byte (SHA-256 conferido) e compilando no ESP32.
- `platformio.ini` com `esp32dev`, `no_ota.csv`, LittleFS, C++17 e dependencias fixadas.
- Este documento e a rastreabilidade registrados em `docs/`.

