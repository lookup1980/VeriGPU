# 问题 1 修复记录 · 单核固定参数区

2026-12-17，基线 `e394364`，实现 `e7a0f72`，边界校验与回归入口 `5a2b2d7`。对应[方案 C 第一阶段](kernel-arguments.md)。仅修改 C++ 运行时、宿主 IR 改写器、测试及文档。沿用现有控制器、核心、汇编器和设备函数调用约定。

**结论。** 同一求和内核先传 5、再传 2，旧版本输出 31、31。新版本输出 31、4。第二次进入设备函数时 `x11=2`，只读前两个输入，并将 4 写入原输出位置。两次启动共上传一份程序，第二次仅为实参更新 12 字节。常规前端回归在干净的 `5a2b2d7` 快照上全部通过。

## 1. 实现路径

| 位置 | 具体变化 |
|---|---|
| [IR 改写器](../../src/gpu_runtime/patch_hostside.cpp#L490-L550) | 检查 `cudaSetupArgument` 的载入位置和大小，按序核对宿主启动桩、收集到的值和设备模块中的真实函数签名。上限为八个单字，支持 32 位整数、单精度标量和可支持的设备指针。拒绝按值结构体和未支持的多字类型 |
| [内存布局](../../src/gpu_runtime/kernel_abi.h)及[分配器](../../src/gpu_runtime/gpu_runtime.cpp#L49-L115) | 保留 `[0,128)`，八个参数槽占 `[128,160)`，栈占 `[160,288)`。首个用户分配从 288 起。现有 API 没有单块释放，按字对齐顺序分配，单独记录用户请求的有效范围。程序、保留区和对齐补齐的字节不能作为用户缓冲区传入 |
| [参数收集](../../src/gpu_runtime/kernel_launch.cpp#L183-L211)及[浮点打包](../../src/gpu_runtime/launch_args.h#L138-L144) | 配置新函数时清空旧列表，保留本轮 grid、block。非空指针在缩窄前须落入当前上下文的用户分配内。浮点按位复制，保留 `1.5f` 和 `-0.0f` 的位模式 |
| [程序装载和启动](../../src/gpu_runtime/kernel_launch.cpp#L213-L261) | `kernelGo` 取得本轮快照。缓存键包括函数名、设备汇编文本、实参类型序列。首次把 `lw`、设置栈、调用、停机和函数体整体汇编，重定位到实际入口，核对长度后上传。每次只复制本次参数字，零参数跳过复制。调用 `gpuLaunchKernel(entry, 0, nullptr)`，等待完成后复用参数区 |
| [上下文销毁](../../src/gpu_runtime/gpu_runtime.cpp#L67-L73)及[读回](../../src/gpu_runtime/gpu_runtime.cpp#L141-L171) | 销毁时清空缓存、启动状态和用户分配记录。读回等待从本次接收开始计时，每收到一个字重置计时，长时间无进展则显式报错，避免把旧宿主变量当成本轮结果 |

程序缓存按上下文使用。当前仅支持串行调用，调用者不能并发改写同一参数区。指针检查只证明起始地址落在允许范围内，不检查内核之后的每次解引用。零指针可以作为值传入。固定栈仍是 128 字节。未增加线程调度、硬件预装、并发队列或新指令。

## 2. 如何确认是设备执行正确

使用[原求和探针](probes.md)的两轮输入，独立构建后仅在临时副本的 C++ 仿真驱动中观察 Verilator 模型。下表为 `5a2b2d7` 的采样值。地址属于单独的 `sum_ints.cpp`，包含多个函数的新用例有不同的程序长度。

| 观测点 | 第一次启动 | 第二次启动 |
|---|---|---|
| 输入与输出 | 输入从 288 开始，输出地址 308 | 相同 |
| 程序写事务 | 312 起共 42 个字，与 `prog.hex` 逐字一致 | 0 个字 |
| 参数写事务，地址 128、132、136 | 288、5、308 | 288、2、308 |
| `KERNEL_LAUNCH` 的入口、附加字数 | 312、0 | 312、0 |
| 首次进入 PC 344 的 `a0/a1/a2` | 288、5、308 | 288、2、308 |
| 此时 `sp` 和原输出 | 288、999 | 288、999 |
| 设备读输入 | 3、1、7、9、11 | 3、1 |
| 设备对 308 的写入 | 31 | 4 |
| 读回应答及宿主打印 | 31 | 4 |

其中程序前四个字为 `08002503 08402583 08802603 12000113`，依次装载三个参数和栈顶。控制器命令中的 0 表示不携带实参负载。表中第二轮仍有哨兵写入和结果读回，二者是测试本身的流量。

## 3. 回归结果与排错

[新增单源用例](../../examples/cpp_single_source/kernel_args.cpp)在旧实现上第二次调用报告 `expected 0x4 got 0x1f`。同一份用例在新实现上报告 `kernel_args PASS`。每次写入并回读哨兵，宿主接收区以期望值的按位取反初始化。先分别只改变长度、输入地址、输出地址，再交替运行 32 轮，核对选中和未选中的输出。最后切换到八参数、零参数内核，返回已缓存的求和内核，销毁并重新创建上下文。

| 检查 | 结果 |
|---|---|
| [常规回归](run.sh)，干净快照，种子 42 | `PASS all (Verilator seed 42)`。56 个 Python 用例、9 个 C++ 浮点转换向量、9 个 Icarus 脚本、Verilator 核编译和 2 个浮点测试通过 |
| 22 个直接汇编程序 | Icarus 比对 22 次，Verilator 比对 66 次，合计 88 次通过 |
| 单源 C++ | 原有 6 个和新增 1 个通过，原 `sum_ints` 的 10 次读回均为 31 |
| 八参数回写 | 包括输出指针、`0x7ff`、`0x800`、`0xffffffff`、两个不同字型和两个浮点数。末两字为 `0x3fc00000`、`0x80000000` |
| [运行时边界](../../test/cpp/test_kernel_args/check_runtime.cpp) | 验证有效内部地址、空指针、保留区、填充区、带高位的伪地址、销毁后的旧地址和第九个参数。拒绝启动后参数区哨兵不变。另用零参数程序实际写回 7、7、11，覆盖缓存命中和同名不同代码 |
| [签名负例](../../test/cpp/test_kernel_args/run.sh) | 由 Clang 分别生成宿主和设备 IR。九参数、`long long`、`double` 按预期在改写器被拒绝，脚本匹配指定错误，其他编译错误不会算通过 |
| 独立 HIP 兼容性检查，`e7a0f72` | [两个示例](run-hip.sh)均向 288 复制 12 字节。加法仅到达原有 `hipLaunchKernel` 桩，未验证加法计算 |

复查中发现的两个边界问题已在 `5a2b2d7` 处理。

- LLVM 在宿主和设备模块中可能给同名结构体分配不同类型身份。现在按普通指针及地址空间核对跨模块的传参方式，宿主内部仍严格匹配载入类型。八参数测试使用命名结构体指针覆盖此情况。
- 若将原有 5,000,000 仿真时间单位限制施加到整个复制，大块数据即使一直有应答也可能失败。改为限制连续没有应答的时长。另在临时用例中向 2 MiB 分配写入 524,288 个递增的 32 位整数，完整读回逐字比较通过。

## 4. 复现

使用[环境说明](README.md)中的固定镜像、rootless Podman 和工具链。从仓库根目录执行。全量脚本包括本次所有常规新增用例，逐项日志位于快照内的 `build/study/logs/`。HIP 较大且独立，可在已构建运行库的目录中另跑。

```bash
set -eo pipefail
mkdir -p build/study
d=$(mktemp -d "$PWD/build/study/stage-c.XXXXXX")
git archive 5a2b2d7 | tar -xf - -C "$d"
(cd "$d" && bash docs/study/run.sh)
grep 'PASS' "$d"/build/study/logs/{kernel-guards,cpp-kernel_args}.log
# 仅需运行时和新增测试时可改用 bash docs/study/run.sh cpp
# 可选的兼容性检查使用 bash docs/study/run-hip.sh
```

**旧版本对照。** 在另一空目录展开 `git archive e394364`，只将新版本的 `examples/cpp_single_source/kernel_args.cpp` 复制到对应位置。运行 `bash docs/study/run.sh cpp`，预期停在 `cpp-kernel_args.log` 的第二次求和，报告 4 与 31 不符。不要混用不同版本的运行库和 IR 改写器。

### 可选的设备侧复核

下面脚本在独立快照里给 `tick()` 的低电平求值之后加入采样，仅读取 Verilator 4.218 生成的内部信号。无需修改 RTL 或工作区源码。`COMMAND` 依次记录指令号、地址、计数。指令号 1、2、3 分别代表向设备写入、从设备读回、启动。时间使用模拟器的 `sim_time`，每个 `tick` 递增 10。只针对上述两轮求和布局。

```bash
set -eo pipefail
mkdir -p build/study
trace=$(mktemp -d "$PWD/build/study/trace-c.XXXXXX")
git archive 5a2b2d7 | tar -xf - -C "$trace"
cd "$trace"
cat > trace.inc <<'SAMPLER'
#define DIE(x) dut->rootp->gpu_card__DOT__gpu_die___DOT__##x
#define CTRL(x) DIE(gpu_controller___DOT__##x)
#define MEM(x) DIE(global_mem_controller___DOT__##x)
    static uint32_t prevPc;
    if (dut->rst) {
        const uint32_t pc = DIE(core1__DOT__pc);
        const auto &regs = DIE(core1__DOT__regs);
        if (DIE(contr_mem_wr_en))
            printf("TRACE %llu HOST_WRITE %u %u\n", (unsigned long long)sim_time, DIE(contr_mem_wr_addr), DIE(contr_mem_wr_data));
        if (CTRL(state) == 1 && CTRL(param_pos) == 1)
            printf("TRACE %llu COMMAND %u %u %u\n", (unsigned long long)sim_time, CTRL(instr), CTRL(params)[0], dut->cpu_in_data);
        if (pc == 344 && pc != prevPc)
            printf("TRACE %llu ENTRY %u %u %u %u sp=%u prev_out=%u\n", (unsigned long long)sim_time, pc, regs[10], regs[11], regs[12], regs[2], MEM(mem)[308/4]);
        prevPc = pc;
        if (MEM(n_write_now) && MEM(n_received_addr) == 308)
            printf("TRACE %llu DEVICE_WRITE %u %u\n", (unsigned long long)sim_time, MEM(n_received_addr), MEM(n_received_data));
        if (MEM(n_read_now) && MEM(n_received_addr) >= 288 && MEM(n_received_addr) < 308)
            printf("TRACE %llu DEVICE_READ %u %u\n", (unsigned long long)sim_time, MEM(n_received_addr), MEM(mem)[MEM(n_received_addr)/4]);
        if (dut->cpu_out_ack)
            printf("TRACE %llu ACK %u %u\n", (unsigned long long)sim_time, CTRL(instr), dut->cpu_out_data);
    }
#undef MEM
#undef CTRL
#undef DIE
SAMPLER
sed -i '/#include "gpu_card.h"/a#include "gpu_card___024root.h"
 /dut->clk = 0;/,/dut->clk = 1;/ { /dut->eval();/r trace.inc
 }' src/gpu_runtime/gpu_runtime.cpp
sed -i -e 's/i < 10/i < 2/' \
    -e '/\/\/ launch the kernel/a\        numValues = i == 0 ? 5 : 2;\n        uint32_t sentinel = 999;\n        gpuCopyToDevice(ptrGpuOut, \&sentinel, 4);' \
    -e 's/returnValue == 31/returnValue == (i == 0 ? 31 : 4)/' examples/cpp_single_source/sum_ints.cpp
image=docker.io/hughperkins/chip_design@sha256:0446de60be1f68881358a3962512698d1e407fa77b48a6b8971ae73f7b14fdee
podman run --rm -i --network=none --ulimit core=0:0 -e VERIGPU_SEED=42 \
  -v "$PWD:/work" -w /work "$image" bash -se <<'PROBES'
timeout 300 bash src/gpu_runtime/build-cmake.sh > build.log 2>&1
timeout 60 bash examples/cpp_single_source/run.sh sum_ints > relaunch.log 2>&1
grep -E 'TRACE|sum_ints.cpp returned result' relaunch.log
PROBES
```

复核 `relaunch.log` 中的 `ENTRY`、`DEVICE_READ`、`DEVICE_WRITE` 和 `ACK`，与第 2 节逐行对照。`HOST_WRITE` 中地址 312 及以上仅应出现连续 42 个字，地址 128 至 136 共出现六个字。本次测试未触及另外四个评审问题，也未运行综合或其他后端步骤。
