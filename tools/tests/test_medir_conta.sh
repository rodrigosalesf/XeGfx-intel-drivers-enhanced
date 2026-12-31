#!/bin/bash
# The arithmetic of g15/medir/medir.py on invented measurements where the right answer is known: it must not find a difference that is not there,
# must find a small real one, must drop what background programs spoiled, and must say so when the Mac was too busy. No measuring here, ~10 s.
cd "$(dirname "$0")/../.." || exit 1
exec python3 -IB - "$PWD/g15/medir/medir.py" <<'P'
import importlib.util, io, math, random, sys, tempfile, os
sp = importlib.util.spec_from_file_location('medir', sys.argv[1]); M = importlib.util.module_from_spec(sp); sp.loader.exec_module(M)
erros = 0
def ok(c, t):
    global erros; print(('ok   ' if c else 'FAIL ') + t); erros += not c
# Feed the real ioreg consumer. Do not query the host, change a sysctl or start a workload.
from types import SimpleNamespace
def battery(start=None, **values):
    row = dict(ExternalConnected='No', IsCharging='No', BatteryInstalled='Yes',
               Voltage=15000, InstantAmperage=-1200, UpdateTime=500)
    row.update(values)
    body = '\n'.join(f'    "{key}" = {v}' for key, v in row.items() if v is not None)
    original = M.roda
    M.roda = lambda *args, **kw: SimpleNamespace(stdout=body, returncode=0)
    try:
        return M.bateria() if start is None else M.bateria(start)
    except (TypeError, ValueError, OverflowError):
        return 'invalid'
    finally:
        M.roda = original
ok(battery() == (18.0, 'bateria'), 'negative signed current is already signed')
ok(battery(InstantAmperage=2**64-1200) == (18.0, 'bateria'), 'unsigned ioreg current is sign extended once')
ok(battery(ExternalConnected='Yes') == (None, 'tomada'), 'AC input is not battery discharge')
ok(battery(InstantAmperage=1200)[0] is None and battery(IsCharging='Yes')[0] is None, 'charging is not discharge')
ok(battery(BatteryInstalled='No')[0] is None and battery(ExternalConnected=None)[0] is None, 'missing source or battery')
for key in ('InstantAmperage', 'Voltage'):
    for v in (None, 0, 'n/a', 2**65):
        ok(battery(**{key:v}) == (None, 'bateria'), f'no invented power for {key}={v}')
ok(battery(499.5) == (18.0, 'bateria'), 'new reading within the sampling interval')
for stamp in (None, 499, 500, 'bad', 2**63):
    ok(battery(500.0, UpdateTime=stamp) == (None, 'bateria'), f'exclude stale, missing or future update {stamp}')
# The package is mandatory. PP1 and the individual residency counters are optional.
def power(text, rc=0):
    original = M.subprocess.Popen, M.processos, M.uso_total, M.sysctl, M.bateria, M.time
    class Timer:
        def __init__(self): self.t = 100
        def time(self): return self.t
        def sleep(self, n): self.t += n
    runs = SimpleNamespace(communicate=lambda:(text, ''), returncode=rc)
    M.subprocess.Popen = lambda *a, **k:runs
    M.processos, M.uso_total, M.sysctl = lambda:{}, lambda:0, lambda *args:0
    M.bateria = lambda *a:(None, 'tomada')
    M.time = Timer()
    m = M.Medida.__new__(M.Medida)
    m.carga, m.apps, m.falhas, m.am, m.tsv, m.tela = None, [], 0, [], io.StringIO(), lambda:60
    try:
        return m.leitura(60, 'A', 0, True)
    except RuntimeError:
        return {}
    finally:
        M.subprocess.Popen, M.processos, M.uso_total, M.sysctl, M.bateria, M.time = original
line = 'msr MSR_IA32_PKG_ENERGY_STATUS 163840'
x = power(line + '\nmsr MSR_IA32_PP0_ENERGY_STATUS 0')
ok(x.get('W') == 2.0 and x.get('nucleos') == 0 and x.get('uhd') is None and x.get('C6') is None,
   'a measured zero and an absent domain remain distinct')
ok(not power('') and not power(line, 1), 'the meter stops on missing package data or a failed collector')
def inventa(r, dif, pares=10, fundo=.08, escondido=.02, so_b=0.0, leituras=0, deriva=.5):
    """One run: slow drift, noise of each reading (0.25 W; the G15 showed 0.06 to 0.28), background programs that wake up for a while and cost power
    (16% of the time), and spikes nobody owns. leituras=0: the block goes on until it has its good readings, as the meter does."""
    am = []; t = 0; fase = r.random() * 6.28; resta = 0; peso = 0.0
    for i in range(pares):
        for j, l in enumerate('AB' if i % 2 == 0 else 'BA'):
            x = boas = 0
            while x == 0 or (x <= leituras if leituras else M.falta(boas, x - 1)):
                if resta: resta -= 1
                elif r.random() < fundo: resta = r.randint(1, 4); peso = r.uniform(20, 150)
                f = r.uniform(1, 5) + (peso if resta else 0); w = 8 + (dif if l == 'B' else 0) + deriva * math.sin(fase + t / 95) + r.gauss(0, .25) + .04 * (f - 3)
                if r.random() < escondido: w += r.uniform(1, 4)
                if l == 'B' and r.random() < so_b: w += r.uniform(3, 6)
                a = {c: 0.0 for c in M.COL}; a.update(t=float(t), hz=60.0, lado=l, bloco=2 * i + j, vale=float(x > 0), W=w, outros=f, tela=60.0, fonte='tomada', fundo=f'mds {f:.1f}', nums='', num={}, ws=20.0, total=25 + f + r.uniform(0, 3)); am.append(a); t += 5
                if x: boas += M.limpa(a, M.limites(am, l))
                x += 1
    return am
res = lambda am: M.compara_ab(am, 'W', M.corta(am))
N = 400; r = random.Random(7)
falso = [res(inventa(r, 0)) for _ in range(N)]; v = sum(c['certo'] for c in falso); ok(v <= .06 * N, f'no difference: finds one in {v} of {N} runs (up to 6%)')
real = [res(inventa(r, -.3)) for _ in range(N)]; v = sum(c['certo'] and c['m'] < 0 for c in real); ok(v >= .9 * N, f'a real -0.30 W in 8 W: found in {v} of {N} runs (at least 90%)')
v = sum(c['lo'] <= -.3 <= c['hi'] for c in real); ok(v >= .9 * N, f'the 95% interval holds the real value in {v} of {N} runs')
ok(not any(c['certo'] and c['m'] > 0 for c in real), 'never the wrong sign')
err = sorted(abs(c['m'] + .3) for c in real)[int(.95 * N)]
curto = sorted(abs((lambda q: sum(b - a for a, b in q) / len(q))(M.pares(a, 'W', None)) + .3) for a in (inventa(r, -.3, pares=2, leituras=2) for _ in range(N)))[int(.95 * N)]
ok(err < .25 and curto > 2.5 * err, f'error of the result, 95 of 100 runs: {err:.2f} W; the old way (2 pairs of 10 s, nothing dropped): {curto:.2f} W')
am = inventa(r, -.3, fundo=0, escondido=0); alvo = [a for a in am if a['vale']][5:9]
for a in alvo: a['outros'] = 90.0; a['W'] += 5
pq = M.corta(am); ok([pq[id(a)] for a in alvo] == ['fundo'] * 4 and sum(v is not None for v in pq.values()) <= 6, 'readings with a busy background program are dropped, and few others')
am = inventa(r, 0, fundo=0, escondido=0); a = [x for x in am if x['vale']]; a[3]['tela'] = 120.0; a[8]['fonte'] = 'bateria'; a[12]['falhas'] = 1.0; a[20]['W'] += 9; a[30]['total'] += 50; pq = M.corta(am)
ok([pq[id(a[i])] for i in (3, 8, 12, 20, 30)] == ['taxa', 'tomada', 'falha', 'valor', 'curto'], 'another refresh rate, the charger, a GPU failure, a lone spike and programs that came and went are dropped')
am = inventa(r, 0, fundo=0, escondido=0)
for a in am: a['total'] += 40.0 if a['lado'] == 'A' else 0.0
ok('curto' not in M.corta(am).values(), 'a switch that makes the driver itself work more is measured, not dropped')
ok(all(id(x) not in pq for x in am if not x['vale']), 'the reading right after a change never counts')
am = inventa(r, 0, fundo=0, escondido=0)
for i, x in enumerate(am): x['outros'] = 200.0 if (x['bloco'] // 2) % 2 and i % 2 else 3.0
t = '\n'.join(M.conta(am)); ok('REFACA' in t and 'B MENOR' not in t and 'B MAIOR' not in t, 'a Mac busy half of the time: asks to do it again, no verdict')
am = inventa(r, -3); t = '\n'.join(M.conta(am, curto=True)); ok('B MENOR' not in t and 'ensaio' in t, 'less than 5 minutes a side: no verdict, even for a big difference')
t = '\n'.join(M.conta(am)); ok('B MENOR' in t and 'WindowServer' in t, 'the same data in a full run: verdict')
v = sum(res(inventa(r, 0, so_b=.03))['certo'] for _ in range(200)); ok(v <= 24, f'rare spikes only on one side do not become a verdict ({v} of 200)')
f = tempfile.NamedTemporaryFile('w', suffix='.tsv', delete=False, encoding='utf-8'); f.write('# a=x\n# b=y\n# minutos=5\n' + '\t'.join(M.COL) + '\n'); am = inventa(r, -.5); am[1]['nums'] = 'ms=12.5; ms=13.5'
for a in am: f.write('\t'.join(a[c] if c in M.TXT else f'{a[c]:.6f}' for c in M.COL) + '\n')
f.close(); c, bm = M.le(f.name); os.unlink(f.name); x, y = res(am), res(bm); ok(c['b'] == 'y' and abs(x['m'] - y['m']) < 1e-4 and bm[1]['num'] == {'ms': [12.5, 13.5]}, 'the recorded file gives the same result')
a = {'1': (5, 1.0, '/x/WindowServer'), '2': (9, 2.0, '/x/mds'), '3': (7, 1.0, '/x/teste')}; b = {'1': (5, 2.0, '/x/WindowServer'), '2': (9, 2.5, '/x/mds'), '3': (7, 1.5, '/x/teste'), '4': (8, .25, '/A b/Safari'), '5': (os.getpgrp(), 9.0, 'ps')}
ok(M.parcelas(a, b, 5, 7, ['safari']) == (20.0, 15.0, 10.0, 'mds 10.0'), 'each program goes to its place: WindowServer, the test, the background, not this meter')
ok(M.nomes_usb('+-o Root  <a>\n  +-o XHCI@14000000  <b>\n    +-o USB Receiver@14a00000  <c>\n    +-o AW-ELC@14700000  <d>\n') == 'AW-ELC, USB Receiver' and M.nomes_usb('+-o Root\n') == 'nada', 'the USB devices are listed by name')
q = lambda *a: M.assentar(*a)[0]
ok((q(60, None), q(700, None), q(900, 60), q(120, 30), q(5000, 4000)) == (540, 0, 120, 480, 0), 'just started: waits for 10 minutes of uptime; just woken: 3 minutes; otherwise not at all')
am = inventa(r, -.5, fundo=0, escondido=0)
for x in am: x['W'] = None
ok('os W dariam' not in '\n'.join(M.conta(am)), 'unavailable package energy cannot turn CPU time into watts')
class Rel:      # a pretended clock: the wait runs whole without waiting
    t = 1000.0
    def time(s): return s.t
    def sleep(s, x): s.t += x
def espera(ligado, fundo, escondido=lambda t: 0):
    k = Rel(); ini = k.t; M.time = k; M.ha = lambda nome: (ligado + k.t - ini) if 'boot' in nome else None; txt = []; M.processos = lambda: {}
    M.roda = lambda *a, **b: None; ut = [0.0, k.t]
    M.parcelas = lambda *a: (0.0, 0.0, fundo(k.t - ini), 'mds 50.0')
    def total(): ut[0] += (k.t - ut[1]) * (fundo(k.t - ini) + escondido(k.t - ini)) / 100; ut[1] = k.t; return ut[0]
    M.uso_total = total; m = M.Medida.__new__(M.Medida); m.ensaio = False; m.antes = None; m.apps = []; m.diz = txt.append
    so = sys.stdout; sys.stdout = io.StringIO()
    try: m.calma()
    finally: sys.stdout = so
    return k.t - ini, ' '.join(txt)
t, x = espera(9000, lambda t: 3); ok(t == 30 and 'calmo' in x, 'a quiet Mac that has been on for hours: 30 s and it starts')
t, x = espera(60, lambda t: 3); ok(595 <= t <= 605 and 'ligou ha 1 min' in x, 'one minute after the start: waits until 10 minutes, then a quiet minute')
t, x = espera(60, lambda t: 80 if t < 700 else 3); ok(755 <= t <= 770 and 'calmo' in x, 'still indexing at 10 minutes: waits until it stops')
t, x = espera(9000, lambda t: 80 if t % 20 < 5 else 3); ok(t == 240 and 'AVISO' in x, 'never quiet: says so after 4 minutes and goes on')
t, x = espera(9000, lambda t: 3, lambda t: 60 if t < 100 else 0); ok(125 <= t <= 140, 'programs that come and go count as work too')
print('failures:', erros); sys.exit(bool(erros))
P
