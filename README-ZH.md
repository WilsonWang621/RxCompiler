# Rx 编译器

[English](README-EN.md) | [简体中文](README-ZH.md)

使用 C++17、ANTLR 4.13.2 和 CMake 实现的 [Rx 语言](https://acmclasscourse-2025.github.io/rx-compiler-specification/)编译器，包含 AST 前端、语义分析、LLVM IR 生成和 RV32IM 后端。

## 从 Rx 源码到 RISC-V 汇编

![编译器解析 Rx 源码并检查语义，依次执行 mem2reg、SCCP 和 LICM。codegen 路径继续选择指令、分配寄存器并生成 RV32IM 汇编。](assets/compiler-pipeline/rx-pipeline-zh.svg)

两条路径执行相同的 [IR 优化](src/optimization/passManager.hpp)，随后由[驱动程序](src/driver.cpp#L154-L161)按 `--stage` 分流。`ir` 将 LLVM IR 写入 `.ll` 文件。`codegen` 把内存中的 IR 模块直接交给 [RV32IM 后端](src/codegen/code_generator.hpp)，再将生成的汇编写入 `.s` 文件。

[下载 Archify 交互图（ZIP）](assets/compiler-pipeline/archify.zip?raw=true)。解压后用浏览器打开 `rx-pipeline-zh.html`，点击右上角的「静态」即可播放动画。点击节点可以查看对应的源码文件和行号。

## 当前进度

- 已接入词法分析、语法分析、语法错误诊断和 AST 打印；正在逐步扩展 AST 构建支持。
- AST 节点已有 `NodeId` 和 `SourceSpan`，用于关联外部语义结果与定位诊断。
- 已实现值／类型命名空间、名字绑定栈、作用域退出恢复和 `ScopeGuard`，以及符号信息、声明索引和语义结果表。
- `SemanticChecker` 第一轮收集顶层声明和关联项，第二轮解析声明类型、检查函数体并求值常量。
- `--stage ast` 构建并打印 AST；`--stage semantic` 进一步执行语义检查，诊断错误时返回 1。
- `--stage ir` 支持标量、短路运算、控制流、引用及转换、数组、结构体、普通函数和方法调用（含 unit 参数），也支持 `Box<T>`、`Vec<T>`、深拷贝和结构化相等比较。
- `--stage codegen` 将同一份 IR 模块降低为 RV32IM/ILP32 汇编，支持标量运算、控制流、寄存器和栈传参、大栈帧、长距离跳转，以及数组和结构体的按值传参与返回。
- IR 和 CodeGen 阶段都运行标量 `mem2reg`，将地址未逃逸且每次读取前均有定义的标量栈槽提升为 SSA。CodeGen 在分配寄存器前将 φ 降低为前驱边上的并行拷贝。
- RV32IM 后端使用线性扫描分配寄存器。跨调用活跃值可使用被调用者保存寄存器或独立 spill 槽。栈帧只保存函数实际写入的被调用者保存寄存器，并在每条返回路径恢复。

RV32 v4 通过全部 13 个官方优化用例和 39 组输入。加入跨调用分配和标量 `mem2reg` 后，本地模拟 OJ 得分从 RV32 v2 的 `0.052871` 提升到 `0.123764`，REIMU 总周期下降 53.01%。 [性能数据与复测方法](benchmarks/README.md)

## 项目结构

```text
src/
  main.cpp          命令行入口
  driver.cpp        源文件、AST、语义分析、IR 与汇编输出流程
  ast/              AST 节点、NodeId、源码范围与打印
  frontend/         ANTLR 解析树到 AST 的转换
  semantic/         符号、作用域、声明收集与语义结果
  ir/               IR 模型、构建器、类型降低与 AST 到 IR 的生成
  optimization/     IR pass 流程、控制流分析与标量提升
  codegen/          指令选择、RV32 调用约定、寄存器分配与汇编输出
  runtime/          提供整数 I/O 和堆分配的 C 运行时
grammar/            ANTLR 词法与语法定义
generated/          已生成的 ANTLR C++ 代码
scripts/            构建、解析器生成与测试运行器
tests/              本地测试与用例，不放在 src/ 中
  ast/              Python AST 回归测试
  semantic/         C++ 作用域单元测试
  ir/               可选的本地 IR 用例，由 Git 忽略
  official/         官方测试用例与 manifest
  custom/           自定义测试用例与 manifest
target/             编译产物和测试日志
```

`tests/` 下只跟踪官方测试子模块 `tests/official/`；本地 AST、语义、IR 和自定义测试全部保持忽略。CI 只使用官方用例，控制流回归也使用官方测试。

## 构建与运行

构建需要支持 C++17 的编译器、CMake、Make、curl 和 `sha256sum`；测试运行器需要 Python 3。编译器构建和语义测试无需 Clang 22 或 REIMU。

在项目根目录执行：

```sh
make build
# 可选：调整构建并行度
make build BUILD_JOBS=4
./target/compiler --stage ast path/to/program.rx
./target/compiler --stage semantic path/to/program.rx
./target/compiler --stage ir path/to/program.rx -o target/program.ll
./target/compiler --stage codegen path/to/program.rx -o target/program.s
./target/compiler --stage ast path/to/program.rx --dump-tree
```

构建入口为 `scripts/build.sh`，使用 Release 配置，构建目录为 `target/build`，可执行文件为 `target/compiler`。脚本会在 `.antlr/` 缺少 ANTLR C++ runtime 4.13.2 压缩包时下载并校验 SHA-256。

更新源码后，直接运行 `target/compiler` 前先执行 `make build`。测试默认构建编译器。语义测试可用 `BUILD=` 复用已有编译器，需要执行程序的测试可用 `BUILD='$(RUNTIME_BUILD)'` 复用编译器并单独构建运行时。

`--dump-tree` 会先打印 ANTLR 解析树，再打印 AST。语法错误返回 1。参数错误、输入文件无法打开或编译器异常时返回 2。

修改 `grammar/` 中的文法后，需要 Java，并将 ANTLR 4.13.2 工具放在 `.antlr/antlr-4.13.2-complete.jar`，然后执行：

```sh
make generate-parser
make build
```

生成的 C++ 文件已经包含在 `generated/`，普通构建不需要 Java，也不会自动重新生成解析器。

## 语义基础设施

AST 保存语法结构、节点 ID 与源码位置；语义结果通过 ID 存在外部表中，不直接增加到各类 AST 节点上。

| 文件 | 职责与当前状态 |
| --- | --- |
| `src/ast/node_id.hpp` | 分配节点 ID，`0` 保留为无效 ID；`ASTNode::id()` 提供访问。 |
| `src/ast/source_span.hpp` | 源码范围与范围合并；ASTBuilder 在构建节点时填写。 |
| `src/semantic/symbol.hpp` | `SymbolId`、符号种类及名字、声明节点、源码位置、可变性等符号信息。 |
| `src/semantic/scope.hpp` | 分开的值／类型名字绑定栈、作用域撤销日志和自动进入／退出作用域的 `ScopeGuard`。 |
| `src/semantic/declaration_table.hpp` | 顶层名字到符号的索引，以及以 `SymbolId` 为键的函数、常量、结构体和关联项信息。 |
| `src/semantic/semantic_model.hpp` | 持久保存声明、符号、节点语义结果及诊断。`semantic_model.cpp` 目前为空。 |
| `src/semantic/semantic_checker.hpp`、`.cpp` | `check()` 收集声明、解析声明类型、检查函数体并验证程序入口。 |
| `src/semantic/type.hpp` | 定义 `TypeId`、类型种类、类型对象和共享类型表。 |

`SourceSpan` 使用左闭右开区间 `[begin, end)`：行列从 1 开始，`offset` 从 0 开始、按 Unicode 码点计数，而不是 UTF-8 字节。当前位置相对于单个输入文件，不保存文件名；默认范围表示未知位置。

`Scope` 只回答“当前这个名字绑定到哪个 `SymbolId`”，不保存类型对象或永久符号信息。`values_` 与 `types_` 分别保存值名与类型名的绑定栈，查找取栈顶，退出作用域按撤销日志逆序恢复。默认拒绝同层重名，传入 `allowShadowing=true` 可允许同层遮蔽；是否允许遮蔽特定符号仍由语义检查器决定。

`SemanticModel` 的主要映射为：

- `symbols`：`SymbolId -> SymbolInfo`；`declaredSymbols`：声明节点 `NodeId -> SymbolId`。
- `resolvedSymbols`：名字使用节点 `NodeId -> SymbolId`；`expressionTypes`、`resolvedTypes` 分别保存表达式和类型引用的类型 ID。
- `constantValues` 保存已求值的标量常量，`expressionInfo` 保存 place 与可变性属性；`diagnostics` 保存源码范围和诊断消息。

第一轮扫描先收集普通顶层声明，再处理 `impl`，使声明索引不受源码先后顺序限制。第二轮填充已解析类型、表达式类型、常量值和表达式属性，供语义检查及 IR 生成使用。声明表持有不拥有 AST 的指针，因此对应 AST 必须比 `SemanticModel` 活得更久；退出局部作用域只恢复名字绑定，不删除模型中的符号或解析结果。

## 测试与配置

`Makefile` 是统一入口，编译器命令配置在 `config.mk`：

| 配置 | 当前行为 |
| --- | --- |
| `COMPILER` | 默认 `./target/compiler`，可覆盖可执行文件路径。 |
| `BUILD_COMPILER` | 默认 `./scripts/build.sh`，供 `make build` 和测试构建使用。 |
| `BUILD` | 构建 C++ 编译器，并为需要执行程序的测试准备 `{runtime}`。 |
| `RUNTIME_BUILD` | 用 `CLANG` 交叉编译 `src/runtime/runtime.c`，找不到 Clang 时复制 `src/runtime/runtime.s`。 |
| `SEMANTIC` | 解析、名字解析与类型检查，不生成 IR。 |
| `IR` | `$(COMPILER) --stage ir {source} -o {output}`，输出 LLVM IR。 |
| `CODEGEN` | `$(COMPILER) --stage codegen {source} -o {output}`，输出 RV32IM/ILP32 汇编。 |
| `CODEGEN_CHECK_ASSEMBLY` | 默认 `false`。设为 `true` 后用 `CLANG` 汇编 CodeGen 输出，检查是否能成功生成目标文件。 |
| `RUN` | 用 REIMU 执行 RV32IM 汇编，保存输出和周期统计。 |

`make test` 默认使用 `STAGE=semantic`，通过 `scripts/test.py` 发现 `tests/` 下的 manifest 并调用自己的 C++ 编译器：

```sh
make test
make test FILTER=official:semantic:arrays
make test FILTER=custom VERBOSE=true
make test COMPILE_TIMEOUT=60
```

测试日志保存在 `target/tests/run-*`。`FILTER` 使用冒号连接目录层级，使用逗号分隔多个选择；留空表示不筛选。`VERBOSE=true` 显示每个用例。默认编译超时为 30 秒，运行超时为 10 秒，可通过 `COMPILE_TIMEOUT`、`RUN_TIMEOUT` 覆盖。`PYTHON` 默认 `python3`。

官方测试通过 `tests/official` 子模块提供；克隆后需执行 `git submodule update --init --recursive`。每个用例目录通过 `manifest.json` 声明源文件、阶段、预期编译结果及可选输入输出，格式见 `tests/official/manifest.schema.json`。官方 `lex`、`parse` 条目仍由运行器跳过。

本地 AST 回归套件放在被忽略的 `tests/ast/` 中，可运行：

```sh
make test-ast
```

该命令先构建编译器，再运行 `test_*builder.py` 套件并比对 AST 输出。目录不存在时会明确报错。

作用域单元测试位于 `tests/semantic/scope_test.cpp`，不由 `make test` 或 `make test-ast` 自动运行。当前测试仍引用旧字段名 `resolved_symbols`，与模型中的 `resolvedSymbols` 不一致，因此暂时无法编译；同步测试后可独立运行：

```sh
mkdir -p target/tests/unit
c++ -std=c++17 -Wall -Wextra -Wpedantic -Isrc/ast \
    tests/semantic/scope_test.cpp -o target/tests/unit/scope_test
./target/tests/unit/scope_test
```

`STAGE` 可设为 `semantic`、`ir`、`codegen` 或 `optimization`，`STAGE=` 选择全部测试阶段。

## IR 验证

```sh
make test STAGE=ir FILTER=official:codegen:builtin-io # 官方 I/O 冒烟测试
make test-ir-control-flow                  # 官方 if/while/loop 回归用例
make test STAGE=ir FILTER=ir                # 可选的本地标量用例
make test STAGE=ir FILTER=official:codegen  # 全部官方 IR 用例
```

运行器从 manifest 的 `codegen` 用例派生 IR 测试。`make test-ir-control-flow` 选择官方分支和循环用例，验证提前返回、条件重复求值、break 值和 continue 目标，并支持相同的编译器、运行时和超时参数。

每个 IR 用例依次执行以下检查，失败后停止该用例，继续其他用例：

| 日志／产物 | 定位 |
| --- | --- |
| `semantic.*` | 独立语义检查，失败说明前端未接受该用例。 |
| `compile.*`、`program.ll` | IR 生成诊断和生成的 LLVM IR。 |
| `clang.*`、`program.s` | Clang 解析、验证并将 IR 编译为 RV32IM；失败需检查 IR 格式、类型或目标编译问题。 |
| `run-N.*` | REIMU 执行失败、超时或实际输出与预期不一致。 |

完整命令、标准输出和错误输出保存在 `target/tests/run-*/用例编号/`。可选的本地用例（如 `tests/ir/scalar.rx`）可以复用同一流程检查调用、整数运算、赋值、引用和移位，但这些用例继续由 Git 忽略，不作为 CI 的依赖，也不应强制添加到版本管理。

## CodeGen 验证

```sh
make test STAGE=codegen FILTER=official:codegen
make test STAGE=codegen FILTER=official:codegen CODEGEN_CHECK_ASSEMBLY=true
```

CodeGen 用例将生成的汇编保存到 `program.s`，编译器或汇编器诊断保存在 `compile.*`。运行器在 REIMU 中逐一执行输入输出用例，并将标准输出与预期结果比对。

## 运行环境

开始验证生成代码时，初始化并单独构建 REIMU（需要 Python 3、xmake 和支持 C++23 的编译器）：

```sh
git submodule update --init --recursive
xmake f -y -P vendor/REIMU -m release -o target/reimu
xmake -y -P vendor/REIMU
```

更新 REIMU 后需重新构建。IR 验证和可选的 CodeGen 汇编检查使用 `CLANG`，默认为 `clang-22`。IR 测试由运行器调用 Clang 将 `program.ll` 编译为 `program.s`。CodeGen 测试由编译器直接生成 `program.s`。两条路径随后调用 `RUN`。

`src/runtime/runtime.c` 提供遵循 ILP32 的整数 I/O 和 `__rx_alloc` 实现。两条路径的批量内存操作都使用 REIMU 提供的 `memcpy` 和 `memmove`。运行器将程序汇编和 `BUILD` 写入 `{runtime}` 的运行时汇编一起交给 REIMU，再从全局 `main` 执行。输出和周期统计分别保存到 `{stdout}` 和 `{profile}`。

## 优化性能测试

构建 REIMU 后，在仓库根目录执行以下命令。

```sh
make build
python3 benchmarks/compare.py
```

脚本用 `target/compiler` 运行官方优化套件，在 `target/tests/run-*/` 生成本次周期报告，并按固定的 Rust 基准计分。

## CI/CD

GitHub Actions 工作流 `.github/workflows/test.yml` 会在每次 push、Pull Request 以及手动触发时签出官方测试子模块并构建 C++ 编译器。每次运行都会在 GitHub Actions Summary 中记录提交、运行链接和最终状态，并保留构建日志 90 天；成功构建的编译器产物保留 30 天，可作为 Code Review 的 CI/CD 记录。

提交 Code Review 时应附上对应的 GitHub Actions Run 链接，并确保构建和测试任务通过。可在 GitHub 分支保护规则中将该任务设为合并前必需。

CI 构建编译器后运行官方语义测试，再配置 Clang 22 和 REIMU，运行全部官方 IR 和 CodeGen 用例。CodeGen 步骤启用 `CODEGEN_CHECK_ASSEMBLY=true`。Actions Summary 记录各阶段结果，`ci-record-*` 产物保留测试日志和各用例输出。
