# Advanced Development with FastLED


![perpetualmaniac_neo_giving_two_pills _one_of_them_is_black_and__4b145870-9ead-4976-b031-f4df3f2bfbe1](https://github.com/user-attachments/assets/9bba6113-688f-469f-8b51-bcb4fea910e5)


## LLDB Debugging on Unit Tests

Yes, we have step through debugging with FastLED using LLDB.

**Quick Start:**
  * Run the failing test in debug mode: `bash test <TestName> --debug`
  * VSCode launch configurations and tasks are in `.vscode/`

**Command Line:**
  * Interactive: `uv run clang-tool-chain-lldb <executable>`
  * For unit tests: `uv run clang-tool-chain-lldb .build/meson-debug/tests/runner -- .build/meson-debug/tests/<test_name>.so` (`.dylib` on macOS; `runner.exe` and `.dll` on Windows). The runner needs the library's path, not just its name.

**Note:** FastLED includes built-in crash handlers that automatically provide excellent stack traces with function names, line numbers, and full call stacks. For most debugging needs, the automatic crash output is sufficient. Use LLDB when you need breakpoints, variable inspection, or step-through debugging.

See `agents/docs/lldb-debugging.md` for detailed LLDB usage guide.

![image](https://github.com/user-attachments/assets/c1246803-df4b-4583-8c11-8243c084afc5)



## Enabling 3-second compile times using our `web-compiler`

  * You must have `docker` installed for fastest compile times. It's free.
  * `cd <FASTLED FOLDER>`
  * `pip install fastled`
  * `fastled examples/Blink/Blink.ino`
    * Cpp changes to the fastled source can be compiled by the live fastled compiler.
           
## Testing your changes

Most of this is in the basic CONTRIBUTING.md guide. But as a reminder
  * Unit Testing: `./test`
  * Linting: `./lint`
  * Compiling on platforms `./compile uno,teensy41,esp32s3 --examples Blink,Apa102HD`
