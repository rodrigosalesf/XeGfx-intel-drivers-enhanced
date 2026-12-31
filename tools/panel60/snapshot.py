#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Read a fixed display-A diagnostic set. No flags to write hardware or select arbitrary offsets."""
import ctypes as ct
import datetime
import json
import os
from pathlib import Path
import platform
import plistlib
import re
import struct
import subprocess
import sys

# Intel display 13. Do not expose pointers, surfaces, raw EDID or interrupt status (W1C).
REGISTERS = dict(conf=0x70008, func=0x60400, msa=0x60410, misc=0x70030,
                 htotal=0x60000, vtotal=0x6000c, vblank=0x60010,
                 source=0x6001c, plane=0x70180, stride=0x70188,
                 size=0x70190, offset=0x701a4, psr=0x60800, psr2=0x60900, fbc=0x43208)


def output(*args):
    return subprocess.check_output(args, timeout=5, stderr=subprocess.PIPE)


def query(name, flag='-n'):
    return output('/usr/sbin/sysctl', flag, 'debug.' + name).decode('ascii').strip()


def awake():
    state = query('xefb_sleep_info').splitlines()[0]
    visual = query('xefb_visual')
    if (query('xegfx_stage') != '7' or query('xefb_power') != '0' or
            'state 2 downs' not in state or
            'device=46a3 display=13' not in visual or 'qualified=1' not in visual or
            'vendor=0dae product=15f5 bpc=6 iface=5' not in visual or
            'checksum=1 reference=1' not in visual):
        raise ValueError('expected the active, qualified 46a3 panel and stock display power policy')
    return state, visual


def registers():
    # regCtl reads inside one call. The input changes the shared diagnostic
    # selector only. Do not share this test with another selector client.
    fn = ct.CDLL(None, use_errno=True).sysctlbyname
    fn.argtypes = [ct.c_char_p, ct.c_void_p, ct.POINTER(ct.c_size_t), ct.c_void_p, ct.c_size_t]
    fn.restype = ct.c_int
    regs = {}
    for name, offset in REGISTERS.items():
        value, size, selector = ct.c_uint32(), ct.c_size_t(4), ct.c_uint32(offset)
        if fn(b'debug.xefb_reg', ct.byref(value), ct.byref(size), ct.byref(selector), 4) or size.value != 4:
            raise OSError(ct.get_errno(), 'display read unavailable')
        regs[name] = value.value
        if value.value == 0xffffffff or (name == 'conf' and value.value >> 30 != 3):
            raise ValueError('pipe asleep or unreadable')
        if name == 'func' and (value.value & 0xff700000) != 0x8a200000:
            raise ValueError('not the expected internal eDP/SST 6 bpc stream')
    return regs


def decode(r):
    tiling = (r['plane'] >> 10) & 7
    units = {0: 64, 1: 512, 4: 128}
    return dict(active=[(r[k] & 65535)+1 for k in ('htotal','vtotal')],
                total=[(r[k] >> 16)+1 for k in ('htotal','vtotal')],
                pipe_six_spatial=(r['misc'] & 0x080008fc) == 0x50,
                msa_six_rgb=(r['msa'] & 0xe6) == 0,
                truncation=bool(r['misc'] & 256), precision=bool(r['misc'] & 0x800000),
                plane_enabled=bool(r['plane'] >> 31), tile_code=tiling,
                stride_bytes=units[tiling]*(r['stride'] & 4095) if tiling in units else None,
                psr1=bool(r['psr'] >> 31), psr2=bool(r['psr2'] >> 31), fbc=bool(r['fbc'] >> 31))


def snapshot():
    if platform.system() != 'Darwin' or os.geteuid() == 0:
        raise ValueError('run as a normal user on the Acer')
    nodes = plistlib.loads(output('/usr/sbin/ioreg', '-a', '-r', '-d', '1', '-l', '-n', 'GFX0'))
    expect = {'vendor-id': 0x8086, 'subsystem-vendor-id': 0x1025, 'subsystem-id': 0x1616}
    if (len(nodes) != 1 or nodes[0].get('nmxgpu-claimed') is not True or
            any(nodes[0].get(k) != struct.pack('<I', v) for k,v in expect.items()) or
            query('xefb_reg', '-d') != 'debug.xefb_reg: read one display register: write its offset, read the value'):
        raise ValueError('no matching Acer or register read service')
    state, visual = awake()
    regs = registers()
    if awake()[0] != state or regs != registers() or awake()[0] != state:
        raise ValueError('unstable display, retry after the transition')
    boot = re.match(rb"\{ sec = (\d+),", output('/usr/sbin/sysctl','-n','kern.boottime'))
    if not boot:
        raise ValueError('unknown boot time')
    return dict(boot=int(boot.group(1)), time=datetime.datetime.now().astimezone().isoformat(timespec='seconds'),
                os=output('/usr/bin/sw_vers', '-productVersion').decode().strip(),
                build=output('/usr/bin/sw_vers', '-buildVersion').decode().strip(),
                power=state, driver_check=visual, reads=2,
                registers={k:format(v,'08x') for k,v in regs.items()}, decoded=decode(regs))



def resume(before, after):
    """Validate a reference-profile display transition, never trigger sleep."""
    if any(not before.get(k) or before[k] != after.get(k) for k in ('boot', 'os', 'build')):
        raise ValueError('different or unknown boot')
    if datetime.datetime.fromisoformat(before['time']) >= datetime.datetime.fromisoformat(after['time']):
        raise ValueError('snapshot order')
    counters = []
    for s in (before, after):
        power = re.fullmatch(r'sleep .+ \| state 2 downs (\d+) ups (\d+) \| '
                             r'last down to (\d+), up from (\d+), slept (\d+) ms', s['power'])
        if not power:
            raise ValueError('no display power counters')
        counters.append(tuple(map(int, power.groups())))
        if s['reads'] != 2 or set(s['registers']) != set(REGISTERS):
            raise ValueError('incomplete register sample')
        r = {k: int(v,16) for k,v in s['registers'].items()}
        d = decode(r)
        expected = ('profile=reference ', 'qualified=1 ', 'device=46a3 display=13',
                    'vendor=0dae product=15f5 bpc=6 iface=5', 'checksum=1 reference=1')
        # Same Acer native timing and linear RGB layout as XifbPacing::Mode.
        # A valid colour register is insufficient if the plane moved or shrank.
        if (not all(t in s['driver_check'] for t in expected) or
                any(v < 0 or v >= 0xffffffff for v in r.values()) or
                r['conf'] >> 30 != 3 or (r['func'] & 0xff700000) != 0x8a200000 or
                d['active'] != [1920,1080] or d['total'] != [2250,1132] or
                r['vblank'] != r['vtotal'] or r['source'] != 0x077f0437 or
                r['size'] != 0x0437077f or r['offset'] or d['stride_bytes'] != 7680 or
                (r['plane'] & 0x8f909f13) != 0x84000000 or
                not d['msa_six_rgb'] or not d['pipe_six_spatial'] or not d['truncation'] or not d['precision']):
            raise ValueError('reference colour, mode or link not confirmed')
    old, new = counters
    cycles = new[0] - old[0]
    if cycles <= 0 or new[1]-old[1] != cycles or new[2] != new[3] or new[2] >= 2 or not new[4]:
        raise ValueError('no complete framebuffer power cycle')
    different = [name for name in REGISTERS if before['registers'][name] != after['registers'][name]]
    return dict(display_cycles=cycles, last_down_to=new[2], last_ms=new[4],
                reference_6bpc_spatial=True, changed_registers=different,
                full_system_sleep_verified=False)


if __name__ == '__main__':
    if len(sys.argv) == 1:
        info = snapshot()
    elif len(sys.argv) == 4 and sys.argv[1] == '--compare':
        info = resume(*(json.loads(Path(f).read_text()) for f in sys.argv[2:]))
    else:
        raise SystemExit('usage: snapshot.py [--compare BEFORE.json AFTER.json]')
    print(json.dumps(info, indent=2))
