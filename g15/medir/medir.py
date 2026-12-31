#!/usr/bin/env python3
"""O medidor unico: energia, processador e quadros, sempre do mesmo jeito.

  python3 g15/medir/medir.py ab 60hz [--hz 60,48]      compara uma chave desligada (A) e ligada (B)
  python3 g15/medir/medir.py ab --chave debug.x=0,1 --carga 'programa' [--numero 'nome=regex']
  python3 g15/medir/medir.py ab --bits 805306368 --carga 'programa'     os mesmos bits do xe-live, sem e com
  python3 g15/medir/medir.py uso [--app Safari,WebKit] [--nota texto]    um estado so (a bateria, um video, uma versao)
  python3 g15/medir/medir.py uso parado janela       as duas cenas fixas de cada versao: tela parada e uma janelinha animando (~13 min)
  python3 g15/medir/medir.py compara antes.tsv depois.tsv                dois "uso" de partidas ou versoes diferentes
  python3 g15/medir/medir.py conta arquivo.tsv                           refaz a conta de uma medida gravada

As regras (iguais em todo teste):
  - 5 minutos de medida por lado, uma leitura a cada 5 s: 60 leituras de A e 60 de B. Menos que isso e ensaio, e nao da veredito.
  - A e B se alternam em blocos de 30 s (AB BA AB ...): o que sobe ou desce devagar pesa igual. A leitura logo depois da troca nao conta.
  - Em cada leitura ficam gravados os programas de fundo e quanto cada um trabalhou.
  - Sai da conta, com a mesma regra dos dois lados: leitura em que os programas de fundo passaram de 2 x o normal + 5 pontos (tambem os que
    abriram e fecharam nesses 5 s, que so aparecem no total do processador), que pegou a tela noutra taxa, a troca da tomada ou uma falha da GPU; e a que ficou longe demais das outras do mesmo lado (3,5 desvios robustos).
  - Leitura estragada pelos programas de fundo e repetida na hora, ate o bloco ter 6 boas (no maximo 12 tentativas). Bloco com menos de 4 boas
    nao vale, e o par e refeito no fim (ate 3 pares a mais). Tudo isso sem olhar os watts.
  - So ha diferenca se o intervalo de 95% nao passa pelo zero, os pares concordam e a conta SEM cortar nada (pelas medianas) da o mesmo lado.
  - O intervalo vale para aquela medida. De uma medida para outra o ganho ainda muda (60 Hz em 29/12: -2,4 e -3,0 W): ganho menor que uns 0,6 W
    pede uma segunda medida, e so vale se as duas derem o mesmo lado. Naquele dia o receptor do mouse e um relogio carregando estavam no USB so na
    primeira: solte do USB o que puder. O que estava ligado fica gravado, e o medidor avisa se mudou no meio.
  - Antes de medir, espera o Mac assentar: ate completar 10 min de ligado ou 3 min de acordado, e depois 30 s seguidos de programas de fundo
    quietos (1 min seguido se ele acabou de ligar). Pode rodar logo depois de reiniciar: ele percebe e aguarda.
Feche o Claude e nao use o Mac. Ctrl+C para, e tudo volta ao que era. ENSAIO=1: nao muda chave, nao pede senha, nao espera a calma."""
import argparse, atexit, ctypes, itertools, os, re, signal, subprocess, sys, threading, time
from statistics import mean, median, stdev
RAIZ = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..'))
PKGC = os.path.join(RAIZ, '../xegfx-build/testes/bin/pkgc'); XELIVE = '/Library/GPUBundles/nvmtl-xe/xe-live'; MARCA = '/private/tmp/xegfx-medindo'
SEG, BLOCO, MINIMO, EXTRA = 5, 6, 5.0, 3          # segundos por leitura, leituras por bloco, minutos por lado, pares a mais
RECEITAS = {'60hz': dict(chave='debug.xeaccel_iop_xe_flip_pause=0,1', carga='out/quadros {fps} 100000', diz='a espera da troca de quadro com a tela a 60 Hz'),
            'relogio': dict(chave='debug.xeaccel_boost=0,1', carga='CENA=texto out/zoom-passos 1', diz='o relogio que sobe quando a animacao atrasa'),
            'esperas': dict(bits=805306368, carga='out/tela-cheia nativa 2; out/janelas 1', numero=['maior buraco ms=maior (\\d+) ms', 'buracos > 25 ms=buracos > 25 ms: (\\d+)'], diz='as duas esperas do xe-live')}
CENAS = {'parado': '', 'janela': 'out/quadros {fps} 100000'}      # as mesmas em toda versao, para o "compara"
COL = 't hz lado bloco vale W nucleos uhd C2 C6 C8 C10 ws teste outros total quadros mhz bateria tela fonte falhas fundo nums'.split()
TXT = {'lado', 'fonte', 'fundo', 'nums'}
MOSTRA = [('W', 'W do processador', 2), ('nucleos', 'W dos nucleos', 2), ('uhd', 'W da UHD', 2), ('bateria', 'W da bateria', 2), ('ws', 'WindowServer %', 1), ('teste', 'programa do teste %', 1),
          ('quadros', 'quadros por segundo', 1), ('mhz', 'relogio da UHD MHz', 0), ('C8', 'descanso C8 %', 0), ('C10', 'descanso C10 %', 0)]
T95 = [12.706, 4.303, 3.182, 2.776, 2.571, 2.447, 2.365, 2.306, 2.262, 2.228, 2.201, 2.179, 2.160, 2.145, 2.131, 2.120, 2.110, 2.101, 2.093, 2.086, 2.080, 2.074, 2.069, 2.064, 2.060, 2.056, 2.052, 2.048, 2.045, 2.042]
t95 = lambda gl: T95[gl - 1] if gl <= 30 else 1.96 + 2.5 / gl
def n(x, d=2, sinal=False): return (f'{x:+.{d}f}' if sinal else f'{x:.{d}f}').replace('.', ',')

# ---- a conta (nao mede nada; tools/tests/test_medir_conta.sh prova com dados inventados)
def limite(v): return 2 * median(v) + 5 if v else 15.0      # % de um nucleo: acima disso, os programas de fundo estragaram a leitura
def escondido(a): return max(0.0, a['total'] - a['ws'] - a['teste'] - a['outros'])      # o nucleo do macOS e os programas que abriram e fecharam na leitura
def limites(am, lado):
    """O de fundo e um so; o escondido e de cada lado, porque a propria chave pode mudar o trabalho do driver dentro do macOS."""
    v = [a for a in am if a['vale']]; return limite([a['outros'] for a in v]), limite([escondido(a) for a in v if a['lado'] == lado])
def limpa(a, lim): return a['outros'] <= lim[0] and escondido(a) <= lim[1]
def falta(boas, feitas): return boas < BLOCO and feitas < 2 * BLOCO      # o bloco pede mais uma leitura?
def corta(am, k='W'):
    """Diz por que cada leitura sai da conta (None = fica). So olha a propria medida na ultima regra."""
    ok = [a for a in am if a['vale']]; pq = {}
    if not ok: return pq
    lim = {l: limites(ok, l) for l in {a['lado'] for a in ok}}; fonte = ok[0]['fonte']
    for a in ok:
        pq[id(a)] = ('fundo' if a['outros'] > lim[a['lado']][0] else 'curto' if escondido(a) > lim[a['lado']][1] else 'taxa' if a['hz'] and a['tela'] and a['tela'] != a['hz'] else 'tomada' if a['fonte'] != fonte else 'falha' if a['falhas'] else None)
    for hz, l in {(a['hz'], a['lado']) for a in ok}:
        v = [a for a in ok if (a['hz'], a['lado']) == (hz, l) and not pq[id(a)] and a[k] is not None]
        if len(v) < 8: continue
        m = median(a[k] for a in v); s = max(1.4826 * median(abs(a[k] - m) for a in v), 0.01 * abs(m), 1e-6)
        for a in v:
            if abs(a[k] - m) > 3.5 * s: pq[id(a)] = 'valor'
    return pq
def blocos(am, k, pq, minimo=4, resumo=mean):
    b = {}
    for a in am:
        if a['vale']: b.setdefault((a['bloco'], a['lado']), []).append(a)
    r = {}
    for c, v in b.items():
        x = [a[k] for a in v if not (pq and pq.get(id(a))) and a[k] is not None]
        if len(x) >= min(minimo, max(1, len(v))): r[c] = resumo(x)
    return r
def pares(am, k, pq, resumo=mean):
    b = blocos(am, k, pq, resumo=resumo); r = []
    for i in sorted({c[0] // 2 for c in b}):
        a, z = (next((v for (j, l), v in b.items() if j // 2 == i and l == x), None) for x in 'AB')
        if a is not None and z is not None: r.append((a, z))
    return r
def intervalo(d):
    m = mean(d); e = t95(len(d) - 1) * stdev(d) / len(d) ** .5 if len(d) > 1 else float('inf'); return m, m - e, m + e
def acaso(d):
    """Chance de o acaso dar uma diferenca deste tamanho: troca os sinais dos pares de todos os jeitos."""
    alvo = abs(sum(d)) - 1e-12; return sum(abs(sum(s * x for s, x in zip(ss, d))) >= alvo for ss in itertools.product((1, -1), repeat=len(d))) / 2 ** len(d)
def compara_ab(am, k, pq):
    p = pares(am, k, pq); q = pares(am, k, None, median)      # q: nada cortado; medianas, que um pico so nao derruba
    if len(p) < 2 or len(q) < 2: return None
    d = [b - a for a, b in p]; m, lo, hi = intervalo(d); cru = median(b - a for a, b in q)
    return dict(n=len(p), a=mean(a for a, _ in p), b=mean(b for _, b in p), m=m, lo=lo, hi=hi, cru=cru, certo=len(p) >= 7 and lo * hi > 0 and cru * m > 0 and acaso(d) < .05)
def fundo_de(am):
    g = {}
    for a in am:
        for p in filter(None, (a['fundo'] or '').split('; ')):
            nome, v = p.rsplit(' ', 1); g[nome] = g.get(nome, 0) + float(v)
    return ', '.join(f'{x} {n(v / max(1, len(am)), 0)}%' for x, v in sorted(g.items(), key=lambda i: -i[1])[:4])
def conta(am, nomes=('A', 'B'), curto=False):
    r = []; NUM = sorted({x for a in am for x in a.get('num', {})})
    for x in NUM:
        for a in am: a['#' + x] = mean(a['num'][x]) if a.get('num', {}).get(x) else None
    for hz in dict.fromkeys(a['hz'] for a in am):
        t = [a for a in am if a['hz'] == hz and a['vale']]; pq = corta([a for a in am if a['hz'] == hz]); fora = [a for a in t if pq.get(id(a))]; tipo = {}
        for a in fora: tipo[pq[id(a)]] = tipo.get(pq[id(a)], 0) + 1
        nt = {'fundo': 'programas de fundo', 'curto': 'programas que abriram e fecharam', 'valor': 'valor fora do normal', 'taxa': 'tela noutra taxa', 'tomada': 'tomada/bateria', 'falha': 'falha da GPU'}
        r.append(f'{int(hz)} Hz: {len(t)} leituras de {SEG} s, {len(fora)} fora da conta' + (' (' + ', '.join(f'{nt[x]} {v}' for x, v in tipo.items()) + ')' if fora else ''))
        f = [a for a in t if pq.get(id(a)) == 'fundo']; r.append(f'   programas de fundo, no normal: {n(median(a["outros"] for a in t), 1)}% de um nucleo ({fundo_de([a for a in t if a not in f])})')
        if f: r.append(f'   nas leituras tiradas: {fundo_de(f)}')
        if not {'A', 'B'} <= {a['lado'] for a in t}:      # um estado so
            bons = [a for a in t if not pq.get(id(a))]
            for k, nome, d in MOSTRA + [('#' + x, x, 1) for x in NUM]:
                v = [a[k] for a in bons if a.get(k) is not None]; b = list(blocos(t, k, pq).values()) if v else []
                if len(b) > 1: m, lo, hi = intervalo(b); r.append(f'   {nome:<22} {n(m, d):>8}   (95%: {n(lo, d)} a {n(hi, d)})')
            if len(fora) > .3 * len(t): r.append('   REFACA: mais de 30% das leituras sairam da conta')
            continue
        lados = {l: sum(1 for a in fora if a['lado'] == l) for l in 'AB'}; r.append(f'   A = {nomes[0]}, B = {nomes[1]}; fora da conta: A {lados["A"]}, B {lados["B"]}'); principal = None
        for k, nome, d in MOSTRA + [('#' + x, x, 1) for x in NUM]:
            c = compara_ab(t, k, pq)
            if not c or (not c['a'] and not c['b']): continue
            if k == 'W': principal = c
            pc = f' ({n(100 * c["m"] / c["a"], 1, True)}%)' if c['a'] else ''
            fim = 'ensaio, nao vale' if curto else ('B MENOR' if c['m'] < 0 else 'B MAIOR') if c['certo'] else 'sem diferenca clara'
            r.append(f'   {nome:<22} A {n(c["a"], d):>7}  B {n(c["b"], d):>7}   B-A {n(c["m"], d, True)}{pc}, 95%: {n(c["lo"], d, True)} a {n(c["hi"], d, True)}   {fim}')
        if principal:
            r.append(f'   sem cortar nada, os W dariam {n(principal["cru"], 2, True)}; pares bons: {principal["n"]}')
            if not curto and principal['n'] < 7: r.append('   REFACA: menos de 7 pares bons, o Mac estava trabalhando noutra coisa')
        else: r.append('   poucas leituras boas para comparar')
    return r

# ---- arquivo
def le(arq):
    cab = {}; am = []
    for i, l in enumerate(open(arq, encoding='utf-8')):
        l = l.rstrip('\n')
        if l.startswith('# '): c, _, v = l[2:].partition('='); cab[c] = v; continue
        if l.startswith('t\t'): continue
        a = {c: (x if c in TXT else float(x) if x != '' else None) for c, x in zip(COL, l.split('\t'))}; a['bloco'] = int(a['bloco']); a['num'] = {}
        for p in filter(None, a['nums'].split('; ')): x, v = p.rsplit('=', 1); a['num'].setdefault(x, []).append(float(v))
        am.append(a)
    return cab, am

# ---- a medida
libc = ctypes.CDLL(None)
def sysctl(nome, tipo=int):
    b = ctypes.create_string_buffer(4096); t = ctypes.c_size_t(4096)
    if libc.sysctlbyname(nome.encode(), b, ctypes.byref(t), None, 0): return None
    return int.from_bytes(b.raw[:t.value], sys.byteorder, signed=t.value == 4) if tipo is int else b.raw[:t.value].split(b'\0')[0].decode('utf-8', 'replace')
def uso_total():      # segundos de processador de tudo, com o nucleo do macOS
    b = (ctypes.c_uint32 * 4)(); q = ctypes.c_uint32(4); libc.host_statistics(libc.mach_host_self(), 3, b, ctypes.byref(q)); return (b[0] + b[1] + b[3]) / 100
def ha(nome):      # segundos desde kern.boottime ou kern.waketime (None: ainda nao dormiu)
    b = ctypes.create_string_buffer(16); t = ctypes.c_size_t(16)
    if libc.sysctlbyname(nome.encode(), b, ctypes.byref(t), None, 0): return None
    s = int.from_bytes(b.raw[:8], sys.byteorder); return max(0.0, time.time() - s) if s else None
LIGOU, ACORDOU, QUIETO = 600, 180, 8      # segundos para assentar depois de ligar e de acordar; % de um nucleo que ainda e calma
def assentar(ligado, acordado):
    """(segundos que faltam, motivo, leituras calmas seguidas de 5 s, maximo de leituras depois disso)"""
    f = [(LIGOU - ligado, f'o Mac ligou ha {ligado / 60:.0f} min', 12, 180)] if ligado is not None else []
    if acordado is not None and (ligado is None or acordado < ligado): f.append((ACORDOU - acordado, f'o Mac acordou ha {acordado / 60:.0f} min', 6, 72))
    f = [x for x in f if x[0] > 0]; return max(f) if f else (0, '', 6, 48)
AMB = dict(os.environ, LC_ALL='C')
def roda(*a, **k): return subprocess.run(a, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, universal_newlines=True, env=AMB, **k)
def processos():
    r = {}
    for l in roda('ps', '-Ao', 'pid=,pgid=,time=,comm=').stdout.split('\n'):
        p = l.split(None, 3)
        if len(p) < 4: continue
        s = 0.0
        for x in p[2].split(':'): s = s * 60 + float(x)
        r[p[0]] = (int(p[1]), s, p[3])
    return r
def parcelas(a, b, seg, grupo, apps):
    """% de um nucleo: WindowServer, programa do teste, e os outros, com os cinco maiores."""
    ws = teste = 0.0; f = {}; eu = os.getpgrp()
    for pid, (g, s, nome) in b.items():
        d = s - (a[pid][1] if pid in a and a[pid][2] == nome else 0.0)
        if d <= 0 or g == eu: continue
        d = 100 * d / seg; curto = nome.rsplit('/', 1)[-1]
        if curto == 'WindowServer': ws += d
        elif g == grupo or any(x.lower() in nome.lower() for x in apps): teste += d
        else: f[curto] = f.get(curto, 0) + d
    return ws, teste, sum(f.values()), '; '.join(f'{x.replace(";", ",")} {v:.1f}' for x, v in sorted(f.items(), key=lambda i: -i[1])[:5] if v >= .3)
def nomes_usb(t):      # so os nomes: numero de serie nao entra no arquivo
    return ', '.join(sorted(m[1].strip() for m in re.finditer(r'\+-o (.+?)@[0-9a-f]+', t) if not re.match(r'(Apple\w*)?(XHCI|EHCI|.*Root Hub)', m[1]))) or 'nada'
def usb(): return nomes_usb(roda('ioreg', '-p', 'IOUSB', '-w0').stdout)
def bateria(inicio=None):
    """Descarga do notebook em W. Descartar o valor em cache de uma leitura anterior."""
    proc = roda('ioreg', '-r', '-c', 'AppleSmartBattery', '-w0', '-d1')
    if proc.returncode: return None, 'desconhecida'
    campos = dict(re.findall(r'^\s*"(\w+)"\s*=\s*(\S+)', proc.stdout, re.MULTILINE))
    if campos.get('ExternalConnected') == 'Yes': return None, 'tomada'
    if campos.get('ExternalConnected') != 'No' or campos.get('BatteryInstalled') != 'Yes':
        return None, 'desconhecida'
    invalida = (None, 'bateria')
    if campos.get('IsCharging') != 'No': return invalida
    try:
        if inicio is not None and not inicio < int(campos['UpdateTime']) <= time.time(): return invalida
        ma, mv = int(campos['InstantAmperage']), int(campos['Voltage'])
    except (KeyError, ValueError):
        return invalida
    if 1 << 63 <= ma < 1 << 64: ma -= 1 << 64
    if not -(1 << 31) <= ma < 0 or not 0 < mv < 1 << 32: return invalida
    return -ma * mv / 1e6, 'bateria'

def contadores_pkgc(saida, codigo):
    """O pacote e obrigatorio. Uma linha ausente nao significa consumo ou residencia zero."""
    valores = {}
    if codigo: raise RuntimeError('pkgc falhou, medida interrompida')
    for linha in saida.splitlines():
        if not linha.startswith('msr '): continue
        campos = linha.split()
        if len(campos) < 3: continue
        chave, valor = campos[-2:]
        try:
            v = float(valor)
        except ValueError:
            continue
        if 0 <= v < float('inf'): valores[chave] = v
    if 'MSR_IA32_PKG_ENERGY_STATUS' not in valores:
        raise RuntimeError('energia do pacote ausente ou invalida, medida interrompida')
    def converte(nome, escala):
        return valores[nome] / escala / SEG if nome in valores else None
    return (lambda x: converte(f'MSR_IA32_{x}_ENERGY_STATUS', 16384),
            lambda x: converte(f'MSR_IA32_PKG_C{x}_RESIDENCY', 2.6112e7))

class Carga:
    """O programa do teste: roda no seu proprio grupo, recomeca quando acaba, e entrega os numeros que imprime."""
    def __init__(s, linha, numeros): s.linha, s.re, s.v, s.p, s.fim, s.voltas = linha, [(x.partition('=')[0], re.compile(x.partition('=')[2])) for x in numeros or []], [], None, False, 0; threading.Thread(target=s.corre, daemon=True).start()
    def corre(s):
        while not s.fim:
            t0 = time.time(); s.p = subprocess.Popen(s.linha, shell=True, cwd=RAIZ, start_new_session=True, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, stdin=subprocess.DEVNULL, universal_newlines=True, errors='replace')
            for l in s.p.stdout:
                for nome, e in s.re:
                    for m in e.finditer(l): s.v.append((time.time(), nome, float(m[1].replace(',', '.'))))
            s.p.wait(); s.voltas += 1
            if time.time() - t0 < 1: time.sleep(1)
    def grupo(s): return s.p.pid if s.p else -1
    def para(s):
        s.fim = True
        if s.p and s.p.poll() is None:
            try: os.killpg(s.p.pid, signal.SIGTERM)
            except OSError: pass
class Medida:
    def __init__(s, o):
        s.o = o; s.am = []; s.carga = None; s.taxa = None; s.antes = None; s.ensaio = bool(os.environ.get('ENSAIO')); s.apps = [x for x in (o.app or '').split(',') if x]
        s.lados = ('', ''); s.falhas = sysctl('debug.xeaccel_iop_fail') or 0
        if o.chave:
            s.nome, _, v = o.chave.partition('='); s.lados = tuple(f'{s.nome.rsplit(".", 1)[-1]} {x}' for x in v.split(',')); s.val = v.split(','); s.antes = roda('sysctl', '-n', s.nome).stdout.strip()
            if not s.antes or len(s.val) != 2: sys.exit(f'PAREI: este driver nao tem a chave {s.nome}, ou faltam os dois valores')
        elif o.bits:
            s.nome = 'xe-live'; s.antes = open(XELIVE).read().strip(); p = s.antes.split()
            if len(p) != 2: sys.exit(f'PAREI: nao entendi o xe-live: {s.antes}')
            s.val = [f'{p[0]} {int(p[1]) & ~o.bits}', f'{p[0]} {int(p[1]) | o.bits}']; s.lados = (f'xe-live sem {o.bits}', f'xe-live com {o.bits}')
    def poe(s, v):
        if s.ensaio: return True
        if s.nome == 'xe-live':
            roda('sudo', '-n', 'sh', '-c', 'printf "%s\\n" "$1" > "$2.novo" && chmod 644 "$2.novo" && mv -f "$2.novo" "$2"', 'x', v, XELIVE); return open(XELIVE).read().strip() == v
        roda('sudo', '-n', 'sysctl', f'{s.nome}={v}'); return roda('sysctl', '-n', s.nome).stdout.strip() == v
    def tela(s): v = roda(f'{RAIZ}/out/tela-hz', 'agora').stdout.strip(); return float(v) if re.fullmatch(r'[\d.]+', v) else None
    def leitura(s, hz, lado, bloco, vale):
        p0, c0, q0, t0 = processos(), uso_total(), sysctl('debug.xeaccel_iop_ok') or 0, time.time(); k = subprocess.Popen([PKGC, str(SEG)], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, universal_newlines=True, env=AMB); mhz = []
        while time.time() - t0 < SEG - .3:
            f = (sysctl('debug.xegfx_freq', str) or '').split(); mhz += [float(f[1])] if len(f) > 1 and f[1].isdigit() else []; time.sleep(.5)
        w, c = contadores_pkgc(k.communicate()[0], k.returncode); dt = time.time() - t0; p1 = processos(); q1 = sysctl('debug.xeaccel_iop_ok') or 0
        ws, teste, outros, fundo = parcelas(p0, p1, dt, s.carga.grupo() if s.carga else -1, s.apps)
        bat, fonte = bateria(t0); fa = sysctl('debug.xeaccel_iop_fail') or 0; num = [x for x in (s.carga.v if s.carga else []) if x[0] >= t0]
        a = dict(t=time.time(), hz=hz, lado=lado, bloco=bloco, vale=float(vale), W=w('PKG'), nucleos=w('PP0'), uhd=w('PP1'), C2=c(2), C6=c(6), C8=c(8), C10=c(10), ws=ws, teste=teste, outros=outros, total=100 * (uso_total() - c0) / dt,
                 quadros=((q1 - q0) & 0xffffffff) / dt, mhz=mean(mhz) if mhz else None, bateria=bat, tela=s.tela(), fonte=fonte, falhas=float(fa - s.falhas), fundo=fundo, nums='; '.join(f'{x}={v:g}' for _, x, v in num), num={})
        for _, x, v in num: a['num'].setdefault(x, []).append(v)
        s.falhas = fa; s.am.append(a); s.tsv.write('\t'.join(a[x] if x in TXT else '' if a[x] is None else f'{a[x]:.3f}'.rstrip('0').rstrip('.') for x in COL) + '\n'); s.tsv.flush(); return a
    def calma(s):
        if s.ensaio: return
        falta_s, motivo, seguidas, maximo = assentar(ha('kern.boottime'), ha('kern.waketime')); fim = time.time() + falta_s
        if falta_s: s.diz(f'{motivo}: espero mais {n(falta_s / 60, 1)} min para ele assentar (pode deixar, a medida comeca sozinha)')
        while time.time() < fim:
            if s.antes: roda('sudo', '-n', '-v')
            print(f'\r   faltam {(fim - time.time()) / 60:.1f} min  ', end='', flush=True); time.sleep(min(10, max(.1, fim - time.time())))
        print(('\r' if falta_s else '') + 'esperando os programas de fundo pararem (feche o Claude e solte o mouse)...', flush=True); ok = 0
        for i in range(maximo):
            if s.antes: roda('sudo', '-n', '-v')
            a, c = processos(), uso_total(); time.sleep(5); w, t, o, f = parcelas(a, processos(), 5, -1, s.apps); e = max(0, 20 * (uso_total() - c) - w - t - o); ok = ok + 1 if o < QUIETO and e < 2 * QUIETO else 0
            if ok == seguidas: s.diz(f'Mac calmo ha {5 * seguidas} s: programas de fundo em {n(o, 1)}% de um nucleo'); return
            if i % 6 == 5 and not ok: print(f'   ainda em {n(o + e, 0)}%: {f}', flush=True)
        s.diz(f'AVISO: o Mac nao se acalmou em {maximo // 12} min (programas de fundo em {n(o, 0)}%: {f}); as leituras ruins saem da conta')
    def diz(s, t): print(t, flush=True); s.txt.write(t + '\n'); s.txt.flush()
    def roda(s):
        o = s.o; nb = max(1, round(o.min * 60 / SEG / BLOCO)); curto = o.min < MINIMO; ab = s.antes is not None; taxas = [float(x) for x in o.hz.split(',')] if o.hz else [s.tela() or 0]
        for f in [PKGC, f'{RAIZ}/out/tela-hz'] + [f'{RAIZ}/{x}' for x in re.findall(r'(?:^|[ ;])(out/\S+)', o.carga or '')]:
            if not os.access(f, os.X_OK): sys.exit(f'PAREI: falta {f}')
        if os.path.exists(MARCA): sys.exit(f'PAREI: ja ha uma medida rodando ({MARCA})')
        if ab and not s.ensaio and subprocess.run(['sudo', '-v']).returncode: sys.exit(1)
        os.makedirs(f'{RAIZ}/out/medir', exist_ok=True); base = f'{RAIZ}/out/medir/{o.nome}-{time.strftime("%y%m%d-%H%M%S")}'; s.tsv = open(base + '.tsv', 'w', encoding='utf-8'); s.txt = open(base + '.txt', 'w', encoding='utf-8')
        open(MARCA, 'w').close(); atexit.register(lambda: os.path.exists(MARCA) and os.unlink(MARCA)); subprocess.Popen(['caffeinate', '-dims', '-w', str(os.getpid())])
        versao = (open('/Library/XeGfx-G15/VERSAO').read().strip() if os.path.exists('/Library/XeGfx-G15/VERSAO') else '?'); durou = len(taxas) * ((2 if ab else 1) * nb * (BLOCO + 1) * (SEG + .4) / 60 + .7)
        cab = dict(nome=o.nome, nota=o.nota or '', a=s.lados[0], b=s.lados[1], minutos=o.min, versao=versao, macos=roda('sw_vers', '-productVersion').stdout.strip(), carga=o.carga or '', usb=usb()); s.usb = {cab['usb']}
        for c, v in cab.items(): s.tsv.write(f'# {c}={v}\n')
        s.tsv.write('\t'.join(COL) + '\n'); s.diz(f'{o.nome}{": " + o.nota if o.nota else ""} | driver {versao}, macOS {cab["macos"]}, {bateria()[1]}, tela em {n(s.tela() or 0, 0)} Hz')
        s.diz(f'{n(o.min, 1)} min por {"lado" if ab else "taxa"}, uma leitura a cada {SEG} s; ~{durou:.0f} min depois que o Mac se acalmar, ou mais se ele trabalhar noutra coisa' + (' | ENSAIO: curto demais para decidir' if curto else ''))
        s.diz(f'no USB: {cab["usb"]} (solte o que puder: mouse, pendrive, relogio carregando)')
        s.calma()
        for hz in taxas:
            if hz != s.tela():
                s.taxa = subprocess.Popen([f'{RAIZ}/out/tela-hz', f'{hz:g}'], stdin=subprocess.PIPE, stdout=subprocess.PIPE, universal_newlines=True); time.sleep(2.5)
                if s.tela() != hz: s.diz(f'{hz:g} Hz: a tela nao aceitou'); s.solta(); continue
            if o.carga: s.carga = Carga(o.carga.format(fps=int(min(60, hz or 60)), hz=int(hz)), o.numero); time.sleep(3 if s.ensaio else 20)      # aquece
            i = 0; alvo = nb
            while i < alvo:
                for j, l in enumerate(('AB' if i % 2 == 0 else 'BA') if ab else '-'):
                    b = 2 * i + j if ab else i; s.usb.add(usb())
                    if ab:
                        if not s.ensaio: roda('sudo', '-n', '-v')
                        if not s.poe(s.val['AB'.index(l)]): sys.exit(f'PAREI: {s.nome} nao mudou')
                    if ab or i == 0: s.leitura(hz, l, b, False)      # logo depois da troca: gravada, mas fora da conta
                    boas = feitas = 0
                    while falta(boas, feitas):
                        a = s.leitura(hz, l, b, True); feitas += 1; boas += limpa(a, limites([x for x in s.am if x['hz'] == hz], l)); f = f' | {a["fundo"].split("; ")[0]}' if a['fundo'] else ''
                        print(f'\r{hz:g} Hz, bloco {b + 1} de {(2 if ab else 1) * alvo} ({l}): {n(a["W"], 1)} W, fundo {n(a["outros"], 0)}%{f}'[:110].ljust(112), end='', flush=True)
                i += 1
                if i == alvo and ab and not curto and alvo < nb + EXTRA:     # refaz os pares que os programas de fundo estragaram (sem olhar os watts)
                    m = [a for a in s.am if a['hz'] == hz]; q = {c: v for c, v in corta(m).items() if v != 'valor'}
                    if len(pares(m, 'W', q)) < nb: alvo += 1
            print(); s.solta()
        s.usb.add(usb()); s.fim()
        if len(s.usb) > 1: s.diz('AVISO: o USB mudou no meio da medida: ' + ' | '.join(sorted(s.usb)))
        s.diz('\n'.join(conta(s.am, s.lados, curto))); s.diz(f'falhas da GPU: {sum(a["falhas"] for a in s.am):.0f} | gravado em {os.path.relpath(base, RAIZ)}.txt e .tsv')
    def solta(s):
        if s.carga: s.carga.para(); s.carga = None
        if s.taxa: s.taxa.stdin.close(); s.taxa.wait(); s.taxa = None; time.sleep(1)
    def fim(s):
        s.solta()
        if s.antes and not s.ensaio:
            if s.poe(s.antes): print(f'{s.nome} de volta em {s.antes}')
            else: print(f'ATENCAO: {s.nome} nao voltou. Era: {s.antes}')
        s.antes = None if not s.ensaio else s.antes
def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter); p.add_argument('modo', choices=['ab', 'uso', 'compara', 'conta', 'lista']); p.add_argument('alvo', nargs='*')
    for x in ('chave', 'carga', 'hz', 'app', 'nota'): p.add_argument('--' + x)
    p.add_argument('--bits', type=int); p.add_argument('--numero', action='append'); p.add_argument('--min', type=float, default=MINIMO); o = p.parse_args()
    if o.modo == 'lista': print('\n'.join(f'{k:<10} {v["diz"]}' for k, v in RECEITAS.items())); return
    if o.modo == 'conta':
        for a in o.alvo: c, am = le(a); print('\n'.join(conta(am, (c.get('a', 'A'), c.get('b', 'B')), float(c.get('minutos', 5)) < MINIMO)))
        return
    if o.modo == 'compara':
        if len(o.alvo) != 2: sys.exit('compara antes.tsv depois.tsv')
        (ca, a), (cb, b) = (le(x) for x in o.alvo); print(f'A = {ca.get("nota") or ca.get("versao")}, B = {cb.get("nota") or cb.get("versao")} (medidas separadas: o que muda de uma partida para outra entra junto)')
        if ca.get('usb') != cb.get('usb'): print(f'AVISO: o USB nao era o mesmo. A: {ca.get("usb", "nao gravado")} | B: {cb.get("usb", "nao gravado")}')
        for k, nome, d in MOSTRA:
            x, y = (list(blocos(z, k, corta(z)).values()) for z in (a, b))
            if len(x) < 5 or len(y) < 5 or not (mean(x) or mean(y)): continue
            va, vb = stdev(x) ** 2 / len(x), stdev(y) ** 2 / len(y); m = mean(y) - mean(x); e = t95(min(len(x), len(y)) - 1) * (va + vb) ** .5
            print(f'   {nome:<22} A {n(mean(x), d):>7}  B {n(mean(y), d):>7}   B-A {n(m, d, True)}, 95%: {n(m - e, d, True)} a {n(m + e, d, True)}   ' + (('B MENOR' if m < 0 else 'B MAIOR') if abs(m) > e else 'sem diferenca clara'))
        return
    o.nome = 'uso'
    if o.modo == 'uso' and [x for x in o.alvo if x not in CENAS]: sys.exit(f'cenas: {", ".join(CENAS)}')
    if o.modo == 'ab':
        o.nome = o.alvo[0] if o.alvo else (o.chave or 'xe-live').partition('=')[0].rsplit('.', 1)[-1]
        if o.alvo:
            if o.nome not in RECEITAS: sys.exit(f'nao conheco {o.nome}; ha: {", ".join(RECEITAS)}')
            for k, v in RECEITAS[o.nome].items():
                if k != 'diz' and not getattr(o, k): setattr(o, k, v)
        if not (o.chave or o.bits): sys.exit('diga a receita, --chave ou --bits')
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(143)); signal.signal(signal.SIGHUP, lambda *_: sys.exit(129)); carga = o.carga
    for cena in (o.alvo if o.modo == 'uso' and o.alvo else ['']):
        if cena: o.nome, o.carga = 'uso-' + cena, CENAS[cena]
        else: o.carga = carga
        m = Medida(o)
        try: m.roda()
        except RuntimeError as erro: sys.exit(str(erro))
        except KeyboardInterrupt: print('\nparado'); break
        finally: m.fim(); os.path.exists(MARCA) and os.unlink(MARCA)
if __name__ == '__main__': main()
