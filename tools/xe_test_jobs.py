# SPDX-License-Identifier: BSD-2-Clause
"""XeGfx regression inventory. New shell tests need an explicit classification."""
from dataclasses import dataclass, field
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
EXCLUDED = {'gc6_guard': 'excluded by g15/provas.py on active display systems'}
SHELL = """
app_args aviso_boots enc_inside gc6_guard icb_range instalar instalar_mux k5_scaled llvm_alone
lower_passes lowlat medir_conta provas reader_late reflect_once report_gc6 xe_boost_timer xe_flippause
xe_live_default xe_residency xe_surface xe_use_list xegfx_mux xg_aging xg_apptile xg_chunk xg_d3 xg_dmar xg_ebtime xg_env
xg_ggtt xg_idle xg_gtclock xg_kept xg_kpages xg_loose xg_pm_down xg_pm_gates xg_pm_up xg_pool_desk xg_pressure xg_stretch
xg_subgroup xg_vmtrace xgthreads xifb_auxbl xifb_hidpi13 xifb_lost xifb_mux xifb_sim
xifb_ten xifb_tiles xifb_vblank
""".split()
# A test that substitutes a tool, an installer, or a boot service gets a
# separate mode. Only the fixtures run. No live installer is a runner job.
FIXTURES = {'instalar', 'instalar_mux', 'xegfx_mux', 'report_gc6', 'provas', 'medir_conta', 'aviso_boots'}
# Keep a distinct completion line for each executable. A stub that exits
# successfully without running its assertions must not pass the whole job.
HDMI_CASES = {
    'ddc': 'HDMI DDC:',
    'clock': 'HDMI clock:',
    'catalog': 'HDMI EDID:',
    'timing_packet': 'HDMI timing/AVI:',
    'eld': 'ELD real Samsung sinks:',
    'extensions': 'HDMI review:',
    'hotplug': 'HDMI hotplug:',
    'audio': 'HDMI audio:',
    'route': 'HDMI route:',
    'segments': 'HDMI E-DDC:',
    'adlp': 'HDMI ADL-P:',
}
HOST = {
    'sparse_tiles': 'tools/tests/host/sparse_tiles.c',
    'mesh_grid': 'tools/tests/host/mesh_grid.c',
    'display_ids': 'tools/tests/host/display_ids.cpp',
    'panel_depth': 'tools/tests/host/panel_depth.cpp',
    'panel_exit': 'tools/tests/host/panel_exit.c',
    'panel_timing': 'tools/tests/host/panel_timing.cpp',
    'panel_pacing': 'tools/tests/host/panel_pacing.cpp',
    'visual_reference': 'tools/test_xifb_visual.cpp',
    'visual_roundtrip': 'aci/tests/visual.cpp',
    'colour_coefficients': 'tools/test_xefb_colour.c',
    'shader_modes': 'tools/tests/host/shader_modes.c',
    'xe_boost': 'tools/tests/test_xe_boost.c',
    'spirv_live': 'tools/tests/test_spirv_live.c',
}


@dataclass
class Job:
    name: str
    kind: str
    steps: list
    requires: tuple = ()
    env: dict = field(default_factory=dict)
    shim_case: str = ''


def jobs(a, out):
    python = [sys.executable, '-IB']
    for name in SHELL:
        path = ROOT / 'tools/tests' / ('test_' + name + '.sh')
        if not path.is_file():
            raise ValueError('missing registered shell test ' + name)
        command = ['/bin/bash', path]
        requires = ('fixtures',) if name in FIXTURES else ()
        env = {}
        if name == 'llvm_alone':
            requires = ('llvm',)
            command.append(a.llvm)
        if name == 'lowlat':
            requires = ('gpu', 'video_bin')
            env['LIB'] = str(a.video_bin / 'libnmxvt.dylib') if a.video_bin else ''
        yield Job(name, 'shell', [('script', command)], requires, env)
    for source in sorted((ROOT / 'shim/tests').glob('t_*.*')):
        if source.suffix not in ('.c', '.cpp'):
            continue
        name = 'shim_' + source.stem
        env = {'XG_TEST_OUT': str(out / name), 'PYTHON': sys.executable}
        requires = ()
        if '// consts:' in source.read_text():
            env['XG_XNU_REF'] = str(a.xnu_ref)
            requires = ('xnu_ref',)
        yield Job(name, 'shim', [('extract-build-run', ['/bin/bash', 'shim/tests/run.sh', source.stem])],
                  requires, env)
    hdmi_steps = []
    for case in HDMI_CASES:
        source = ROOT / 'harness/hdmi' / ('test_' + case + '.cpp')
        binary = out / 'xifb_hdmi' / case
        hdmi_steps.append(('compile-' + case, [
            'clang++', '-std=c++17', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-UNDEBUG',
            '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-Ikexts/XeGfxIntelFB',
            source, '-o', binary]))
        hdmi_steps.append(('run-' + case, [binary]))
    yield Job('xifb_hdmi', 'cpu', hdmi_steps)
    for name, source in HOST.items():
        cpp = source.endswith('.cpp')
        compiler = ['clang++', '-std=c++17'] if cpp else ['clang', '-std=gnu11']
        flags = ['-g', '-O1', '-Wall', '-Wextra', '-Werror', '-I.', '-Iplugin',
                 '-fsanitize=address,undefined', '-fno-sanitize-recover=all']
        binary = out / name / 'check'
        yield Job(name, 'cpu', [('compile', compiler + flags + [source, '-o', binary]),
                                ('execute', [binary])])
    for name, script in [('runner_contract', 'tools/tests/host/runner_contract.py'),
                         ('panel_tools', 'tools/tests/host/panel_tools.py'),
                         ('panel_exit_logs', 'tools/tests/host/panel_exit_logs.py'),
                         ('stream_evidence', 'tools/tests/host/stream_check.py'),
                         ('web_evidence', 'tools/tests/host/web_scene.py'),
                         ('player_evidence', 'tools/tests/host/player.py'),
                         ('video_hdr', 'tools/tests/host/video_hdr.py'),
                         ('xifb_hdmi_probe', 'tools/tests/host/hdmi_observation.py'),
                         ('colour_writer', 'aci/tests/colour_writer.py')]:
        yield Job(name, 'cpu', [('script', python + [script])])
    for mode in ('address,undefined', 'thread'):
        name = 'taskq_' + mode.split(',')[0]
        yield Job(name, 'shim', [('extract-build-run', ['/bin/bash', 'shim/tests/run.sh', 't_taskq_cancel'])],
                  env={'XG_TEST_OUT': str(out / name), 'PYTHON': sys.executable, 'XG_TEST_SANITIZER': mode},
                  shim_case='t_taskq_cancel')
        yield Job('feedback_' + mode.split(',')[0], 'cpu', [
            ('script', python + ['aci/tests/feedback_queue.py', '--san', mode])])
        name = 'host_keep_' + mode.split(',')[0]
        test = out / name / 'check'
        yield Job(name, 'cpu', [
            ('compile', ['clang', '-fobjc-arc', '-fblocks', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                         '-fsanitize=' + mode, '-fno-sanitize-recover=all', '-Iplugin',
                         'tools/tests/host/host_keep.m', '-framework', 'Foundation', '-o', test]),
            ('no-observer', [test, '--unavailable']), ('execute', [test])])
    headers = {'XEVIDEO_VK_INC': str(a.vk_include)}
    yield Job('video_planes', 'cpu', [('script', ['/bin/bash', 'tools/tests/host/video/run.sh'])],
              ('vk_include',), headers)
    yield Job('translator_fixtures', 'integrity', [('digest', ['/bin/bash', '-ec',
        'cd translator/translator/validation/fixtures/public && shasum -a 256 -c UPSTREAM.sha256'])])
    for crate in ('translator', 'wrapper'):
        yield Job('rust_' + crate, 'rust', [('cargo', ['cargo', 'test', '--locked', '--offline',
                  '--manifest-path', 'translator/' + crate + '/Cargo.toml', '--no-fail-fast'])], ('cargo',))
    for name in ('intelfb', 'agdc', 'accel'):
        required = ('kext_sdk', 'ogkm') if name == 'accel' else ('kext_sdk',)
        dest = out / ('build_' + name)
        yield Job('build_' + name, 'build', [('compile', ['/bin/bash', 'build/build_xegfx' + name + '.sh'])],
                  required, {'SDKROOT': str(a.kext_sdk), 'OGKM': str(a.ogkm), 'OUTROOT': str(dest)})
    yield Job('build_panel_repaint', 'build', [
        ('compile', ['/bin/bash', 'tools/panel60/repaint/build.sh',
                     out / 'build_panel_repaint/XeGfx Repaint.app'])],
        ('plugin_sdk',), {'SDKROOT': str(a.plugin_sdk)})
    yield Job('build_panel_exit_checks', 'build', [
        ('compile', ['/bin/bash', 'tools/panel60/repaint/tests/build.sh',
                     out / 'build_panel_exit_checks/fixtures'])],
        ('plugin_sdk',), {'SDKROOT': str(a.plugin_sdk)})
    yield Job('build_panel_client', 'build', [
        ('compile', ['/bin/bash', 'tools/panel60/buildpace.sh', 'tools/panel60/pace.m',
                     out / 'build_panel_client/pace'])],
        ('plugin_sdk',), {'SDKROOT': str(a.plugin_sdk)})
    yield Job('build_webkit', 'build', [('compile', ['/bin/bash', 'build/build_xegfxwebkit.sh', out / 'build_webkit'])],
              ('web_deps',), {'DEPS': str(a.web_deps)})
    yield Job('build_plugin', 'build', [('compile', ['/bin/bash', 'build/build_plugin.sh']),
              ('signature', ['codesign', '--verify', '--strict', out / 'build_plugin/plugin/NVMTLDriver'])],
              ('plugin_sdk', 'deps'), {'RELEASE': '1', 'XEGFX_PLUGIN_SDK': str(a.plugin_sdk),
                                       'XEGFX_DEPS': str(a.deps), 'XEGFX_OUT': str(out / 'build_plugin')})
    yield Job('translator_abi', 'integrity',
              [('abi', ['/bin/bash', 'build/check_xlate.sh', a.translator])], ('translator',))
    yield Job('gpu_callback', 'gpu', [('compile-run', python + ['tools/tests/gpu/callback_table.py',
              '--translator', a.translator, '--vk-include', a.vk_include, '--output', out / 'gpu_callback/run'])],
              ('gpu', 'translator', 'vk_include'))
    probe = out / 'gpu_caps/probe'
    yield Job('gpu_caps', 'gpu', [('compile', ['clang', '-std=gnu11', '-Wall', '-Wextra', '-Werror',
              '-Wno-missing-field-initializers', '-I' + str(a.vk_include), 'tools/tests/gpu/vk_features.c', '-o', probe]),
              ('probe', [probe])], ('gpu', 'vk_include'))
    importer = out / 'gpu_video_import/client'
    yield Job('gpu_video_import', 'gpu', [('compile', [
        'clang', '-std=gnu11', '-O1', '-fobjc-arc', '-Wall', '-Wextra', '-Werror',
        '-Wno-missing-field-initializers', '-I.', '-I' + str(a.vk_include),
        'tools/tests/gpu/video_import.m', 'video/src/xehost.c', '-framework', 'Foundation',
        '-framework', 'CoreVideo', '-framework', 'CoreFoundation', '-framework', 'IOSurface',
        '-o', importer]), ('readback', [importer])], ('gpu', 'vk_include'))
    require = ('gpu', 'provider', 'translator')
    yield Job('gpu_coreimage', 'gpu', [('pair', python + ['tools/tests/gpu/coreimage.py',
              '--provider', a.provider, '--translator', a.translator, '--output', out / 'gpu_coreimage/run'])], require)
    yield Job('gpu_archive', 'gpu', [('roundtrip', python + ['tools/tests/gpu/archive.py',
              '--provider', a.provider, '--translator', a.translator, '--output', out / 'gpu_archive/run'])], require)
    yield Job('gpu_archive_abi', 'gpu', [('roundtrip', python + ['tools/tests/gpu/archive.py',
              '--check-abi', '--provider', a.provider, '--translator', a.translator,
              '--output', out / 'gpu_archive_abi/run'])], require)
    yield Job('gpu_archive_cross', 'gpu', [('roundtrip', python + ['tools/tests/gpu/archive.py',
              '--provider', a.provider, '--translator', a.translator, '--peer-translator', a.peer_translator,
              '--output', out / 'gpu_archive_cross/run'])], require + ('peer_translator',))
    for suite in ('events', 'residency', 'surface', 'air', 'icb', 'sparse', 'stream', 'async', 'cadence', 'tile', 'tileflow', 'mesh', 'meshclock', 'meshguard'):
        name = 'gpu_' + suite
        yield Job(name, 'gpu', [('client', python + ['tools/tests/gpu/metal.py',
                  '--suite', suite, '--provider', a.provider, '--translator', a.translator,
                  '--output', out / name / 'run'])], require)
    vfe = python + ['aci/tests/vfe/run.py']
    folder = out / 'gpu_vfe/run'
    yield Job('gpu_vfe', 'gpu', [('readback', vfe + [a.provider, folder, '--translator', a.translator, '--glass']),
                                  ('audit', vfe + ['audit', folder])], require)
    yield Job('gpu_video_metal', 'gpu', [('consumer', python + ['tools/tests/gpu/video_metal.py',
              '--provider', a.provider, '--translator', a.translator, '--bin', a.video_bin,
              '--output', out / 'gpu_video_metal/run'])], require + ('video_bin',))
    for engine in ('display', 'webkit', 'chrome'):
        name = 'gpu_' + engine
        extra = ['--chrome', a.chrome] if engine == 'chrome' else []
        inputs = ('gpu', 'chrome') if engine == 'chrome' else ('gpu',)
        yield Job(name, 'gpu', [('local', python + ['tools/tests/gpu/web_scene.py', '--engine', engine,
                  '--output', out / name / 'run'] + extra)], inputs)
    yield Job('gpu_player', 'gpu', [('seeks', python + ['tools/tests/gpu/player.py',
              '--bin', a.video_bin, '--output', out / 'gpu_player/run'])], ('gpu', 'video_bin'))
    for suffix in ('', '_hdr'):
        name = 'gpu_video' + suffix
        req = ('gpu', 'video_bin') + (('long_hdr',) if suffix else ())
        command = python + ['tools/tests/gpu/video.py', '--bin', a.video_bin, '--output', out / name / 'run']
        yield Job(name, 'gpu', [('codecs', command + (['--long-hdr'] if suffix else []))], req)
