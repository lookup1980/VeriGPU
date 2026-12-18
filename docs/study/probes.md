# 设计评审的最小复现实验

> 问题 1 已在[方案 C 第一阶段](kernel-arguments-stage-c.md)修复。使用当前运行库执行下方脚本，求和应返回 31 和 4，退出码为 0。复现原失败须在 `e394364` 构建并执行。

这些是为核查源码结论追加的基线诊断。它们不改变原项目的测试集和期望文件。产品代码与 `301c7ce` 一致，驱动使用本分支的停机检查。先按[复现说明](README.md)执行 `bash docs/study/run.sh cpp` 生成运行库，再从仓库根目录运行下面整段命令。脚本在唯一的临时目录内复制源文件和运行库，保留日志供复查。

```bash
set -e
probe=$(mktemp -d "$PWD/build/study/probe.XXXXXX")
echo "$probe"
mkdir -p "$probe"/build/runtime-linux
cp -r examples run.py src test verigpu "$probe/"
cp build/runtime-linux/{libverigpu_runtime.so,patch_hostside} "$probe/build/runtime-linux/"
cp docs/study/review_probe.asm "$probe/examples/direct/"
image=docker.io/hughperkins/chip_design@sha256:0446de60be1f68881358a3962512698d1e407fa77b48a6b8971ae73f7b14fdee
podman run --rm -i --network=none --ulimit core=0:0 -e VERIGPU_SEED=42 \
  -v "$probe:/work" -w /work "$image" bash -se <<'PROBES'
python run.py --name review_probe > arithmetic.log 2>&1
grep -E '^out(\.s)? |^cycle_count' arithmetic.log
for op in divu remu; do
    printf 'li x1, 7\nli x2, 2\n%s x0, x1, x2\nhalt\n' "$op" > "examples/direct/$op.asm"
    for option in "" --verilator; do
        rc=0
        timeout 60 python run.py $option --name "$op" > "$op$option.log" 2>&1 || rc=$?
        echo "$op $option exit $rc"
        grep -E 'Core failed to halt|core_driver.halt' "$op$option.log" || true
    done
done
sed -i -e 's/i < 10/i < 2/' \
    -e '/\/\/ launch the kernel/a\        numValues = i == 0 ? 5 : 2;\n        uint32_t sentinel = 999;\n        gpuCopyToDevice(ptrGpuOut, \&sentinel, 4);' \
    -e 's/returnValue == 31/returnValue == (i == 0 ? 31 : 4)/' examples/cpp_single_source/sum_ints.cpp
rc=0
timeout 60 bash examples/cpp_single_source/run.sh sum_ints > relaunch.log 2>&1 || rc=$?
echo "relaunch exit $rc"
tail -4 relaunch.log
PROBES
```

## 结果如何解读

[汇编输入](review_probe.asm)按相邻两行输出设置对照。没有配置黄金文件，因此这里以原始输出为依据。基线与修订驱动均在 298 个行为仿真周期后停机。

| 输出序号 | 操作 | 期望 | 实际 |
|---|---|---|---|
| 0、1 | 先写独立寄存器，再覆盖加数寄存器 | 11、11 | 11、12 |
| 2、3 | 无符号、有符号比较 `0xffffffff` 和零 | 0、1 | 0、0 |
| 4、5 | 逻辑、算术右移 `0x80000000` 一位 | `40000000`、`c0000000` | `40000000`、`40000000` |

**写零寄存器。** 两条除法类指令各自独立运行，后面只有正常停机。两种仿真均报告 `Core failed to halt`，退出码 1。Icarus 到 40,000 周期上限时 `halt=0`。Verilator 在第一种初始化模式即失败，未继续后两种。若出现退出码 124，表示外层超时，不能直接归为同一原因。

**同一内核改变长度。** 保留全部五个输入，只改宿主传入的有效长度。每次发起前把输出位置覆写为 999，用于检查输出是否更新。第一次求和得到 31，第二次应为 3 + 1 = 4，实际再次读到 31，断言失败，退出码 134。此实验确认第二次调用的宿主可见结果错误。日志未记录哨兵回读、第二次设备写事务或函数入口寄存器，无法单凭打印值判定设备实际执行了几轮循环。参数缓存和列表累积的作用见[逐项评审](five-issues.md)。
