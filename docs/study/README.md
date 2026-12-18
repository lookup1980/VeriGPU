# VeriGPU 前端研究与复现

**当前可以从单源 C++ 一直跑到单核 RTL，再由宿主读回结果。** 仓库没有提供独立手写的 C 指令级参考模型。这里跑通的 C++ 模型由 Verilator 从 RTL 生成，手写运行库负责驱动。Icarus 使用同一份设计，两个仿真器结果一致不能替代独立的指令语义验证。

| 想了解什么 | 入口 |
|---|---|
| 从全局架构读到模块和时钟 | [沿一次求和跟踪编译、控制器、单核和存储](architecture.md) |
| 特点、值得借鉴的做法、改进优先级与取舍 | [设计评审](design-review.md) |
| 自带测试逐例结果、原始失败和解决方法 | [验证结果与排错记录](results.md) |
| 五个问题分别如何触发、影响谁、如何修复和验收 | [五个前端问题逐项评审](five-issues.md) |
| 问题 1 修复后的地址布局、测试和设备跟踪 | [方案 C 第一阶段实现与验证](kernel-arguments-stage-c.md) |
| 问题 1 的完整传参路径、B/C 设计和实际 GPU 对照 | [Kernel 参数传递专题](kernel-arguments.md) |
| 为什么已有示例通过仍会算错或卡住 | [五类偏差的最小复现实验](probes.md) |

## 从新检出开始

在 Linux x86-64 上准备 Git、Bash 和可用的 rootless Podman。首次运行要能访问 Docker Hub 与 PyPI。脚本用容器内的工具链，构建和日志保留在检出目录。示例构建脚本会重建同名的 `build/<示例>`，建议从干净目录执行。

```bash
git clone -b codex/verigpu-frontend-study https://github.com/lookup1980/VeriGPU.git
cd VeriGPU
bash docs/study/run.sh
```

看到 `PASS all (Verilator seed 42)` 表示常规前端回归通过。复验包括 56 个 Python 用例、9 个 C++ 位转换向量、9 个 Icarus 脚本、Verilator 核编译及两个浮点测试、22 个汇编程序的 88 次输出比对，以及 7 个单源示例和参数边界检查。大体积的 HIP 实验和预期暴露问题的诊断单独执行。

```bash
# 另需 curl、unzip、sha256sum、PyTorch 下载站及约 10 GiB 临时空间
bash docs/study/run-hip.sh
```

HIP 脚本依赖前一阶段生成的 `build/runtime-linux/libverigpu_runtime.so`。下载约 1.4 GB 的历史版本 wheel，校验 SHA-256，解压后仅在临时目录替换库链接，退出时清理。**两个 Python 进程都运行到了预期 API，但加法内核没有执行。** 详见[证据](results.md)。主机已有的 Python 和 PyTorch 不受影响。

## 断点与单例

全量脚本遇错会停下并输出日志尾部。根据最后打印的文件名和下表重跑对应组，无需重做其他组。构建与执行命令设 300 秒外层超时，HIP 单次执行 45 秒。退出码 124 表示超时，需要结合最后一条日志排查。

| 命令 | 内部入口 | `build/study/logs/` 下的主要日志 |
|---|---|---|
| `bash docs/study/run.sh py` | `python -m pytest -v test/py` | `pytest.log` |
| `bash docs/study/run.sh sv` | `test/behav/run_sv_unit_tests.sh`、`run_examples.sh` | `sv.log`、`asm.log` |
| `bash docs/study/run.sh verilator` | `test/behav/run_verilator_unit_tests.sh`、`run_examples_verilator.sh` | `vtor.log`、`asm-vtor.log` |
| `bash docs/study/run.sh cpp` | 位转换、`src/gpu_runtime/build-cmake.sh`、参数校验、逐个运行 `examples/cpp_single_source/run.sh` | `float-*.log`、`runtime.log`、`kernel-guards.log`、`cpp-*.log` |
| `bash docs/study/run-hip.sh` | 两个 `examples/pytorch/test_*.py` | 单独保存在 `build/study/hip/test_*.log` |

用 `VERIGPU_SEED=123 bash docs/study/run.sh verilator` 更换 Verilator 单元测试和直接汇编随机初始化的种子。单源示例沿用项目自己的启动脚本，运行库未显式调用 `Verilated::commandArgs`，不能假设它应用了相同的随机配置。

要单独重跑一条汇编或一个已构建运行库的 C++ 示例，可使用同一镜像和挂载路径。以下三条在容器里依次执行。

```bash
image=docker.io/hughperkins/chip_design@sha256:0446de60be1f68881358a3962512698d1e407fa77b48a6b8971ae73f7b14fdee
podman run --rm --network=none -v "$PWD:/work" -w /work -e VERIGPU_SEED=42 "$image" bash -ec '
    python run.py --name test_divu_modu_mul
    python run.py --verilator --name test_divu_modu_mul
    timeout 300 bash examples/cpp_single_source/run.sh sum_ints
'
```

同一目录只运行一个组。汇编和 C++ 运行时共用 `build/prog.hex`，Icarus 还共用 `a.out`。需要并行时用不同检出目录，不要只分开容器。CMake 缓存含绝对路径，每次都将仓库挂载到 `/work`。如需查单源编译产物，可查看 `build/sum_ints/` 下的主机 IR、设备 IR 和设备汇编。根目录 `build/prog.asm`、`build/prog.hex` 仅反映最后一次相关运行。

## 版本和验证边界

| 项目 | 本次环境 |
|---|---|
| 宿主 | Ubuntu 26.04.1 LTS，x86-64，Podman 5.7.0 |
| 镜像 | [原有 CI 配置](../../.circleci/config.yml)使用的 `hughperkins/chip_design`，固定为上方 digest。Ubuntu 20.04.4，Python 3.8.10 |
| 编译与仿真 | CMake 3.16.3、G++ 9.4.0、Icarus Verilog 11.0、Verilator 4.218 |
| LLVM | Clang/LLVM 14.0.1，设备端 `/usr/local/bin/llc-zfinx` 为 LLVM 15.0.0git，SHA-256 为 `5261ae83760fac2ea26f503aa510069c653ac23a551bf701a0302368055a59f1` |
| Python | pytest 8.3.5 及依赖锁定在 [run.sh](run.sh)，安装到 `build/study/py` |
| 独立 HIP 实验 | PyTorch 1.11.0+rocm4.5.2，`torch.version.hip` 报 4.4.21432-f9dccde4，NumPy 1.23.5、typing-extensions 4.4.0 |

以 `301c7ce` 为研究基线。恢复点依次为 `5416e74` 修复四个行为测试入口，`2af72b6` 加强失败判定，`8239ffd` 归档架构和评审。已从干净快照复验常规前端与 HIP 路径，并在隔离副本复现五项偏差。问题 1 在 `e7a0f72` 改用单核固定参数区，`5a2b2d7` 补齐边界验证并通过干净快照回归。问题 2 至 5 保留原状。

范围按 [test 目录说明](../../test/README.md)、[examples](../../examples/README.md) 和 CI 的前端任务确定。略过 `cicd` 外层的 Yosys 版本探测，直接执行相应行为入口。未跑综合、门级仿真、静态时序或布局布线。周期来自行为仿真输出。明确停用的 [old](../../test/old/README.md)、[原型](../../prot/README.md)、第三方自测、未启用的 `.asm_` 文件与 Markdown 链接检查不计入产品回归。多核夹具额外做了编译诊断，未扩展到实现多核功能。
