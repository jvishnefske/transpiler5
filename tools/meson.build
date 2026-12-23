# All five tools are defined in this one meson.build so their binaries land
# together in <builddir>/tools/, which the lit site config points at as the
# tool directory (lit's add_tool_substitutions wants a single dir).
#
# Every executable links the monolithic libMLIR dylib (via mlir_dep), so the
# static libMLIR* archive lists from the CMake tool targets — including
# emitrust-opt's all-dialects/all-conversions registration libs — collapse
# into that one dependency; clang_dep (libclang-cpp) is added only where the
# CMake target pulls in clang libraries.

tool_link_args = emitrust_cpp_args

emitrust_opt = executable('emitrust-opt',
  'emitrust-opt/emitrust-opt.cpp',
  include_directories: emitrust_inc,
  cpp_args: tool_link_args,
  link_with: [lib_convert_to_emitrust, lib_lower_containers,
              lib_lower_external_requirements, lib_actor_lift,
              lib_actor_thread],
  dependencies: [llvm_dep, mlir_dep, tblgen_dep],
  install: true)

emitrust_translate = executable('emitrust-translate',
  'emitrust-translate/emitrust-translate.cpp',
  include_directories: emitrust_inc,
  cpp_args: tool_link_args,
  link_with: [lib_target_rust],
  dependencies: [llvm_dep, mlir_dep, tblgen_dep],
  install: true)

emitrust_import_c = executable('emitrust-import-c',
  'emitrust-import-c/emitrust-import-c.cpp',
  include_directories: emitrust_inc,
  cpp_args: tool_link_args,
  link_with: [lib_importc],
  dependencies: [llvm_dep, mlir_dep, clang_dep, tblgen_dep],
  install: true)

emitrust_cc = executable('emitrust-cc',
  'emitrust-cc/emitrust-cc.cpp',
  'emitrust-cc/ActorLiftPlan.cpp',
  'emitrust-cc/ActorPlan.cpp',
  'emitrust-cc/CrateEmitter.cpp',
  'emitrust-cc/LinkMerge.cpp',
  'emitrust-cc/Partition.cpp',
  'emitrust-cc/RatchetReport.cpp',
  'emitrust-cc/ProgressReport.cpp',
  include_directories: emitrust_inc,
  cpp_args: tool_link_args,
  link_with: [lib_project, lib_importc, lib_target_rust,
              lib_convert_to_emitrust, lib_lower_containers,
              lib_lower_external_requirements, lib_actor_lift,
              lib_actor_thread],
  dependencies: [llvm_dep, mlir_dep, clang_dep, tblgen_dep],
  install: true)

emitrust_clang = executable('emitrust-clang',
  'emitrust-clang/emitrust-clang.cpp',
  include_directories: emitrust_inc,
  cpp_args: tool_link_args,
  link_with: [lib_project, lib_importc,
              lib_convert_to_emitrust, lib_lower_containers],
  dependencies: [llvm_dep, mlir_dep, clang_dep, tblgen_dep],
  install: true)

# Test-only: builds clang AST nodes for importer behaviours whose source
# spelling static analysis reports in every legal form, and runs the importer
# on them (test/Import/AST). It reaches the importer's internal CImporter
# class, so it links the static ImportC library and is never installed. Its
# --emit modes run a changed AST through emitrust-cc's own lowering, actor
# lift and crate rendering (test/EndToEnd), so it compiles those driver
# sources too.
emitrust_ast_probe = executable('emitrust-ast-probe',
  'emitrust-ast-probe/emitrust-ast-probe.cpp',
  'emitrust-ast-probe/ChainCases.cpp',
  'emitrust-ast-probe/SwitchShapeCases.cpp',
  'emitrust-ast-probe/MutationCases.cpp',
  'emitrust-ast-probe/EndToEnd.cpp',
  'emitrust-ast-probe/EndToEndCases.cpp',
  'emitrust-ast-probe/DeclarationCases.cpp',
  'emitrust-cc/ActorLiftPlan.cpp',
  'emitrust-cc/ActorPlan.cpp',
  'emitrust-cc/CrateEmitter.cpp',
  include_directories: emitrust_inc,
  cpp_args: tool_link_args,
  link_with: [lib_project, lib_importc, lib_target_rust,
              lib_convert_to_emitrust, lib_lower_containers,
              lib_lower_external_requirements, lib_actor_lift,
              lib_actor_thread],
  dependencies: [llvm_dep, mlir_dep, clang_dep, tblgen_dep],
  install: false)

# FR-296: the clang plugin emitrust-bx dumps C++ through (clang's JSON AST
# without the bodies of system-header functions). clang++ loads it with
# -fplugin=, so it links nothing: the running clang resolves its symbols.
# test/lit.cfg.py hands its path to emitrust-bx in EMITRUST_BX_CLANG_PLUGIN.
emitrust_bx_dump = shared_module('emitrust-bx-dump',
  'emitrust-bx-dump/emitrust-bx-dump.cpp',
  cpp_args: tool_link_args,
  dependencies: [llvm_dep.partial_dependency(includes: true, compile_args: true),
                 clang_dep.partial_dependency(includes: true, compile_args: true)],
  name_prefix: '',
  install: false)

emitrust_tools = [emitrust_opt, emitrust_translate, emitrust_import_c,
                  emitrust_cc, emitrust_clang, emitrust_ast_probe,
                  emitrust_bx_dump]


# FR-265: emitrust-gx -- the bijective Ghidra-pseudo-C <=> safe-Rust path. A
# RUST crate; the sibling emitrust-bx is Python. Meson takes the FIRST .rs as
# the crate root and resolves the rest through `mod` via rustc --emit=dep-info.
# MEASURED (FR-264 S1): the non-first sources get NO ninja build-order edge --
# they arrive only through the discovered depfile -- so this list must stay
# static files(); a GENERATED .rs here would race. main.rs MUST remain first.
#
# -C overflow-checks=on is deliberate in a release build: the repo's rule is
# that silently wrong is never acceptable, and release-mode Rust wraps silently.
# User rust_args land LAST, so this correctly overrides meson's
# -C overflow-checks=no (and -C debug-assertions=on overrides b_ndebug's =no on
# the test binary, where buildtype=release would otherwise compile out every
# debug_assert!). #![forbid(unsafe_code)] in src/main.rs is the in-source twin,
# so the TOOL has zero unsafe, not only its output.
#
# The unit-test hook is a SECOND executable() with --test, not `cargo test`:
# meson's own rust.test() returns no handle, so its executable could not join
# emitrust_tools and lit could not depend on it. Consequence: the property
# suites live in #[cfg(test)] modules inside src/, not in tests/.
if have_rust
  gx_sources = files(
    'emitrust-gx/src/main.rs',   # crate root -- MUST be first
    'emitrust-gx/src/loc.rs',
  )
  gx_rust_args = ['-C', 'overflow-checks=on', '-D', 'unsafe_code']

  emitrust_gx = executable('emitrust-gx', gx_sources,
    rust_args: gx_rust_args,
    override_options: ['rust_std=2021'],
    install: true)

  gx_unittests = executable('emitrust-gx-unittests', gx_sources,
    rust_args: gx_rust_args + ['--test', '-C', 'debug-assertions=on'],
    override_options: ['rust_std=2021'],
    install: false)

  emitrust_tools += [emitrust_gx, gx_unittests]
endif
