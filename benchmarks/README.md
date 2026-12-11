# RV32IM 性能基准

## 实验记录

| 版本 | 测量日期 | 后端版本 | 官方优化用例 | Rx 总周期 | 本地模拟 OJ 分数 |
| --- | --- | --- | ---: | ---: | ---: |
| [RV32 v1](rv32-v1.csv) | 2026-12-08 | `95dc923` | 13/13，39/39 组输出 | 518,018,831,975 | 0.019528 |
| [RV32 v2 · 线性扫描](rv32-v2/optimization-cycles.json) | 2026-12-09 | `80d7d35` | 13/13，39/39 组输出 | 190,658,018,909 | 0.052871 |
| [RV32 v3 · 跨调用分配](rv32-v3/optimization-cycles.json) | 2026-12-11 | `75a9086` | 13/13，39/39 组输出 | 157,815,791,157 | 0.066023 |
| [RV32 v4 · 标量 mem2reg](rv32-v4/optimization-cycles.json) | 2026-12-11 | `ec9dd23` | 13/13，39/39 组输出 | 89,585,313,757 | 0.123764 |

### RV32 v4 · 标量 mem2reg

`--stage ir` 和 `--stage codegen` 共用标量提升。入口块上地址未逃逸、直接访问类型一致的 `i32`、`i1` 和 `ptr` 栈槽，在每次读取前都有定义时转换为 SSA。活跃性限制 φ 的插入位置。后端在分配寄存器前拆分关键边，将同一条边上的 φ 输入变成并行拷贝，用临时寄存器保留拷贝环中的旧值。 [标量提升](../src/optimization/mem2reg.hpp) · [φ 降低](../src/codegen/phi_lowering.hpp)

`loop-state-merges` 的 IR 中，`alloca` 从 26 条降到 12 条，`load` 从 72 条降到 12 条，`store` 从 52 条降到 14 条。相比 v3，39 组输入的周期均下降，合计下降 **43.23%**。相比 v2，总周期下降 **53.01%**，相比 v1 下降 **82.71%**。本地通过官方 Semantic 236 例、IR 与 CodeGen 各 60 例，两条执行路径各有 115 组输出匹配，并通过 Clang 22 汇编检查。 [实现提交](https://github.com/WilsonWang621/RxCompiler/commit/ec9dd2399cef01a5ea221d3fad4e56e09f43b494)

### RV32 v3 · 跨调用分配

降低后的 `Call` 记录物理寄存器破坏。线性扫描据此为跨调用活跃值选择可用的 `s0–s11`，寄存器不足时仍为落栈值分配独立槽。`FrameLayout` 只保存函数实际写入的被调用者保存寄存器，并在每条返回路径恢复。递归、栈传参、隐藏返回指针与大栈帧通过官方 CodeGen 和 Clang 22 汇编检查。相比 v2，39 组输入的周期均下降，合计下降 **17.23%**，相比 v1 下降 **69.53%**。 [实现提交](https://github.com/WilsonWang621/RxCompiler/commit/75a90865014fdd87056c7b87a0abbdc184b0cd17) · [实现提交的 CI](https://github.com/WilsonWang621/RxCompiler/actions/runs/48754275806)

### 两项优化的动态访存

| 优化 | 代表输入 | 改动前 `mem` | 改动后 `mem` |
| --- | --- | ---: | ---: |
| 跨调用分配 | `live-state-calls` / `large-variant` | [26,569,171](rv32-v2/live-state-calls.large-variant.profile) | [23,574,115](rv32-v3/live-state-calls.large-variant.profile) |
| 标量 `mem2reg` | `loop-state-merges` / `large-variant` | [217,038,528](rv32-v3/loop-state-merges.large-variant.profile) | [91,606,564](rv32-v4/loop-state-merges.large-variant.profile) |

### RV32 v2 · 线性扫描

后端用全函数线性扫描回收已结束区间占用的寄存器，并在寄存器不足时让结束最晚的区间落栈。跨调用活跃的区间使用栈槽。与 v1 相比，13 个优化用例的周期均下降，合计下降 **63.19%**。本地还通过了 60 个官方 CodeGen 用例、115 组执行检查和 Clang 22 汇编检查。 [实现提交](https://github.com/WilsonWang621/RxCompiler/commit/80d7d351d8661af1ca5da46db172bace0cdc5e84) · [实现提交的 CI](https://github.com/WilsonWang621/RxCompiler/actions/runs/48321030841) · [版本标签 `rv32-v2`](https://github.com/WilsonWang621/RxCompiler/tree/rv32-v2)

两组代表输入的 REIMU 动态访存指令数如下。周期报告保留全部 39 组输入。

| 用例与输入 | RV32 v1 `mem` | RV32 v2 `mem` |
| --- | ---: | ---: |
| [`integer-mixing` / `large-variant`](rv32-v2/integer-mixing.large-variant.profile) | 358,652,238 | 126,900,910 |
| [`loop-state-merges` / `large-variant`](rv32-v2/loop-state-merges.large-variant.profile) | 624,407,302 | 258,110,956 |

### RV32 v1 · 基线

RV32 v1 记录自研后端完成标量、控制流、调用约定和聚合值降低后的表现。此时分配器为虚拟寄存器使用栈槽，标量 SSA 提升和优化 pass 尚待实现。在这批公开用例上，v1 后端与 Rust 的逐用例周期比几何平均为 **51.21×**。 [v1 寄存器分配器](https://github.com/WilsonWang621/RxCompiler/blob/95dc92311ff445c9abf5fe81039659ef525b0096/src/codegen/register_allocator.hpp)

差距最大的三个用例可以作为后续优化的观测点。

| 用例 | RV32 v1 周期 | 最低有效 Rust 周期 | Rust 档位 | Rust / Rx |
| --- | ---: | ---: | --- | ---: |
| scalar-optimization | 45,500,839,883 | 72,606,149 | 3 | 0.001596 |
| integer-mixing | 42,400,136,828 | 115,505,377 | 2 | 0.002724 |
| loop-state-merges | 73,875,861,172 | 290,162,201 | z | 0.003928 |

## 测量环境

| 项目 | 固定条件 |
| --- | --- |
| v1 后端源码 | `95dc92311ff445c9abf5fe81039659ef525b0096` |
| v1 测试入口 | `642db7f61483e44ca7cd9cbab715c6b29a7ffd4d`，与后端提交的 `src/` 相同 |
| v2 后端与测试入口 | `80d7d351d8661af1ca5da46db172bace0cdc5e84` |
| 官方测试集 | `c1e81964c8f7813d4b4de68cc0cbc4332dca57c7` |
| REIMU | `66dcdbda8c88c769c36124c58a9d9afd25824841`，Release，默认周期权重，`--memory=256M --stack=1M` |
| Rx 构建 | Linux x86-64，GCC 13.3.0，CMake Release，目标 RV32IM/ILP32 |
| Rx 运行时 | Clang 22.1.8 通过 `config.mk` 的 `RUNTIME_BUILD` 从 `src/runtime/runtime.c` 生成 |
| Rust 参考 | `rustc 1.98.0 (88d9e12ae 2026-08-18)`，`riscv32im-unknown-none-elf`，课程参考 runtime |

RV32 v2 沿用表中的测试集、REIMU、运行参数、编译工具链和 Rust 参考数据。运行时汇编与 v1 逐字节一致。

RV32 v3 和 v4 沿用以上测量配置。v2 的 39 组周期已复跑并与归档一致，三次测量的运行时汇编逐字节一致。`mem` 是 REIMU 统计的动态访存指令数。

`rv32-v1.csv` 一行对应一组输入。Rust 参考路径使用课程模板的 `crates/rx` 和 `entry.rs`，为每个用例分别尝试 `0`、`1`、`2`、`3`、`s`、`z`。参考 crate 以 Release 和 LTO 构建，生成测试汇编时使用 fat LTO，关闭整数溢出检查并使用 `panic=abort`。全部输入输出匹配后才记录该档位的周期。各档分别通过 0、5、13、13、13、10 个用例。空单元格表示本地 REIMU 无法解析对应档位为该用例生成的汇编。六档都尝试过，13 个用例各自至少有一个有效 Rust 基准。 [逐输入数据](rv32-v1.csv) · [课程参考配置](https://github.com/ACMClassCourse-2025/rx-compiler/blob/main/config.mk)

分数按用例计算。先将每个档位对该用例所有输入的周期相加，再从有效 Rust 档位中取最小值。用它除以 Rx 在该用例上的周期和，最后对 13 个比值取几何平均。分数 `1.0` 对应该公开测试集上的 Rust 基准。这里记录的是本地模拟结果，线上评测的工具链或用例目录变化可能影响分数。

## 后续对照

按项目 README 准备 REIMU 和 Clang 22 后，从仓库根目录构建并计分。脚本运行完整优化套件，使用本次生成的周期报告。

```sh
make build
python3 benchmarks/compare.py
```

以下命令使用已归档的周期报告复算 RV32 v3 和 v4 的分数。

```sh
python3 benchmarks/compare.py benchmarks/rv32-v3/optimization-cycles.json
python3 benchmarks/compare.py benchmarks/rv32-v4/optimization-cycles.json
```

脚本检查 39 组输入是否与 v1 一致，输出逐用例周期、相对 v1 的周期变化和最后一行 `Score`。比较时保持测试集版本、REIMU、运行参数和 Rust 基准一致。

每个完成全量验证的优化里程碑在实验记录中追加一行，并保留逐输入周期。随记录附上实现提交、实验假设、相对 v1 和上一里程碑的变化、退化用例，以及正确性测试或 CI 链接。若工具链或用例目录发生变化，在新环境下重测对照版本与优化版本，并将这一轮数据另行记录。
