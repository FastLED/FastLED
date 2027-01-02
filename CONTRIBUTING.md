## Contributing

The most important part about contributing to FastLED is knowing how to test your changes.

The FastLED library includes a powerful cli that can compile to any device. It will run if you have either [python](https://www.python.org/downloads/) or [uv](https://github.com/astral-sh/uv) installed on the system.

## FastLED compiler cli

[![clone and compile](https://github.com/FastLED/FastLED/actions/workflows/build_clone_and_compile.yml/badge.svg)](https://github.com/FastLED/FastLED/actions/workflows/build_clone_and_compile.yml)

The FastLED compiler cli can be invoked at the project root.

On macOS and Linux run these in a shell. On Windows use git-bash or `compile.bat`.

```bash
git clone https://github.com/fastled/fastled
cd fastled
./compile uno  # Compiles Blink by default (linux/macos/git-bash)
# compile.bat  # Windows.
```

## Linting and Unit Testing

```bash
./lint
./test  # runs unit tests
# Note that you do NOT need to install the C++ compiler toolchain
# for compiling + running unit tests via ./test. The compiler (soldr's
# clang on Linux, clang-tool-chain on macOS and Windows) will be
# automatically installed when you run the tests.
```


### Testing platforms and examples

By default, `./compile <board>` compiles the Blink example. You can specify different examples or use the `all` keyword to compile all examples:

```bash
# Compile Blink (default)
./compile uno

# Compile specific examples
./compile teensy41,teensy40 --examples ColorPalette
./compile esp32dev,esp32s3,esp32c3,esp32c6,esp32s2 --examples Blink,Apa102HD

# Compile ALL examples (use 'all' keyword)
./compile uno all
./compile esp32dev all
```

## Unit Tests

Shared code is unit-tested on the host machine. They can be found at `tests/` at the root of the repo. Unit testing only requires either `python` or `uv` to be installed. The C++ compiler toolchain will be installed automatically.

The easiest way to run the tests is just use `./test`

## QEMU Emulation Testing

FastLED validates ESP32 examples end-to-end with fbuild's native QEMU runner. The exact CI invocation lives in `.github/workflows/qemu_template.yml`.

### Running ESP32 Examples in QEMU locally

```bash
# 1. Stage source/config only; fbuild performs the build in the next command.
uv run ci/stage_fbuild_project.py \
    --board esp32s3 \
    --example BlinkParallel \
    --define FASTLED_ESP32_IS_QEMU \
    --build-dir .build/fbuild/esp32s3

# 2. Emulate with fbuild (auto-downloads the Espressif QEMU binary on first run).
uv run fbuild test-emu \
    --emulator qemu \
    --environment esp32s3 \
    --timeout 120 \
    --halt-on-success "Initialized 4 LED strips with 256 LEDs each" \
    --halt-on-error "Guru Meditation|abort\\(\\)|Backtrace:|TEST_SUITE_COMPLETE: FAIL|QEMU_LCD_CLOCKLESS_REGISTRATION: FAIL" \
    .build/fbuild/esp32s3
```

Swap `esp32s3` for `esp32dev`, `esp32c3`, or any other QEMU-supported target. CI runs the same two-step sequence in `qemu_template.yml`.

## VSCode

We support VSCode with powerful IntelliSense auto-completion via the [clangd](https://marketplace.visualstudio.com/items?itemName=llvm-vs-code-extensions.vscode-clangd) extension.

### Setup

Run the installation script to automatically install the clangd extension and generate IntelliSense configuration:

```bash
bash install
```

This will:
- Auto-install the clangd extension for VSCode/Cursor
- Generate `compile_commands.json` for IntelliSense
- Set up debugging capabilities

*Changes in non platform specific code can be tested quickly in our webcompiler by invoking the script `./wasm` at the project root*

## Debugging

FastLED has built-in crash handlers that print stack traces with function names and line numbers, and in many cases that output is enough. When a test fails, re-run it in debug mode, which enables the address, leak and undefined-behavior sanitizers:

```bash
bash test <TestName> --debug
```

The repo also ships VSCode launch configurations and tasks in `.vscode/`, including "🎯 Auto Debug (Smart File Detection)".

For more, see [agents/docs/debugging.md](agents/docs/debugging.md) and [agents/docs/lldb-debugging.md](agents/docs/lldb-debugging.md).


## Once you are done
  * run `./test`
  * run `./lint`
  * Then submit your code via a git pull request.

## Pull Request Guidelines

**All PRs will be squash merged.** When your pull request is merged, all commits will be squashed into a single commit on the main branch. This keeps the project history clean and linear.

What this means for you:
- Feel free to make as many commits as needed during development
- No need to manually squash or rebase your commits before submitting
- The PR title and description should clearly summarize the changes (they become the squash commit message)
- All commit history within the PR will be preserved in the PR description upon merge


## Going deeper

[ADVANCED_DEVELOPMENT.md](https://github.com/FastLED/FastLED/blob/master/ADVANCED_DEVELOPMENT.md)
