"""Verificacao numerica de src/moving_average.cpp, src/volume.cpp e alerts.h.

Este PC nao possui compilador C++ nativo com biblioteca padrao (so ha o
cross-compiler xtensa do ESP32), portanto a conferencia dos valores e feita
aqui, reproduzindo passo a passo o mesmo algoritmo com precisao float32
(struct 'f'), igual ao 'float' do ESP32. O teste C++ equivalente esta em
tools/host_test/hosttest.cpp.

As constantes de calibracao (curva mV -> litros e limite operacional) e as
faixas dos cenarios do simulador sao lidas dos headers REAIS do projeto: se
elas mudarem sem que este verificador acompanhe, o script falha.
"""
import math
import os
import re
import struct

F32 = lambda x: struct.unpack('f', struct.pack('f', float(x)))[0]

HERE = os.path.dirname(os.path.abspath(__file__))
INCLUDE_DIR = os.path.join(HERE, '..', '..', 'include')


class MovingAverage:
    """Copia de include/moving_average.h + src/moving_average.cpp."""

    def __init__(self, window=50):
        self.k_max = 50
        self.window = min(max(window, 1), self.k_max)
        self.buf = [0.0] * self.k_max
        self.next = 0
        self.count = 0
        self.sum = F32(0.0)

    def add(self, value):
        if self.count == self.window:
            self.sum = F32(self.sum - self.buf[self.next])
        else:
            self.count += 1
        self.buf[self.next] = F32(value)
        self.sum = F32(self.sum + F32(value))
        self.next += 1
        if self.next >= self.window:
            self.next = 0

    def average(self):
        if self.count == 0:
            return F32(0.0)
        return F32(self.sum / F32(self.count))


def read_header(name):
    path = os.path.join(INCLUDE_DIR, name)
    with open(path, encoding='utf-8', errors='replace') as handle:
        return handle.read()


def read_const(name, text=None, pattern=None):
    """Le uma constante real de um header do projeto."""
    text = read_header('config.h') if text is None else text
    rx = pattern or (r'constexpr\s+[\w:]+\s+' + name + r'\s*=\s*([-\d.]+)[fFuUlL]*;')
    match = re.search(rx, text)
    if match is None:
        raise SystemExit('constante %s nao encontrada no header' % name)
    return float(match.group(1))


# ---------------------------------------------------------------------------
#  Curva de calibracao: copia de include/volume.h + src/volume.cpp
# ---------------------------------------------------------------------------
def _read_cal_points():
    path = os.path.join(HERE, '..', '..', 'src', 'volume.cpp')
    with open(path, encoding='utf-8', errors='replace') as handle:
        text = handle.read()
    body = re.search(r'kCalPoints\[\]\s*=\s*\{(.*?)\};', text, re.S)
    if body is None:
        raise SystemExit('tabela kCalPoints nao encontrada em src/volume.cpp')
    pairs = re.findall(r'\{\s*([\d.]+)f\s*,\s*([\d.]+)f\s*\}', body.group(1))
    return tuple((float(mv), float(liters)) for mv, liters in pairs)


CAL_POINTS = _read_cal_points()
MAX_OPERATIONAL_LITERS = read_const(
    'kMaxOperationalLiters', read_header('volume.h'))
LITERS_PER_MM = read_const('kLitersPerMm', read_header('volume.h'))
ADC_VREF = read_const('kAdcReferenceV', read_header('volume.h'))
ADC_MAX = read_const('kAdcMaxCounts', read_header('volume.h'))

# Delta minimo de publicacao por mudanca significativa: lido de config.h, para o
# espelho nunca divergir do firmware (D27).
TB_PUBLISH_DELTA_LITERS = read_const('TB_PUBLISH_DELTA_LITERS')

# Cadeia do programa original (congelada): NAO participa da conversao nova,
# serve apenas de referencia historica do tamanho da correcao.
LEGACY_OFFSET_MM = 50.0
LEGACY_CORRECTION = 1.05


def liters_for_mv(mv):
    """Copia de volume::litersForMilliVolts (curva pura, sem teto)."""
    mv = F32(mv)
    if not (mv > CAL_POINTS[0][0]):
        return CAL_POINTS[0][1]
    for i in range(1, len(CAL_POINTS)):
        x0, y0 = CAL_POINTS[i - 1]
        x1, y1 = CAL_POINTS[i]
        if mv <= x1:
            return F32(y0 + F32(F32(y1 - y0) * F32(F32(mv - x0) / F32(x1 - x0))))
    return CAL_POINTS[-1][1]


def liters_from_mv(mv):
    """Copia de volume::litersFromMilliVolts (curva + teto operacional)."""
    liters = liters_for_mv(mv)
    return MAX_OPERATIONAL_LITERS if liters > MAX_OPERATIONAL_LITERS else liters


def mv_for_liters(liters):
    """Copia de volume::milliVoltsForLiters (inverso, usado pelo simulador)."""
    liters = F32(liters)
    if not (liters > CAL_POINTS[0][1]):
        return CAL_POINTS[0][0]
    for i in range(1, len(CAL_POINTS)):
        y0, x0 = CAL_POINTS[i - 1][1], CAL_POINTS[i - 1][0]
        y1, x1 = CAL_POINTS[i][1], CAL_POINTS[i][0]
        if liters <= y1:
            return F32(x0 + F32(F32(x1 - x0) * F32(F32(liters - y0) / F32(y1 - y0))))
    return CAL_POINTS[-1][0]


def mv_from_adc(adc):
    """Copia de volume::milliVoltsFromAdc."""
    return F32(F32(F32(adc) * F32(ADC_VREF * 1000.0)) / ADC_MAX)


def level_mm_to_adc(level_mm):
    """Copia de volume::levelMmToAdc (nivel geometrico -> contagem do ADC)."""
    if level_mm < 0.0:
        level_mm = 0.0
    liters = F32(F32(level_mm) * LITERS_PER_MM)
    return F32(mv_for_liters(liters) * F32(ADC_MAX / F32(ADC_VREF * 1000.0)))


def volume_compute(adc, milli_volts):
    """Copia de volume::compute: (mV, nivel equivalente, litros)."""
    liters = liters_from_mv(milli_volts)
    return F32(milli_volts), F32(F32(liters) / LITERS_PER_MM), liters


def original_liters(adc):
    """Cadeia ANTIGA congelada (inteiros), so para comparacao historica."""
    tensao = adc * (3.3 / 1023.0)
    leitura = int(tensao / 1.1 * 1000.0)
    nivel = int((leitura - LEGACY_OFFSET_MM) / LEGACY_CORRECTION)
    if nivel < 0:
        nivel = 0
    return int(nivel * 41.52)


def decide_publish(inp):
    """Copia de include/publish_policy.h (publish_policy::decide)."""
    if not inp['sampleValid']:
        return 'NONE'
    if not inp['hasPublished']:
        return 'FIRST'
    if inp['publishAfterReconnect']:
        return 'RECONNECT'
    since = (inp['nowMs'] - inp['lastPublishMs']) & 0xFFFFFFFF
    changed = abs(F32(inp['volumeL'] - inp['lastPublishedL'])) >= inp['deltaLiters']
    if changed and since >= inp['minIntervalMs']:
        return 'DELTA'
    if since >= inp['heartbeatMs']:
        return 'HEARTBEAT'
    return 'NONE'


class PublishGate:
    """Copia da resolucao de ThingsBoard::update()/enqueue().

    Reproduz a separacao entre decisao (sempre, com ou sem transporte) e
    transporte (condicional): sem sessao MQTT ou com backlog pendente a amostra
    vira registro na fila, e o baseline da politica so avanca depois de a
    gravacao ser confirmada.
    """

    def __init__(self, delta=TB_PUBLISH_DELTA_LITERS, heartbeat_ms=3600000,
                 min_interval_ms=10000):
        self.delta = F32(delta)
        self.heartbeat_ms = heartbeat_ms
        self.min_interval_ms = min_interval_ms
        self.has_published = False
        self.publish_after_reconnect = False
        self.last_published = F32(0.0)
        self.last_publish_ms = 0
        self.pending = 0        # registros pendentes na fila offline
        self.append_ok = True   # LittleFS disponivel / gravacao confirmada
        self.published = 0
        self.enqueued = 0
        self.last_reason = 'NONE'

    def connection_lost(self):
        self.publish_after_reconnect = True

    def _register(self, now_ms, volume):
        self.has_published = True
        self.last_published = F32(volume)
        self.last_publish_ms = now_ms

    def _enqueue(self, now_ms, volume):
        if not self.append_ok:
            return False
        self._register(now_ms, volume)
        self.publish_after_reconnect = False
        self.pending += 1
        self.enqueued += 1
        return True

    def step(self, now_ms, volume, online):
        self.last_reason = decide_publish({
            'sampleValid': True,
            'hasPublished': self.has_published,
            'publishAfterReconnect': self.publish_after_reconnect,
            'volumeL': F32(volume),
            'lastPublishedL': self.last_published,
            'nowMs': now_ms,
            'lastPublishMs': self.last_publish_ms,
            'deltaLiters': self.delta,
            'heartbeatMs': self.heartbeat_ms,
            'minIntervalMs': self.min_interval_ms,
        })
        if self.last_reason == 'NONE':
            return self.last_reason
        if online and self.pending == 0:
            self._register(now_ms, volume)
            self.publish_after_reconnect = False
            self.published += 1
            return self.last_reason
        self._enqueue(now_ms, volume)
        return self.last_reason


# ---------------------------------------------------------------------------
#  Alertas de nivel: copia de include/alerts.h
#
#  Os percentuais configurados sao a UNICA coisa persistida (registro WCFG de
#  32 B). Os litros de cada limiar sao derivados na hora a partir da referencia
#  de 100% (volume::kMaxOperationalLiters).
# ---------------------------------------------------------------------------
ALERT_RECORD_SIZE = 32
ALERT_RECORD_MAGIC = 0x47464357      # "WCFG"
ALERT_RECORD_VERSION = 1

NORMAL, RISK, CRITICAL = 0, 1, 2
(NONE_EVENT, RISK_ENTERED, CRITICAL_ENTERED,
 CRITICAL_RECOVERED, RISK_RECOVERED) = range(5)


def crc32(data):
    crc = 0xFFFFFFFF
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ (0xEDB88320 if (crc & 1) else 0)
    return (~crc) & 0xFFFFFFFF


def alert_reference():
    """Copia de alerts::maxReferenceLiters()."""
    return MAX_OPERATIONAL_LITERS


def liters_for_pct(pct):
    """Copia de alerts::litersForPct()."""
    return F32(alert_reference() * F32(pct / 100.0))


def enter_risk_liters(cfg):
    return liters_for_pct(cfg['risk'])


def enter_critical_liters(cfg):
    return liters_for_pct(cfg['critical'])


def recover_risk_liters(cfg):
    return liters_for_pct(cfg['risk'] + cfg['hist'])


def recover_critical_liters(cfg):
    return liters_for_pct(cfg['critical'] + cfg['hist'])


def alert_level_for(cfg, volume):
    """Copia de alerts::levelFor()."""
    if volume <= enter_critical_liters(cfg):
        return CRITICAL
    if volume <= enter_risk_liters(cfg):
        return RISK
    return NORMAL


def alert_step(state, cfg, volume):
    """Copia de alerts::step() (uma transicao por chamada)."""
    if state == CRITICAL:
        if volume >= recover_critical_liters(cfg):
            return RISK, CRITICAL_RECOVERED
        return state, NONE_EVENT
    if state == RISK:
        if volume >= recover_risk_liters(cfg):
            return NORMAL, RISK_RECOVERED
        if volume <= enter_critical_liters(cfg):
            return CRITICAL, CRITICAL_ENTERED
        return state, NONE_EVENT
    if volume <= enter_critical_liters(cfg):
        return CRITICAL, CRITICAL_ENTERED
    if volume <= enter_risk_liters(cfg):
        return RISK, RISK_ENTERED
    return state, NONE_EVENT


def encode_alert_record(cfg, level, event, volume, generation):
    """Copia de alerts::encodeRecord() (layout de 32 B)."""
    out = bytearray(ALERT_RECORD_SIZE)
    struct.pack_into('<I', out, 0, ALERT_RECORD_MAGIC)
    out[4] = ALERT_RECORD_VERSION
    out[5] = cfg['risk']
    out[6] = cfg['critical']
    out[7] = cfg['hist']
    out[8] = level
    out[9] = 1
    out[10] = event
    struct.pack_into('<f', out, 11, F32(volume))
    struct.pack_into('<I', out, 20, generation)
    struct.pack_into('<I', out, 28, crc32(bytes(out[:28])))
    return bytes(out)


def decode_alert_record(raw):
    """Copia de alerts::decodeRecord() (magic, versao e CRC)."""
    if len(raw) != ALERT_RECORD_SIZE:
        return None
    if struct.unpack('<I', raw[0:4])[0] != ALERT_RECORD_MAGIC:
        return None
    if raw[4] != ALERT_RECORD_VERSION:
        return None
    if struct.unpack('<I', raw[28:32])[0] != crc32(raw[:28]):
        return None
    return {'risk': raw[5], 'critical': raw[6], 'hist': raw[7], 'level': raw[8]}


# ---------------------------------------------------------------------------
#  /status: formato e tamanho da mensagem (copia de include/telegram_text.h)
#
#  A linha de rede entra imediatamente antes da linha de firmware. Aqui tambem
#  se confere que a mensagem do pior caso cabe em TG_MESSAGE_MAX e que o
#  formulario do POST (kFormCapacity, em src/telegram.cpp) comporta o texto
#  depois do URL-encoding - os dois limites que precisam andar juntos.
# ---------------------------------------------------------------------------
def read_src(name):
    path = os.path.join(HERE, '..', '..', 'src', name)
    with open(path, encoding='utf-8', errors='replace') as handle:
        return handle.read()


TG_MESSAGE_MAX = int(
    read_const('TG_MESSAGE_MAX', read_header('telegram_text.h')))
FORM_CAPACITY = int(
    re.search(r'kFormCapacity\s*=\s*(\d+)\s*;',
              read_src('telegram.cpp')).group(1))
RATE_STABLE_LPM = read_const('RATE_STABLE_LPM', read_header('rate.h'))

BADGES = {
    'RISK': '\u26a0\ufe0f <b>ATEN\u00c7\u00c3O</b>',
    'CRITICAL': '\u203c\ufe0f <b>CR\u00cdTICO</b>',
    'NORMAL': '\u2705 <b>NORMAL</b>',
}


def grouped(value):
    """Copia de formatGroupedLong (separador de milhar por ponto)."""
    value = int(value)
    text = str(abs(value))
    parts = []
    while len(text) > 3:
        parts.insert(0, text[-3:])
        text = text[:-3]
    parts.insert(0, text)
    return ('-' if value < 0 else '') + '.'.join(parts)


def liters_keycap(liters):
    """Copia de formatLitersKeycap: cada digito vira ASCII + U+FE0F + U+20E3."""
    value = int(liters + 0.5) if liters >= 0 else int(liters - 0.5)
    out = []
    for char in grouped(value):
        out.append(char + '\ufe0f\u20e3' if char.isdigit() else char)
    return ''.join(out)


def rate_text(liters_per_minute, has_rate):
    """Copia de formatRate."""
    if not has_rate:
        return 'sem base'
    if -RATE_STABLE_LPM < liters_per_minute < RATE_STABLE_LPM:
        return '\u2192 est\u00e1vel'
    arrow = '\u2191' if liters_per_minute > 0 else '\u2193'
    return '%s %s L/min' % (arrow, grouped(int(abs(liters_per_minute) + 0.5)))


def uptime_text(seconds):
    """Copia de formatUptime."""
    days = seconds // 86400
    hours = (seconds // 3600) % 24
    minutes = (seconds // 60) % 60
    if days > 0:
        return '%dd %dh %dm' % (days, hours, minutes)
    if hours > 0:
        return '%dh %dm' % (hours, minutes)
    return '%dm' % minutes


def status_row(label, has_data, low, high):
    """Copia de formatStatusRow (rotulo com 8 colunas, valores com 7)."""
    if has_data:
        low_text = grouped(int(low + 0.5) if low >= 0 else int(low - 0.5))
        high_text = grouped(int(high + 0.5) if high >= 0 else int(high - 0.5))
    else:
        low_text = high_text = '-'
    return '%-8s|%7s |%7s |' % (label, low_text, high_text)


def status_table(rows):
    """Copia de formatStatusTable (bloco <pre>).

    O rotulo do cabecalho leva um ESPACO no literal: "Período" tem 7 caracteres
    mas 8 bytes em UTF-8, entao %-8s nao o preencheria (ver o comentario no
    header).
    """
    body = '\n'.join(status_row(*row) for row in rows)
    return ('<pre>%-8s|%7s |%7s |\n'
            '--------|--------|--------|\n'
            '%s</pre>' % ('Per\u00edodo ', '    M\u00edn', '    M\u00e1x', body))


def wifi_line(ssid, rssi):
    """Copia de formatWifiLine (linha de rede do /status).

    O literal comeca com '\n': no /status ele entra como bloco proprio, depois da
    tabela, e o separador e' a quebra embutida (nao um '\n' extra no formato).
    """
    if not ssid:
        return '\nRede wi-fi: sem conex\u00e3o'
    return '\nRede wi-fi: %s   RSSI: %d dBm' % (ssid, rssi)


def heap_k(bytes_value):
    """Copia de formatHeapK: heap em KB arredondado ("84k")."""
    return '%dk' % ((bytes_value + 512) // 1024)


def reboot_line(data):
    """Copia de formatRebootLine (linha de diagnostico do /status)."""
    if boot_reason_is_expected(data.get('boot_reason_code')):
        return ''
    rom = 'RTC %d/%d' % (data['rom_cpu0'], data['rom_cpu1'])
    if not data.get('previous_valid'):
        return 'Rein\u00edcios: %d | \u00faltimo: %s | %s' % (
            data['boot_count'], data['boot_reason'], rom)
    return 'Rein\u00edcios: %d | \u00faltimo: %s, %s, heap %s/%s | %s' % (
        data['boot_count'], data['boot_reason'],
        uptime_text(data['previous_uptime']), heap_k(data['previous_heap']),
        heap_k(data['previous_min_heap']), rom)


def status_message(data):
    """Copia de buildStatusMessage (rede antes da versao, reinicios no fim)."""
    table = status_table(data['rows'])
    rate = rate_text(data['rate'], data['has_rate'])
    wifi = wifi_line(data['ssid'], data['rssi'])
    uptime = uptime_text(data['uptime'])
    reboot = '\n' + reboot_line(data) if data.get('has_reboot') else ''
    if not data['has_level']:
        return ('Volume atual: sem leitura\n'
                '\n'
                'Tend\u00eancia (5 min): %s\n'
                '\n'
                '%s\n'
                '%s\n'
                'Vers\u00e3o: %s\n'
                'Uptime: %s%s' % (rate, table, wifi, data['version'], uptime,
                                  reboot))
    return ('Volume atual: %s\n'
            '\n'
            '%s\n'
            '\n'
            'Tend\u00eancia (5 min): %s\n'
            '\n'
            '%s\n'
            '%s\n'
            'Vers\u00e3o: %s\n'
            'Uptime: %s%s' % (BADGES[data['level']], liters_keycap(data['volume']),
                              rate, table, wifi, data['version'], uptime, reboot))


def url_encoded_length(text):
    """Tamanho do texto depois do urlEncode() de src/telegram.cpp."""
    total = 0
    for byte in text.encode('utf-8'):
        safe = (chr(byte).isalnum() and byte < 128) or chr(byte) in '-_.~'
        total += 1 if safe else 3
    return total


# ---------------------------------------------------------------------------
#  /w: limites vigentes e estado atual (copia de buildWarningsLimits)
#
#  Layout conferido caractere a caractere: alinhamento por ESPACOS (sem <pre>),
#  titulo em negrito, referencia de 100% na primeira linha e o volume em
#  digitos-emoji no fim, separado por uma linha em branco.
# ---------------------------------------------------------------------------
def warnings_limits(cfg, level, volume, has_volume):
    reference = grouped(int(alert_reference() + 0.5))
    risk = grouped(int(enter_risk_liters(cfg) + 0.5))
    critical = grouped(int(enter_critical_liters(cfg) + 0.5))
    lines = [
        'Refer\u00eancia:  100%% = %s L' % reference,
        'Aten\u00e7\u00e3o: \u26a0\ufe0f %d%% = %s L' % (cfg['risk'], risk),
        'Cr\u00edtico:    \u203c\ufe0f  %d%% = %s L' % (cfg['critical'], critical),
        'Margem retorno: %d pontos %%' % cfg['hist'],
    ]
    if not has_volume:
        lines.append('Volume atual:  sem leitura')
        return '\n'.join(lines)
    lines.append('Volume atual:  %s' % BADGES[level])
    return '\n'.join(lines) + '\n\n' + liters_keycap(volume)


def warnings_message(cfg, level, volume, has_volume):
    """Copia de buildWarningsMessage (titulo em negrito + bloco)."""
    return '<b>Alertas de n\u00edvel</b>\n' + warnings_limits(
        cfg, level, volume, has_volume)


# ---------------------------------------------------------------------------
#  /h: a lista de comandos e' lida do proprio telegram_text.h
#
#  O texto do /help nao tem algoritmo: o teste le os literais do header e confere
#  que TODO token aceito pelo parser aparece na lista (comando que nao aparece no
#  /help nao existe para o operador) e que a mensagem cabe no limite.
# ---------------------------------------------------------------------------
# ---------------------------------------------------------------------------
#  Literais de um TG_TEXT(...) do header
#
#  Le apenas as strings entre parenteses da chamada (para no primeiro token que
#  nao e' literal), decodifica \n e \" e devolve o texto final. Serve para
#  conferir mensagens cujo conteudo E' a especificacao (/h e aviso de boot).
# ---------------------------------------------------------------------------
def tg_text_literals(function_name):
    text = read_header('telegram_text.h')
    match = re.search(function_name + r'\s*\(', text)
    if match is None:
        raise SystemExit('funcao %s nao encontrada em telegram_text.h'
                         % function_name)
    body = text[text.index('TG_TEXT(', match.end()) + len('TG_TEXT('):]
    parts = []
    index = 0
    while index < len(body):
        while index < len(body) and body[index] in ' \t\r\n':
            index += 1
        if index >= len(body) or body[index] != '"':
            break
        index += 1
        chunk = []
        while body[index] != '"':
            if body[index] == '\\':
                chunk.append(body[index])
                chunk.append(body[index + 1])
                index += 2
                continue
            chunk.append(body[index])
            index += 1
        parts.append(''.join(chunk))
        index += 1
    return ''.join(parts).replace('\\n', '\n').replace('\\"', '"')


def help_text_from_header():
    return tg_text_literals('buildHelpMessage')


def help_text_rendered():
    """/h RENDERIZADO: o C++ injeta os recuos em NBSP por %s.

    buildHelpMessage monta 4 sub-linhas com recuo de 4 NBSP e 2 continuacoes com
    15 NBSP (fillNbsp). Aqui o espelho substitui os seis %s na mesma ordem, para
    medir o tamanho real da mensagem e conferir o recuo.
    """
    partes = help_text_from_header().split('%s')
    if len(partes) != 7:
        raise SystemExit('/h: esperados 6 recuos %%s, encontrados %d'
                         % (len(partes) - 1))
    recuos = ['\u00a0' * 4] * 4 + ['\u00a0' * 15] * 2
    texto = partes[0]
    for recuo, parte in zip(recuos, partes[1:]):
        texto += recuo + parte
    return texto


def parser_command_tokens():
    text = read_header('telegram_text.h')
    return sorted(set(re.findall(r'tgMatchCommand\(out,\s*"(/[^"]+)"\)', text)))


# ---------------------------------------------------------------------------
#  Aviso de boot: tres linhas, SEM volume
#
#  O aviso sai ~1 s apos o reboot, quando a media movel ainda esta cheia de
#  amostras da energizacao; por isso o volume nao entra nele (ver o comentario de
#  buildBootMessage em telegram_text.h). Este teste le o formato do header e
#  falha se a linha de volume voltar.
# ---------------------------------------------------------------------------
def header_slice(start_marker, length=1600, name='telegram_text.h'):
    """Trecho de um header do projeto a partir de um marcador (lê literais)."""
    text = read_header(name)
    start = text.index(start_marker)
    return text[start:start + length]


def boot_format_from_header():
    """Literais do corpo do aviso de boot.

    buildBootMessage tem TRES chamadas de TG_TEXT - a linha "Rodou", o bloco com
    o codigo do RTC e o corpo -, entao aqui o trecho inteiro da funcao e'
    devolvido e o teste procura os literais dentro dele.
    """
    return header_slice('inline void buildBootMessage', 2600)


def boot_reason_is_expected(code_name):
    """Copia de bootReasonIsExpected: /reboot e /ota nao levam diagnostico."""
    return code_name in ('SOFTWARE_RESTART', 'OTA')


def boot_message(reason, version, note='', ran=None, reason_code=None,
                 rom=(15, 14)):
    """Copia de buildBootMessage: 3 linhas + nota + bloco de diagnostico."""
    detail = ''
    if not boot_reason_is_expected(reason_code):
        line = ''
        if ran is not None:
            line = 'Rodou %s | heap %s (m\u00edn %s)' % (
                uptime_text(ran['uptime']), heap_k(ran['heap']),
                heap_k(ran['min_heap']))
            if ran['rssi'] < 0:
                line += ' | RSSI %d dBm' % ran['rssi']
        rom_text = 'RTC %d/%d' % rom
        block = ('%s\n%s' % (line, rom_text)) if line else rom_text
        detail = '\n\n<blockquote>%s</blockquote>' % block
    return 'Reiniciado.\nMotivo: %s\nVersão: %s%s%s%s' % (
        reason, version, '\n' if note else '', note, detail)


def main():
    failures = 0

    def check(ok, label):
        nonlocal failures
        print(('  [ok]   ' if ok else '  [FALHA] ') + label)
        if not ok:
            failures += 1

    print('== MovingAverage ==')
    mv = MovingAverage(50)
    check(mv.count == 0 and mv.average() == 0.0,
          'buffer zerado: contagem 0 e media 0')

    mv.add(10.0)
    check(abs(mv.average() - 10.0) < 1e-6 and mv.count == 1,
          '1 amostra: media = 10 (posicoes nao preenchidas ignoradas)')
    mv.add(20.0)
    check(abs(mv.average() - 15.0) < 1e-6, '2 amostras: media = 15')

    full = MovingAverage(50)
    for i in range(1, 51):
        full.add(float(i))
    check(full.count == 50 and abs(full.average() - 25.5) < 1e-5,
          '50 amostras 1..50: media = 25,5 e janela cheia')

    full.add(100.0)
    check(abs(full.average() - (1275.0 - 1.0 + 100.0) / 50.0) < 1e-5,
          'janela cheia: descarta a mais antiga (media = 27,48)')

    cont = MovingAverage(50)
    history, idx, seen = [0.0] * 50, 0, 0
    rng, worst = 0x12345678, 0.0
    for _ in range(20000):
        rng ^= (rng << 13) & 0xFFFFFFFF
        rng ^= rng >> 17
        rng ^= (rng << 5) & 0xFFFFFFFF
        rng &= 0xFFFFFFFF
        value = float(rng % 100000) + 0.5
        cont.add(value)
        history[idx] = value
        idx = (idx + 1) % 50
        if seen < 50:
            seen += 1
        naive = sum(history[:seen]) / seen
        worst = max(worst, abs(naive - cont.average()))
    print('        maior desvio vs media ingenua em 20000 passos: %.6f L' % worst)
    check(worst < 0.02, 'soma acumulada equivale a media ingenua (O(1))')

    cont.count = 0
    cont.next = 0
    cont.sum = F32(0.0)
    check(cont.count == 0 and cont.average() == 0.0,
          'reset(): contagem e media voltam a zero')

    small = MovingAverage(5)
    for i in range(1, 10):
        small.add(float(i))
    check(small.count == 5 and abs(small.average() - 7.0) < 1e-6,
          'janela de 5 amostras (5..9 apos descartar 1..4)')

    print('\n== volume: curva mV -> L ==')
    check(len(CAL_POINTS) == 11,
          '11 pontos de calibracao lidos de src/volume.cpp (%d)' % len(CAL_POINTS))

    ok = True
    for mv, liters in CAL_POINTS:
        got = liters_for_mv(mv)
        if abs(got - liters) > 0.01:
            ok = False
            print('        ponto %.2f mV -> %.1f L (esperado %.1f L)'
                  % (mv, got, liters))
    check(ok, 'cada ponto da tabela devolve o volume de referencia exato')

    ok = True
    for i in range(1, len(CAL_POINTS)):
        (x0, y0), (x1, y1) = CAL_POINTS[i - 1], CAL_POINTS[i]
        mid_mv, mid_liters = 0.5 * (x0 + x1), 0.5 * (y0 + y1)
        got = liters_for_mv(mid_mv)
        if abs(got - mid_liters) > 0.5:
            ok = False
            print('        meio do trecho %d: %.2f mV -> %.1f L (esperado %.1f L)'
                  % (i, mid_mv, got, mid_liters))
    check(ok, 'interpolacao linear por trechos entre pontos adjacentes')

    zero_ok = (liters_for_mv(0.0) == 0.0 and liters_for_mv(50.0) == 0.0
               and liters_from_mv(106.0) == 0.0
               and volume_compute(0, 0.0)[2] == 0.0)
    check(zero_ok, 'abaixo de 106,46 mV: volume limitado a zero')

    top = CAL_POINTS[-1][1]
    check(abs(liters_for_mv(1100.0) - top) < 0.01
          and abs(liters_for_mv(3300.0) - top) < 0.01,
          'acima de 1092,52 mV: curva satura em %.0f L (sem extrapolacao)' % top)

    check(abs(liters_from_mv(1092.52) - MAX_OPERATIONAL_LITERS) < 0.01
          and abs(liters_from_mv(3300.0) - MAX_OPERATIONAL_LITERS) < 0.01,
          'limite operacional de %.0f L aplicado sobre a curva'
          % MAX_OPERATIONAL_LITERS)
    check(abs(MAX_OPERATIONAL_LITERS - 30000.0) < 1e-3,
          'teto operacional lido de volume.h: %.0f L (volume maximo do reservatorio)'
          % MAX_OPERATIONAL_LITERS)
    cap_mv = mv_for_liters(MAX_OPERATIONAL_LITERS)
    check(liters_from_mv(cap_mv - 2.0) < MAX_OPERATIONAL_LITERS
          and liters_from_mv(cap_mv + 2.0) == MAX_OPERATIONAL_LITERS,
          'o teto entra em vigor em ~%.1f mV (~%.0f mm)'
          % (cap_mv, MAX_OPERATIONAL_LITERS / LITERS_PER_MM))

    ok = True
    for mv, liters in CAL_POINTS:
        got = mv_for_liters(liters)
        if abs(got - mv) > 0.01:
            ok = False
            print('        inverso do ponto %.1f L -> %.2f mV (esperado %.2f mV)'
                  % (liters, got, mv))
    check(ok, 'mv_for_liters e o inverso da curva nos 11 pontos')

    print('        nivel -> ADC -> litros (erro de quantizacao do ADC)')
    worst_sim, sim_ok = 0.0, True
    for level in range(0, 1001, 100):
        counts = int(level_mm_to_adc(float(level)) + 0.5)
        _, _, liters = volume_compute(counts, mv_from_adc(counts))
        # Acima do teto o volume satura DE PROPOSITO: o esperado geometrico e'
        # limitado ao teto, senao o erro mediria o clamp e nao o ADC.
        expected = min(level * LITERS_PER_MM, MAX_OPERATIONAL_LITERS)
        error = liters - expected
        worst_sim = max(worst_sim, abs(error))
        if abs(error) > 1900.0:
            sim_ok = False
        print('        %4d mm -> ADC %3d -> %8.1f L (esperado %8.1f L, dif %+7.1f L)'
              % (level, counts, liters, expected, error))
    print('        maior erro de quantizacao: %.1f L' % worst_sim)
    check(sim_ok, 'simulador reproduz o nivel dentro do erro do ADC (< 1.900 L)')

    print('\n== referencia historica: cadeia antiga no mesmo ponto de tensao ==')
    worst = 0.0
    for mv, liters in CAL_POINTS:
        adc = int(mv * (ADC_MAX / (ADC_VREF * 1000.0)) + 0.5)
        legacy = original_liters(adc)
        worst = max(worst, abs(liters - legacy))
        print('        %7.2f mV (ADC %3d): curva=%8.1f L  antiga=%8d L  dif=%+8.1f L'
              % (mv, adc, liters, legacy, liters - legacy))
    print('        maior correcao aplicada: %.1f L' % worst)

    print('\n== publish_policy::decide (Etapa 2) ==')
    policy = {
        'sampleValid': False, 'hasPublished': False, 'publishAfterReconnect': False,
        'volumeL': 1000.0, 'lastPublishedL': 1000.0, 'nowMs': 2000,
        'lastPublishMs': 1000, 'deltaLiters': TB_PUBLISH_DELTA_LITERS,
        'heartbeatMs': 3600000, 'minIntervalMs': 10000,
    }

    def policy_case(expected, label, **changes):
        policy.update(changes)
        got = decide_publish(policy)
        check(got == expected, '%s -> %s (esperado %s)' % (label, got, expected))

    policy_case('NONE', 'sem leitura valida')
    policy_case('FIRST', 'primeira leitura valida', sampleValid=True)
    policy_case('NONE', 'volume igual, heartbeat distante', hasPublished=True)
    check(TB_PUBLISH_DELTA_LITERS == 100.0,
          'delta minimo de publicacao lido de config.h: %.0f L'
          % TB_PUBLISH_DELTA_LITERS)
    policy_case('NONE', 'variacao de %.0f L (< delta)'
                % (TB_PUBLISH_DELTA_LITERS - 1.0),
                volumeL=1000.0 + TB_PUBLISH_DELTA_LITERS - 1.0)
    policy_case('NONE', 'delta atingido antes do intervalo minimo',
                volumeL=1000.0 + TB_PUBLISH_DELTA_LITERS)
    policy_case('DELTA', 'delta de %.0f L apos 10 s' % TB_PUBLISH_DELTA_LITERS,
                nowMs=11000)
    policy_case('HEARTBEAT', '60 min sem mudanca', nowMs=1000 + 3600000, volumeL=1000.0)
    policy_case('RECONNECT', 'reconexao publica imediatamente', nowMs=2000,
                publishAfterReconnect=True)

    print('\n== offline: decisao independente do transporte ==')
    gate = PublishGate()
    gate.step(1000, 1000.0, True)
    check(gate.published == 1 and gate.pending == 0,
          'online: FIRST publica e a fila fica vazia')

    gate.connection_lost()
    check(gate.step(2000, 1000.0, False) == 'RECONNECT',
          'offline: politica decide RECONNECT')
    check(gate.pending == 1, 'offline: RECONNECT vira 1 registro')
    check(not gate.publish_after_reconnect,
          'offline: RECONNECT nao permanece como estado continuo')

    for step in range(39):
        gate.step(2250 + 250 * step, 1005.0 if step % 2 else 1000.0, False)
    check(gate.pending == 1,
          'offline ~10 s sem variacao: nenhum registro por ciclo de 250 ms')

    gate.step(12000, 1000.0 + TB_PUBLISH_DELTA_LITERS, False)
    check(gate.last_reason == 'DELTA' and gate.pending == 2,
          'offline: DELTA apos o intervalo minimo enfileira')
    gate.step(12250, 1000.0 + 2.0 * TB_PUBLISH_DELTA_LITERS, False)
    check(gate.pending == 2, 'offline: DELTA antes do intervalo minimo espera')
    gate.step(22000, 1000.0 + 2.0 * TB_PUBLISH_DELTA_LITERS, False)
    check(gate.pending == 3, 'offline: DELTA apos o intervalo enfileira de novo')

    hb = PublishGate()
    hb.step(1000, 500.0, True)
    hb.connection_lost()
    hb.step(2000, 500.0, False)
    check(hb.pending == 1, 'heartbeat: registro de reconexao enfileirado')
    hb.step(2000 + 3600000, 500.0, False)
    check(hb.last_reason == 'HEARTBEAT' and hb.pending == 2,
          'offline: heartbeat enfileira mesmo sem variacao')

    bad = PublishGate()
    bad.step(1000, 500.0, True)
    bad.connection_lost()
    bad.append_ok = False
    bad.step(2000, 500.0, False)
    check(bad.pending == 0, 'falha de gravacao: nenhum registro criado')
    check(bad.publish_after_reconnect,
          'falha de gravacao: RECONNECT continua pendente')
    check(bad.last_publish_ms == 1000,
          'falha de gravacao: baseline da politica nao avanca')
    bad.append_ok = True
    bad.step(2250, 500.0, False)
    check(bad.pending == 1 and not bad.publish_after_reconnect,
          'retentativa: grava uma unica vez e libera o RECONNECT')

    backlog = PublishGate()
    backlog.step(1000, 500.0, True)
    backlog.connection_lost()
    backlog.step(2000, 500.0, False)
    backlog.step(22000, 500.0 + TB_PUBLISH_DELTA_LITERS, False)
    backlog.step(33000, 500.0 + 2.0 * TB_PUBLISH_DELTA_LITERS, True)
    check(backlog.pending == 3 and backlog.published == 1,
          'reconexao com backlog: leitura nova entra na fila (ordem preservada)')
    backlog.pending = 0
    backlog.step(45000, 500.0 + 3.0 * TB_PUBLISH_DELTA_LITERS, True)
    check(backlog.published == 2, 'fila vazia: volta a publicar direto')

    boot = PublishGate()
    boot.step(1000, 400.0, False)
    check(boot.pending == 1 and boot.published == 0,
          'primeira leitura sem conexao: vai para a fila (FIRST)')

    print('\n== alertas: referencia de 100% e percentuais ==')
    check(abs(alert_reference() - 30000.0) < 1e-3,
          'referencia de 100%% = %.0f L (volume maximo do reservatorio, D28)'
          % alert_reference())

    cfg = {
        'risk': int(read_const('ALERT_DEFAULT_RISK_PCT')),
        'critical': int(read_const('ALERT_DEFAULT_CRITICAL_PCT')),
        'hist': int(read_const('ALERT_DEFAULT_HIST_PCT')),
    }
    check(cfg == {'risk': 60, 'critical': 30, 'hist': 5},
          'percentuais de fabrica lidos de config.h: 60/30/5')
    check(abs(enter_risk_liters(cfg) - 18000.0) < 1e-3
          and abs(enter_critical_liters(cfg) - 9000.0) < 1e-3,
          'atencao 60%% -> %.0f L | critico 30%% -> %.0f L'
          % (enter_risk_liters(cfg), enter_critical_liters(cfg)))
    check(abs(recover_risk_liters(cfg) - 19500.0) < 1e-3
          and abs(recover_critical_liters(cfg) - 10500.0) < 1e-3,
          'recuperacao: 65%% -> %.0f L | 35%% -> %.0f L'
          % (recover_risk_liters(cfg), recover_critical_liters(cfg)))

    raw = encode_alert_record(cfg, RISK, RISK_ENTERED, 23456.0, 42)
    decoded = decode_alert_record(raw)
    check(decoded is not None
          and decoded['risk'] == cfg['risk']
          and decoded['critical'] == cfg['critical']
          and decoded['hist'] == cfg['hist']
          and decoded['level'] == RISK,
          'percentuais 60/30/5 sobrevivem ao registro WCFG de 32 B')
    check(abs(enter_risk_liters(decoded) - 18000.0) < 1e-3
          and abs(enter_critical_liters(decoded) - 9000.0) < 1e-3,
          'litros recalculados com a referencia nova a partir dos percentuais lidos')

    corrupted = bytearray(raw)
    corrupted[5] = 55
    check(decode_alert_record(bytes(corrupted)) is None,
          'registro com percentual alterado (CRC invalido) e recusado')

    other = {'risk': 50, 'critical': 25, 'hist': 10}
    check(abs(enter_risk_liters(other) - 15000.0) < 1e-3
          and abs(enter_critical_liters(other) - 7500.0) < 1e-3
          and abs(recover_risk_liters(other) - 18000.0) < 1e-3
          and other['risk'] == 50 and other['critical'] == 25
          and other['hist'] == 10,
          '50/25/10 -> 15.000/7.500/18.000 L, percentuais preservados')

    state, events = NORMAL, []
    for volume in (18001.0, 18000.0, 9000.0, 10500.0, 19500.0):
        state, event = alert_step(state, cfg, volume)
        events.append(event)
    check(events == [NONE_EVENT, RISK_ENTERED, CRITICAL_ENTERED,
                     CRITICAL_RECOVERED, RISK_RECOVERED] and state == NORMAL,
          'transicoes com a referencia de 30.000 L '
          '(18.001/18.000/9.000/10.500/19.500 L)')

    # -----------------------------------------------------------------------
    #  Cenarios do simulador: constantes reais de config.h x curva nova
    # -----------------------------------------------------------------------
    print('\n== cenarios do simulador (config.h x curva nova) ==')
    names = ('SIM_CONSTANT_LEVEL_MM', 'SIM_FILLING_START_MM', 'SIM_FILLING_END_MM',
             'SIM_DRAINING_START_MM', 'SIM_DRAINING_END_MM',
             'SIM_OSCILLATING_CENTER_MM', 'SIM_OSCILLATING_AMPLITUDE_MM',
             'SIM_CRITICAL_LEVEL_MM', 'SIM_RECOVERY_START_MM',
             'SIM_RECOVERY_END_MM')
    sim = {name: read_const(name) for name in names}
    # Topo da curva em mm: o ultimo ponto do ensaio (1000 mm). O arredondamento
    # evita que 41520/41.52 (= 999,9999... em ponto flutuante) reprove o limite.
    top_mm = round(CAL_POINTS[-1][1] / LITERS_PER_MM, 6)
    level_names = tuple(n for n in names if not n.endswith('_AMPLITUDE_MM'))
    check(all(0.0 <= sim[name] <= top_mm for name in level_names)
          and 0.0 < sim['SIM_OSCILLATING_AMPLITUDE_MM'] <= top_mm,
          'niveis dos cenarios dentro da faixa calibrada (0..%.0f mm)' % top_mm)
    check(sim['SIM_OSCILLATING_CENTER_MM'] + sim['SIM_OSCILLATING_AMPLITUDE_MM'] <= top_mm
          and sim['SIM_OSCILLATING_CENTER_MM'] - sim['SIM_OSCILLATING_AMPLITUDE_MM'] >= 0.0,
          'OSCILLATING inteiro na faixa calibrada')
    check(sim['SIM_DRAINING_END_MM'] < sim['SIM_DRAINING_START_MM'],
          'DRAINING desce (pre-requisito do CYCLE)')

    def sample_liters(level_mm):
        """Caminho completo do simulador: nivel -> ADC -> mV -> litros."""
        counts = int(level_mm_to_adc(level_mm) + 0.5)
        return volume_compute(counts, mv_from_adc(counts))[2]

    check(sample_liters(0.0) == 0.0
          and sample_liters(top_mm) == MAX_OPERATIONAL_LITERS,
          'fundo da faixa -> 0 L | topo da faixa -> teto de %.0f L'
          % MAX_OPERATIONAL_LITERS)
    top_mv = mv_from_adc(int(level_mm_to_adc(top_mm) + 0.5))
    check(abs(top_mv - CAL_POINTS[-1][0]) < 4.0,
          'topo da faixa gera a tensao do ultimo ponto (%.2f mV, %d contagens)'
          % (top_mv, int(level_mm_to_adc(top_mm) + 0.5)))

    drain_ms = read_const('SIM_CYCLE_DRAIN_MS')
    fill_ms = read_const('SIM_CYCLE_FILL_MS')

    def cycle_level(phase_ms):
        if phase_ms < drain_ms:
            t = phase_ms / drain_ms
            return (sim['SIM_DRAINING_START_MM']
                    + (sim['SIM_DRAINING_END_MM'] - sim['SIM_DRAINING_START_MM']) * t)
        t = (phase_ms - drain_ms) / fill_ms
        return (sim['SIM_DRAINING_END_MM']
                + (sim['SIM_DRAINING_START_MM'] - sim['SIM_DRAINING_END_MM']) * t)

    state, cycle_events, cycle_times = NORMAL, [], {}
    for second in range(0, int((drain_ms + fill_ms) / 1000.0) + 1):
        state, event = alert_step(state, cfg, sample_liters(cycle_level(second * 1000.0)))
        if event != NONE_EVENT:
            cycle_events.append(event)
            cycle_times[event] = second
    ordered = [RISK_ENTERED, CRITICAL_ENTERED, CRITICAL_RECOVERED, RISK_RECOVERED]
    check(cycle_events == ordered,
          'CYCLE mantem os quatro avisos em um ciclo (%s)' % ', '.join(
              '%s em %ss' % (name, cycle_times.get(name, '?'))
              for name in ordered))

    period_ms = read_const('SIM_OSCILLATING_PERIOD_MS')
    state, osc_events = NORMAL, []
    for second in range(0, int(period_ms / 1000.0) + 1):
        level = (sim['SIM_OSCILLATING_CENTER_MM']
                 + sim['SIM_OSCILLATING_AMPLITUDE_MM']
                 * math.sin(2.0 * math.pi * second * 1000.0 / period_ms))
        state, event = alert_step(state, cfg, sample_liters(level))
        if event != NONE_EVENT:
            osc_events.append(event)
    check(CRITICAL_ENTERED not in osc_events
          and RISK_ENTERED in osc_events and RISK_RECOVERED in osc_events
          and all(e in (RISK_ENTERED, RISK_RECOVERED) for e in osc_events),
          'OSCILLATING continua cruzando apenas a atencao (%d transicoes)'
          % len(osc_events))

    # -----------------------------------------------------------------------
    #  /status: linha de rede e limites de buffer
    # -----------------------------------------------------------------------
    print('\n== /status: linha de rede wi-fi ==')
    check(wifi_line('Bavi_NET_2G', -67) ==
          '\nRede wi-fi: Bavi_NET_2G   RSSI: -67 dBm',
          'conectado: "\nRede wi-fi: <SSID>   RSSI: -yy dBm"')
    check(wifi_line('', 0) == '\nRede wi-fi: sem conex\u00e3o',
          'sem conexao: linha fixa, sem RSSI')

    worst = {
        'has_level': True,
        'volume': 30000.0,
        'level': 'CRITICAL',
        'has_rate': True,
        'rate': -9999.0,
        'rows': [('Hoje', True, 29064.0, 30000.0),
                 ('Ontem', True, 29064.0, 30000.0),
                 ('7 dias', True, 29064.0, 30000.0),
                 ('30 dias', True, 29064.0, 30000.0)],
        'ssid': 'ABCDEFGHIJKLMNOPQRSTUVWXYZ012345',
        'rssi': -100,
        'version': '9.9.9',
        'uptime': 0xFFFFFFFF,
        # Linha de reinicios no pior caso: contador de 5 digitos, a causa mais
        # longa ("Watchdog de interrupcao"), heap de 3 digitos em KB e o codigo
        # cru do RTC no maior valor.
        'has_reboot': True,
        'boot_count': 99999,
        'boot_reason': 'Watchdog de interrup\u00e7\u00e3o',
        'boot_reason_code': 'INT_WATCHDOG',
        'rom_cpu0': 255,
        'rom_cpu1': 255,
        'previous_valid': True,
        'previous_uptime': 0xFFFFFFFF,
        'previous_heap': 131072,
        'previous_min_heap': 131072,
    }
    message = status_message(worst)
    size = len(message.encode('utf-8'))
    check('RSSI: -100 dBm\nVers\u00e3o: 9.9.9' in message,
          'a linha de rede fica imediatamente antes da linha de versao')
    check('Firmware' not in message,
          'o termo antigo (Firmware) nao aparece mais no /status')
    check(size < TG_MESSAGE_MAX,
          '/status do pior caso cabe em TG_MESSAGE_MAX (%d de %d bytes)'
          % (size, TG_MESSAGE_MAX))
    check(message.endswith(
        '\nRein\u00edcios: 99999 | \u00faltimo: Watchdog de interrup\u00e7\u00e3o, '
        '49710d 6h 28m, heap 128k/128k | RTC 255/255'),
          'a linha de reinicios fecha o /status (contador, causa, uptime, heap, RTC)')

    sem_checkpoint = dict(worst, previous_valid=False, boot_count=1,
                          boot_reason='Energiza\u00e7\u00e3o',
                          boot_reason_code='POWER_ON')
    check(status_message(sem_checkpoint).endswith(
        '\nRein\u00edcios: 1 | \u00faltimo: Energiza\u00e7\u00e3o | RTC 255/255'),
          'sem checkpoint da execucao anterior: contador, causa e RTC')

    for code in ('SOFTWARE_RESTART', 'OTA'):
        pedido_status = status_message(dict(worst, boot_reason_code=code))
        check('Rein\u00edcios' not in pedido_status,
              '/status: reinicio comandado (%s) sem linha de diagnostico' % code)

    sem_reinicio = status_message({key: value for key, value in worst.items()
                                   if key != 'has_reboot'
                                   and not key.startswith('boot_')
                                   and not key.startswith('previous_')})
    check('Rein\u00edcios' not in sem_reinicio,
          'sem dados de reinicio o /status nao ganha linha extra')

    prefix = len('chat_id=-1001234567890&parse_mode=HTML&text=')
    encoded = url_encoded_length(message)
    check(prefix + encoded < FORM_CAPACITY,
          'pior caso depois do URL-encoding cabe no formulario (%d de %d bytes)'
          % (prefix + encoded, FORM_CAPACITY))
    check(FORM_CAPACITY >= 3 * TG_MESSAGE_MAX + 64,
          'kFormCapacity acompanha TG_MESSAGE_MAX (%d >= %d)'
          % (FORM_CAPACITY, 3 * TG_MESSAGE_MAX + 64))

    offline = status_message({
        'has_level': False, 'volume': 0.0, 'level': 'NORMAL',
        'has_rate': False, 'rate': 0.0,
        'rows': [('Hoje', False, 0.0, 0.0)] * 4,
        'ssid': '', 'rssi': 0, 'version': '9.9.9', 'uptime': 60,
    })
    check('Rede wi-fi: sem conex\u00e3o\nVers\u00e3o: 9.9.9' in offline,
          'sem conexao e sem leitura: a linha continua antes da versao')

    tabela = status_table([('Hoje', True, 21047.0, 30000.0),
                           ('Ontem', True, 1850.0, 37383.0),
                           ('7 dias', True, 1850.0, 41520.0),
                           ('30 dias', True, 1850.0, 41520.0)])
    esperado_tabela = ('<pre>Per\u00edodo |    M\u00edn |    M\u00e1x |\n'
                       '--------|--------|--------|\n'
                       'Hoje    | 21.047 | 30.000 |\n'
                       'Ontem   |  1.850 | 37.383 |\n'
                       '7 dias  |  1.850 | 41.520 |\n'
                       '30 dias |  1.850 | 41.520 |</pre>')
    check(tabela == esperado_tabela,
          '/status: coluna do periodo com 8 colunas (rotulo + separador)')
    if tabela != esperado_tabela:
        print('        esperado: %r' % esperado_tabela)
        print('        obtido:   %r' % tabela)

    # -----------------------------------------------------------------------
    #  /w: layout dos limites (espacos, linhas em branco e negrito)
    # -----------------------------------------------------------------------
    print('\n== /w: limites e estado ==')
    digitos = ''.join(d + '\ufe0f\u20e3' for d in '29') + '.' + \
              ''.join(d + '\ufe0f\u20e3' for d in '998')
    check(liters_keycap(29998.0) == digitos,
          'volume do /w em digitos-emoji (29.998)')

    esperado = ('<b>Alertas de n\u00edvel</b>\n'
                'Refer\u00eancia:  100% = 30.000 L\n'
                'Aten\u00e7\u00e3o: \u26a0\ufe0f 60% = 18.000 L\n'
                'Cr\u00edtico:    \u203c\ufe0f  30% = 9.000 L\n'
                'Margem retorno: 5 pontos %\n'
                'Volume atual:  \u2705 <b>NORMAL</b>\n'
                '\n' + digitos)
    obtido = warnings_message(cfg, 'NORMAL', 29998.0, True)
    check(obtido == esperado,
          '/w reproduz o layout pedido (negrito, espacos e linha em branco)')
    if obtido != esperado:
        print('        esperado: %r' % esperado)
        print('        obtido:   %r' % obtido)

    check(len(obtido.encode('utf-8')) < TG_MESSAGE_MAX,
          '/w cabe em TG_MESSAGE_MAX (%d de %d bytes)'
          % (len(obtido.encode('utf-8')), TG_MESSAGE_MAX))

    pior = {'risk': 100, 'critical': 99, 'hist': 100}
    pior_texto = warnings_message(pior, 'CRITICAL', 30000.0, True)
    check(len(pior_texto.encode('utf-8')) < TG_MESSAGE_MAX,
          '/w no pior caso cabe em TG_MESSAGE_MAX (%d de %d bytes)'
          % (len(pior_texto.encode('utf-8')), TG_MESSAGE_MAX))

    sem_leitura = warnings_message(cfg, 'NORMAL', 0.0, False)
    check('Volume atual:  sem leitura' in sem_leitura
          and '\n\n' not in sem_leitura
          and not sem_leitura.endswith('sem leitura\n'),
          '/w sem leitura: linha final unica, sem bloco de digitos')

    aplicado = 'Limites atualizados.\n' + warnings_limits(cfg, 'NORMAL',
                                                          29998.0, True)
    check(aplicado.startswith('Limites atualizados.\n')
          and 'Alertas de n\u00edvel' not in aplicado
          and 'Margem retorno: 5 pontos %' in aplicado,
          '/w a c m: mesmo bloco de limites, sem o titulo')

    # -----------------------------------------------------------------------
    #  /h: lista completa (inclusive /reboot e /ota)
    # -----------------------------------------------------------------------
    print('\n== /h: lista de comandos ==')
    ajuda = help_text_rendered()
    tokens = parser_command_tokens()
    check(tokens == ['/h', '/help', '/ota', '/reboot', '/reset', '/s',
                     '/status', '/w', '/warnings'],
          'parser aceita 9 tokens (%s)' % ', '.join(tokens))

    faltando = [token for token in tokens
                if re.search(r'(?:^|[\s(])' + re.escape(token) + r'(?:[\s,)]|$)',
                             ajuda, re.M) is None]
    check(not faltando,
          'todo comando aceito pelo parser aparece no /h (falta: %s)'
          % (', '.join(faltando) if faltando else 'nenhum'))
    linhas = ajuda.split('\n')
    check(any(linha.startswith('/reboot - ') for linha in linhas),
          '/h: /reboot em linha propria, com descricao')
    check(any(linha.startswith('/ota [force] - ') for linha in linhas),
          '/h: /ota com a opcao force na propria linha')
    check(any(linha.startswith('/reset [all] - ') for linha in linhas),
          '/h: /reset com a opcao all na propria linha')
    check(ajuda.startswith('<b>Comandos disponíveis</b>\n\n<u>Operacionais:</u>\n'),
          '/h: titulo em negrito e subtitulo sublinhado')
    check('\n\n<u>Administrativos:</u>\n' in ajuda,
          '/h: Administrativos em bloco proprio, sublinhado')

    # Recuo em NBSP (o Telegram colapsa espacos ASCII fora de <pre>).
    nbsp = '\u00a0'
    check(('#' + nbsp * 4 + '[a] = atenção (1 a 100)') in
          ('#' + ajuda.replace('\n', '#')),
          '/h: sub-linhas do /w recuadas em 4 NBSP')
    check(('#' + nbsp * 15 + 'ou a que estiver publicada') in
          ('#' + ajuda.replace('\n', '#')),
          '/h: continuacao do /ota recuada em 15 NBSP')

    # /reset (dois passos): os literais ficam no header e o espelho confere que o
    # prazo mostrado ao operador e' o mesmo do config.h, nao um numero solto.
    reset_src = header_slice('inline void buildResetAskMessage', 1400)
    check(reset_src.count(
              'Responda /reset ok em até 2 min para confirmar.') == 2,
          '/reset: o prazo da confirmacao e o mesmo nos dois escopos')
    check('buildResetDoneMessage' in read_header('telegram_text.h') and
          'buildResetExpiredMessage' in read_header('telegram_text.h') and
          'buildResetUsageMessage' in read_header('telegram_text.h') and
          'buildResetFailedMessage' in read_header('telegram_text.h'),
          '/reset: pedido, conclusao, expirado, uso e falha tem mensagem propria')
    confirmacao = int(read_const('TELEGRAM_RESET_CONFIRM_MS',
                                 read_header('config.h')))
    check(confirmacao == 120000,
          'confirmacao do /reset vale 2 min (%d ms)' % confirmacao)

    tamanho = len(ajuda.encode('utf-8'))
    print('        /h: %d bytes de %d' % (tamanho, TG_MESSAGE_MAX))
    check(tamanho < TG_MESSAGE_MAX, '/h cabe em TG_MESSAGE_MAX')
    prefixo = len('chat_id=-1001234567890&parse_mode=HTML&text=')
    codificado = url_encoded_length(ajuda)
    check(prefixo + codificado < FORM_CAPACITY,
          '/h depois do URL-encoding cabe no formulario (%d de %d bytes)'
          % (prefixo + codificado, FORM_CAPACITY))

    # -----------------------------------------------------------------------
    #  Aviso de boot: tres linhas, sem volume (+ diagnostico da execucao anterior)
    # -----------------------------------------------------------------------
    print('\n== aviso de boot ==')
    formato = boot_format_from_header()
    check('"Reiniciado.\\n"' in formato and '"Motivo: %s\\n"' in formato
          and '"Versão: %s%s%s%s"' in formato,
          'aviso de boot = Reiniciado./Motivo/Versão (+ nota e diagnostico)')
    check('Volume' not in formato and '"\\n\\n"' not in formato,
          'aviso de boot sem linha de volume nem bloco de digitos')
    check('Rodou %s | heap %s' in formato and 'RSSI %d dBm' in formato,
          'aviso de boot traz a execucao anterior (uptime, heap e RSSI)')
    check('"\\n\\n<blockquote>%s\\nRTC %u/%u</blockquote>"' in formato
          and '"\\n\\n<blockquote>RTC %u/%u</blockquote>"' in formato,
          'diagnostico em bloco ao final, com o codigo cru do RTC')
    trecho_esperado = header_slice('inline bool bootReasonIsExpected', 400,
                                   'boot_reason.h')
    check('BOOT_REASON_SOFTWARE_RESTART' in trecho_esperado
          and 'BOOT_REASON_OTA' in trecho_esperado
          and 'BROWNOUT' not in trecho_esperado
          and 'TASK_WATCHDOG' not in trecho_esperado,
          'so /reboot e /ota suprimem o diagnostico (D22)')

    simples = boot_message('Reinício (/reboot)', '2.2.2',
                           reason_code='SOFTWARE_RESTART')
    check(simples == 'Reiniciado.\nMotivo: Reinício (/reboot)\nVersão: 2.2.2',
          'aviso de boot renderizado: %r' % simples)
    check('\u20e3' not in simples,
          'aviso de boot sem digitos-emoji (nenhum volume no corpo)')

    com_nota = boot_message('Energização', '2.2.2', 'OTA: não atualizado (x)',
                            reason_code='POWER_ON')
    check(com_nota.endswith('\nOTA: não atualizado (x)\n\n'
                            '<blockquote>RTC 15/14</blockquote>'),
          'a nota do /ota entra depois da versao, antes do bloco')

    anterior = {'uptime': 4 * 3600 + 12 * 60, 'heap': 86016,
                'min_heap': 21504, 'rssi': -67}
    com_anterior = boot_message('Watchdog de tarefa', '2.2.2', '',
                                anterior, 'TASK_WATCHDOG')
    check(com_anterior.endswith(
        '\n\n<blockquote>Rodou 4h 12m | heap 84k (m\u00edn 21k) | '
        'RSSI -67 dBm\nRTC 15/14</blockquote>'),
        'a execucao anterior fecha o aviso em bloco, com o RTC: %r'
        % com_anterior)
    sem_rssi = boot_message('Energização', '2.2.2', '',
                            dict(anterior, rssi=0), 'POWER_ON')
    check(sem_rssi.endswith(
        '\n\n<blockquote>Rodou 4h 12m | heap 84k (m\u00edn 21k)\n'
        'RTC 15/14</blockquote>') and 'RSSI' not in sem_rssi,
          'sem Wi-Fi no checkpoint o bloco termina no heap + RTC')
    boot_sem_checkpoint = boot_message('Watchdog de hardware', '2.2.2', '',
                                       None, 'HARDWARE_WATCHDOG')
    check(boot_sem_checkpoint.endswith(
        '\n\n<blockquote>RTC 15/14</blockquote>'),
          'sem checkpoint o bloco traz so o codigo do RTC')

    pedido = boot_message('Reinício (/reboot)', '2.2.2', '', anterior,
                          'SOFTWARE_RESTART')
    check(pedido == 'Reiniciado.\nMotivo: Reinício (/reboot)\nVersão: 2.2.2',
          '/reboot: aviso termina na versao, sem diagnostico')
    pedido = boot_message('Atualização OTA (/ota)', '2.2.2', '', anterior, 'OTA')
    check('Rodou' not in pedido and 'blockquote' not in pedido,
          '/ota: aviso sem diagnostico')

    print('\n%s (%d falha(s))'
          % ('TODOS OS TESTES PASSARAM' if failures == 0 else 'HOUVE FALHAS', failures))
    return 0 if failures == 0 else 1


if __name__ == '__main__':
    raise SystemExit(main())
