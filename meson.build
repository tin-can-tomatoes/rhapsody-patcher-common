# rhapsody-patcher-common: the patch logic shared by the Rhapsody MDD patchers.
#
# Stand-alone (native), to build and run the host test:
#   meson setup build
#   meson compile -C build
#   ./build/host_test rhapsody.img other.img "ATI Driver Update" [header.v1 [header.v2]]
#
# As a subproject (how rhapsody-patcher-mdd-linux and rhapsody-patcher-mdd-macos9
# use it; they keep this tree in common/ and link subprojects/common to it):
#   common = subproject('common')
#   patchcore_dep = common.get_variable('patchcore_dep')
#
# Variables a parent project can take with get_variable():
#   patchcore_dep    dependency: the static library 'patchcore' (core.c, rhapdisk.c,
#                    md5.c) for the host machine, with the include directory of core.h
#   core_sources     the same sources plus the generated bootx_additions.h, for a
#                    parent that has to compile them itself (e.g. natively in a cross build)
#   embed_sources    generated bootx_orig.h when Apple's header is built in, else []
#   embed_args       ['-DBOOTX_EMBED_ORIGINAL=1'] when Apple's header is built in, else []
#   core_inc         include_directories() of core.h and md5.h
#   bootx_embed      true when Apple's original BootX header is built in
#   common_version   this project's version
project('rhapsody-patcher-common', 'c',
  version : '0.8',
  meson_version : '>= 1.1.0',
  default_options : [
    'buildtype=plain',
    'optimization=2',
    'debug=false',
    'warning_level=1',     # -Wall
  ],
)

common_version = meson.project_version()
add_project_arguments('-Wno-pointer-sign', language : 'c')

# Boot loader header. The patched header is made at run time from the original
# on the Rhapsody disk, so a build needs only our Forth words (bootx_additions.h).
# Apple's original header can also be built in (bootx_orig.h), for undo without
# the backup file and for updating the first patched header (v1). It is taken
# from, in this order: -Dbootx_source=<disk image or device> (extracted at setup),
# the BOOTX_SOURCE environment variable (same), or the already extracted file
# named by -Dbootx_header if it exists. Otherwise nothing of Apple's is built in.
# As a subproject the options are spelled -Dcommon:bootx_source=... and so on.
fs = import('fs')
python = find_program('python3', native : true)
gen_bootx = files('tools/gen-bootx-data.py')
extract_bootx = files('tools/extract-bootx.py')
bootx_additions = files('src/bootx-additions.fs')

bootx_source = get_option('bootx_source')
bootx_source_from = '-Dbootx_source'
if bootx_source == ''
  bootx_source = run_command(python, '-c',
    'import os, sys; sys.stdout.write(os.environ.get("BOOTX_SOURCE", ""))',
    check : true).stdout().strip()
  bootx_source_from = 'BOOTX_SOURCE'
endif

bootx_orig = ''          # extracted original to build in with a custom_target
bootx_orig_ready = false  # bootx_orig.h already written at setup
if bootx_source != ''
  # Extract at setup (a device cannot be a build input), into the build
  # directory, and write bootx_orig.h from it straight away.
  extracted = meson.current_build_dir() / 'BootX-header.orig'
  message('Extracting Apple\'s BootX header from ' + bootx_source + ' (' + bootx_source_from + ')')
  r = run_command(python, extract_bootx, bootx_source, '-o', extracted, check : false)
  if r.returncode() != 0
    error('\n\nCould not extract Apple\'s BootX header from ' + bootx_source +
          ' (named by ' + bootx_source_from + '):\n' + r.stderr() +
          '\nGive an unpatched Rhapsody 1.2v3 disk image or disk that you can read, or\n' +
          'leave ' + bootx_source_from + ' unset to build without the original.\n')
  endif
  message(r.stderr().strip())
  r = run_command(python, gen_bootx, 'original', extracted, bootx_additions,
    meson.current_build_dir() / 'bootx_orig.h', check : false)
  if r.returncode() != 0
    error(r.stderr())
  endif
  bootx_orig = extracted
  bootx_orig_ready = true
elif get_option('bootx_header') != ''
  h = get_option('bootx_header')
  if not fs.is_absolute(h)
    h = meson.current_source_dir() / h
  endif
  if fs.is_file(h)
    bootx_orig = h
  endif
endif
bootx_embed = bootx_orig != ''

if bootx_embed
  message('Apple\'s original BootX header is built in from ' + bootx_orig + '.\n' +
          'Everything built here that uses the patch logic contains Apple\'s text: do not publish it.')
else
  message('\n' +
    '*** Building WITHOUT Apple\'s original BootX header. ***\n' +
    'The boot loader patch is made at run time from the disk. Undo needs the file\n' +
    '"BootX header backup" that the patcher saves when it applies the patch, and a disk\n' +
    'carrying the first patched header (v1) cannot be updated without that file.\n' +
    'To build the original in, use -Dbootx_source=<disk image or /dev/sdX> (as a\n' +
    'subproject: -Dcommon:bootx_source=...) or BOOTX_SOURCE, or extract it with\n' +
    '  python3 ' + (meson.current_source_dir() / 'tools' / 'extract-bootx.py') + ' <disk image or /dev/sdX>')
endif
summary({'Apple\'s original BootX header built in' : bootx_embed}, bool_yn : true)

bootx_add_h = custom_target('bootx_additions.h',
  input : [gen_bootx, bootx_additions],
  output : 'bootx_additions.h',
  command : [python, '@INPUT0@', 'additions', '@INPUT1@', '@OUTPUT@'],
)
core_sources = files('src/core.c', 'src/rhapdisk.c', 'src/md5.c') + [bootx_add_h]
if bootx_orig_ready
  embed_sources = []
  embed_args = ['-DBOOTX_EMBED_ORIGINAL=1']
elif bootx_embed
  bootx_orig_h = custom_target('bootx_orig.h',
    input : [gen_bootx, bootx_orig, bootx_additions],
    output : 'bootx_orig.h',
    command : [python, '@INPUT0@', 'original', '@INPUT1@', '@INPUT2@', '@OUTPUT@'],
  )
  embed_sources = [bootx_orig_h]
  embed_args = ['-DBOOTX_EMBED_ORIGINAL=1']
else
  embed_sources = []
  embed_args = []
endif

core_inc = include_directories('src')
# pic : false: the objects are compiled as the compiler does by default for an
# executable (as Retro68 needs, and the same code a native front end gets when it
# compiles these sources itself); Meson would otherwise add -fPIC.
core_lib = static_library('patchcore', core_sources, embed_sources,
  include_directories : core_inc,
  c_args : embed_args,
  pic : false,
)
patchcore_dep = declare_dependency(
  link_with : core_lib,
  include_directories : core_inc,
)

# Native test of the patch logic against disk images (see README). Built by
# default stand-alone, not by default as a subproject (-Dcommon:host_test=enabled).
# It is always native, so it can also be built inside a cross build.
host_test_opt = get_option('host_test')
if host_test_opt.enabled() or (host_test_opt.auto() and not meson.is_subproject())
  add_languages('c', native : true)
  # host_test uses the same configuration as the library; with a built-in original
  # host_test_noembed is built as well, to test the configuration without it.
  host_tests = [['host_test', embed_sources, embed_args]]
  if bootx_embed
    host_tests += [['host_test_noembed', [], []]]
  endif
  foreach t : host_tests
    executable(t[0], 'tools/host_test.c', core_sources, t[1],
      include_directories : core_inc,
      native : true,
      c_args : ['-D_FILE_OFFSET_BITS=64'] + t[2],
      override_options : ['optimization=1'],
    )
  endforeach
endif
