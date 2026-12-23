> Macro support is paused. The macro implementation and historical tests are
> retained but excluded from builds and active tests. Macro declarations are
> rejected explicitly; no macro evaluation, expansion or Debug inventory runs.

# Optic CLI and component architecture

`optic` is a short-lived command-line coordinator. `opticc` is an independent
compiler process. There is no resident core or persistent IPC protocol.

```text
optic.cpp -> optic::cli::CliTool -> process launcher -> opticc
                                                     -> optic::compiler::driver::CompilerInstance
```

## Build and installation

A C++23 compiler and standard library with `<format>` support, plus CMake 3.20+
are required. Python 3 is optional for integration tests.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build --output-on-failure
cmake --install build --prefix ./install
```

On multi-configuration generators, select `--config Debug` for build/install
and `-C Debug` for CTest. `cmake --build build --target optic` builds only the
coordinator; `--target opticc` builds only the compiler. Disable test targets
with `-DBUILD_TESTING=OFF`.

Both executables link `optic_common` for terminal formatting, Unicode text and
executable discovery. `optic_frontend` is an internal static library shared by the compiler and C++
contract tests. The coordinator does not link it. This library does not implement
the future runtime-language parser; the dormant macro implementation contains a private preprocessing
grammar.

Both tools install into `bin/`. When running directly from a build directory,
they also sit beside each other (in the configuration directory where applicable).

## Commands and current functionality

| Command | Current behavior |
| --- | --- |
| `optic help`, `optic --help`, `optic -h` | Print coordinator help without launching a component. |
| `optic --version` | Print the coordinator version. |
| `optic build <files>` | Delegate to `opticc build`; analyze sources, then report missing native code generation and fail. |
| `optic run <files>` | Delegate to `opticc run`; analyze sources, then report missing bytecode generation/runtime and fail. |
| `optic debug <files>` | Delegate to `opticc debug`; print compiler configuration, dependencies and preprocessed tokens. This is frontend inspection, not source-level debugging. |
| `optic install`, `optic uninstall`, `optic test` | Report that the command is not implemented and fail. |

`optic` without a command prints usage and returns 2. Unknown commands return 2.
The standalone compiler uses `opticc <build|run|debug> [options] <files.optic>`.
Use `optic debug --help` or `opticc --help` to inspect compiler arguments.

Both `--help` and `--version` show a banner with the tool name, version,
mode and absolute executable path. The coordinator identifies itself as
`Optic Toolchain` and the compiler as `Optic Compiler`. Compiler-specific help
uses the compiler banner. Redirected output retains the banner without ANSI
colors, including the multi-line version output.

The debug trace shows one banner matching the command the user ran. For
`optic debug` the coordinator sets `OPTIC_DEBUG_LAUNCHER=optic` in the child
environment so the compiler can render the toolchain banner. Direct
`opticc debug` uses the compiler banner. In both cases `Executable` identifies
the compiler binary that processed the files. Standalone AST exports omit
the banner.

Examples:

```sh
optic debug "examples/hello world.optic"
opticc debug --color-diagnostics=disable -g sample.optic
opticc debug -- -filename.optic
```

`--` terminates compiler option parsing. An empty argument is rejected. Repeated
flags enable the flag once rather than toggling it. `--name=value` parses the
value after `=` and validates its type against the declared option.
`--color-diagnostics` controls ANSI colors for diagnostics and the debug tree
trace. The default `auto` checks stdout and stderr independently. It skips color
for redirected streams, a nonempty `NO_COLOR` variable or `TERM=dumb`. On Windows
the console must also have virtual terminal processing enabled. Explicit
`enable` and `disable` override automatic color selection. Standalone AST
exports stay free of terminal formatting in all three modes.

`-Wall` updates diagnostic
configuration; warning coverage still depends on frontend implementation. `-g`
is recorded for a future backend and does not yet emit debug information.

## Component discovery and process contract

Compiler discovery uses this order:

1. A nonempty `OPTIC_COMPILER` environment variable (an executable path or name).
2. `opticc` beside the running `optic` executable (`opticc.exe` on Windows).
3. `opticc` found through `PATH`.

An explicit override or an existing sibling that fails to launch produces an
error; the coordinator does not silently substitute another compiler.
Both tools query the operating system for the running binary on Linux, macOS
and Windows. The fallback uses a path-qualified `argv[0]` or searches `PATH`
on POSIX. The displayed executable path resolves symbolic links when possible.
If discovery fails, the banner reports `unavailable`. Source paths in module
tables remain relative to the working directory when possible.

The coordinator passes the command and following arguments as distinct argv
entries. It never constructs a shell command. Standard input, output and error
are inherited so diagnostics and token dumps appear while the compiler runs.
On Windows, arguments are encoded for the Microsoft CRT argv convention; the
current narrow-character spawn API is limited to paths representable by the
active code page. Windows and macOS implementations require platform validation.

The coordinator waits synchronously and returns the component's exit status.
On POSIX a signaled child maps to `128 + signal`. Terminal-generated signals
reach the shared foreground process group; there is no separate signal relay
for signals sent only to the coordinator PID. Missing components return 127;
other launch/wait errors return 126. The compiler returns 1 for invalid input,
frontend diagnostics or unavailable backend functionality.

`CompilerInstance::run` receives only compiler arguments, excluding both the
executable name and the mode. The standalone entry point selects `CompilerMode`.
The CLI owns general help; the compiler owns compiler-specific help.

## Namespaces and file responsibilities

The shared root is `optic::`; each component owns its namespace, with compiler
subsystems nested under `optic::compiler`:

| Namespace | Members |
| --- | --- |
| `optic::cli` | `CliTool`, component discovery and process execution. |
| `optic::compiler::driver` | `CompilerInstance`, configuration, diagnostics, `Module`, `ModuleGraph` and compiler argument helpers. |
| `optic::compiler::lexer` | `Lexer`, tokens, lookup tables and operator trie. |
| `optic::compiler::preprocessor` | Token preprocessing, import loading with macro support paused. |

Namespaces describe subsystems, not individual files. For example, `Module`
belongs to the driver, so there is no `module` namespace. The future parser
should use `optic::compiler::parser`; no parser namespace or API is introduced
until that subsystem exists. Compiler argument helpers belong directly to the
driver, rather than a separate `cli_tooling` namespace. Dependencies between
subsystems use explicit qualifications such as `lexer::token_t` and
`driver::DiagnosticsEngine`.

The two process entry points
remain global `main` functions. `tokens_types.def` remains a macro expansion
list included inside the compiler implementation; it is not a standalone API.

| Files | Responsibility and migration |
| --- | --- |
| `common/terminal.*`, `common/text.*` | Shared Unicode banners, help layout, colors, UTF-8 validation and output escaping. |
| `common/executable.*` | Absolute path discovery for the running process. |
| `optic.cpp` | Minimal CLI process entry point and exception reporting. |
| `cli/cli_tool.hpp`, `cli/cli_tool.cpp` | Replace removed `core/core.hpp` and `core/core.cpp`; own command routing, usage, and delegation. |
| `cli/process.hpp`, `cli/process.cpp` | Component discovery, process creation, inherited streams and exit status. |
| `compiler/opticc.cpp` | Standalone compiler entry point, mode selection and compiler help routing. |
| `compiler/driver/compiler_instance.hpp`, `.cpp` | Compiler configuration and phase coordination; explicit argv contract, input checks and unavailable-backend errors. |
| `compiler/driver/args.hpp`, `.cpp` | Compiler argument helpers; corrected option values, empty-input guards and double parsing. |
| `compiler/driver/diagnostics_engine.hpp`, `.cpp` | Diagnostics under `optic::compiler::driver`; configuration setter connects parsed diagnostic options. |
| `compiler/driver/module.hpp`, `.cpp` | Canonical source ownership, dependency edges and deterministic ordering. |
| `compiler/lexer/lexer.hpp`, `.cpp` | Lexical analyzer under `optic::compiler::lexer`; system includes stay outside the namespace. |
| `compiler/lexer/tables.hpp` | Lexical lookup tables under `optic::compiler::lexer`. |
| `compiler/lexer/tokens.hpp` | Token types under `optic::compiler::lexer`. |
| `compiler/lexer/lexer.cpp` | Longest operator matching reads ahead without cursor rollback or a dynamically allocated trie. |
| `compiler/preprocessor/preprocessor.hpp`, `.cpp` | Token preprocessing over the driver module graph; see [preprocessor documentation](preprocessor.md). |
| `compiler/preprocessor/macro.hpp`, `.cpp` | Per-module macro environments, a private macro grammar, typed scalar evaluation and transactional expansion; see [macros](macros.md). |
| `CMakeLists.txt` | Separate build/install targets and optional CTest integration. |
| `tests/cli_component.cpp` | Executable fixture for argv, streams, exit codes and POSIX signals. |
| `tests/cli_integration.py` | Integration checks using real processes and temporary directories. |
| `README.md`, `docs/cli.md` | Current structure, usage, migration scope and limitations. |

Each modified C++ file has a Doxygen file description. The namespace migration
changes qualified C++ API names; downstream C++ callers must use the appropriate `optic::compiler::<subsystem>::` qualification.

## Future orchestration

The parser, semantic analysis, optimization, linking and code-generation driver
methods remain placeholders. Preprocessing is connected to the driver and resolves imports before the parser.
The parser consumes each module separately in dependency order; it must retain
module identity for diagnostics and symbol resolution. See
[preprocessing and module ownership](preprocessor.md).

When artifacts exist, build should generate a declared output path; run should
compile bytecode and invoke a VM, or compile a native executable and launch it
directly. A native executable does not need the bytecode VM. Real debugger
integration should distinguish debugging the generated program from compiler
tracing, while preserving or explicitly migrating the current `debug` command.

Package management should live in its own component and share internal operations
for install/uninstall/reinstall. Persistent IPC should be introduced only if a
component needs interactive requests or useful state between commands.

## Debug terminal output

Help, version and the default debug view (`--ast=tree`) measure the terminal
when printing starts. The layout uses up to 100 columns, with a default of 80
when the width is unknown. In a narrow terminal the banner moves the version
onto its own line, then drops the frame if needed. Long headings use shorter
names. Paths and trace lines wrap without truncation. Redirected traces retain
full logical lines. Width estimates use C++23 Unicode formatting and exclude
ANSI color sequences. Fonts and terminal settings can affect actual glyph widths.

Color and Unicode are independent. On POSIX, the tools check the locale's
character encoding (`LC_ALL`, `LC_CTYPE`, then `LANG`). Windows consoles use
the output code page. A non-UTF-8 terminal or `TERM=dumb` selects ASCII borders,
tree branches and status markers. Paths and source text retain their original
characters. Font coverage cannot be detected automatically.

```sh
NO_COLOR=1 optic debug main.optic
TERM=dumb optic debug main.optic
```

The configuration shows input files in command-line order and sorts options
and flags by name. Here is the layout at 40 columns in a UTF-8 terminal.

```text
━━ Compiler Configuration ━━━━━━━━━━━━━━

  ◇ Input files (1)
    └ .vscode/file1.optic

  ◇ Options
    Name                 │ Value
    ─────────────────────┼────────
    --color-diagnostics  │ auto

  ◇ Flags
    Name                 │ State
    ─────────────────────┼───────────
    -Wall                │ ○ disabled
    -g                   │ ○ disabled
```

The [preprocessor trace](preprocessor.md) and [syntax trees](parser.md) share
module IDs and display paths. Names are yellow, literals green, operators red,
types blue and declarations magenta. The final status includes module,
preprocessed token (excluding EOF), error and warning counts.

Option values retain their typed representation; boolean options use `true` or
`false`. Flags use `enabled` or `disabled`. Name columns expand for longer names.
Build and Run do not print the configuration table.
