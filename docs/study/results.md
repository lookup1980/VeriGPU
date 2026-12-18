# 前端验证结果与排错记录

> 本文保留修复前的分析，相关运行时源码链接固定到 `e394364`。问题 1 已采用[方案 C 第一阶段](kernel-arguments-stage-c.md)，当前求和示例的启动入口为 312，参数区从 128 开始。

2026-12-16 在 Linux x86-64 上复验。原始基线为 `301c7ce`，干净目录使用 `2af72b6` 的测试代码和[前端脚本](run.sh)。该次复验没有修改 `src/`、汇编器、汇编程序和黄金文件。各行计数的单位不同，有重复覆盖，不能相加作为独立测试数。

## 运行了什么

| 入口 | 实际结果 | 判据与限制 |
|---|---|---|
| [Python](../../test/py) | 56/56 | 汇编器 47 项，另 9 项仅调用 `str_to_names` 做字符串解析，没有运行时序流程 |
| [C++ 位转换](../../test/cpp/test_float_convert) | 9/9 | 原程序只打印，用 Python `struct.pack(">f", value)` 对照十进制、十六进制、二进制和往返值 |
| [Icarus 行为测试](../../test/behav/run_sv_unit_tests.sh) | 基线逐项 5/9，修订后 9/9 | 8 个独立单元脚本，另一个调用下表的除法集成程序 |
| [Verilator](../../test/behav/run_verilator_unit_tests.sh) | 核心编译通过，2/2 浮点测试 | 加法 12 次、乘法 25 次应答，开启 SV 断言，均见 `finished`，无 `fail=1` |
| [直接汇编](../../examples/direct) | Icarus 22/22，Verilator 66/66 | 22 个程序，同一程序各执行 1 次和 3 次，每次均停机且输出与仓库文件一致 |
| [C++ 单源](../../examples/cpp_single_source) | 6/6 | 编译主机与设备代码，执行 `gpu_card` 模型，再在主机检查结果 |
| [PyTorch](../../examples/pytorch) | 两个脚本退出码均为 0 | 张量创建观察到复制请求。加法仅到达未实现的启动函数，**不计作加法通过** |
| [多核实验夹具](../../test/behav/compute_unit_and_mem.sv) | 不能展开 | 依赖未接完的原型，没有在用的程序或黄金文件，详见下文 |

以上检查只回答已给输入在当前仿真环境中的表现。另做的[诊断实验](probes.md)发现了五类偏差，包括能让核停止前进的除法写零寄存器问题。

## 手写汇编的逐例结果

`asm.log` 的周期从打开核使能开始，到观察到停机为止，排除编译和装载。使用 `mem_large.sv` 的 5 拍等待配置。原驱动输出文字提到复位，实际计数以 [t_at_reset 的赋值位置](../../test/behav/core_and_mem_driver.sv#L100-L104)为准。Verilator 的三轮为初始化 0、1 和随机值，第三轮种子 42。比较内容包含输出序号、32 位位串和展示数值。

| 程序 | Icarus 周期 | Icarus 匹配 | Verilator 匹配 |
|---|---:|---:|---:|
| [calc_factorial](../../examples/direct/calc_factorial.asm) | 198 | 1/1 | 3/3 |
| [calc_primes](../../examples/direct/calc_primes.asm) | 10,120 | 1/1 | 3/3 |
| [from_clang1](../../examples/direct/from_clang1.asm) | 1,284 | 1/1 | 3/3 |
| [matrix_mul](../../examples/direct/matrix_mul.asm) | 7,784 | 1/1 | 3/3 |
| [prime_numbers_cpp](../../examples/direct/prime_numbers_cpp.asm) | 30,484 | 1/1 | 3/3 |
| [sieve_eratosthenes](../../examples/direct/sieve_eratosthenes.asm) | 6,558 | 1/1 | 3/3 |
| [simple_float_mul](../../examples/direct/simple_float_mul.asm) | 94 | 1/1 | 3/3 |
| [sum_ints](../../examples/direct/sum_ints.asm) | 264 | 1/1 | 3/3 |
| [sum_ints_from_unified_source](../../examples/direct/sum_ints_from_unified_source.asm) | 810 | 1/1 | 3/3 |
| [test_addi](../../examples/direct/test_addi.asm) | 318 | 1/1 | 3/3 |
| [test_branch](../../examples/direct/test_branch.asm) | 192 | 1/1 | 3/3 |
| [test_divu_modu_mul](../../examples/direct/test_divu_modu_mul.asm) | 966 | 1/1 | 3/3 |
| [test_float_add_mul](../../examples/direct/test_float_add_mul.asm) | 530 | 1/1 | 3/3 |
| [test_float_load_store](../../examples/direct/test_float_load_store.asm) | 126 | 1/1 | 3/3 |
| [test_li](../../examples/direct/test_li.asm) | 294 | 1/1 | 3/3 |
| [test_li_float](../../examples/direct/test_li_float.asm) | 462 | 1/1 | 3/3 |
| [test_load_store](../../examples/direct/test_load_store.asm) | 834 | 1/1 | 3/3 |
| [test_lui_auipc](../../examples/direct/test_lui_auipc.asm) | 228 | 1/1 | 3/3 |
| [test_mul](../../examples/direct/test_mul.asm) | 108 | 1/1 | 3/3 |
| [test_opimm](../../examples/direct/test_opimm.asm) | 444 | 1/1 | 3/3 |
| [test_ops](../../examples/direct/test_ops.asm) | 444 | 1/1 | 3/3 |
| [test_out](../../examples/direct/test_out.asm) | 498 | 1/1 | 3/3 |
| 合计 | 63,040 | 22/22 | 66/66 |

## 单元及单源的观测值

Icarus 的 `sv.log` 中，浮点加、乘、转换辅助函数分别检查 12、23、18 组。分块加减法各 6、5 组，乘法 11 组，除法器 9 组（含两组除零），小存储器 8 写 11 读，每次确认均为 5 拍。集成脚本另跑 `test_divu_modu_mul`，复用了该程序的 16 行期望输出。浮点单元使用项目的 [reals_near](../../test/lib/float_test_funcs.sv#L3-L80)，按数值量级缩放后比较，不保证末位完全一致。

| 单源程序 | 已核对的结果 |
|---|---|
| `data_transfer` | 回读 3、1、7、9、11 |
| `sum_ints` | 同一组参数连续十次返回 31，变更参数另见反例 |
| `mul_ints` | 2079 |
| `sum_floats` | 与 115.8003 的绝对误差小于 0.0002，默认打印为 115.8 |
| `mul_floats` | 与 3.5721 的绝对误差小于 0.0002 |
| `matrix_mul` | 2×3 与 3×4 相乘。第一行为 22.436、127.366、28.95、−98.32，第二行为 33.43、13.86、51.17、−7.08。8 项各自误差均小于 0.0002 |

## 原始失败、处置和复查

| 问题 | 证据与解决办法 |
|---|---|
| 主机缺少仿真器和对应版本的 LLVM，无法使用 sudo | 用已有的 rootless Podman 复用项目 CI 镜像。镜像自带专用 `llc-zfinx`，缺 pytest，单独安装到构建目录。镜像摘要与版本见[复现说明](README.md) |
| Git 未设置作者 | 提交时通过 `git -c user.name=Codex -c user.email=codex@localhost commit` 指定作者，未改全局配置 |
| CI 的 SV 聚合脚本只调用五项，还会掩盖编译失败 | 基线逐条执行才看到四项失败。现在枚举九项，启用 `pipefail`、临时独立日志和错误标记检查。分块加减用例改为打印实际任务输入，避免调试时看到无关的 X |
| 浮点加法及辅助函数找不到文件或 `data_width` | 两个入口修正目录并加入 `src/const.sv`。加法夹具原来递归实例化自身，改为实例化实际加法器 |
| 除法集成脚本仍引用旧的 `comp`、`proc` 与 `examples/test_divu_modu.asm` | 历史提交 `8d629a0` 扩展并重命名程序，`0dd4ea9` 移入 direct。现在使用当前 `core_and_mem` 行为路径及配套黄金文件 |
| 延迟存储器模块已迁移 | 将原向量接到 `global_mem_controller.core1_*`，关闭未用的控制器端口。读请求接收后撤销，检查 ack，并改用能计到 1000 的计数器。保留了非对齐同字访问检查 |
| 第一次 Verilator 批跑在 `calc_primes` 没有输出 | 当时并行的 C++ 运行时也写入 [build/prog.hex](https://github.com/lookup1980/VeriGPU/blob/e3943644385f99343a572008af6466a7d0252424/src/gpu_runtime/kernel_launch.cpp#L149-L171)，现场文件以栈初始化而非素数程序开头。改为单目录串行，连续复验 66 次比对成功。并行必须连构建目录一起隔离 |
| 仿真退出异常或输出缺轮也可能通过 | `run.py` 改为检查子进程退出码、运行轮数、逐轮完整输出及未知主操作码的提示。两种驱动均要求停机。现已不依赖 `/tmp/out.txt`。未知指令的识别依赖当前 RTL 的打印内容 |
| 浮点检查原先可能漏错 | 三个单源程序的 Clang 警告指出调用了整数 `abs`，改为 `std::fabs`，保持 0.0002 阈值不变。Verilator 驱动将按位取反改为逻辑非 |

**失败路径也做了验证。** 在一次性副本中，把 `calc_factorial` 的最终停机分别换成原地跳转和 `word 0`，另保留正常停机但提供错误参考值。两个仿真器都分别拒绝了超时、未知操作码和输出不匹配。再删除 Verilator 第三轮，驱动报告只收到两轮。强制浮点加法夹具 `fail=1` 以及把求和参考值增加 0.5，修订后的两个断言都触发了。上述故障注入未进入正式用例。

## 留给评审的边界

- **HIP** 使用 [run-hip.sh](run-hip.sh) 在临时目录把 PyTorch 自带的三个运行库链接到本次编译的 VeriGPU 库。两次独立脚本执行均观察到 `hipMalloc size=2097152` 和向 128 地址复制 12 字节的请求。张量示例没有回读断言。加法发出一个块、每块 256 线程的启动调用，[hipLaunchKernel](../../src/gpu_runtime/hip_api.cpp#L116-L126)仅打印且未返回声明的状态码。要完成真正的加法需要设备代码和启动路径，超出本次验证范围。
- **多核夹具** 在单核 Icarus 编译列表中以 `prot/compute_unit/compute_unit.sv`、`test/behav/compute_unit_and_mem{,_driver}.sv` 替换单核夹具，选择 `-tnull -s compute_unit_and_mem_driver`。原型第 34 行端口列表末尾有多余逗号。仅在临时副本删除该逗号后，仍缺少七个 `mem_*` 端口，且核心间仲裁、统一停机未完成。没有用单核替代它来报通过。
- **其他警告** Icarus 提示短程序未填满 256 字的装载缓冲区、部分任务声明空端口和时间单位缺省。设备转换阶段提示忽略 `sm_35`，LLVM 14 还报告指针 API 弃用。现有用例的输出及停机检查均成功。没有据此推断更长程序、其他 LLVM 版本或其他 ISA 输入也能工作。
