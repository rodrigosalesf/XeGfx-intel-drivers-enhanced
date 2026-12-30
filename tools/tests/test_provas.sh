#!/bin/bash
# g15/provas.py, the fixed list of tests of a version, on a pretended package: what counts as done, what it refuses to take on trust
# (a sleep, a night, a day, the energy), and that a wrong answer from a program is not taken for a right one. Runs none of the real tests.
cd "$(dirname "$0")/../.." || exit 1
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; mkdir "$T/pacote"; echo v1-2-gabcdef1 > "$T/pacote/VERSAO"
XB=$T python3 -IB - "$PWD/g15/provas.py" "$T" <<'P'
import importlib.util, io, os, sys, time
sp = importlib.util.spec_from_file_location('provas', sys.argv[1]); P = importlib.util.module_from_spec(sp); sp.loader.exec_module(P); T = sys.argv[2]
P.RAIZ = T; P.INST = T + '/VERSAO-instalada'; erros = 0; real = P.roda
def ok(c, t):
    global erros; print(('ok   ' if c else 'FAIL ') + t); erros += not c
def cala(f, *a):
    so = sys.stdout; sys.stdout = io.StringIO()
    try: return f(*a), sys.stdout.getvalue()
    finally: sys.stdout = so
def pronto(*a):
    sys.argv = ['provas.py', 'pronto', *a]
    try: cala(P.main); return 0
    except SystemExit as e: return int(bool(e.code))
beta = [x[0] for x in P.LISTA if not x[2]]; so_final = [x[0] for x in P.LISTA if x[2]]
ok(pronto() == 1, 'nothing done: not ready')
for n in beta: cala(P.grava, n, True, 'x')
ok(pronto() == 0 and pronto('--final') == 1, 'the short list done: ready for a beta, not for a release')
for n in so_final: cala(P.grava, n, True, 'x')
ok(pronto('--final') == 0, 'the whole list done: ready for a release')
cala(P.grava, 'webgl', False, 'caiu'); ok(pronto() == 1, 'the last result counts: one failure and it is not ready any more')
open(T + '/pacote/VERSAO', 'w').write('v1-3-gabcdef2\n'); ok(pronto() == 1, 'another package starts from nothing')
open(P.INST, 'w').write('v1-2-gabcdef1\n'); ok('nao esta instalada' in P.confere('sono')[0], 'a sleep of another version does not count')
open(P.INST, 'w').write('v1-3-gabcdef2\n'); agora = time.time(); os.utime(P.INST, (agora - 10 * 3600,) * 2); h = lambda s: time.strftime('%Y-%m-%d %H:%M:%S -0300 ', time.localtime(agora - s)); log = []
P.roda = lambda cmd, seg=60, **a: ('\n'.join(log), 0) if 'pmset' in str(cmd) else ('', 0)
ok(P.confere('sono')[0] != '', 'no sleep in the log: refused')
log += [h(12 * 3600) + 'Sleep Entering Sleep state', h(11 * 3600) + 'Wake Wake from Deep Idle']; ok(P.confere('sono')[0] != '', 'a sleep from before the installation: refused')
log += [h(9 * 3600) + 'Sleep Entering Sleep state', h(9 * 3600 - 14) + 'DarkWake from Deep Idle', h(9 * 3600 - 50) + 'Sleep Entering Sleep state', h(9 * 3600 - 170) + 'Wake Wake from Deep Idle']
ok(P.confere('sono') == ('', '2 descidas, a maior de 2 min'), 'a lid sleep of 2 minutes: taken'); ok(P.confere('noite')[0] != '', '... but it is not a night'); ok(P.confere('dia')[0] == '', '10 hours since the installation, awake: a day')
log += [h(8 * 3600) + 'Sleep Entering Sleep state', h(3 * 3600) + 'Wake Wake from Deep Idle']; ok(P.confere('noite')[0] == '' and P.confere('dia')[0] != '', '5 hours asleep: a night, and no longer a day of use')
os.makedirs(T + '/out/medir'); ok('falta a medida' in P.confere('energia')[0], 'no energy measurement: refused')
m = lambda c, v, k, d: open(f'{T}/out/medir/uso-{c}-{d}.tsv', 'w').write(f'# nome=uso\n# minutos={k}\n# versao={v}\n')
for c in ('parado', 'janela'): m(c, 'v1-3-gabcdef2', 1.0, 'a')
ok(P.confere('energia')[0] != '', 'a 1 minute rehearsal: refused')
for c in ('parado', 'janela'): m(c, 'v1-3-gabcdef2', 5.0, 'b')
ok(cala(P.confere, 'energia')[0][0] == '', '5 minutes, the first version measured: taken as the reference')
for c in ('parado', 'janela'): m(c, 'v0', 5.0, 'antes')
res = ['   W do processador A 7,00 B 6,90 B-A -0,10, 95%: -0,20 a +0,01   sem diferenca clara']; P.roda = lambda cmd, seg=60, **a: (res[0], 0)
ok(cala(P.confere, 'energia')[0][0] == '', 'the same energy as the version before: taken'); res[0] = res[0].replace('-0,10', '+0,40').replace('sem diferenca clara', 'B MAIOR'); ok(cala(P.confere, 'energia')[0][0] == '', '0.4 W more: within what two runs of one driver differ')
res[0] = res[0].replace('+0,40', '+0,90'); ok('gasta mais' in cala(P.confere, 'energia')[0][0], '0.9 W more than the version before: refused')
certo = {'out/alinha4': 'OK', 'out/amostras': '56 casos, 0 com erro', 'out/stagein-formatos': 'x: ok, width 32', 'out/half3-stagein': '64 de 64 elementos half3 certos', 'out/indices': 'ruins 0 de 7', 'out/posicao-buffer': 'total ruins 0 de 140',
         'out/pontos': 'ref 4 float4 canos ok; cobertos  8192/ 8192 errados     0  ok', 'out/mpsgraph-matriz': 'all right', 'out/solta-superficie': 'rounds 40, failed 0, first at -1', 'out/dois-processos': 'app 0 tela 0 | quadros errados na tela 0 de 300'}
P.roda = lambda cmd, seg=60, **a: (certo[cmd[0]], 0); ok(cala(P.desenhos)[0][0] == [], 'right answers from the drawing programs: all pass')
for prog, ruim in {'out/alinha4': 'ERRO', 'out/amostras': '56 casos, 10 com erro', 'out/stagein-formatos': 'x: WRONG', 'out/half3-stagein': '6 de 64', 'out/indices': 'ruins 3 de 7', 'out/posicao-buffer': 'total ruins 10 de 140', 'out/pontos': 'cobertos 8192/ 8192 errados   812  RUIM',
                   'out/mpsgraph-matriz': 'wrong 12', 'out/solta-superficie': 'rounds 40, failed 3', 'out/dois-processos': 'quadros errados na tela 40 de 300'}.items():
    P.roda = lambda cmd, seg=60, **a: (ruim if cmd[0] == prog else certo[cmd[0]], 0); r = cala(P.desenhos)[0][0]; ok(r and all(x.startswith(prog) for x in r), f'{prog}: "{ruim}" is a failure')
P.roda = lambda cmd, seg=60, **a: (certo[cmd[0]], 134 if cmd[0] == 'out/pontos' else 0); ok(len(cala(P.desenhos)[0][0]) == 5, 'the right words and then a crash: a failure')
os.makedirs(T + '/r'); P.RELATOS = (T + '/r',); j = lambda f, tipo, prog, lib: open(f'{T}/r/{f}', 'w').write('{"app_name":"x","bug_type":"%s"}\n{ "procPath" : "%s", "usedImages" : [ {"name":"%s"} ] }' % (tipo, prog.replace('/', '\\/'), lib))
j('Safari-1.ips', '309', '/Applications/Safari.app/Contents/MacOS/Safari', 'NVMTLDriverXe'); j('mds-1.ips', '309', '/usr/bin/mds', 'libSystem'); j('banca-1.ips', '309', '/private/tmp/x/banca', 'NVMTLDriverXe'); j('uso-1.ips', '202', '/Applications/Safari.app/Contents/MacOS/Safari', 'NVMTLDriverXe')
ok(P.caidos(0) == ['Safari-1.ips'], 'a crash with our driver loaded counts; without it, of a test of ours, or a report that is not a crash does not'); j('Kernel-1.ips', '210', '', 'panicString'); ok('panico Kernel-1.ips' in P.caidos(0), 'a panic counts'); ok(P.caidos(time.time() + 60) == [], 'only what came after the installation')
P.roda = real; ok(P.roda(['sleep', '5'], 1)[1] == 124, 'a program that hangs is stopped and counts as a failure')
print('failures:', erros); sys.exit(bool(erros))
P
