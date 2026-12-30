# ============================================================================
# SHARED PRECOMPILED HEADER (Manual PCH Management)
# ============================================================================
# Create a single PCH file shared by all tests to avoid per-target duplication.
# Meson creates one PCH per executable by default, which would create 100+ PCH
# files for identical compilation settings. This manual approach builds test.h
# once and shares it across all test executables.

# Import filesystem module for directory checks
fs = import('fs')

# Find uv for running Zig compiler
uv = find_program('uv')

# Absolute forward-slash -I args — see ci/meson/shared/meson.build for rationale
# (issue #2328). All project-wide includes MUST be spelled identically everywhere
# or clang's #pragma once dedup is silently defeated on Windows.
test_abs_include_args = [
  path_norm_I_root,  # For test includes (normalized abs forward-slash).
  path_norm_I_tests, # For "test.h" includes from test subdirectories.
  path_norm_I_src,   # For library.
]

# Build precompiled header from test_pch.h (contains FastLED.h + doctest + common headers)
# Uses the same C++ compiler configured in meson_native.txt to ensure PCH compatibility
# Wrapper script fixes the depfile to reference PCH output instead of temp .obj file
#
# NOTE: This PCH is standalone (not chained on fastled_pch). PCH chaining caused
# persistent build failures because zccache/compile_pch.py caching could update
# FastLED.h.pch mtime after test_pch.h.pch was built, making clang reject the
# chain with "module file has a different size or modification time than expected".
# Instead, test_pch.h directly #includes FastLED.h, making this PCH self-contained.
cpp_compiler = meson.get_compiler('cpp')
test_pch_input_abs = path_norm_root + '/tests/test_pch.h'
test_pch = custom_target('test_pch',
  input: 'test_pch.h',
  output: 'test_pch.h.pch',      # Only PCH is an output; .d file is depfile only
  depfile: 'test_pch.h.d',
  command: [
    uv, 'run', 'python',
    meson.project_source_root() / 'ci/compile_pch.py',
    native_pch_compiler,
    '-c',                          # Suppress linker step (MinGW driver adds link job without -c)
    '-Wno-unused-command-line-argument',  # ...so drivers that add no link job report -c as unused
    '-x', 'c++-header',           # Treat input as C++ header
    test_pch_input_abs,            # Canonical absolute forward-slash spelling
    '-o', '@OUTPUT@',              # test_pch.h.pch
    '-MD', '-MF', '@DEPFILE@',     # Generate dependency file (will be fixed by wrapper)
    get_option('cpp_args'),        # Includes native-file SDK selection on Apple debug
    unit_test_compile_args,        # Same flags as all tests
    '-fPIC',                       # Required: tests build as shared_library which needs PIC
    test_abs_include_args,
    path_norm_I_stub,  # For Arduino.h in FastLED.h
    # STRICT PCH VALIDATION FLAGS (to catch invalidation issues):
    '-Werror=invalid-pch',                      # Treat invalid PCH as hard error
    '-verify-pch',                              # Load and verify PCH is not stale
    '-fpch-validate-input-files-content',       # Validate based on content, not just mtime
    '-fpch-instantiate-templates',              # Instantiate templates during PCH build
  ],
  install: false
)

# NOTE: doctest_main.cpp and fl_unittest.cpp are compiled ONCE into test_shared_objs
# and linked into each test DLL via extract_all_objects(). This eliminates ~410 redundant
# compiler invocations. __declspec(dllexport) works correctly from pre-compiled objects.

# Build runner executable (static, generic DLL loader)
# This executable loads a test DLL and calls its run_tests() function
# It will be copied to each test directory as <test_name>.exe
#
# IMPORTANT: The runner intentionally does NOT link against fastled_lib.
# Only the test DLLs should link FastLED to avoid duplicate vtables/symbols
# which cause UBSAN "invalid vptr" errors when objects cross library boundaries.
# The runner uses std:: types instead of fl:: types to stay lightweight.
#
# System libraries (pthread, dbghelp, psapi) are linked here (once)
# instead of in each test_X.dll (176 times), significantly reducing build time.
# The runner.exe provides these symbols to the loaded DLL at runtime.
# Crash handler is also setup in runner.exe before loading any DLL.
#
# NOTE: runner_link_args, runner_cpp_args, and crash_handler_lib are defined
# in root meson.build and shared with examples/meson.build for consistency.
# libunwind is conditionally linked via -lunwind in runner_link_args when available.
# Absolute forward-slash -I args (issue #2328) — DO NOT use include_directories()
# here. Meson emits -I..\..\src on Windows which breaks #pragma once.
runner_exe = executable('runner',
  'shared/runner.cpp',
  cpp_args: runner_cpp_args + [path_norm_I_src, path_norm_I_stub, path_norm_I_tests],
  link_args: runner_link_args,
  link_with: [crash_handler_lib] + apple_runner_watchdog_libs,
  implicit_include_directories: false,
  install: false
)

# Discover and organize tests using external Python script
# Output format: TEST:<name>:<file_path>:<category>:<tier>
# <file_path> is relative to this directory and starts with the tier directory
# (unit/ or integration/); <name> never includes the tier.
# Uses hash-based caching to avoid re-running organize_tests.py when test files unchanged
cache_script = meson.current_source_dir() / 'test_metadata_cache.py'
tests_source_dir = meson.current_source_dir()
tests_build_dir = meson.current_build_dir()
# Find Python once for configuration helpers and test wrappers.
python_exe = host_python

# Check if cache is valid
cache_check = run_command(
  python_exe, cache_script, '--check', tests_source_dir, tests_build_dir,
  check: false,
  env: host_python_env
)

if cache_check.returncode() == 0
  # Cache hit - use cached metadata
  test_metadata_output = cache_check.stdout().strip()
  message('Using cached test metadata (no changes detected)')
else
  # Cache miss - run full discovery
  message('Running test discovery (cache invalid or missing)')

  discovery_result = run_command(
    python_exe, meson.current_source_dir() / 'organize_tests.py',
    tests_source_dir,
    check: true,
    env: host_python_env
  )
  test_metadata_output = discovery_result.stdout().strip()

  # Update cache
  run_command(
    python_exe, cache_script, '--update',
    tests_source_dir, tests_build_dir, test_metadata_output,
    check: true,
    env: host_python_env
  )
endif

# Parse test metadata
test_names = []
test_file_paths = {}
test_categories = {}
test_tiers = {}

foreach line : test_metadata_output.split('\n')
  if line != ''
    # Parse line format: TEST:<name>:<file_path>:<category>:<tier>
    parts = line.split(':')
    test_name = parts[1]
    test_file = parts[2]
    test_category = parts[3]
    test_tier = parts.length() > 4 ? parts[4] : 'unit'

    test_names += test_name
    test_file_paths += {test_name: test_file}
    test_categories += {test_name: test_category}
    test_tiers += {test_name: test_tier}
  endif
endforeach

# Build individual test DLLs and runner executables

# Track all test DLLs and runners for alias
all_test_dlls = []
all_test_runners = []
# Integration-tier DLLs and runner copies (tests/integration/**): not built by default, built by
# the `integration_tests` alias that `bash test --integration` compiles.
integration_test_targets = []
integration_test_names = []

# Environment for test execution - ensure fastled.dll and runtime DLLs are discoverable
test_env = environment()
test_env.prepend('PATH', fastled_lib_dir)
# Windows GNU runtime DLLs are copied beside link outputs by the zccache
# deploy hook. Linux/macOS use their linked runtime search paths instead.

# ============================================================================
# SHARED TEST OBJECTS (compiled once, reused by all test DLLs)
# ============================================================================
# doctest_main.cpp and fl_unittest.cpp have identical compilation flags across
# all test DLLs. Compiling them once eliminates ~410 redundant compiler
# invocations. Objects are linked into each DLL via extract_all_objects()
# which preserves __declspec(dllexport) directives from doctest_main.cpp.
shared_test_cpp_args = test_abs_include_args + unit_test_compile_args + [
    '-DTEST_DLL_MODE',
    '-include-pch', meson.current_build_dir() / 'test_pch.h.pch',
    '-Werror=invalid-pch',
    '-fpch-validate-input-files-content',       # Validate PCH by content, not mtime
]

test_shared_objs_lib = static_library('test_shared_objs',
  [
    # Relative, for the same reason as test_sources below: an absolute source
    # path makes meson flatten the whole path into the object file's name
    # (FastLED#2887).
    'doctest_main.cpp',
    'shared/fl_unittest.cpp',
    'unit/misc/coroutine_impl.cpp',
    test_pch,
  ],
  cpp_args: shared_test_cpp_args,
  pic: true,
  implicit_include_directories: false,
  install: false
)
shared_test_objects = test_shared_objs_lib.extract_all_objects(recursive: false)

# P2 TINY layout probe: compile headers under an isolated tiny-memory
# configuration. It deliberately does not link fastled_lib or use test_pch,
# avoiding host-tier ODR/PCH contamination of sizeof assertions.
color_profile_tiny_layout = executable('color_profile_tiny_layout',
  'unit/fl/channels/color_profile_tiny_layout.cpp',
  cpp_args: test_abs_include_args + unit_test_compile_args + [
    '-DFL_PLATFORM_HAS_TINY_MEMORY=1',
    '-DFL_PLATFORM_HAS_LARGE_MEMORY=0',
    '-DFL_PLATFORM_HAS_HUGE_MEMORY=0',
    '-DFL_COLOR_PROFILE_RUNTIME=0',
  ],
  link_args: unit_test_link_args,
  implicit_include_directories: false,
  build_by_default: false,
  install: false
)
test('color_profile_tiny_layout', color_profile_tiny_layout)

# Consistent TINY production library plus runtime identity probe. Never link
# against host-tier fastled_lib: the ABI/layout flags must match both sides.
fastled_tiny_lib = static_library('fastled_tiny_profile',
  fastled_sources + platforms_shared_files,
  cpp_args: base_compile_args + test_abs_include_args + [
    '-DFASTLED_BUILDING_DLL',
    '-DFL_PLATFORM_HAS_TINY_MEMORY=1',
    '-DFL_PLATFORM_HAS_LARGE_MEMORY=0',
    '-DFL_PLATFORM_HAS_HUGE_MEMORY=0',
    '-DFL_COLOR_PROFILE_RUNTIME=0',
  ],
  implicit_include_directories: false,
  build_by_default: false,
  install: false
)
color_profile_tiny_runtime = executable('color_profile_tiny_runtime',
  'unit/fl/channels/color_profile_tiny_runtime.cpp',
  cpp_args: test_abs_include_args + unit_test_compile_args + [
    '-DFL_PLATFORM_HAS_TINY_MEMORY=1',
    '-DFL_PLATFORM_HAS_LARGE_MEMORY=0',
    '-DFL_PLATFORM_HAS_HUGE_MEMORY=0',
    '-DFL_COLOR_PROFILE_RUNTIME=0',
  ],
  link_args: unit_test_link_args,
  link_with: fastled_tiny_lib,
  implicit_include_directories: false,
  build_by_default: false,
  install: false
)
test('color_profile_tiny_runtime', color_profile_tiny_runtime)

# JSON integers beyond 32 bits on the low-memory tier, with the same library.
json_low_memory = executable('json_low_memory',
  'unit/fl/stl/json_low_memory.cpp',
  cpp_args: test_abs_include_args + unit_test_compile_args + [
    '-DFL_PLATFORM_HAS_TINY_MEMORY=1',
    '-DFL_PLATFORM_HAS_LARGE_MEMORY=0',
    '-DFL_PLATFORM_HAS_HUGE_MEMORY=0',
    '-DFL_COLOR_PROFILE_RUNTIME=0',
  ],
  link_args: unit_test_link_args,
  link_with: fastled_tiny_lib,
  implicit_include_directories: false,
  build_by_default: false,
  install: false
)
test('json_low_memory', json_low_memory)

# Isolated whole-library worker-default variant: every translation unit uses
# the same flags, without the ordinary library or its PCH in this process.
engine_worker_default_args = [
  '-DFL_ENGINE_WORKER_CORE=fl::Core::Core1',
  '-DFL_ENGINE_WORKER_PRIORITY=fl::Priority::Medium',
]
engine_worker_defaults_lib = static_library('fastled_engine_worker_defaults',
  fastled_sources + platforms_shared_files,
  cpp_args: base_compile_args + test_abs_include_args + engine_worker_default_args + [
    '-DFASTLED_BUILDING_DLL',
  ],
  pic: true,
  implicit_include_directories: false,
  build_by_default: false,
  install: false
)
engine_worker_defaults_runtime = shared_library('engine_worker_defaults_runtime',
  'unit/fl/channels/engine_worker_defaults.cpp',
  objects: shared_test_objects,
  cpp_args: test_abs_include_args + unit_test_compile_args + engine_worker_default_args + [
    '-DTEST_DLL_MODE',
  ],
  link_args: host_machine.system() == 'windows'
    ? unit_test_link_args + ['-ldbghelp', '-lpsapi'] : unit_test_link_args,
  link_with: [engine_worker_defaults_lib, crash_handler_lib],
  name_prefix: '',
  implicit_include_directories: false,
  build_by_default: false,
  install: false
)
test('engine_worker_defaults_runtime', runner_exe,
  args: [engine_worker_defaults_runtime.full_path()],
  workdir: meson.project_source_root(),
  depends: [engine_worker_defaults_runtime],
)

# Build each test as a DLL with shared PCH
foreach test_name : test_names
  # Get test file path from dynamic map (for subdirectories) or default to test_name.cpp
  test_file = test_file_paths.get(test_name, test_name + '.cpp')
  is_integration = test_tiers.get(test_name, 'unit') == 'integration'

  # Test sources: only the unique test file + PCH dependency
  # doctest_main.cpp and fl_unittest.cpp are pre-compiled in shared_test_objects
  # Relative, not absolute. Meson derives each object file's name from the
  # source path it is given; an absolute source gets the entire path flattened
  # into that name, e.g.
  #   C__Users_me_dev_fastled_.claude_worktrees_my-branch_tests_misc_foo.cpp.obj
  # `test_file` is already relative to this directory, so passing it directly
  # collapses the object name to unit_misc_foo.cpp.obj -- around 90 characters
  # shorter per object. That matters on Windows, where the encoded name is what
  # pushed builds under .claude/worktrees/<branch>/ past MAX_PATH (FastLED#2887).
  test_sources = [
    test_file,
    test_pch,
  ]
  test_cpp_args = shared_test_cpp_args
  if test_name == 'fl_channels_encoder_availability'
    # Caller macros deliberately differ from the library; never reuse its PCH.
    test_sources = [test_file]
    test_cpp_args = test_abs_include_args + unit_test_compile_args + [
      '-DTEST_DLL_MODE',
      '-DFASTLED_DISABLE_UCS7604=1',
      '-DFASTLED_DISABLE_SPI_CHIPSETS=1',
    ]
  endif

  # These tests select a different FastPin provider before including the header.
  # The shared PCH has already selected the host provider, so it cannot be used.
  if test_name in ['fl_system_fastpin_mapped_toggle', 'fl_system_fastpin_avr_toggle', 'fl_system_fastpin_forced_no_pinmap', 'fl_system_fastpin_nrf52_set_clr']
    test_sources = [test_file]
    test_cpp_args = test_abs_include_args + unit_test_compile_args + ['-DTEST_DLL_MODE']
  endif

  # host_sim.cpp is now compiled as part of libfastled.a when STUB_PLATFORM is defined
  # No need to add it explicitly to individual tests anymore

  # Build test as a shared library (DLL)
  # Add system libraries needed by crash handler (dbghelp, psapi on Windows)
  test_link_args = unit_test_link_args
  if test_name == 'fl_stl_function_list'
    # The allocation-failure define must never be layered onto the shared PCH.
    test_sources = [test_file]
    test_cpp_args = test_abs_include_args + unit_test_compile_args + ['-DTEST_DLL_MODE']
    if host_machine.system() == 'linux' and host_machine.cpu_family() in ['x86_64', 'aarch64']
      wrap_flag = '-Wl,--wrap=_ZN2fl9libc_impl13aligned_allocEmm'
      # Verify the compiler ABI and linker wrapping against the real declaration.
      allocator_wrap_supported = cpp_compiler.links('''
#include "fl/stl/cstdlib.h"
#include "fl/stl/type_traits.h"
using AllocFn = void* (*)(unsigned long, unsigned long);
static_assert(fl::is_same<decltype(&fl::libc_impl::aligned_alloc), AllocFn>::value, "allocator ABI");
namespace fl { namespace libc_impl {
void* aligned_alloc(fl::size_t, fl::size_t) FL_NO_EXCEPT { return nullptr; }
} }
extern "C" void* __real__ZN2fl9libc_impl13aligned_allocEmm(fl::size_t, fl::size_t) FL_NO_EXCEPT;
extern "C" void* __wrap__ZN2fl9libc_impl13aligned_allocEmm(fl::size_t a, fl::size_t n) FL_NO_EXCEPT {
    return __real__ZN2fl9libc_impl13aligned_allocEmm(a, n);
}
int main() { return __wrap__ZN2fl9libc_impl13aligned_allocEmm(8, 8) != nullptr; }
''', args: test_abs_include_args + unit_test_compile_args + unit_test_link_args + [wrap_flag],
        name: 'function_list allocator symbol and linker wrapping')
      if allocator_wrap_supported
        test_cpp_args += ['-DFL_TEST_ALLOC_FAILURE_WRAP=1']
        test_link_args += [wrap_flag]
      else
        warning('Skipping function_list allocation-failure injection: allocator symbol/linker wrapping unavailable')
      endif
    else
      warning('Skipping function_list allocation-failure injection: unsupported allocator ABI')
    endif
  endif
  test_link_with = [fastled_lib, crash_handler_lib]  # crash_handler_lib from root meson.build

  if host_machine.system() == 'windows'
    # Add Windows system libraries needed by crash handler
    test_link_args += ['-ldbghelp', '-lpsapi']
  endif

  test_dll = shared_library(test_name,
    test_sources,
    objects: shared_test_objects,
    cpp_args: test_cpp_args,
    link_args: test_link_args,
    link_with: test_link_with,
    name_prefix: '',  # Remove 'lib' prefix on Windows (produce 'test.dll' not 'libtest.dll')
    implicit_include_directories: false,
    # Integration-tier suites are heavy; only build them on request.
    build_by_default: not is_integration,
    install: false
  )

  # Track test DLL for alias
  if is_integration
    integration_test_targets += test_dll
    integration_test_names += test_name
  else
    all_test_dlls += test_dll
  endif

  # Copy runner.exe to test directory as <test_name>.exe
  # build_by_default: false - only built when running specific tests (runner.py:855)
  # Bulk test runs use runner.exe directly via test_wrapper.py or runner_exe
  test_runner = custom_target(test_name + '_runner',
    input: runner_exe,
    output: test_name + '.exe',
    command: ['cp', '@INPUT@', '@OUTPUT@'],
    depends: [test_dll],  # Ensure DLL is built first
    build_by_default: false
  )

  # Track test runner for alias
  if is_integration
    integration_test_targets += test_runner
  else
    all_test_runners += test_runner
  endif

  # Register test: runner.exe loads the DLL and executes it

  # Skipped tests: still compile but don't run in the test suite.
  # Previously fl_remote_* tests were skipped due to timeouts under parallel load.
  # All three now run in parallel with the default 20s timeout (fast enough).
  skipped_tests = []

  if test_name in skipped_tests
    continue
  endif

  # Some tests have race conditions when run in parallel (use wall-clock time via micros())
  is_serial = test_name in ['fl_file_system', 'channel_driver_uart', 'fl_remote_loopback']

  # Configure timeout with deadlock detection
  # Default timeout is 20 seconds per test (generous for most tests)
  # Hung tests will be detected, get stack dumps via lldb/gdb, then killed
  test_timeout = 20

  # Slow tests that need extended timeout (60 seconds) when running in parallel
  # These are typically integration tests, network tests, or computationally intensive tests
  slow_tests = [
    'fastled_core',                 # Main integration test
    'fl_fx_2d',                    # 2D animation effects (heavy computation)
    'fl_spi',                      # SPI communication test
    'fl_xypath',                   # XY path computation test
    'fx_wled',                     # WLED effects test
    'fl_hsv2rgb_accuracy',          # Color conversion accuracy test (many iterations)
    'rmt5_channel_engine',         # RMT5 channel engine test
    'rmt5_peripheral_mock',        # RMT5 peripheral mock test
    'fl_audio_detector_beat',       # Beat detector tests (FFT-intensive)
    'fl_audio_detector_vibe',       # Vibe detector tests (FFT-intensive)
    'fl_audio_detector_vocal',      # Vocal detector tests (real audio decoding + FFT)
    'fl_channels_adapters_spi_channel_adapter', # SPI channel adapter test
    'channel_driver_uart',          # UART channel engine test
    'uart_waveform_alignment',      # UART waveform timing test
    'fl_stl_asio_http_chunked_encoding', # HTTP chunked encoding test
    'fl_stl_asio_http_connection',       # HTTP connection test
    'fl_stl_asio_http_http_parser',      # HTTP parser test
    'fl_stl_asio_http_http_transport',   # HTTP transport test
    'fl_stl_asio_http_native_client',    # HTTP native client test (network I/O)
    'fl_stl_asio_http_native_server',    # HTTP native server test (network I/O)
    'fl_stl_asio_http_server',           # HTTP server test
    'fl_stl_asio_http_server_loopback',  # HTTP server loopback test
    'fl_stl_asio_http_stream_client',    # HTTP stream client test (network I/O)
    'fl_stl_asio_http_stream_server',    # HTTP stream server test
    'fl_stl_asio_http_stream_transport', # HTTP stream transport test
    'fl_stl_asio_http_test_utils_mock_http', # HTTP mock test utilities
    'fl_stl_json_cross_thread',   # Threaded JSON stress takes ~35s under core ASan
    'fl_codec',                   # MP3 golden corpus (SIMD-vs-scalar timing moved to integration mp3_simd_perf)
    'power_mgt',                  # Power-model sweeps; hit 20s at host load ~130
  ]

  if test_name in slow_tests
    test_timeout = 60  # Extended timeout for slow tests
  endif

  # Integration-tier suites are heavy by definition (the colorimetric strategy
  # table alone took ~96 s on a heavily loaded host). They run in their own suite so
  # the default `meson test` invocation can exclude them with
  # `--no-suite integration`.
  test_suite = []
  if is_integration
    test_timeout = 300  # INTEGRATION_TEST_TIMEOUT_SECONDS in ci/meson/test_discovery.py
    test_suite = ['integration']
  endif

  # Check if deadlock detection wrapper should be used
  # Set FASTLED_TEST_WRAPPER=1 to enable wrapper with stack dumping
  use_wrapper = get_option('test_wrapper')

  # Build per-test environment: inherit shared PATH and set runner watchdog
  # timeout to match the meson timeout (runner defaults to 20s otherwise).
  this_test_env = environment()
  this_test_env.prepend('PATH', fastled_lib_dir)
  # Runtime-DLL PATH injection removed — see test_env above and #3129 A6.
  this_test_env.set('FASTLED_TEST_TIMEOUT', test_timeout.to_string())

  if use_wrapper
    # Use Python wrapper for deadlock detection with stack traces
    test(test_name, python_exe,
      args: [
        meson.current_source_dir() / 'test_wrapper.py',
        runner_exe.full_path(),
        test_dll.full_path(),
        test_timeout.to_string(),
      ],
      workdir: meson.project_source_root(),
      depends: [test_dll],
      is_parallel: not is_serial,
      timeout: test_timeout,
      env: this_test_env,
      suite: test_suite,
    )
  else
    # Direct test execution (Meson handles timeout, but no stack dumps)
    test(test_name, runner_exe,
      args: [test_dll.full_path()],
      workdir: meson.project_source_root(),
      depends: [test_dll],
      is_parallel: not is_serial,
      timeout: test_timeout,
      env: this_test_env,
      suite: test_suite,
    )
  endif
endforeach

# Create alias target that builds all unit-tier test DLLs and runners
alias_target('all_tests', all_test_dlls + all_test_runners)

# `bash test --integration` compiles this alias, then runs the integration
# suite. runner_exe is included so a fresh build directory can run them, and
# keeps the alias valid (and the run a no-op) when the tier is empty.
alias_target('integration_tests', integration_test_targets + [runner_exe])

message('Individual test DLL build enabled: ' + test_names.length().to_string() + ' test DLLs + runners ('
  + integration_test_names.length().to_string() + ' integration tier, built on request)')

# ============================================================================
# PROFILING BINARIES (standalone, not tests)
# ============================================================================
# Standalone executables for performance benchmarking and profiling.
# NOT registered as tests - build only, run via 'bash profile <function>'.

# Profile test framework (tests/profile/)
# Profile tests are auto-generated via ci/profile/generate_profile_test.py
# and auto-discovered by tests/profile/meson.build
if fs.is_dir('profile')
  subdir('profile')
endif
