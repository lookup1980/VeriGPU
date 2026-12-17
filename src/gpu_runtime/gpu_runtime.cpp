#include <stdlib.h>
#include <iostream>
#include <stdexcept>
#include <fstream>
#include <verilated.h>
#include <vector>
#include <bitset>
#include <verilated_vcd_c.h>
#include "gpu_card.h"

#include "gpu_runtime.h"
#include "kernel_abi.h"

#define MAX_SIM_TIME 5000000
// #define MAX_SIM_TIME 250
vluint64_t sim_time = 0;
// yes we need to move to 64-bits soonish...
uint32_t totalMemoryBytes = 16 * 1024 * 1024; // 16MB

double sc_time_stamp()
{
    return sim_time;
}

static gpu_card *dut = 0;

static uint32_t nextAddress;
static std::vector<MemoryInfo> userAllocations;

enum e_instr
{
    NOP = 0,
    COPY_TO_GPU = 1,
    COPY_FROM_GPU = 2,
    KERNEL_LAUNCH = 3
};

void tick()
{
    dut->clk = 0;
    sim_time += 5;
    dut->eval();
    dut->clk = 1;
    sim_time += 5;
    dut->eval();
}

void gpuCreateContext()
{
    if (dut)
        throw std::runtime_error("GPU context already active");
    dut = new gpu_card;
    dut->rst = 0;
    // dut->oob_wen = 0;
    // dut->ena = 0;
    dut->cpu_recv_instr = NOP;

    tick();

    dut->rst = 1;
    tick();

    // The kernel argument slots and stack are never returned by gpuMalloc.
    nextAddress = VeriGPU::stackTop;
}

void gpuDestroyContext()
{
    VeriGPU::resetKernelCache();
    userAllocations.clear();
    delete dut;
    dut = 0;
}

std::ostream &operator<<(std::ostream &os, const MemoryInfo &mi)
{
    os << "MemoryInfo(pos=" << mi.pos << ", size=" << mi.size << ")";
    return os;
}

// There is no individual free operation. Keep user allocation bounds separate
// from program images so a kernel pointer cannot designate code or padding.
static void *allocateDeviceBytes(uint32_t bytes)
{
    if (!dut || !bytes || bytes > totalMemoryBytes)
        throw std::runtime_error("Invalid GPU allocation");
    const uint32_t alignedBytes = (bytes + 3u) & ~3u;
    if (alignedBytes > totalMemoryBytes - nextAddress)
        throw std::runtime_error("Not enough free space");
    const uintptr_t address = nextAddress;
    nextAddress += alignedBytes;
    return reinterpret_cast<void *>(address);
}

void *gpuMalloc(uint32_t requestedBytes)
{
    std::cout << "gpuMalloc " << requestedBytes << std::endl;
    void *ptr = allocateDeviceBytes(requestedBytes);
    userAllocations.emplace_back(reinterpret_cast<uintptr_t>(ptr), requestedBytes);
    return ptr;
}

void *VeriGPU::allocateProgram(uint32_t bytes)
{
    return allocateDeviceBytes(bytes);
}

bool VeriGPU::isDevicePointer(const void *ptr)
{
    const auto address = reinterpret_cast<uintptr_t>(ptr);
    for (const auto &allocation : userAllocations)
        if (address >= allocation.pos && address - allocation.pos < allocation.size)
            return true;
    return false;
}

void gpuCopyToDevice(void *gpuMemPtr, const void *srcData, size_t numBytes)
{
    // std::cout << "gpuCopyToDevice our addr " << srcData << " theirs " << gpuMemPtr << " numBytes " << numBytes << std::endl;
    dut->cpu_recv_instr = COPY_TO_GPU;
    tick();

    dut->cpu_in_data = (uint32_t)(size_t)gpuMemPtr;
    tick();

    dut->cpu_in_data = (uint32_t)numBytes;
    tick();

    dut->cpu_recv_instr = NOP;
    uint32_t *srcDataWords = (uint32_t *)srcData;
    long numWords = numBytes >> 2;
    for (long i = 0; i < numWords; i++)
    {
        // std::cout << "sending word " << i << " which is " << srcDataWords[i] << std::endl;
        dut->cpu_in_data = srcDataWords[i];
        tick();
    }
    // std::cout << "hopefully copied data to GPU" << std::endl;
}

void gpuCopyFromDevice(void *destData, const void *gpuMemPtr, size_t numBytes)
{
    // std::cout << "gpuCopyFromDevice our addr " << destData << " theirs " << gpuMemPtr << " numBytes " << numBytes << std::endl;
    dut->cpu_recv_instr = COPY_FROM_GPU;
    tick();

    dut->cpu_in_data = (uint32_t)(size_t)gpuMemPtr;
    tick();

    dut->cpu_in_data = (uint32_t)numBytes;
    tick();

    dut->cpu_recv_instr = NOP;
    uint32_t *destDataWords = (uint32_t *)destData;
    long numWords = numBytes >> 2;
    // std::cout << "gpuCopyFromDevice numWords=" << numWords << " sim_time=" << sim_time << std::endl;
    long i = 0;
    auto lastProgress = sim_time;
    while (i < numWords) {
        if (sim_time - lastProgress >= MAX_SIM_TIME)
            throw std::runtime_error("Incomplete GPU readback");
        // std::cout << "gpuCopyFromDevice i=" << i << " sim_time=" << sim_time << std::endl;
        if (dut->cpu_out_ack) {
            lastProgress = sim_time;
            destDataWords[i] = dut->cpu_out_data;
            // std::cout << "gpuCopyFromDevice received word " << i << " which is " << destDataWords[i] << std::endl;
            i++;
        }
        tick();
    }
    // for (long i = 0; i < numWords; i++)
    // {
    //     tick();
    //     destDataWords[i] = dut->cpu_out_data;
    //     std::cout << "received word " << i << " which is " << destDataWords[i] << std::endl;
    // }
    // std::cout << "hopefully received data from GPU" << std::endl;
}

void gpuLaunchKernel(const void *kernelPos, uint32_t numParams, const uint32_t *const p_params)
{
    dut->cpu_recv_instr = KERNEL_LAUNCH;
    tick();

    dut->cpu_in_data = (size_t)kernelPos;
    tick();

    dut->cpu_in_data = numParams;
    tick();

    for(int i = 0; i < numParams; i++) {
        dut->cpu_in_data = p_params[i];
        tick();
    }
    dut->cpu_recv_instr = NOP;

    while (!dut->cpu_out_ack)
    {
        // std::cout << "gpu_runtime.cpp awaiting cpu_out_ack" << std::endl;
        tick();
    }
    // std::cout << "gpu_runtime.cpp gpuLaunchKernel kernel finished" << std::endl;
}
