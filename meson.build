# Meson build for the EmitRust standalone MLIR dialect, parallel to the
# CMake build (which remains the canonical CI configuration). Instead of the
# per-component static archives CMake links, this build links the monolithic
# libMLIR / libclang-cpp / libLLVM dylibs from the nix dev shell; the object
# code is the same, so tool behavior is identical.
#
# Usage (inside `nix develop`, which provides MLIR_DIR / Clang_DIR /
# LIBCLANG_PATH and puts llvm-config, mlir-tblgen and lit on PATH):
#   meson setup build-meson
#   meson compile -C build-meson
#   meson test -C build-meson --verbose    # runs the full lit suite
#
# The PDLL showcase (the old CMake build's EMITRUST_ENABLE_PDLL, default
# OFF) was deleted with that build (FR-245); the C++ patterns are the
# shipping baseline, and the #ifdef EMITRUST_ENABLE_PDLL seams in the
# arith/ub conversions remain as the documented (never-defined) hook.
# b_ndebug=if-release matches CMake's Release -DNDEBUG: clang/LLVM inline
# header assertions must be compiled out, or C++ inputs whose decls have
# non-identifier names abort the importer instead of being rejected.
project('emitrust', 'cpp',
  default_options: ['cpp_std=c++17', 'buildtype=release',
                    'b_ndebug=if-release'],
  meson_version: '>=1.1.0')

fs = import('fs')
cpp = meson.get_compiler('cpp')

# ---------------------------------------------------------------------------
# Toolchain discovery. The nix dev shell exports MLIR_DIR / Clang_DIR /
# LIBCLANG_PATH (see flake.nix); everything else is derived from them, the
# same way CMake's find_package(MLIR)/find_package(Clang) would.
# ---------------------------------------------------------------------------
mlir_cmake_dir = run_command('sh', '-c', 'printf %s "$MLIR_DIR"',
  check: true).stdout()
clang_cmake_dir = run_command('sh', '-c', 'printf %s "$Clang_DIR"',
  check: true).stdout()
llvm_cmake_dir = run_command('sh', '-c', 'printf %s "$LLVM_DIR"',
  check: true).stdout()
libclang_dir = run_command('sh', '-c', 'printf %s "$LIBCLANG_PATH"',
  check: true).stdout()
if mlir_cmake_dir == '' or clang_cmake_dir == '' or llvm_cmake_dir == '' \
    or libclang_dir == ''
  error('MLIR_DIR, Clang_DIR, LLVM_DIR and LIBCLANG_PATH must be set; ' +
        'run meson inside `nix develop`.')
endif

# <mlir-dev>/lib/cmake/mlir -> <mlir-dev>; headers live in <mlir-dev>/include.
mlir_dev_prefix = fs.parent(fs.parent(fs.parent(mlir_cmake_dir)))
mlir_inc_dir = mlir_dev_prefix / 'include'
clang_dev_prefix = fs.parent(fs.parent(fs.parent(clang_cmake_dir)))
clang_inc_dir = clang_dev_prefix / 'include'

# The MLIR libraries live in a different store path than the dev output;
# MLIRConfig.cmake records it as MLIR_INSTALL_PREFIX.
mlir_prefix = run_command('sh', '-c',
  'sed -n \'s/^set(MLIR_INSTALL_PREFIX "\\(.*\\)")$/\\1/p\' ' +
  '"$MLIR_DIR/MLIRConfig.cmake"',
  check: true).stdout().strip()
if mlir_prefix == ''
  error('could not read MLIR_INSTALL_PREFIX from MLIRConfig.cmake')
endif

# On Linux, nixpkgs ships only the versioned dylib name (libMLIR.so.21.1,
# no dev symlink); on Darwin it ships a plain libMLIR.dylib. Either way,
# resolve it by glob instead of find_library.
libmlir_glob = host_machine.system() == 'darwin' ? 'libMLIR.dylib' : 'libMLIR.so*'
libmlir_path = run_command('sh', '-c',
  'ls "' + mlir_prefix + '/lib"/' + libmlir_glob + ' 2>/dev/null | sort | head -n1',
  check: true).stdout().strip()
if libmlir_path == ''
  error('no ' + libmlir_glob + ' under ' + mlir_prefix + '/lib')
endif

# LLVM is resolved from $LLVM_DIR's own llvm-config, NOT by
# `dependency('llvm', method: 'config-tool')`: meson's config-tool search
# scans PATH for every versioned llvm-config name and keeps the HIGHEST
# version that satisfies the constraint, so a host llvm-config outranks the
# dev shell's. ubuntu-latest started shipping LLVM 22 in November 2026 and
# CI began compiling nix clang-21.1.8 headers against
# /usr/lib/llvm-22/include -- `llvm::detail::ConstantLog2` moved, and
# ImportC failed to compile while every nix path in the command line looked
# correct. Deriving the one include/lib pair from $LLVM_DIR, the way
# MLIR_DIR and Clang_DIR already are, makes the toolchain independent of
# what else is installed on the machine.
llvm_dev_prefix = fs.parent(fs.parent(fs.parent(llvm_cmake_dir)))
llvm_config = find_program(llvm_dev_prefix / 'bin' / 'llvm-config')

llvm_version = run_command(llvm_config, '--version', check: true).stdout().strip()
if not llvm_version.version_compare('>=21')
  error('LLVM_DIR points at LLVM ' + llvm_version + '; >=21 is required')
endif

llvm_inc_dir = run_command(llvm_config, '--includedir',
  check: true).stdout().strip()
llvm_bin_dir = run_command(llvm_config, '--bindir',
  check: true).stdout().strip()
llvm_lib_dir = run_command(llvm_config, '--libdir',
  check: true).stdout().strip()
llvm_link_args = run_command(llvm_config, '--ldflags', '--libs', 'core',
  'support', 'object', 'binaryformat', 'targetparser', '--system-libs',
  check: true).stdout().split()

llvm_dep = declare_dependency(
  include_directories: include_directories(llvm_inc_dir),
  link_args: llvm_link_args,
  # test/meson.build reads these to point lit at FileCheck and the dylibs;
  # they were `llvm_dep.get_variable(configtool: ...)` while this was a
  # config-tool dependency.
  variables: {'bindir': llvm_bin_dir, 'libdir': llvm_lib_dir})

mlir_dep = declare_dependency(
  include_directories: include_directories(mlir_inc_dir),
  link_args: [libmlir_path])

clang_dep = declare_dependency(
  include_directories: include_directories(clang_inc_dir),
  dependencies: cpp.find_library('clang-cpp', dirs: [libclang_dir]))

# Flags matching HandleLLVMOptions for this LLVM (RTTI on, EH off).
emitrust_cpp_args = [
  '-fno-exceptions',
  '-funwind-tables',
  '-D_GNU_SOURCE',
  '-D__STDC_CONSTANT_MACROS',
  '-D__STDC_FORMAT_MACROS',
  '-D__STDC_LIMIT_MACROS',
]

# Adds both include/ (dialect headers) and <builddir>/include/ (TableGen
# output; custom_target outputs mirror the source tree).
emitrust_inc = include_directories('include')

mlir_tblgen = find_program('mlir-tblgen')

# Populates emitrust_tablegen with every generated-.inc custom target.
emitrust_tablegen = []
subdir('include/EmitRust')

# Ordering-only dependency that makes any consumer wait for the generated
# headers (the canonical Meson generated-headers pattern).
tblgen_dep = declare_dependency(sources: emitrust_tablegen)

subdir('lib')

# FR-265: emitrust-gx is a Rust crate. Meson's native rust support builds it as
# an ordinary executable() into <builddir>/tools/, so lit's
# add_tool_substitutions treats it exactly like the five C++ tools and no cargo
# or registry is involved (the crate is std-only, deliberately: offline and
# hermetic by construction -- the one in-repo Cargo.toml that pulls crates.io
# builds solely off ambient ~/.cargo state, which the pre-commit gate must not
# rest on). required:false rather than a project() language so a checkout
# without rustc still CONFIGURES.
have_rust = add_languages('rust', required: false, native: false)

# FR-264 S1 measured: `add_languages('rust')` resolves its LINKER through
# detect_c_compiler(), independent of the languages project() declares -- so the
# real prerequisite is a C COMPILER on PATH, and with none present rust silently
# goes missing while setup still exits 0. Left unguarded, both gx executables
# would vanish from the build and the suite would still report green with
# emitrust-gx absent: exactly the stale-or-missing-binary oracle weakening that
# ruled out a lit substitution in the first place. Fail loudly instead.
if not have_rust and find_program('rustc', required: false).found()
  error('rustc is on PATH but meson could not enable the rust language; a C ' \
      + 'compiler (cc/gcc/clang) must also be present. Fix the toolchain ' \
      + 'rather than silently dropping emitrust-gx from the build.')
endif

subdir('tools')
subdir('test')
