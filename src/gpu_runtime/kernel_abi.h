#pragma once

#include <cstdint>

namespace VeriGPU
{
    // Byte addresses in the single, synchronously dispatched GPU context.
    constexpr uint32_t maxKernelArgs = 8; // RV32 a0..a7, one word each
    constexpr uint32_t argBase = 128;     // retain the null guard below this
    constexpr uint32_t stackBase = argBase + maxKernelArgs * sizeof(uint32_t);
    constexpr uint32_t stackTop = stackBase + 128;
    static_assert(stackBase <= 2048, "argument offsets must fit lw offset(x0)");
    static_assert(stackTop % 16 == 0, "misaligned kernel stack");

    void resetKernelCache();
    void *allocateProgram(uint32_t bytes);
    bool isDevicePointer(const void *ptr);
}
