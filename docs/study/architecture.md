# VeriGPU 的一条计算路径，从 C++ 调用到单核写回

> 本文保留修复前的分析，相关运行时源码链接固定到 `e394364`。问题 1 已采用[方案 C 第一阶段](kernel-arguments-stage-c.md)，当前求和示例的启动入口为 312，参数区从 128 开始。

**先看一次求和。** [sum_ints.cpp](../../examples/cpp_single_source/sum_ints.cpp#L5-L36) 把 3、1、7、9、11 送到模拟显存，启动一个 kernel（设备函数），再从输出地址读一个字，断言它等于 31。五个数由一个核在循环里逐个累加。跟踪输入地址、程序入口和完成信号，就能看清软件与硬件如何配合。

本文依据提交 `301c7ce` 的源码和[本次前端研究](README.md)留下的日志及编译产物。文中分别标注了日志观测和按源码推算的结果。先读第 1 节看系统边界，第 2–4 节跟一次调用，第 5–6 节深入执行单元与存储。

## 1. 哪些部分真正连在一起

[项目愿景](../../README.md#L3-L15) 面向机器学习训练和 ASIC 实现。当前实现的是一个由宿主程序驱动的单核 RTL（寄存器传输级）仿真系统。宿主负责准备数据与程序，控制器负责切换工作阶段，核执行指令，模拟全局内存保存程序、栈和数据。

```mermaid
flowchart TB
    H["宿主应用 + C++ runtime"]
    subgraph V["Verilator 生成的 gpu_card 模型"]
        subgraph D["gpu_die"]
            G["gpu_controller"]
            C["core1 · 单个 32 位核"]
            M["global_mem_controller · 内含 mem 数组"]
            G -->|"设置 PC、使能、清理"| C
            C -->|"core_halt"| G
            G <-->|"装入代码与数据、读回"| M
            C <-->|"取指、LW、SW"| M
        end
    end
    H -->|"cpu_recv_instr / cpu_in_data"| G
    G -->|"cpu_out_ack / cpu_out_data"| H
```

图中省略时钟、复位和调试输出。核对实例比看模块名更可靠。[gpu_card.sv 第 18–33 行](../../src/gpu_card.sv#L18-L33) 只实例化 `gpu_die`，外置全局内存仍是注释。[gpu_die.sv 第 54–127 行](../../src/gpu_die.sv#L54-L127) 连接一个存储控制器、一个 `core core1` 和一个 GPU 控制器。两条访问内存的路径最终落在同一数组。

| 看到的概念 | 当前能从源码确认的能力 | 仍需区分的目标 |
|---|---|---|
| GPU 并行 | `cudaConfigureCall` 记录 grid、block，拒绝非零动态共享内存。`kernelGo` 计算尺寸后只调用一次 `gpuLaunchKernel`，没有向 RTL 下发线程坐标。[配置](https://github.com/lookup1980/VeriGPU/blob/e3943644385f99343a572008af6466a7d0252424/src/gpu_runtime/kernel_launch.cpp#L96-L131) · [启动](https://github.com/lookup1980/VeriGPU/blob/e3943644385f99343a572008af6466a7d0252424/src/gpu_runtime/kernel_launch.cpp#L474-L490) | 多核、SIMT、指令并行和缓存不能由 `<<<...>>>` 推出。参见[规划表](../planning.md#L9-L25)。 |
| 浮点计算 | [浮点参数](../../src/float/float_params.sv#L1-L3) 是 1 位符号、8 位指数、23 位尾数域，共 32 位。核接入[加法和乘法单元](../../src/core.sv#L130-L168)。 | README 中的 BF16 和更多数学函数属于愿景。位宽也不能证明 IEEE 754 全面兼容。 |
| HIP 与 PyTorch | [hip_api.cpp](../../src/gpu_runtime/hip_api.cpp#L72-L85) 将分配和一条复制路径转给 runtime，复制始终调用 `gpuCopyToDevice`。[hipLaunchKernel](../../src/gpu_runtime/hip_api.cpp#L116-L132) 只打印信息，未返回声明的错误码。 | [PyTorch 示例说明](../../examples/pytorch/README.md#L9-L11) 把张量创建和加法分开列出。下文的单源启动走项目自有 runtime。 |

本次两个 PyTorch 示例的日志都出现了到设备地址 128 的 12 字节复制请求。[加法示例](../../examples/pytorch/test_add.py#L5-L9)还触发了 `hipLaunchKernel`，打印的配置为 1 个块、每块 256 个线程。该函数未把命令送入 RTL，示例也未检查结果，因此无法据此声称执行了 256 个线程或完成加法。原始观测见本地 `build/study/hip/test_create_tensor.log` 和 `build/study/hip/test_add.log`。

### C model 在哪一层

在这条链路中，会运行在 CPU 上的代码有三种角色。

- **手写宿主程序和驱动。** `gpu_runtime.cpp` 分配地址、驱动端口和时钟。`gpuCreateContext` 创建 `new gpu_card`，先将低有效的 `rst` 拉低，再释放。`tick()` 先置 `clk=0` 再置 `clk=1`，各调用一次 `eval()`。[源码第 25–65 行](https://github.com/lookup1980/VeriGPU/blob/e3943644385f99343a572008af6466a7d0252424/src/gpu_runtime/gpu_runtime.cpp#L25-L65)
- **由 RTL 生成的 C++ 仿真模型。** [CMake 第 34–67 行](../../src/gpu_runtime/CMakeLists.txt#L34-L67) 把 SystemVerilog 交给 `verilate`，顶层与前缀都选 `gpu_card`，生成的模型与手写驱动进入同一个共享库。核的 PC、寄存器和握手行为仍由 RTL 定义。
- **结果依据。** 示例中的 `assert(returnValue == 31)` 是应用级检查。这里没有接入另一份独立手写、逐指令执行并与 RTL 对拍的 C 参考模型。用 Verilator 执行 RTL 和用独立模型判断指令语义是否正确，是两种不同的验证工作。

## 2. 同一份源文件如何进入两个执行环境

[示例脚本第 85–129 行](../../examples/cpp_single_source/run.sh#L85-L129) 分别为宿主和设备编译同一份 C++，两边都先生成 LLVM 中间表示（IR）。宿主侧最终得到可执行文件，设备侧先停在汇编文本。要到运行时知道显存地址之后，才能确定设备程序在内存中的最终布局。

```mermaid
flowchart TB
    S["sum_ints.cpp"] -->|"clang++ --cuda-host-only"| H["hostraw.ll"]
    S -->|"clang++ --cuda-device-only"| D["device.ll"]
    D -->|"llc-zfinx"| A["device.s"]
    H --> P["patch_hostside"]
    D --> P
    A --> P
    P --> L["hostpatched.ll"]
    L -->|"llc + g++，链接 libverigpu_runtime"| E["宿主可执行文件"]
    E -->|"运行时调用 kernelGo"| G["汇编并装入设备程序"]
```

1. **生成设备汇编。** 脚本给 `llc-zfinx` 指定 `--march=riscv32 -mattr=+m,+zfinx`。这与核中整数和浮点复用同一组寄存器的设计对应。Linux 脚本明确指向特定的 [llc-zfinx 路径](../../examples/cpp_single_source/run.sh#L42-L54)，不能从编译参数推断核支持这些扩展的全部指令。
2. **改写宿主启动代码。** [patch_hostside.cpp 第 768–789 行](https://github.com/lookup1980/VeriGPU/blob/e3943644385f99343a572008af6466a7d0252424/src/gpu_runtime/patch_hostside.cpp#L768-L789) 将 `device.s` 存入宿主 LLVM 模块的全局变量。[第 625–680 行](https://github.com/lookup1980/VeriGPU/blob/e3943644385f99343a572008af6466a7d0252424/src/gpu_runtime/patch_hostside.cpp#L625-L680) 把启动改写成 `configureKernel(名字, 汇编文本)`、逐项 `setKernelArg…`、`kernelGo()`。所以宿主进程能直接取到设备汇编。
3. **首次装入。** [kernelGo](https://github.com/lookup1980/VeriGPU/blob/e3943644385f99343a572008af6466a7d0252424/src/gpu_runtime/kernel_launch.cpp#L403-L469) 为栈申请空间，构造参数指令和启动代码。先以偏移 0 汇编启动代码及函数体来估算大小，再申请代码空间，按实际位置重新汇编。它把参数指令拼在最前面，用与上传数据相同的 `gpuCopyToDevice` 上传，然后按核函数名缓存入口。
4. **汇编器的接口。** [assemble](https://github.com/lookup1980/VeriGPU/blob/e3943644385f99343a572008af6466a7d0252424/src/gpu_runtime/kernel_launch.cpp#L135-L189) 写出 `build/prog.asm`，调用 Python 汇编器并传入 `--offset`，再把 `build/prog.hex` 逐字读回。`offset` 参与[标签绝对地址](../../verigpu/assembler.py#L527-L533)与[跳转位移](../../verigpu/assembler.py#L749-L762)的计算。

## 3. 手算首次 sum_ints 启动

**日志观测。** 本地 `build/study/logs/cpp-sum_ints.log` 第 50–67 行依次记录了 20、4、128、180 字节的分配请求，以及十次 `sum_ints.cpp returned result 31`。在 `build/sum_ints/sum_ints-hostpatched.ll` 第 82–88 行可以看到两个指针参数之间夹着一个整数参数，随后调用 `kernelGo`。

**地址推算。** 新进程第一次创建上下文，按 [main 的顺序](../../examples/cpp_single_source/sum_ints.cpp#L19-L36) 分配。宿主跳过前 128 字节，按请求字节数拆分空闲区，返回的是转换成 `void *` 的设备字节地址。宿主应把它交给复制和启动函数。[分配器第 62–116 行](https://github.com/lookup1980/VeriGPU/blob/e3943644385f99343a572008af6466a7d0252424/src/gpu_runtime/gpu_runtime.cpp#L62-L116)

| 字节地址，右端不含 | 内容 | 推导 |
|---|---|---|
| `[128,148)` | 输入 3、1、7、9、11 | 5 × 4 字节 |
| `[148,152)` | 输出一个字 | 1 × 4 字节 |
| `[152,280)` | 栈，初始 `sp=280` | [stackSize 为 128](https://github.com/lookup1980/VeriGPU/blob/e3943644385f99343a572008af6466a7d0252424/src/gpu_runtime/kernel_launch.h#L26) |
| `[280,304)` | 依次装入 `a0=128`、`a1=5`、`a2=148` | 每个参数两条 4 字节指令 |
| `[304,324)` | `li sp,280`、`jal x1,核函数`、`halt` | 第二次汇编偏移为 280 + 24。[li 展开](../../verigpu/assembler.py#L284-L314)后这三行共 1 + 1 + 3 条指令 |
| `[324,460)` | `_Z8sum_intsPjjS_` 函数体 | 本次 `build/sum_ints/sum_ints-device.s` 第 8–47 行中有 34 条指令。代码合计 24 + 20 + 136 = 180 字节 |

**为什么启动地址是 280，而函数体在更后面？** [uint32_to_li](https://github.com/lookup1980/VeriGPU/blob/e3943644385f99343a572008af6466a7d0252424/src/gpu_runtime/kernel_launch.cpp#L191-L220) 把第 i 个参数编码成写 `x(10+i)` 的 `LUI + ADDI`，即使数字很小也固定两条。先执行这段代码，进入函数时才有参数。接着 `jal` 将返回地址留在 `x1`，函数结束时 [ret 展开为 jalr](../../verigpu/assembler.py#L515-L517)，回到启动代码的 `halt`。

例如，第二个实参 5 对应索引 1。按上述编码函数推算，地址 288 处是 `lui x11,0`（`0x000005b7`），292 处是 `addi x11,x11,5`（`0x00558593`）。这两条由 C++ 直接写入 `paramsCode`，核对装载内容要看[拼好的 combinedCode](https://github.com/lookup1980/VeriGPU/blob/e3943644385f99343a572008af6466a7d0252424/src/gpu_runtime/kernel_launch.cpp#L462-L467)，单独打开 `prog.hex` 会漏掉它们。

循环按 `128 + 4*i` 读输入，累加值依次为 3、4、11、20、31，最后向地址 148 写 31。宿主等到完成信号后发起另一次读回，才取得这个值。可用[仓库中的另一份求和汇编](../../examples/direct/sum_ints_from_unified_source.asm#L73-L100)对照 `bgeu`、`slli`、`lw`、`add`、`sw` 和 `ret`。那份文件使用[单独的栈和三项输入](../../examples/direct/sum_ints_from_unified_source.asm#L26-L52)，预期 26，不能当作本次编译产物。

## 4. 控制器协议如何把宿主和核接起来

**两套指令必须分开看。** 宿主在 `cpu_recv_instr` 上发一个控制器命令，用 `cpu_in_data` 逐拍送 32 位字。内核的机器指令则放在显存里，由核按 PC 取回。控制器从不逐条解释 kernel 的加、乘、访存指令。

下面的命令值由 [C++ 枚举](https://github.com/lookup1980/VeriGPU/blob/e3943644385f99343a572008af6466a7d0252424/src/gpu_runtime/gpu_runtime.cpp#L31-L37) 与 [RTL 枚举](../../src/gpu_controller.sv#L131-L145) 分别定义。控制器只在 `STATE_IDLE` 采样命令，随后进入 [STATE_RECV_PARAMS](../../src/gpu_controller.sv#L183-L269)。表中的参数从命令后的下一拍起依次送入。

| 命令 | 后续输入 | 控制器动作 | 宿主看什么 |
|---|---|---|---|
| 0 · `NOP` | 无 | 保持空闲 | 无 |
| 1 · `COPY_TO_GPU` | 目标字节地址、字节数、逐字数据 | `RECEIVE_DATA` 每拍置写使能，地址加 4 | 发完即返回，没有单独的写完成 ack |
| 2 · `COPY_FROM_GPU` | 源字节地址、字节数 | `SEND_DATA` 等 `mem_rd_ack`，转发读值，再发下一个读请求 | 每次 `cpu_out_ack=1` 取一个 `cpu_out_data` |
| 3 · `KERNEL_LAUNCH` | 入口字节地址、参数个数 N、N 个字 | `KERNEL_LAUNCH` 请求设置 PC，`KERNEL_LAUNCH2` 使能核并等停机 | `cpu_out_ack=1` 表示结束，结果需另行读回 |

对照[驱动发送及轮询](https://github.com/lookup1980/VeriGPU/blob/e3943644385f99343a572008af6466a7d0252424/src/gpu_runtime/gpu_runtime.cpp#L120-L202)和[控制器执行及应答](../../src/gpu_controller.sv#L270-L328)。以首次求和为例，下图省略空闲拍与寄存器延迟，数字均为十进制。

```mermaid
sequenceDiagram
    participant H as 宿主
    participant G as gpu_controller
    participant M as 全局内存
    participant C as core1
    H->>G: 命令 1，128，20，3，1，7，9，11
    G->>M: 写入 5 个输入字
    H->>G: 命令 1，280，180，机器码
    G->>M: 写入参数指令、启动代码和函数体
    H->>G: 命令 3，280，3，128，5，148
    G->>C: 先 set_pc_req 和 280，再 ena
    C->>M: 从 280 开始取指，读输入，操作栈
    M-->>C: 每次读请求返回一个字及 ack
    C->>M: 地址 148 写入 31
    M-->>C: 写完成 ack
    C-->>G: 返回启动代码，执行 halt
    G-->>H: 关闭核并置 clr，cpu_out_ack 有效
    H->>G: 命令 2，148，4
    G->>M: 读地址 148
    M-->>G: contr_rd_ack 和 31
    G-->>H: cpu_out_ack 和 31
```

有三点会影响调试。

- **谁告诉宿主已经停机？** [gpu_die 的连线](../../src/gpu_die.sv#L82-L127) 将核的 `halt` 直接连给控制器的 `core_halt`。虽然 die 声明了同名顶层输出 `halt`，这条内部信号没有驱动它。宿主 [gpuLaunchKernel](https://github.com/lookup1980/VeriGPU/blob/e3943644385f99343a572008af6466a7d0252424/src/gpu_runtime/gpu_runtime.cpp#L179-L202) 只轮询 `cpu_out_ack`，没有超时分支。遇到[未知主操作码](../../src/core.sv#L606-L609)也可能触发停机，因此完成信号无法替代结果检查。
- **参数谁来消费？** 控制器收下 `params[0]` 的入口和 `params[1]` 的计数，再收完剩余参数。传给核的控制端口只有使能、清理和设置 PC。首次装入时写进程序的参数指令决定入参。若同名函数换参数，[缓存命中时跳过代码上传](https://github.com/lookup1980/VeriGPU/blob/e3943644385f99343a572008af6466a7d0252424/src/gpu_runtime/kernel_launch.cpp#L426-L470)，宿主传了新数值也可能沿用首次值。[变更长度的实验](probes.md)中第二次期望 4，实际仍为 31。
- **重复十次是否等于验证十组入参？** 示例每次传同一组值。[静态启动配置](https://github.com/lookup1980/VeriGPU/blob/e3943644385f99343a572008af6466a7d0252424/src/gpu_runtime/kernel_launch.cpp#L82-L89)的参数向量由 [setter 追加](https://github.com/lookup1980/VeriGPU/blob/e3943644385f99343a572008af6466a7d0252424/src/gpu_runtime/kernel_launch.cpp#L303-L350)，在配置和启动路径中未见清空。[启动时](https://github.com/lookup1980/VeriGPU/blob/e3943644385f99343a572008af6466a7d0252424/src/gpu_runtime/kernel_launch.cpp#L484-L490)又发送整个向量。按此推演，第七次调用会有 21 个参数，加两个头字超过 [RTL 的 20 个槽位](../../src/gpu_controller.sv#L69-L75)。十次结果均为 31 的日志只确认了宿主每次读到的值，不能排除参数累积或越界。

## 5. 核怎样从一条指令走到下一条

[位宽参数](../../src/const.sv#L1-L5)规定指令、地址、数据各 32 位。[核心状态](../../src/core.sv#L33-L47)包括一个 PC、32 个通用寄存器和一份保留给多周期操作的 `c2_instr`。指令到达时，[译码逻辑](../../src/core.sv#L723-L745)从同一字取出 opcode、rd、rs1、rs2 和立即数，直接读两个源寄存器。整型和浮点运算都走这组端口。

```mermaid
stateDiagram-v2
    [*] --> C0
    C0 --> C1: ena 有效，发出首次取指
    C1 --> C1: 等取指 ack，或短指令完成并请求下一条
    C1 --> C2: 发出数据访存或长运算请求
    C2 --> C2: 等数据或运算结果
    C2 --> C1: 操作完成，按需写回并请求下一条
    C1 --> C0: 停机后由控制器 clr
```

**C0、C1、C2 是可停留多拍的控制状态。** [主状态机](../../src/core.sv#L759-L795)在 `ena` 有效时工作。`read_next_instr` 同时选择下一个 PC、发读请求并将后继状态设为 C1，所以通常只在开始时经过 C0。组合逻辑产生下一状态与写回意图，[时钟沿](../../src/core.sv#L798-L887)更新 PC、状态和寄存器。低有效异步复位及高有效同步清理都将 PC 设为 128，显式清零的通用寄存器只有 `x0`，正常写回也会过滤对它的写。启动时 `set_pc_req` 可覆盖默认 PC。

### 三种典型的数据流

1. **整数加法和分支。** 取指 `mem_ack` 到达后，C1 可以完成 `ADD` 的运算和下一条取指请求。[分块加法器](../../src/int/chunked_add_task.sv#L26-L36)并行算高半部带进位和不带进位两种结果，再按低半部进位选择。分支在 C1 比较两寄存器，在目标地址和 `pc+4` 之间[直接选择](../../src/core.sv#L265-L307)。[JAL 和 JALR](../../src/core.sv#L489-L521)还会把 `pc+4` 送到目的寄存器。
2. **加载和存储。** 假设 `a0=128`，执行 `lw x5,8(a0)`。C1 从指令拼出带符号偏移，向 136 发数据读，保留指令并转 C2。下一个 `mem_ack` 对应数据 7，C2 用保留的 rd 选择 `x5` 写回，同时取下一条。普通 `sw` 等写完成再取指，不写寄存器。[发请求](../../src/core.sv#L564-L577) · [消费响应](../../src/core.sv#L613-L633)
3. **长运算。** C1 将操作数与请求送往专用单元。C2 根据保存的指令选择要等待的响应，得到结果后才继续取指。[浮点路径](../../src/core.sv#L309-L376) · [整数路径](../../src/core.sv#L419-L476) · [整数结果回收](../../src/core.sv#L637-L675)

| 单元 | 内部如何推进一次运算 | 核如何拿结果 |
|---|---|---|
| [MUL](../../src/int/mul_pipeline_32bit.sv#L63-L98) | IDLE 接单，MUL1 用生成的组合逻辑每拍生成 2 位，位置从 0 到 30，共 16 个计算拍 | `mul_ack` 和 32 位 `mul_out` |
| [DIVU / REMU](../../src/int/int_div_regfile.sv#L115-L239) | 非零除数从最高位向下比较、减去移位除数并置商位。除数为零走快捷路径，商全 1，余数为被除数 | 单元送出写寄存器请求、编号和数据，核回 `div_wr_reg_ack`。核只选择商或余数之一。若目的为 `x0`，两个选择都为零，单元不发写请求，C2 会一直等待。[实测见反例](probes.md) |
| [FADD.S](../../src/float/float_add_pipeline.sv#L101-L205) | IDLE 拆字段并对阶，S1 按符号加减有效数，S2 规格化和打包 | `fadd_ack` 和 `fadd_out` |
| [FMUL.S](../../src/float/float_mul_pipeline.sv#L105-L186) | 计算符号和指数，24 位有效数乘法每拍产生 2 位，S2 移位打包。任一输入指数域为零就直接输出正零，非正规数也落入此分支 | `fmul_ack` 和 `fmul_out` |

这些单元内部划分了计算步骤，但同一单元通常只在 IDLE 接单。核也会等当前操作完成才发下一次取指。因此「16 个计算拍」只描述整数乘法器的迭代部分。整条指令还需要取指、发送请求和写回，无法由模块名 `pipeline` 推断每拍能接一条指令。

还有一处读波形时容易忽略。[op_op 开头](../../src/core.sv#L378-L385)先置 `wr_reg_req=1`，而 [默认写数据](../../src/core.sv#L711-L715)为零。`MUL/DIVU/REMU` 分支只阻止 PC 前进，未撤销这个请求。因此按 RTL 推演，非零目的寄存器可能在 C1 先被写零，在 C2 收到结果时再被覆盖。观察写使能时要同时检查状态和对应的完成信号。

判断 ISA 支持范围时，先从[枚举](../../src/op_const.sv#L43-L72)定位编码，再核对[实际分派](../../src/core.sv#L552-L611)及运算分支。例如 `FSQRT` 有枚举，`op_fp` 仅实现加、乘。[有符号比较和算术右移](../../src/core.sv#L395-L417)仍保留无符号实现，负数可能暴露差异。

## 6. 存储、等待周期与可观测输出

[global_mem_controller](../../src/global_mem_controller.sv#L14-L49)让两个客户共享同一组 32 位字。两个端口都将字节地址右移两位得到下标。因此输入地址 128、输出地址 148、程序入口 280 对应 `mem[32]`、`mem[37]`、`mem[70]`。低两位被丢弃，地址 11 和 8 会访问同一个字。复制函数按 `numBytes >> 2` 计数，控制器却按地址加 4 直到达到字节边界。安全推演应使用按字对齐的地址和正的 4 字节倍数长度。

- **控制器端口**在[时钟沿](../../src/global_mem_controller.sv#L168-L179)按 `contr_wr_en` 写数组，按 `contr_rd_en` 读数组并置 `contr_rd_ack`。它不经过核心侧的模拟延迟计数器。
- **核心端口**只有一组[共享地址及读写请求](../../src/core.sv#L170-L201)。[存储状态逻辑](../../src/global_mem_controller.sv#L99-L139)锁存一笔请求，置忙并开始倒计时。计数到零才产生确认，[时钟沿同步返回读值或落实写入](../../src/global_mem_controller.sv#L186-L209)。核心实际按 `mem_ack` 推进。取指与数据访问争用同一条路径，每次 `lw` 都要等一次取指和一次数据读取。

**怎样数一次读？** [运行时参数](../../src/mem_16mb.sv#L1-L2)设 `mem_simulated_delay=5`。把存储器第一次锁存请求的上升沿记为 t。下表列出边沿之后的寄存器值，不包含发起请求之前的准备工作。

| 上升沿 | t | t+1 | t+2 | t+3 | t+4 | t+5 |
|---|---:|---:|---:|---:|---:|---:|
| `clks_to_wait` | 4 | 3 | 2 | 1 | 0 | 0 |
| `core1_busy` | 1 | 1 | 1 | 1 | 1 | 0 |
| `core1_ack` | 0 | 0 | 0 | 0 | 0 | 1 |

t+5 之后核的组合逻辑才能使用本次读值，若为加载，写回发生在下一上升沿。模型中的等待拍数与真实显存频率、带宽之间没有直接换算关系。

**容量也要核对单位。** [宿主分配器](https://github.com/lookup1980/VeriGPU/blob/e3943644385f99343a572008af6466a7d0252424/src/gpu_runtime/gpu_runtime.cpp#L14-L18)按 16 MiB 字节预算管理地址。[运行时构建](../../src/gpu_runtime/CMakeLists.txt#L45-L65)选用 `mem_16mb.sv`，但其 `memory_size=16×1024×1024` 在 RTL 中是数组的字数，按每字 4 字节计算为 64 MiB。文件名、可分配预算、模型实际数组大小不能互换。

### 直接汇编示例为什么也能运行

[run.py 的默认路径](../../run.py#L6-L31)把手写汇编按偏移 128 编码，使用 [core_and_mem](../../test/behav/core_and_mem.sv#L45-L87) 和 [测试驱动](../../test/behav/core_and_mem_driver.sv#L69-L104)。驱动代替 GPU 控制器装入代码、设置入口并使能核。这条路径沿用同一个核心和存储控制器，绕过宿主编译、地址分配和启动协议。该路径选用 [mem_large.sv](../../src/mem_large.sv) 的 512 个字（2 KiB），等待参数仍为 5。这里的 128 是代码入口，在第 3 节的单源示例中却是输入数组地址。

[汇编器](../../verigpu/assembler.py#L375-L410)将输出伪指令展开成访存操作，[halt](../../verigpu/assembler.py#L487-L492)也展开为一次特殊地址写。[核的 op_store](../../src/core.sv#L523-L550)在访问普通内存前拦截三种地址。

| 写入地址，十进制 | 核产生的效果 | 观察者 |
|---|---|---|
| 1000000 | `outen=1`，`out` 给出整数位串 | [驱动记录输出](../../test/behav/core_and_mem_driver.sv#L57-L63) |
| 1000004 | `halt=1`，不再请求下一条 | 直接示例由驱动等待，单源示例由 GPU 控制器等待 |
| 1000008 | `outflen=1`，`out` 给出浮点位串 | [驱动按浮点格式打印](../../test/behav/core_and_mem_driver.sv#L131-L140) |

回到开头的求和，判断它是否成功要依次核对三件事。核执行普通存储把 31 写到地址 148，随后写特殊地址 1000004 通知控制器停机，最后宿主通过命令 2 读回 148。第一个动作产生结果，第二个动作结束执行，第三个动作让结果对宿主可见。
