# FastLED Project Rules (formerly .cursorrules)

This is older guidance. Where it disagrees with `AGENTS.md`, `agents/docs/cpp-standards.md` or `agents/docs/python-standards.md`, those files win.

## 🚨 CRITICAL: PYTHON EXECUTION REQUIREMENTS - NO EXCEPTIONS! 🚨

### MANDATORY COMMAND EXECUTION RULES - ALL AGENTS MUST FOLLOW

**🚨 ABSOLUTELY FORBIDDEN: Direct python/python3 execution**
- ❌ **NEVER use:** `python3 <command>`
- ❌ **NEVER use:** `python <command>`  
- ❌ **NEVER use:** `./python`
- ❌ **NEVER use:** Direct Python interpreter calls

**✅ MANDATORY: Always use uv run**
- ✅ **ALWAYS use:** `uv run python <command>`
- ✅ **ALWAYS use:** `uv run python -c "..."`
- ✅ **ALWAYS use:** `uv run python script.py`

**NO EXCEPTIONS - ALL PYTHON CODE MUST RUN THROUGH UV:**

```bash
# ✅ CORRECT - Use uv run python
uv run test.py            # or: bash test
uv run python ci/ci-compile.py uno --examples Blink
uv run python ci/util/build_info_analyzer.py --board uno --show-defines

# ❌ FORBIDDEN - Direct python execution
python3 ci/wasm_compile.py         # NO!
python ci/ci-compile.py            # NO!
python3 -c "import something"      # NO!
python3 script.py                  # NO!
```

**THIS RULE APPLIES TO:**
- 🚨 **All test execution**
- 🚨 **All script execution** 
- 🚨 **All build commands**
- 🚨 **All analysis tools**
- 🚨 **All development commands**
- 🚨 **ALL Python code execution without exception**

**WHY:** The project uses UV for dependency management and execution environment. Direct python3 calls bypass the controlled environment and may use wrong Python versions or missing dependencies.

**ENFORCEMENT:** Any agent using direct python3/python commands is in violation of project requirements.

### 🚨 UV RUN MANDATE - FINAL WARNING 🚨

**IF YOU SEE ANY COMMANDS IN THIS PROJECT DOCUMENTATION THAT USE `python3` OR `python` DIRECTLY:**

1. **🚫 DO NOT COPY THEM** - They are legacy commands that must be updated
2. **✅ ALWAYS REPLACE** `python3` with `uv run python` 
3. **✅ ALWAYS REPLACE** `python` with `uv run python`
4. **📝 UPDATE DOCUMENTATION** when you find python3 commands 

**EXAMPLES OF MANDATORY REPLACEMENTS:**
```bash
# ❌ If you see this in docs (WRONG):
python3 script.py

# ✅ Always use this instead (CORRECT):
uv run python script.py

# ❌ If you see this in docs (WRONG):  
python -c "import something"

# ✅ Always use this instead (CORRECT):
uv run python -c "import something"
```

**UV RUN IS NOT OPTIONAL - IT IS MANDATORY FOR ALL PYTHON EXECUTION.**
## 🚨 CRITICAL: NO DEFAULT VALUES POLICY 🚨

### MANDATORY: Explicit Parameter Policy - NO DEFAULTS ALLOWED

**🚨 ABSOLUTELY FORBIDDEN: Default values in dataclasses and function parameters**

**❌ NEVER USE DEFAULT VALUES:**
- Function parameters with defaults
- Dataclass fields with default values
- Method parameters with defaults
- Optional parameters with fallback values

**✅ ALWAYS REQUIRE EXPLICIT VALUES:**
- All function parameters must be explicitly provided by caller
- All dataclass fields must be explicitly specified
- Use Optional types for truly optional parameters, but no defaults
- Force callers to handle every parameter consciously

**WHY NO DEFAULTS:**
- **Signature changes break compilation** - Adding/removing parameters forces all callers to update
- **Prevents silent bugs** - Missing parameter updates become compile-time errors
- **Explicit intent** - Every call site shows exactly what values are being passed
- **Refactoring safety** - Internal changes are caught immediately by type checker
- **Code clarity** - No hidden behavior from default values

**EXAMPLES:**

```python
# ❌ FORBIDDEN - Default values hide signature changes
@dataclass
class Config:
    name: str = "default"
    enabled: bool = True
    timeout: int = 30

def process_data(data: bytes, validate: bool = True, timeout: int = 30):
    pass

# ✅ CORRECT - Explicit values required
@dataclass  
class Config:
    name: str
    enabled: bool
    timeout: int

def process_data(data: bytes, validate: bool, timeout: int):
    pass

# Usage requires all parameters
config = Config(name="test", enabled=True, timeout=60)
process_data(data=my_data, validate=False, timeout=30)
```

**BENEFITS:**
- **Immediate feedback** when function signatures change
- **No silent failures** from missed parameter updates
- **Self-documenting code** - all parameters visible at call sites
- **Safer refactoring** - type checker catches all usage sites
- **Consistent behavior** - no surprising default value interactions

**EXCEPTIONS (Use Sparingly):**
- Constructor overloads where defaults truly make sense for usability
- Public API methods where backwards compatibility is critical
- BUT: Internal/private functions should NEVER have defaults

**ENFORCEMENT:**
This policy should be enforced by linters and code review. Adding defaults to existing code without explicit justification is not allowed.

## 🚨 CRITICAL: STRICT ENVIRONMENT HANDLING - NO SILENT FAILURES 🚨

### MANDATORY: Fail Fast on Missing Environment Dependencies - NO EXCEPTIONS

**🚨 ABSOLUTELY FORBIDDEN: Silent fallbacks for missing critical resources**

**❌ NEVER DO SILENT FALLBACKS:**
- Missing configuration files → throw error, don't use defaults
- Missing environment variables → throw error, don't substitute defaults  
- Missing build flags → throw error, don't continue with partial config
- Missing required paths → throw error, don't create alternatives
- Missing dependencies → throw error, don't skip functionality

**✅ ALWAYS FAIL FAST AND EXPLICIT:**
- Throw descriptive RuntimeError/ValueError for missing resources
- Include the expected path/location in error message
- Explain why the resource is required
- Provide clear instructions for fixing the issue
- Use explicit checks before proceeding with operations

**WHY NO SILENT FALLBACKS:**
- **Hidden failures** - Silent fallbacks mask configuration problems
- **Inconsistent behavior** - Code works differently in different environments  
- **Hard to debug** - Missing configs cause subtle bugs hours later
- **Security risks** - Default values may be insecure or inappropriate
- **Configuration drift** - Systems diverge silently when configs are missing

**EXAMPLES:**

```python
# ❌ FORBIDDEN - Silent fallback hides missing config
def load_config(config_path: str) -> Dict[str, Any]:
    try:
        with open(config_path) as f:
            return json.load(f)
    except FileNotFoundError:
        print(f"Warning: {config_path} not found, using defaults")
        return {"timeout": 30, "retries": 3}  # BAD: Silent defaults

# ✅ CORRECT - Fail fast with clear error
def load_config(config_path: str) -> Dict[str, Any]:
    try:
        with open(config_path) as f:
            return json.load(f)
    except FileNotFoundError:
        raise RuntimeError(
            f"CRITICAL: Configuration file not found at {config_path}. "
            f"This file is required for proper operation. "
            f"Please ensure the file exists and is readable."
        )

# ❌ FORBIDDEN - Silent environment variable fallback  
def get_build_dir() -> str:
    return os.environ.get("BUILD_DIR", "/tmp/default")  # BAD: Hidden default

# ✅ CORRECT - Explicit environment requirement
def get_build_dir() -> str:
    build_dir = os.environ.get("BUILD_DIR")
    if not build_dir:
        raise RuntimeError(
            "CRITICAL: BUILD_DIR environment variable is required but not set. "
            "Please set BUILD_DIR to the target build directory."
        )
    return build_dir
```

**STRICT ENFORCEMENT AREAS:**
- **Build configuration files** (build_flags.toml, CMakeLists.txt, etc.)
- **Environment variables** required for compilation/testing
- **Tool dependencies** (compilers, archivers, etc.)
- **Input file paths** passed as parameters
- **Required directories** for output/temporary files

**RARE EXCEPTIONS (Require Explicit Justification):**
- User-facing CLI tools where missing optional config is acceptable
- Graceful degradation for non-critical features only
- BUT: Core build/compilation functionality must NEVER have silent fallbacks

**ERROR MESSAGE REQUIREMENTS:**
- Start with "CRITICAL:" prefix for build/config errors
- Include the exact path/variable name that was expected
- Explain what the missing resource is used for
- Provide actionable steps to fix the issue

**ENFORCEMENT:**
Any function that silently handles missing critical resources without throwing an explicit error is in violation of project requirements. Code review must catch and reject such patterns.

## Cursor Configuration

### Post-Change Hooks
Run linting after every code change:
```yaml
post_change_hooks:
  - command: "bash lint"
    description: "Run code formatting and linting"
    working_directory: "."
```

## MCP Server Configuration
This project includes a custom MCP server (`mcp_server.py`), run with `uv run mcp_server.py`. It provides tools for running tests, compiling examples, code fingerprinting, linting, project information, build info analysis, symbol analysis, stack trace setup, a web compiler (`run_fastled_web_compiler`, foreground agents only) and `validate_completion`.

**BACKGROUND AGENTS:** The MCP server includes a mandatory `validate_completion` tool that MUST be used before indicating task completion. This tool runs `bash test` and ensures all tests pass.

## Project Structure
- `src/` - Main FastLED library source code
- `examples/` - Arduino examples demonstrating FastLED usage
- `tests/` - Test infrastructure plus three C++ test tiers: `tests/unit/` (default doctest suites),
  `tests/integration/` (heavy doctest suites, `bash test --integration`) and `tests/profile/` (`bash profile`)
- `ci/` - Continuous integration scripts
- `docs/` - Documentation

## Key Commands
- `bash test` - Run all tests
- `bash test --cpp` - Run C++ tests only
- `bash test --integration` - Run the C++ integration tier (tests/integration/)
- `bash test TestName` - Run a specific C++ test (for example `bash test xypath`)
- `bash lint` - Run code formatting/linting
- `bash compile <board> --examples <example>` - Compile examples for a platform (for example `bash compile uno --examples Blink`)
- `bash compile wasm --examples Blink` - Compile a sketch to WASM
- `bash bloat <board>` - Per-symbol flash/RAM report (see `agents/docs/binary-size-analysis.md`)

## Linting
Always use `bash lint`; do not run individual linting tools directly.

## Development Guidelines
- Follow existing code style and patterns
- Run tests before committing changes
- Use the MCP server tools for common tasks
- Check examples when making API changes

## .INO File Creation Rules

See `AGENTS.md` -> "Examples Policy". Do not create one-off sketches; test new functionality in `examples/AutoResearch/AutoResearch.ino`. A hook blocks new `.ino` files under `examples/`.

### Memory Management with Smart Pointers and Moveable Objects
**🚨 CRITICAL: Always use proper RAII patterns - smart pointers, moveable objects, or wrapper classes instead of raw pointers for resource management.**

**Resource Management Options:**
- ✅ **PREFERRED**: `fl::shared_ptr<T>` for shared ownership (multiple references to same object)
- ✅ **PREFERRED**: `fl::unique_ptr<T>` for exclusive ownership (single owner, automatic cleanup)
- ✅ **PREFERRED**: Moveable wrapper objects (like `fl::promise<T>`) for safe copying and transferring of unique resources
- ✅ **ACCEPTABLE**: `fl::vector<T>` storing objects by value when objects support move/copy semantics
- ❌ **AVOID**: `fl::vector<T*>` storing raw pointers - use `fl::vector<fl::shared_ptr<T>>` or `fl::vector<fl::unique_ptr<T>>`
- ❌ **AVOID**: Manual `new`/`delete` - use `fl::make_shared<T>()` or `fl::make_unique<T>()`

**Moveable Wrapper Pattern:**
When you have a unique resource (like a future, file handle, or network connection) that needs to be passed around easily, create a moveable wrapper class that:
- Internally manages the unique resource (often with `fl::unique_ptr<T>` or similar)
- Provides copy semantics through shared implementation details
- Maintains clear ownership semantics
- Allows safe transfer between contexts

**Examples:**
```cpp
// GOOD - Using smart pointers
fl::vector<fl::shared_ptr<Connection>> mActiveConnections;
auto conn = fl::make_shared<Connection>();
mActiveConnections.push_back(conn);

// GOOD - Using unique_ptr for exclusive ownership
fl::unique_ptr<Connection> owned = fl::make_unique<Connection>();

// BAD - Raw pointers require manual memory management
fl::vector<Connection*> mRawConnections;  // Who calls delete?
```

For pointer lifetime rules see `agents/docs/cpp-standards.md` -> "Long-Lived Pointers Are `fl::shared_ptr`".

## Command Execution
See `AGENTS.md` -> "Command Execution" and `agents/docs/build-system.md`: use the bash wrappers (`bash test`, `bash compile`, `bash lint`, `bash autoresearch`), run Python with `uv run python`, and stay in the project root.

### DELETE Operations - DANGER ZONE (ALL AGENTS):
- 🚨 **STOP and ask for permission** before ANY delete operations
- ✅ **EXCEPTION:** Single files that you just created are OK to delete
- ❌ **NEVER delete multiple files** without explicit permission
- ❌ **NEVER delete directories** without explicit permission
- ❌ **NEVER delete system files or project files** without permission

### Git-Bash Terminal Truncation Issue
**🚨 IMPORTANT: Git-Bash terminal may truncate the first character of commands**

**Problem:** The git-bash terminal on Windows sometimes truncates the first character of commands, causing them to fail or execute incorrectly.

**Solution:** Pre-pend commands with an additional space when using git-bash:
- ✅ **CORRECT**: ` bash test` (note the leading space)
- ❌ **INCORRECT**: `bash test` (may get truncated to `ash test`)

**Examples:**
```bash
# Good - with leading space for git-bash compatibility
 bash test
 uv run python test.py
 bash lint

# Bad - may get truncated in git-bash
bash test
uv run python test.py
bash lint
```

**Why:** This ensures commands work reliably across all terminal environments, especially git-bash on Windows systems.

### MANDATORY MEMORY REFRESH BEFORE COMPLETION
**🚨 ALL AGENTS MUST REFRESH THEIR MEMORY BEFORE CONCLUDING WORK:**

- **The AI shall read the cursor rules again to find out what to do before task is considered complete**
  - This is MANDATORY for both foreground and background agents
  - Reading the cursor rules refreshes your memory about the latest project rules, coding standards, and requirements
  - This ensures you have current information about testing procedures, validation tools, and completion requirements
  - Do NOT indicate your work is "done" until you have refreshed your memory by reading the cursor rules

## 🚨 CRITICAL REQUIREMENTS FOR BACKGROUND AGENTS 🚨

### MANDATORY PRE-COMPLETION VALIDATION
**ALL BACKGROUND AGENTS MUST FOLLOW THESE REQUIREMENTS BEFORE INDICATING COMPLETION:**

1. **🚨 ALWAYS RUN `bash test` BEFORE INDICATING COMPLETION**
   - This is MANDATORY and NON-NEGOTIABLE for all background agents
   - The command `bash test` runs the full test suite including unit tests and compilation checks
   - Background agents MUST NOT indicate they are "done" until ALL tests pass

2. **🚨 USE MCP SERVER VALIDATION TOOL**
   - Use the `validate_completion` tool from the MCP server: `uv run mcp_server.py`
   - This tool runs `bash test` and validates that all tests pass
   - Only indicate completion if this validation tool returns success

3. **🚨 ZERO TOLERANCE FOR TEST FAILURES**
   - If ANY test fails, the background agent MUST fix the issues before completion
   - Do NOT indicate completion with failing tests
   - Do NOT ignore test errors or warnings

Orchestrated sub-agents have a carve-out: see `agents/tests.md` -> "Orchestrated Sub-Agent Carve-Out".

### Background Agent Completion Checklist:
- [ ] All code changes have been made
- [ ] `bash test` has been run and ALL tests pass
- [ ] No compilation errors or warnings
- [ ] MCP server `validate_completion` tool shows success
- [ ] Only then indicate task completion

**FAILURE TO FOLLOW THESE REQUIREMENTS WILL RESULT IN BROKEN CODE SUBMISSIONS.**

### C++ Design Patterns
**Shared Implementation Pattern:** When writing a lot of code that applies the same operation on a bunch of C++ objects, try and determine if those objects share a common base class or internal object. If so consider whether it's appropriate to move the implementation into a shared space.

## Code Standards

Python sections below are superseded where they differ from `agents/docs/python-standards.md` (no `Any`, no stdlib `subprocess`, `X | None` unions).

### Python List Comprehensions

**🚨 AVOID: List comprehensions in favor of explicit loops**

**❌ WRONG - Using list comprehensions:**
```python
# Hard to read and debug
files = [f for f in os.listdir() if f.endswith('.py')]
results = [process(x) for x in data if is_valid(x)]
nested = [(x, y) for x in range(5) for y in range(3)]
```

**✅ CORRECT - Using explicit loops:**
```python
# Clear and debuggable
files = []
for f in os.listdir():
    if f.endswith('.py'):
        files.append(f)

results = []
for x in data:
    if is_valid(x):
        results.append(process(x))

nested = []
for x in range(5):
    for y in range(3):
        nested.append((x, y))
```

**Why avoid list comprehensions:**
- ✅ **Readability** - Explicit loops are easier to read and understand
- ✅ **Debuggability** - Can set breakpoints and inspect variables in loops
- ✅ **Maintainability** - Easier to modify and extend loop logic
- ✅ **Error handling** - Can add try/except blocks in loops
- ✅ **Step-by-step clarity** - Operations are clearly separated and ordered

**When list comprehensions ARE acceptable:**
- ✅ **Simple transformations**: `squares = [x * x for x in numbers]`
- ✅ **Basic filtering**: `evens = [x for x in numbers if x % 2 == 0]`
- ✅ **Single-purpose operations**: `names = [user.name for user in users]`

**Key principle:** If the operation involves multiple conditions, transformations, or would benefit from step-by-step debugging, use an explicit loop instead.

### Python Function Parameter and Return Types

**🚨 MANDATORY: ALL function parameters MUST have explicit type annotations - NO EXCEPTIONS!**
**🚨 MANDATORY: ALL function return types MUST have explicit type annotations - NO EXCEPTIONS!**
**🚨 MANDATORY: NO DEFAULT VALUES in function parameters - NO EXCEPTIONS!**

This rule applies to:
- ✅ Regular function parameters (no defaults) AND return types
- ✅ Method parameters (including self/cls, no defaults) AND return types
- ✅ Lambda parameters (no defaults) AND return types
- ✅ Callback function parameters (no defaults) AND return types
- ✅ Generator function parameters (no defaults) AND return types
- ✅ Async function parameters (no defaults) AND return types
- ✅ Protocol method parameters (no defaults) AND return types

**Examples:**

```python
# ❌ WRONG - Missing parameter types
def process_data(data):
    return data

# ❌ WRONG - Missing return type annotation
def run_tests():
    pass

# ❌ WRONG - Partial typing and defaults
def validate_user(name: str, age, enabled: bool = True):
    return True

# ❌ WRONG - Has default values (even with types)
def process_data(data: bytes, validate: bool = True) -> bytes:
    return data

# ✅ CORRECT - All parameters typed, no defaults, explicit return type
def process_data(data: bytes, validate: bool) -> bytes:
    return data

# ✅ CORRECT - Explicit return type for functions returning None
def run_tests() -> None:
    pass

# ✅ CORRECT - Method parameters typed including self
class DataProcessor:
    def process(self, data: bytes) -> bytes:
        return data

# ✅ CORRECT - Lambda parameters typed
callback: Callable[[int], None] = lambda x: None

# ✅ CORRECT - Async function parameters typed
async def fetch_data(url: str) -> bytes:
    return await download(url)
```

**Return Type Requirements:**
- ✅ Functions that return nothing: `-> None`
- ✅ Functions that return a value: `-> ReturnType`
- ✅ Functions that return optional values: `-> Optional[ReturnType]` or `-> ReturnType | None`
- ✅ Functions that return multiple types: `-> Union[Type1, Type2]` or `-> Type1 | Type2`
- ✅ Generator functions: `-> Generator[YieldType, SendType, ReturnType]`
- ✅ Async functions: `-> Awaitable[ReturnType]` or `async def func() -> ReturnType`

**ABSOLUTELY FORBIDDEN:**
- ❌ Functions without return type annotations: `def function():`
- ❌ Methods without return type annotations: `def method(self):`

**Protocol Method Parameters:**
```python
# ❌ WRONG - Protocol methods missing parameter types
class DataHandler(Protocol):
    def handle(self, data): ...
    def process(self, input, count): ...

# ✅ CORRECT - All Protocol method parameters typed
class DataHandler(Protocol):
    def handle(self, data: bytes) -> None: ...
    def process(self, input: str, count: int) -> bool: ...
```

**Why This Rule Exists:**
- Enables complete static type checking
- Prevents type-related bugs
- Improves code clarity and maintainability
- Makes refactoring safer
- Provides better IDE support
- Ensures Protocol interfaces are fully typed

### Python Variable Types and Type Safety

**🚨 FORBIDDEN: Partially unknown types - All variables must have explicit type annotations**

**❌ WRONG - Implicit typing creates partially unknown types:**
```python
all_files = []                    # Type: list[Unknown]
config = {}                       # Type: dict[Unknown, Unknown]  
result = None                     # Type: None (loses type info)
data = get_some_data()            # Type: Unknown
```

**✅ CORRECT - Explicit type annotations prevent unknown types:**
```python
all_files: list[str] = []         # Type: list[str]
config: dict[str, str] = {}       # Type: dict[str, str]
result: str | None = None         # Type: str | None
data: ResponseData = get_some_data()  # Type: ResponseData
```

**🚨 CRITICAL: Lists MUST be properly and fully typed**

**❌ WRONG - Implicit list typing:**
```python
mylist = []                       # Type: list[Unknown] - BAD!
items = []                        # Type: list[Unknown] - BAD!
results = []                      # Type: list[Unknown] - BAD!
```

**✅ CORRECT - Explicit list typing:**
```python
mylist: list[str] = []            # Type: list[str] - GOOD!
items: list[int] = []             # Type: list[int] - GOOD!
results: list[dict[str, str]] = [] # Type: list[dict[str, str]] - GOOD!
```

**Why explicit types are mandatory:**
- ✅ **IDE support** - Better autocomplete and error detection
- ✅ **Type safety** - Catches type errors at development time
- ✅ **Documentation** - Code is self-documenting with clear types
- ✅ **Refactoring safety** - Type changes are caught throughout codebase
- ✅ **Runtime validation** - Works with `@typechecked` decorator

**Function signatures must also have explicit types:**
```python
# ❌ WRONG - Missing type annotations
def process_files(files, config):
    return []

# ✅ CORRECT - Complete type annotations
def process_files(files: list[str], config: Config) -> list[str]:
    return []

# ✅ CORRECT - With Optional and complex types
def parse_data(data: str, timeout: int | None) -> ParsedData | None:
    return None
```

**🚨 CRITICAL: TUPLES FOR MULTIPLE RETURN VALUES ARE FORBIDDEN**

**NEVER use tuples for multiple return values - use dataclass structs instead:**

**❌ WRONG - Tuples have no named fields:**
```python
def compile_examples() -> tuple[int, int, float]:
    return successful_count, failed_count, compile_time

def link_programs() -> tuple[int, int]:
    return linked_count, failed_count

# Usage becomes unclear and error-prone
success, failed, time = compile_examples()  # Which is which?
a, b = link_programs()  # What do a and b represent?
```

**✅ CORRECT - Dataclass structs with named fields:**
```python
@dataclass
class CompilationResult:
    successful_count: int
    failed_count: int
    compile_time: float

@dataclass  
class LinkingResult:
    linked_count: int
    failed_count: int

def compile_examples() -> CompilationResult:
    return CompilationResult(
        successful_count=success,
        failed_count=failed,
        compile_time=time
    )

def link_programs() -> LinkingResult:
    return LinkingResult(linked_count=linked, failed_count=failed)

# Usage is clear and self-documenting
result = compile_examples()
print(f"Success: {result.successful_count}, Failed: {result.failed_count}")
```

**When tuples ARE acceptable:**
- ✅ **Coordinates/positions**: `point: tuple[float, float]` (x, y coordinates)
- ✅ **Immutable pairs**: `key_value: tuple[str, Any]` (dict items)
- ✅ **Type annotations**: `Union[tuple[str, int], tuple[str, str]]` (variant types)
- ✅ **Single conceptual unit**: `rgb: tuple[int, int, int]` (color components)

**Key principle:** If the tuple elements have different semantic meanings, use a dataclass instead.

**🚨 CRITICAL: Python functions SHOULD NOT return dict UNLESS ABSOLUTELY NECESSARY.**

**Use dataclass structs for type-checked arguments and return values instead of raw dictionaries:**

**❌ WRONG - Returning raw dict:**
```python
def parse_args(...) -> argparse.Namespace:
    # Returns argparse namespace
    
def get_config(...) -> dict:
    return {"name": "test", "enabled": True}
```

**✅ CORRECT - Using @typechecked dataclass structs:**
```python
from dataclasses import dataclass
from typeguard import typechecked

@typechecked
@dataclass
class Args:
    val: int
    name: str
    enabled: bool
    
    def __post_init__(self):
        # Only business logic validation - types are auto-validated by @typechecked!
        if self.val < 0:
            raise ValueError("val must be non-negative")

def parse_args(...) -> Args:
    # Use argparse here, then convert to Args dataclass
    parsed = parser.parse_args()
    return Args(
        val=parsed.val,
        name=parsed.name,
        enabled=parsed.enabled
    )

@typechecked
@dataclass 
class Config:
    name: str
    enabled: bool
    timeout: int = 30  # Default value
    
    def __post_init__(self):
        # Only business logic validation - types are auto-validated by @typechecked!
        if not self.name:
            raise ValueError("name cannot be empty")
        if self.timeout <= 0:
            raise ValueError("timeout must be positive")

def get_config(...) -> Config:
    return Config(name="test", enabled=True)
```

**Benefits of @typechecked dataclass approach:**
- ✅ **Automatic type safety** - `@typechecked` validates all types at runtime automatically
- ✅ **Minimal boilerplate** - No manual `isinstance()` checks needed
- ✅ **Clear separation** - `__post_init__` only for business logic, not type validation
- ✅ **IDE support** - Better autocomplete and type hints
- ✅ **Documentation** - Self-documenting parameter structure
- ✅ **Refactoring safety** - Changes to structure are caught at compile time
- ✅ **Testing** - Easier to create test data with known structure

**When dict IS acceptable:**
- ✅ **Temporary internal data** that won't cross function boundaries
- ✅ **JSON parsing results** that are immediately converted to dataclasses
- ✅ **Configuration dictionaries** from external sources (but convert to dataclass ASAP)
- ✅ **Dynamic data** where the keys are not known at design time

### @typechecked Decorator Usage

**🚨 MANDATORY: Use @typechecked decorator for all dataclasses with type annotations**

```python
from dataclasses import dataclass
from typeguard import typechecked

@typechecked
@dataclass
class CompilerSettings:
    compiler_path: str
    optimization_level: int
    debug_symbols: bool
    include_paths: list[str]
    
    def __post_init__(self):
        # Only business logic validation - NO manual type checking needed!
        if not self.compiler_path:
            raise ValueError("compiler_path cannot be empty")
        if self.optimization_level not in [0, 1, 2, 3]:
            raise ValueError(f"optimization_level must be 0-3, got {self.optimization_level}")
        if not all(isinstance(path, str) for path in self.include_paths):
            raise TypeError("include_paths must contain only strings")
```

**Key Benefits:**
- ✅ **Zero boilerplate** - No manual `isinstance()` checks
- ✅ **Automatic validation** - All type annotations enforced at runtime
- ✅ **Better error messages** - Clear type mismatch errors from typeguard
- ✅ **Focus on business logic** - `__post_init__` only for domain validation

**Example Type Validation:**
```python
# ✅ This works
settings = CompilerSettings(
    compiler_path="/usr/bin/gcc",
    optimization_level=2,
    debug_symbols=True,
    include_paths=["/usr/include", "/opt/local/include"]
)

# ❌ This raises TypeError automatically
settings = CompilerSettings(
    compiler_path="/usr/bin/gcc",
    optimization_level="O2",  # TypeError: should be int
    debug_symbols=True,
    include_paths=["/usr/include"]
)
```

**Migration strategy for existing code:**
1. **Identify functions returning dict** - prioritize public APIs first
2. **Create equivalent @typechecked dataclass** with same fields
3. **Add @typechecked decorator** and remove manual type validation
4. **Update function signature** to return dataclass
5. **Add conversion logic** from internal dict to dataclass
6. **Update callers** to use dataclass fields instead of dict keys
7. **Simplify __post_init__** to only business logic validation

### parse_args Function Signature Requirements
**🚨 CRITICAL: All `parse_args` functions MUST accept an optional `list[str]` parameter for custom argument parsing.**

**Function signature pattern:**
```python
def parse_args(args: list[str] | None = None) -> YourDataClass:
    """Parse command line arguments
    
    Args:
        args: Optional list of arguments to parse. If None, uses sys.argv
        
    Returns:
        Parsed arguments as a dataclass
    """
    parser = argparse.ArgumentParser(description="Your description")
    # ... configure parser ...
    
    # Parse from custom args or sys.argv
    parsed = parser.parse_args(args)
    
    # Convert to dataclass
    return YourDataClass(
        field1=parsed.field1,
        field2=parsed.field2,
        # ... other fields
    )
```

**Benefits of optional args parameter:**
- ✅ **Testing flexibility** - Easy to test with custom argument lists
- ✅ **Library usage** - Functions can be called programmatically with specific args
- ✅ **Scripting integration** - Can be used in automation without modifying sys.argv
- ✅ **Backward compatibility** - Default behavior (None) maintains existing functionality

**Examples:**
```python
# Normal usage (uses sys.argv)
args = parse_args()

# Testing usage with custom arguments
args = parse_args(["--verbose", "--output", "test.txt"])

# Programmatic usage
args = parse_args(["--config", config_file, "--debug"])
```

**Why:** This pattern enables flexible argument parsing for testing, scripting, and programmatic usage while maintaining backward compatibility with existing code that relies on sys.argv parsing.

### Python Command Construction

**Never use `" ".join()` to build a command string.** Use `list2cmdline` from `running_process`, which escapes spaces and special characters. The stdlib `subprocess` module is banned (see `agents/docs/python-standards.md`).

```python
from running_process.command_render import list2cmdline

cmd_str = list2cmdline(["python", "-m", "ziglang", "ar", "--option", "value with spaces"])
```

### Python Import Organization

**🚨 MANDATORY: All system imports must be at the top of the file - NO EXCEPTIONS!**

**❌ WRONG - Imports inside functions:**
```python
def test_archive(self):
    import sys  # BAD - Import inside function
    import os   # BAD - Import inside function
    sys.argv.append("--test")
    os.path.exists("/tmp")
```

**✅ CORRECT - Imports at module level:**
```python
import sys
import os

def test_archive(self) -> None:
    sys.argv.append("--test")
    os.path.exists("/tmp")
```

**Import organization rules:**
- ✅ **Standard library imports** - Always at the top (sys, os, pathlib, etc.)
- ✅ **Third-party imports** - After standard library imports
- ✅ **Local imports** - After third-party imports  
- ✅ **Alphabetical ordering** - Within each group, sort alphabetically
- ✅ **Blank lines** - Separate each group with a blank line

**Correct import structure:**
```python
# Standard library imports
import os
import sys
from pathlib import Path

# Third-party imports
import pytest
from typeguard import typechecked

# Local imports
from ci.util.paths import PROJECT_ROOT
```

**Rare exceptions (use sparingly):**
- ✅ **Conditional imports** - When import depends on runtime conditions
- ✅ **Circular import avoidance** - When needed to break circular dependencies
- ✅ **Optional dependencies** - When gracefully handling missing packages

**Key principle:** Module-level imports improve readability, enable static analysis, and make dependencies explicit. Function-level imports should be avoided except in exceptional circumstances.

### Python Exception and KeyboardInterrupt Handling

See `agents/docs/python-standards.md` -> "Exception Handling - KeyboardInterrupt". No bare `except:`, never swallow `KeyboardInterrupt`, and in worker threads propagate it with `notify_main_thread()` from `ci.util.global_interrupt_handler`.

### Avoid std:: Prefixed Functions
**DO NOT use `std::` prefixed functions or headers in the codebase.** This project provides its own STL-equivalent implementations under the `fl::` namespace.

**Examples of what to avoid and use instead:**

**Headers:**

**Core Language Support:**
- ❌ `#include <type_traits>` → ✅ `#include "fl/stl/type_traits.h"`
- ❌ `#include <algorithm>` → ✅ `#include "fl/stl/algorithm.h"`
- ❌ `#include <functional>` → ✅ `#include "fl/stl/functional.h"`
- ❌ `#include <initializer_list>` → ✅ `#include "fl/stl/initializer_list.h"`

**Containers:**
- ❌ `#include <vector>` → ✅ `#include "fl/stl/vector.h"`
- ❌ `#include <map>` → ✅ `#include "fl/stl/map.h"`
- ❌ `#include <unordered_map>` → ✅ `#include "fl/stl/unordered_map.h"`
- ❌ `#include <unordered_set>` → ✅ `#include "fl/stl/unordered_set.h"`
- ❌ `#include <set>` → ✅ `#include "fl/stl/set.h"`
- ❌ `#include <span>` → ✅ `#include "fl/stl/span.h"`

**Utilities & Smart Types:**
- ❌ `#include <optional>` → ✅ `#include "fl/stl/optional.h"`
- ❌ `#include <variant>` → ✅ `#include "fl/stl/variant.h"`
- ❌ `#include <utility>` → ✅ `#include "fl/stl/pair.h"` (for std::pair)
- ❌ `#include <string>` → ✅ `#include "fl/stl/string.h"`
- ❌ `#include <memory>` → ✅ `#include "fl/stl/unique_ptr.h"` or `#include "fl/stl/shared_ptr.h"`

**Stream/IO:**
- ❌ `#include <sstream>` → ✅ `#include "fl/stl/sstream.h"`

**Threading:**
- ❌ `#include <thread>` → ✅ `#include "fl/stl/thread.h"`

**Math & System:**
- ❌ `#include <cmath>` → ✅ `#include "fl/math/math.h"`
- ❌ `#include <cstdint>` → ✅ `#include "fl/stl/stdint.h"`

**Functions and classes:**
- ❌ `std::move()` → ✅ `fl::move()`
- ❌ `std::forward()` → ✅ `fl::forward()`
- ❌ `std::vector` → ✅ `fl::vector`
- ❌ `std::enable_if` → ✅ `fl::enable_if`

**Why:** The project maintains its own implementations to ensure compatibility across all supported platforms and to avoid bloating the library with unnecessary STL dependencies.

**Before using any standard library functionality, check if there's a `fl::` equivalent in the `src/fl/` directory first.**

### Compiler Warning Suppression
**ALWAYS use the FastLED compiler control macros from `fl/stl/compiler_control.h` for warning suppression.** This ensures consistent cross-compiler support and proper handling of platform differences.

**Correct Warning Suppression Pattern:**
```cpp
#include "fl/stl/compiler_control.h"

// Suppress specific warning around problematic code
FL_DISABLE_WARNING_PUSH
FL_DISABLE_FORMAT_TRUNCATION  // Use specific warning macros
// ... code that triggers warnings ...
FL_DISABLE_WARNING_POP
```

**Available Warning Suppression Macros:**
- ✅ `FL_DISABLE_WARNING_PUSH` / `FL_DISABLE_WARNING_POP` - Standard push/pop pattern
- ✅ `FL_DISABLE_WARNING(warning_name)` - Generic warning suppression (use sparingly)
- ✅ `FL_DISABLE_WARNING_GLOBAL_CONSTRUCTORS` - Clang global constructor warnings
- ✅ `FL_DISABLE_WARNING_SELF_ASSIGN_OVERLOADED` - Clang self-assignment warnings  
- ✅ `FL_DISABLE_FORMAT_TRUNCATION` - GCC format truncation warnings

**What NOT to do:**
- ❌ **NEVER use raw `#pragma` directives** - they don't handle compiler differences
- ❌ **NEVER write manual `#ifdef __clang__` / `#ifdef __GNUC__` blocks** - use the macros
- ❌ **NEVER ignore warnings without suppression** - fix the issue or suppress appropriately

**Examples:**
```cpp
// ✅ CORRECT - Using FastLED macros
#include "fl/stl/compiler_control.h"

FL_DISABLE_WARNING_PUSH
FL_DISABLE_FORMAT_TRUNCATION
// Code that triggers format truncation warnings
sprintf(small_buffer, "Very long format string %d", value);
FL_DISABLE_WARNING_POP

// ❌ INCORRECT - Raw pragma directives
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-truncation"
sprintf(small_buffer, "Very long format string %d", value);
#pragma GCC diagnostic pop
```

**Why:** The FastLED compiler control system automatically handles:
- **Compiler detection** (GCC vs Clang vs MSVC)  
- **Version compatibility** (warnings that don't exist on older compilers)
- **Platform specifics** (AVR, ESP32, ARM, etc.)
- **Consistent naming** across different compiler warning systems

### Debug Printing
**Use `FL_WARN` for debug printing throughout the codebase.** This ensures consistent debug output that works in both unit tests and live application testing.

**Usage:**
- ✅ `FL_WARN("Debug message: " << message);`
- ❌ `FL_WARN("Value: %d", value);`

**Why:** `FL_WARN` provides a unified logging interface that works across all platforms and testing environments, including unit tests and Arduino sketches.

### Emoticon and Emoji Usage Policy
**NO emoticons or emoji characters are allowed in C++ source files.** This ensures professional, maintainable code that works correctly across all platforms and development environments.

**Prohibited in C++ Files:**
- ❌ **C++ source files** (*.cpp, *.c)
- ❌ **C++ header files** (*.h, *.hpp)
- ❌ **Comments in C++ files** - use clear text instead
- ❌ **String literals in C++ code** - use descriptive text
- ❌ **Log messages in C++ code** - use text prefixes like "SUCCESS:", "ERROR:", "WARNING:"

**Examples of what NOT to do in C++ files:**
```cpp
// ❌ BAD - Emoticons in comments
// 🎯 This function handles user input

// ❌ BAD - Emoticons in log messages  
FL_WARN("✅ Operation successful!");
FL_WARN("❌ Error occurred: " << error_msg);

// ❌ BAD - Emoticons in string literals
const char* status = "🔄 Processing...";
```

**Examples of correct alternatives in C++ files:**
```cpp
// ✅ GOOD - Clear text in comments
// TUTORIAL: This function handles user input

// ✅ GOOD - Text prefixes in log messages
FL_WARN("SUCCESS: Operation completed successfully!");
FL_WARN("ERROR: Failed to process request: " << error_msg);

// ✅ GOOD - Descriptive text in string literals  
const char* status = "PROCESSING: Request in progress...";
```

**Python files:** source files are ASCII-only too. See `agents/docs/cpp-standards.md` -> "ASCII-Only in Source Files".

**Before adding any visual indicators to C++ code, use text-based alternatives like "TODO:", "NOTE:", "WARNING:", "SUCCESS:", "ERROR:" prefixes.**

### Naming Conventions
**Follow these naming conventions for consistency across the codebase:**

**Simple Objects:**
- ✅ Use lowercase class names for simple objects (e.g., `fl::vec2f`, `fl::point`, `fl::rect`)
- ❌ Avoid: `fl::Vec2f`, `fl::Point`, `fl::Rect`

**Complex Objects:**
- ✅ Use CamelCase with uppercase first character for complex objects (e.g., `Raster`, `Controller`, `Canvas`)
- ❌ Avoid: `raster`, `controller`, `canvas`

**Pixel Types:**
- ✅ Use ALL CAPS for pixel types (e.g., `CRGB`, `CHSV`, `HSV16`)
- ❌ Avoid: `crgb`, `Crgb`, `chsv`, `Chsv`

**Member Variables and Functions:**
- Member variables in all classes and structs use `mCamelCase` (see `agents/docs/cpp-standards.md` -> "Naming Conventions"). Plain math aggregates such as `vec2` keep short field names (`x`, `y`).
- Member functions use camelCase (`getValue()`, `setPosition()`).

### Container Parameter Types
**Prefer `fl::span<T>` over `fl::vector<T>` or arrays for function parameters.** `fl::span<T>` provides a non-owning view that automatically converts from various container types, making APIs more flexible and efficient.

**Examples:**
- ✅ `void processData(fl::span<const uint8_t> data)` - accepts arrays, vectors, and other containers
- ❌ `void processData(fl::vector<uint8_t>& data)` - only accepts fl::Vector
- ❌ `void processData(uint8_t* data, size_t length)` - requires manual length tracking

**Benefits:**
- **Automatic conversion:** `fl::span<T>` can automatically convert from `fl::vector<T>`, C-style arrays, and other container types
- **Type safety:** Maintains compile-time type checking while being more flexible than raw pointers
- **Performance:** Zero-cost abstraction that avoids unnecessary copying or allocation
- **Consistency:** Provides a uniform interface for working with contiguous data

**When to use `fl::vector<T>` instead:**
- When you need ownership and dynamic resizing capabilities
- When storing data as a class member that needs to persist

**Why:** Using `fl::span<T>` for parameters makes functions more reusable and avoids forcing callers to convert their data to specific container types.

### Exception Handling
**DO NOT use try-catch blocks or C++ exception handling in the codebase.** FastLED is designed to work on embedded systems like Arduino where exception handling may not be available or desired due to memory and performance constraints.

**Examples of what to avoid and use instead:**

**Avoid Exception Handling:**
- ❌ `try { ... } catch (const std::exception& e) { ... }` - Exception handling not available on many embedded platforms
- ❌ `throw std::runtime_error("error message")` - Throwing exceptions not supported
- ❌ `#include <exception>` or `#include <stdexcept>` - Exception headers not needed

**Use Error Handling Alternatives:**
- ✅ **Return error codes:** `bool function() { return false; }` or custom error enums
- ✅ **Optional types:** `fl::optional<T>` for functions that may not return a value
- ✅ **Assertions:** `FL_ASSERT(condition, "message")` for debug-time validation
- ✅ **Early returns:** `if (!valid) return false;` for error conditions
- ✅ **Status objects:** Custom result types that combine success/failure with data

**Examples of proper error handling:**
```cpp
// Good: Using return codes
bool initializeHardware() {
    if (!setupPins()) {
        FL_WARN("Failed to setup pins");
        return false;
    }
    return true;
}

// Good: Using fl::optional
fl::optional<float> calculateValue(int input) {
    if (input < 0) {
        return fl::nullopt;  // No value, indicates error
    }
    return fl::make_optional(sqrt(input));
}

// Good: Using early returns
void processData(const uint8_t* data, size_t len) {
    if (!data || len == 0) {
        FL_WARN("Invalid input data");
        return;  // Early return on error
    }
    // Process data...
}
```

**Why:** Many embedded platforms (especially Arduino-compatible boards) don't support C++ exceptions or have them disabled to save memory and improve performance. FastLED must work reliably across all supported platforms.

### JSON Usage - Ideal API Patterns
**PREFERRED: Use the `fl::json` class for all JSON operations** (`fl/stl/json.h`).

```cpp
fl::json json = fl::json::parse(jsonStr);
int brightness = json["config"]["brightness"] | 128;  // Gets value or 128 default
fl::string name = json["device"]["name"] | fl::string("default");
bool enabled = json["features"]["networking"] | false;  // Never crashes
```

See `examples/Json/Json.ino` for comprehensive usage.

## ⚠️ CRITICAL WARNING: C++ ↔ JavaScript Bindings

**🚨 EXTREMELY IMPORTANT: DO NOT MODIFY FUNCTION SIGNATURES IN WEBASSEMBLY BINDINGS WITHOUT EXTREME CAUTION! 🚨**

The FastLED project includes WebAssembly (WASM) bindings that bridge C++ and JavaScript code. **Changing function signatures in these bindings is a major source of runtime errors and build failures.**

### Key Binding Files (⚠️ HIGH RISK ZONE ⚠️):
- `src/platforms/wasm/js_bindings.cpp.hpp` - Main JavaScript interface via EM_ASM
- `src/platforms/wasm/ui.cpp.hpp` - UI update bindings with extern "C" wrappers  
- `src/platforms/wasm/active_strip_data.cpp.hpp` - Strip data bindings via EMSCRIPTEN_BINDINGS
- `src/platforms/wasm/fs_wasm.cpp.hpp` - File system bindings via EMSCRIPTEN_BINDINGS

### Before Making ANY Changes to These Files:

1. **🛑 STOP and consider if the change is absolutely necessary**
2. **📖 Read the warning comments at the top of each binding file**  
3. **🧪 Test extensively on WASM target after any changes**
4. **🔗 Verify both C++ and JavaScript sides remain synchronized**
5. **📝 Update corresponding JavaScript code if function signatures change**

### Common Binding Errors:
- **Parameter type mismatches** (e.g., `const char*` vs `std::string`)
- **Return type changes** that break JavaScript expectations
- **Function name changes** without updating JavaScript calls
- **Missing `extern "C"` wrappers** for EMSCRIPTEN_KEEPALIVE functions
- **EMSCRIPTEN_BINDINGS macro changes** without updating JS Module calls

### If You Must Modify Bindings:
1. **Update BOTH sides simultaneously** (C++ and JavaScript)
2. **Maintain backward compatibility** when possible
3. **Add detailed comments** explaining the interface contract
4. **Test thoroughly** with real WASM builds, not just compilation
5. **Update documentation** and interface specs

**Remember: The bindings are a CONTRACT between C++ and JavaScript. Breaking this contract causes silent failures and mysterious bugs that are extremely difficult to debug.**

## 🚨 WASM PLATFORM SPECIFIC RULES 🚨

### WASM Build Awareness

**Root Cause**: Multiple .cpp files are compiled together, causing:
- Duplicate function definitions
- Type signature conflicts
- Symbol redefinition errors

**MANDATORY RULES:**
- **NEVER create duplicate function definitions** across WASM .cpp files
- **USE `EMSCRIPTEN_KEEPALIVE` functions as canonical implementations**
- **MATCH Emscripten header signatures exactly** for external C functions
- **REMOVE conflicting implementations** and add explanatory comments

**Fix Pattern Example:**
```cpp
// In timer.cpp.hpp (CANONICAL)
extern "C" {
EMSCRIPTEN_KEEPALIVE uint32_t millis() {
    // Implementation
}
}

// In js.cpp.hpp (FIXED)
extern "C" {
// NOTE: millis() and micros() functions are defined in timer.cpp.hpp with EMSCRIPTEN_KEEPALIVE  
// to avoid duplicate definitions in unified builds
}
```

### WASM Async Platform Pump Pattern

**🚨 CRITICAL: Avoid long blocking sleeps that prevent responsive async processing**

**MANDATORY RULES:**
- **AVOID long blocking sleeps** (e.g., `emscripten_sleep(100)`) in main loops
- **USE short sleep intervals** (1ms) for responsive yielding in main loops
- **ALLOW JavaScript to control timing** via extern functions rather than blocking C++ loops

**Correct Implementation:**
```cpp
// ✅ GOOD - responsive yielding without blocking
while (true) {
    // Keep pthread alive for extern function calls
    // Use short sleep for responsiveness
    emscripten_sleep(1);    // 1ms yield for responsiveness
}
```

**Why This Matters:**
- Long blocking sleeps prevent responsive browser interaction
- JavaScript should control FastLED timing via requestAnimationFrame
- Short sleep intervals maintain responsiveness while allowing other threads to work

### WASM Function Signature Matching

**🚨 CRITICAL: External C function declarations must match Emscripten headers exactly**

**Common Error Pattern:**
```cpp
// ❌ WRONG - causes compilation error
extern "C" void emscripten_sleep(int ms);

// ✅ CORRECT - matches official Emscripten header  
extern "C" void emscripten_sleep(unsigned int ms);
```

**MANDATORY RULES:**
- **ALWAYS verify against official Emscripten header signatures**
- **NEVER assume parameter types** - check the actual headers
- **UPDATE signatures immediately** when compilation errors occur

### WASM Sketch Compilation

```bash
bash compile wasm --examples Blink                 # compile an example
uv run ci/wasm_compile.py path/to/your/sketch      # compile any sketch directory
uv run ci/wasm_compile.py examples/wasm --check    # also fail on headless-browser runtime errors
uv run ci/wasm_compile.py examples/wasm --run      # also run the Playwright tests
```

See `agents/docs/testing-commands.md` -> "WASM Development Workflow".

### WASM Testing Requirements

**MANDATORY: Always test WASM compilation after platform file changes.**

**Watch For These Error Patterns:**
- `error: conflicting types for 'function_name'`
- `error: redefinition of 'function_name'`
- `warning: attribute declaration must precede definition`
- `RuntimeError: unreachable` (often async-related)

### WASM Platform File Organization
- `timer.cpp.hpp` holds the canonical timing functions with `EMSCRIPTEN_KEEPALIVE`
- `entry_point.cpp.hpp` holds main() and setup/loop coordination with async pumping
- `js.cpp.hpp` holds JavaScript utility functions, without duplicating timer functions
- Entry points include the async infrastructure (`fl/task/executor.h`)
- Comment when removing duplicate implementations to explain unified build conflicts

## Testing
See `agents/tests.md` for assertion macros (`FL_CHECK_EQ`, `FL_CHECK_TRUE`, ...), the blank test template, test tiers and file creation guidelines, and `agents/docs/testing-commands.md` for commands. Run tests with `bash test <test_name>`; never run test executables directly.

## Debugging and Stack Traces
See `agents/docs/debugging.md`. The MCP server's `setup_stack_traces` tool can install stack trace support; the handler is in `tests/crash_handler.h` (`setup_crash_handler()`).

## Build Information and Symbol Analysis
Build a board first (`bash compile <board> --examples Blink`), then:

```bash
uv run python ci/util/build_info_analyzer.py --list-boards
uv run python ci/util/build_info_analyzer.py --board uno --show-defines
uv run python ci/util/build_info_analyzer.py --compare uno esp32dev
uv run python ci/util/symbol_analysis.py --board uno
```

For binary size work see `agents/docs/binary-size-analysis.md` (`bash bloat <board>`).
