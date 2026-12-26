# Rx Compiler

[English](README-EN.md) | [简体中文](README-ZH.md)

A [Rx language](https://acmclasscourse-2025.github.io/rx-compiler-specification/) compiler implemented with C++17, ANTLR 4.13.2 and CMake, with an AST frontend, semantic analysis, LLVM IR generation and an RV32IM backend.

## From Rx source to RISC-V assembly

![The compiler parses Rx, checks types and runs mem2reg, SCCP and LICM. The codegen path continues through instruction selection and register allocation to RV32IM assembly.](assets/compiler-pipeline/rx-pipeline-en.svg)

Both stages run the same [optimization passes](src/optimization/passManager.hpp). At the [output step](src/driver.cpp#L154-L161), `--stage ir` writes LLVM IR to `.ll`. `--stage codegen` passes the in-memory module straight to the [RV32IM backend](src/codegen/code_generator.hpp), which produces assembly for the driver to write to `.s`.

[Download the interactive Archify diagrams (ZIP)](assets/compiler-pipeline/archify.zip?raw=true). Extract the archive and open `rx-pipeline-en.html` in a browser. Click **Still** to start the animation or select a node to see the corresponding source files and line numbers.

## Current status

- Lexing, parsing, syntax diagnostics and AST printing are wired up; AST construction support is being expanded incrementally.
- AST nodes carry `NodeId` and `SourceSpan` for associating external semantic results and locating diagnostics.
- Separate value/type namespaces, name binding stacks, scope-exit restoration and `ScopeGuard` are implemented, alongside symbol information, declaration indexes and semantic result tables.
- The first `SemanticChecker` scan collects top-level declarations and associated items; the second resolves declaration types, checks function bodies and evaluates constants.
- `--stage ast` builds and prints the AST; `--stage semantic` additionally checks semantics and exits with code 1 on diagnostics.
- `--stage ir` generates LLVM IR for scalars, short-circuit operators, control flow, references and coercions, arrays, structs, functions and methods, including unit parameters. It also lowers `Box<T>`, `Vec<T>`, deep cloning and structural equality.
- `--stage codegen` lowers the same IR module to RV32IM/ILP32 assembly. The backend handles scalar operations, control flow, register and stack arguments, large stack frames and long branches, and by-value array and struct arguments and returns.
- Both IR and CodeGen run scalar `mem2reg`. It promotes non-escaping, definitely initialized scalar stack slots to SSA. CodeGen lowers φ nodes to parallel copies on predecessor edges before register allocation.
- The RV32IM backend uses linear-scan register allocation. Values live across a call can use callee-saved registers or spill slots. The stack frame saves the callee-saved registers the function writes and restores them on every return path.

RV32 v4 passes all 13 official optimization cases and 39 input/output pairs. With cross-call register allocation and scalar `mem2reg`, the local OJ simulation score rose from `0.052871` to `0.123764` and total REIMU cycles fell by 53.01% from RV32 v2. [Benchmark data and reproduction steps](benchmarks/README.md)

## Project layout

```text
src/
  main.cpp          CLI entrypoint
  driver.cpp        Source, AST, semantic analysis, IR and assembly output
  ast/              AST nodes, NodeId, source spans and printing
  frontend/         ANTLR parse-tree to AST conversion
  semantic/         Symbols, scopes, declaration collection and results
  ir/               IR model, builder, type lowering and AST-to-IR generation
  optimization/     IR pass pipeline, control-flow analysis and scalar promotion
  codegen/          Instruction selection, RV32 calling convention, register allocation and assembly
  runtime/          C runtime for integer I/O and heap allocation
grammar/            ANTLR lexer and parser definitions
generated/          Generated ANTLR C++ sources
scripts/            Build, parser generation and test runner
tests/              Local tests and fixtures, kept outside src/
  ast/              Python AST regression tests
  semantic/         C++ scope unit tests
  ir/               Optional local IR fixtures, ignored by Git
  official/         Official fixtures and manifests
  custom/           Custom fixtures and manifests
target/             Build artifacts and test logs
```

Only the official testcase submodule `tests/official/` is tracked under `tests/`. Local AST, semantic, IR and custom tests remain ignored. CI uses official fixtures, including its control-flow regressions.

## Building and running

Building requires a C++17 compiler, CMake, Make, curl and `sha256sum`. The test runner requires Python 3. The compiler build and semantic tests do not require Clang 22 or REIMU.

Run from the project root:

```sh
make build
# Optional: adjust build parallelism
make build BUILD_JOBS=4
./target/compiler --stage ast path/to/program.rx
./target/compiler --stage semantic path/to/program.rx
./target/compiler --stage ir path/to/program.rx -o target/program.ll
./target/compiler --stage codegen path/to/program.rx -o target/program.s
./target/compiler --stage ast path/to/program.rx --dump-tree
```

`scripts/build.sh` builds in Release mode using `target/build` and writes the executable to `target/compiler`. If the ANTLR C++ runtime 4.13.2 archive is missing from `.antlr/`, the script downloads it and verifies its SHA-256 checksum.

Run `make build` after source updates before invoking `target/compiler` directly. Tests build the compiler by default. Use `BUILD=` to reuse it for semantic tests, or `BUILD='$(RUNTIME_BUILD)'` to reuse it while preparing the runtime for execution tests.

`--dump-tree` prints the ANTLR parse tree before the AST. Syntax errors exit with code 1. Invalid arguments, unreadable input files and compiler exceptions exit with code 2.

After editing the grammar in `grammar/`, install Java and place the ANTLR 4.13.2 tool at `.antlr/antlr-4.13.2-complete.jar`, then run:

```sh
make generate-parser
make build
```

Generated C++ files are included in `generated/`. Ordinary builds do not require Java and do not regenerate the parser automatically.

## Semantic infrastructure

The AST stores syntax, node IDs and source locations. Semantic results live in external tables keyed by IDs rather than additional fields on individual AST node classes.

| File | Responsibility and current status |
| --- | --- |
| `src/ast/node_id.hpp` | Allocates node IDs, reserving `0` as invalid; accessed through `ASTNode::id()`. |
| `src/ast/source_span.hpp` | Source ranges and range merging; ASTBuilder fills them during node construction. |
| `src/semantic/symbol.hpp` | `SymbolId`, symbol kinds, names, declaration nodes, source locations and mutability information. |
| `src/semantic/scope.hpp` | Separate value/type name binding stacks, scope undo logs and automatic scope entry/exit through `ScopeGuard`. |
| `src/semantic/declaration_table.hpp` | Top-level name-to-symbol indexes and function, constant, struct and associated-item information keyed by `SymbolId`. |
| `src/semantic/semantic_model.hpp` | Retains declarations, symbols, node semantic results and diagnostics. `semantic_model.cpp` is currently empty. |
| `src/semantic/semantic_checker.hpp`, `.cpp` | `check()` collects declarations, resolves their types, checks bodies and validates the program entrypoint. |
| `src/semantic/type.hpp` | Defines `TypeId`, type kinds, type objects and the shared type table. |

`SourceSpan` uses half-open ranges `[begin, end)`. Lines and columns are 1-based; `offset` is 0-based and counts Unicode code points, not UTF-8 bytes. Locations currently refer to a single input file without storing its filename. A default span denotes an unknown location.

`Scope` only answers which `SymbolId` a name currently refers to; it stores neither type objects nor persistent symbol information. `values_` and `types_` hold separate value-name and type-name binding stacks. Lookup reads the stack top, while scope exit restores bindings by replaying undo entries in reverse. Same-scope duplicates are rejected by default; `allowShadowing=true` permits same-scope shadowing. The semantic checker must still decide whether a particular symbol may be shadowed.

The main `SemanticModel` mappings are:

- `symbols`: `SymbolId -> SymbolInfo`; `declaredSymbols`: declaration-node `NodeId -> SymbolId`.
- `resolvedSymbols`: name-use-node `NodeId -> SymbolId`; `expressionTypes` and `resolvedTypes` store type IDs for expressions and type references respectively.
- `constantValues` stores evaluated scalar constants; `expressionInfo` stores place and mutability properties; `diagnostics` stores source spans and diagnostic messages.

The first scan collects ordinary top-level declarations before processing `impl` blocks, so declaration indexes do not depend on source order. The second scan fills resolved types, expression types, constants and expression properties for checking and IR generation. Declaration-table pointers do not own the AST, which must outlive the corresponding `SemanticModel`. Exiting a local scope restores name bindings without deleting symbols or resolved results from the model.

## Tests and configuration

The root `Makefile` provides the common entrypoint. `config.mk` defines the compiler commands:

| Setting | Current behavior |
| --- | --- |
| `COMPILER` | Defaults to `./target/compiler`; override to select another executable. |
| `BUILD_COMPILER` | Defaults to `./scripts/build.sh`; used by `make build` and test builds. |
| `BUILD` | Builds the C++ compiler and prepares `{runtime}` for execution stages. |
| `RUNTIME_BUILD` | Cross-compiles `src/runtime/runtime.c` with `CLANG` or copies `src/runtime/runtime.s` if Clang is unavailable. |
| `SEMANTIC` | Parses, resolves names and checks types without generating IR. |
| `IR` | `$(COMPILER) --stage ir {source} -o {output}` emits LLVM IR. |
| `CODEGEN` | `$(COMPILER) --stage codegen {source} -o {output}` emits RV32IM/ILP32 assembly. |
| `CODEGEN_CHECK_ASSEMBLY` | Defaults to `false`. Set it to `true` to assemble CodeGen output with `CLANG` as a validation step. |
| `RUN` | Executes RV32IM assembly in REIMU and saves output and cycle statistics. |

`make test` defaults to `STAGE=semantic`. `scripts/test.py` discovers manifests under `tests/` and invokes the project's C++ compiler:

```sh
make test
make test FILTER=official:semantic:arrays
make test FILTER=custom VERBOSE=true
make test COMPILE_TIMEOUT=60
```

Logs are saved under `target/tests/run-*`. `FILTER` uses colons between directory levels and commas between selections; an empty value selects all directories. `VERBOSE=true` reports individual cases. Compilation and execution timeouts default to 30 and 10 seconds; override them with `COMPILE_TIMEOUT` and `RUN_TIMEOUT`. `PYTHON` defaults to `python3`.

Official tests are provided by the `tests/official` submodule; run `git submodule update --init --recursive` after cloning. Each fixture directory uses `manifest.json` to declare sources, stages, expected compilation results and optional input/output pairs; see `tests/official/manifest.schema.json` for the format. Official `lex` and `parse` entries are still skipped by the runner.

Local AST regression suites can be placed in the ignored `tests/ast/` directory and run with:

```sh
make test-ast
```

This builds the compiler and runs the `test_*builder.py` suites, comparing AST output. These local suites are also not tracked in Git. A missing directory produces an explicit error.

The scope unit test is in `tests/semantic/scope_test.cpp` and is not run automatically by `make test` or `make test-ast`. It currently references the old `resolved_symbols` field instead of the model's `resolvedSymbols`, so compilation fails until the test is updated. Once synchronized, run it independently:

```sh
mkdir -p target/tests/unit
c++ -std=c++17 -Wall -Wextra -Wpedantic -Isrc/ast \
    tests/semantic/scope_test.cpp -o target/tests/unit/scope_test
./target/tests/unit/scope_test
```

Set `STAGE` to `semantic`, `ir`, `codegen` or `optimization`. An empty `STAGE=` selects all test stages.

## IR validation

```sh
make test STAGE=ir FILTER=official:codegen:builtin-io # Official I/O smoke tests
make test-ir-control-flow                  # Official if/while/loop regressions
make test STAGE=ir FILTER=ir                # Optional local scalar fixtures
make test STAGE=ir FILTER=official:codegen  # All official IR cases
```

The runner derives IR cases from manifest entries with `stage: codegen`. `make test-ir-control-flow` selects the official branch and loop suites, exercising early returns, repeated conditions, break values and continue targets. The same compiler, runtime and timeout overrides apply to this target.

Each IR case runs these checks in order. A failure stops that case while other cases continue:

| Logs / artifacts | Failure location |
| --- | --- |
| `semantic.*` | Independent semantic check: the frontend rejected the case. |
| `compile.*`, `program.ll` | IR generation diagnostics and emitted LLVM IR. |
| `clang.*`, `program.s` | Clang parsing, verification and RV32IM lowering: inspect IR syntax, types or target compilation. |
| `run-N.*` | REIMU execution failure, timeout or output mismatch. |

Commands, stdout and stderr are retained in `target/tests/run-*/case-number/`. Optional local fixtures such as `tests/ir/scalar.rx` can check calls, integer arithmetic, assignments, references and shifts through the same pipeline. These local fixtures remain ignored and are not required by CI; do not force-add them.

## CodeGen validation

```sh
make test STAGE=codegen FILTER=official:codegen
make test STAGE=codegen FILTER=official:codegen CODEGEN_CHECK_ASSEMBLY=true
```

CodeGen cases save assembly in `program.s` and compiler or assembler diagnostics in `compile.*`. For each input/output pair, the runner executes the generated program in REIMU and compares stdout with the expected output.

## Runtime setup

Before validating generated programs, initialize and build REIMU separately. It requires Python 3, xmake and a C++23 compiler:

```sh
git submodule update --init --recursive
xmake f -y -P vendor/REIMU -m release -o target/reimu
xmake -y -P vendor/REIMU
```

Rebuild after updating REIMU. IR validation and the optional CodeGen assembly check use `CLANG`, which defaults to `clang-22`. For IR tests, the runner uses Clang to lower `program.ll` to `program.s`. For CodeGen tests, the compiler writes `program.s` directly. Both paths then invoke `RUN`.

`src/runtime/runtime.c` provides the ILP32 implementations of integer I/O and `__rx_alloc`. Both paths use REIMU's `memcpy` and `memmove` for bulk memory operations. The runner passes the program assembly and the runtime assembly written to `{runtime}` during `BUILD` to REIMU. REIMU starts at the global `main` symbol and saves output and cycle statistics through `{stdout}` and `{profile}`.

## Optimization benchmarks

After building REIMU, run these commands from the repository root.

```sh
make build
python3 benchmarks/compare.py
```

The scorer runs the official optimization suite with `target/compiler`, writes a cycle report under `target/tests/run-*/`, and compares it with the fixed Rust reference.

## CI/CD

The GitHub Actions workflow at `.github/workflows/test.yml` checks out the official testcase submodule and builds the C++ compiler on every push, pull request, and manual invocation. Every run records its commit, run link, and final status in the GitHub Actions summary, retains build logs for 90 days, and retains the successfully built compiler for 30 days as a CI/CD record for code review.

Include the corresponding GitHub Actions run link with each code review and ensure that the build-and-test job passes. GitHub branch protection can require that job before merging.

After building the compiler, CI runs the official semantic suite, sets up Clang 22 and REIMU, then runs the full official IR and CodeGen suites. The CodeGen step enables `CODEGEN_CHECK_ASSEMBLY=true`. The Actions summary records each stage's result, and the `ci-record-*` artifact includes test logs and per-case output.
