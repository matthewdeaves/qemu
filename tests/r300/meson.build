# SPDX-License-Identifier: GPL-2.0-or-later
# Offline tests of the ati-radeon-9700 and Screamer device code and of the
# PowerPC host-FPU fast path.  None of them needs a guest image, Metal or a
# PowerPC compiler; tests/r300/metal.sh has the ones that need Metal.
# test_debug_switches.py also compares the switch table with the README.

if not config_all_devices.has_key('CONFIG_PPC_MAC_GPU')
  subdir_done()
endif

r300_dir = '../../hw/display/r300'
# test_pvs_ref compares bit for bit: no a * b + c as one operation
r300_cargs = cc.get_supported_arguments('-ffp-contract=off')
libr300_test = static_library('r300-test',
  files(r300_dir / 'r300_state.c', r300_dir / 'r300_pvs.c',
        r300_dir / 'r300_us.c', r300_dir / 'r300_draw.c',
        r300_dir / 'r300_cp.c'),
  c_args: r300_cargs,
  build_by_default: false)
libm = cc.find_library('m', required: false)

foreach name : ['test_pvs', 'test_us', 'test_draw', 'test_features',
                'test_upload', 'test_clear', 'test_vs_build',
                'test_writeback', 'test_state_ports',
                'test_panther_resolve', 'test_limits', 'test_cache',
                'test_pm4_framing', 'test_us_alu', 'test_pvs_ref',
                'test_cache_trim',
                'test_2d_packet_headers', 'test_cp_walk', 'test_oom',
                'test_us_state']
  exe = executable(name, files(name + '.c'), link_with: libr300_test,
                   c_args: r300_cargs,
                   dependencies: libm, build_by_default: false)
  # MallocPreScribble: macOS fills new allocations, so a scratch array that
  # is read before it is written shows up.
  env = environment({'MallocPreScribble': '1'})
  if name == 'test_vs_build' or name == 'test_oom'
    env.unset('PPCMAC_R300_CPU_VS')
    test(name + '-cpu', exe, env: {'MallocPreScribble': '1', 'PPCMAC_R300_CPU_VS': '1'},
         workdir: meson.current_source_dir(), suite: ['unit', 'r300'])
  endif
  # some read their register dump from this folder
  # test_cache translates thousands of programs
  test(name, exe, env: env, workdir: meson.current_source_dir(),
       timeout: 120, suite: ['unit', 'r300'])
endforeach

# Buffers of exactly the size asked for, under AddressSanitizer where the
# compiler has it.
asan = []
if cc.links('int main(void) { return 0; }', args: '-fsanitize=address',
            name: 'AddressSanitizer')
  asan = ['-fsanitize=address']
endif
test('test_msaa_size',
     executable('test_msaa_size',
                files('test_msaa_size.c', r300_dir / 'r300_state.c',
                      r300_dir / 'r300_pvs.c', r300_dir / 'r300_us.c',
                      r300_dir / 'r300_draw.c'),
                c_args: r300_cargs + asan, link_args: asan,
                dependencies: libm, build_by_default: false),
     timeout: 120, suite: ['unit', 'r300'])

# These cut the function under test out of the device source and compile it.
host_cc = ' '.join(cc.cmd_array())
foreach name : ['test_cp_reads', 'test_gart_rt', 'test_pm4_dump', 'test_xlat',
                'test_texview_bounds', 'test_debug_switches',
                'test_vram_fold', 'test_scanout_rows']
  test(name, python, args: files(name + '.py'), env: {'CC': host_cc},
       suite: ['unit', 'r300'])
endforeach
test('test_screamer_no_voice', python,
     args: files('../audio/test_screamer_no_voice.py'), env: {'CC': host_cc},
     suite: ['unit', 'r300'])

test('test_screamer_ring',
     executable('test_screamer_ring',
                files('../audio/test_screamer_ring.c'),
                build_by_default: false),
     suite: ['unit', 'r300'])

test('bat_test',
     executable('bat_test', files('../ppc-bat/bat_test.c'),
                build_by_default: false),
     suite: ['unit', 'r300'])

test('fastfp_test',
     executable('fastfp_test', files('../ppc-fp/fastfp_test.c'),
                include_directories: include_directories('../../target/ppc'),
                dependencies: libm, build_by_default: false),
     timeout: 120, suite: ['unit', 'r300'])
