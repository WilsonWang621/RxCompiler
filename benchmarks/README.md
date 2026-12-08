# RV32IM 性能基准

## 实验记录

| 版本 | 测量日期 | 后端版本 | 官方优化用例 | Rx 总周期 | 本地模拟 OJ 分数 |
| --- | --- | --- | ---: | ---: | ---: |
| [RV32 v1](rv32-v1.csv) | 2026-12-08 | `95dc923` | 13/13，39/39 组输出 | 518,018,831,975 | 0.019528 |

RV32 v1 记录自研后端完成标量、控制流、调用约定和聚合值降低后的表现。此时分配器为虚拟寄存器使用栈槽，标量 SSA 提升和优化 pass 尚待实现。在这批公开用例上，当前后端与 Rust 的逐用例周期比几何平均为 **51.21×**。 [寄存器分配器](../src/codegen/register_allocator.hpp)

差距最大的三个用例可以作为后续优化的观测点。

| 用例 | RV32 v1 周期 | 最低有效 Rust 周期 | Rust 档位 | Rust / Rx |
| --- | ---: | ---: | --- | ---: |
| scalar-optimization | 45,500,839,883 | 72,606,149 | 3 | 0.001596 |
| integer-mixing | 42,400,136,828 | 115,505,377 | 2 | 0.002724 |
| loop-state-merges | 73,875,861,172 | 290,162,201 | z | 0.003928 |

## 测量环境

| 项目 | 固定条件 |
| --- | --- |
| 后端源码 | `95dc92311ff445c9abf5fe81039659ef525b0096` |
| 测试入口 | `642db7f61483e44ca7cd9cbab715c6b29a7ffd4d`，与后端提交的 `src/` 相同 |
| 官方测试集 | `c1e81964c8f7813d4b4de68cc0cbc4332dca57c7` |
| REIMU | `66dcdbda8c88c769c36124c58a9d9afd25824841`，Release，默认周期权重，`--memory=256M --stack=1M` |
| Rx 构建 | Linux x86-64，GCC 13.3.0，CMake Release，目标 RV32IM/ILP32 |
| Rx 运行时 | Clang 22.1.8 通过 `config.mk` 的 `RUNTIME_BUILD` 从 `src/runtime/runtime.c` 生成 |
| Rust 参考 | `rustc 1.98.0 (88d9e12ae 2026-08-18)`，`riscv32im-unknown-none-elf`，课程参考 runtime |

`rv32-v1.csv` 一行对应一组输入。Rust 参考路径使用课程模板的 `crates/rx` 和 `entry.rs`，为每个用例分别尝试 `0`、`1`、`2`、`3`、`s`、`z`。参考 crate 以 Release 和 LTO 构建，生成测试汇编时使用 fat LTO，关闭整数溢出检查并使用 `panic=abort`。全部输入输出匹配后才记录该档位的周期。各档分别通过 0、5、13、13、13、10 个用例。空单元格表示本地 REIMU 无法解析对应档位为该用例生成的汇编。六档都尝试过，13 个用例各自至少有一个有效 Rust 基准。 [逐输入数据](rv32-v1.csv) · [课程参考配置](https://github.com/ACMClassCourse-2025/rx-compiler/blob/main/config.mk)

分数按用例计算。先将每个档位对该用例所有输入的周期相加，再从有效 Rust 档位中取最小值。用它除以 Rx 在该用例上的周期和，最后对 13 个比值取几何平均。分数 `1.0` 对应该公开测试集上的 Rust 基准。这里记录的是本地模拟结果，线上评测的工具链或用例目录变化可能影响分数。

## 后续对照

按项目 README 准备 REIMU 和 Clang 22 后，从仓库根目录运行完整优化套件。把运行器列出的报告路径传给对照脚本。

```sh
make test STAGE=optimization FILTER=official:optimization VERBOSE=true
python3 benchmarks/compare.py target/tests/run-<id>/optimization-cycles.json
```

用实际的 `run-*` 目录名替换命令中的占位符。脚本检查 39 组输入是否与 v1 一致，输出逐用例周期、相对 v1 的周期变化和最后一行 `Score`。周期变化为负表示周期减少。比较时保持测试集版本、REIMU、运行参数和 Rust 基准一致。

每个完成全量验证的优化里程碑在实验记录中追加一行，并保留逐输入周期。随记录附上实现提交、实验假设、相对 v1 和上一里程碑的变化、退化用例，以及正确性测试或 CI 链接。若工具链或用例目录发生变化，在新环境下重测对照版本与优化版本，并将这一轮数据另行记录。
