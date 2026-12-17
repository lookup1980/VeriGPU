#include "kernel_launch_ext.h"
#include "kernel_abi.h"
#include <iostream>
#include <stdexcept>
#include <string>

template <typename Action>
void expectError(Action action, const char *message) {
    try {
        action();
    } catch (const std::runtime_error &error) {
        if (std::string(error.what()).find(message) != std::string::npos)
            return;
        throw;
    }
    throw std::runtime_error(std::string("Missing error: ") + message);
}

int main() {
    gpuCreateContext();
    const auto start = reinterpret_cast<uintptr_t>(gpuMalloc(5));
    auto slot = reinterpret_cast<void *>(VeriGPU::argBase);
    uint32_t marker = 0x8192aabb;
    gpuCopyToDevice(slot, &marker, sizeof(marker));

    configureKernel("unused", "");
    setKernelArgPointerVoid(nullptr);
    setKernelArgPointerVoid(reinterpret_cast<void *>(start + 4));
    // Reserved storage, alignment padding and a host-sized value whose low
    // 32 bits alias a valid allocation must all fail before narrowing.
    for (auto ptr : {slot, reinterpret_cast<void *>(start + 5),
                     reinterpret_cast<void *>((1ULL << 32) + start)}) {
        expectError([&] { setKernelArgPointerVoid(ptr); }, "Invalid GPU kernel pointer");
    }

    configureKernel("unused", "");
    for (int i = 0; i < 9; ++i)
        setKernelArgInt32(i);
    expectError(kernelGo, "more than 8 argument registers");
    uint32_t actual = 0;
    gpuCopyFromDevice(&actual, slot, sizeof(actual));
    if (actual != marker)
        throw std::runtime_error("Rejected launch changed argument memory");
    // A zero-argument kernel must actually execute, even on cache hits.
    // Change the body under the same symbol to exercise module identity.
    for (int expected : {7, 7, 11}) {
        auto out = reinterpret_cast<void *>(start);
        gpuCopyToDevice(out, &marker, sizeof(marker));
        const auto source = "probe:\nli a0, " + std::to_string(expected) +
                            "\nsw a0, " + std::to_string(start) + "(x0)\nret\n";
        configureKernel("probe", source.c_str());
        kernelGo();
        gpuCopyFromDevice(&actual, out, sizeof(actual));
        if (actual != static_cast<uint32_t>(expected))
            throw std::runtime_error("Wrong zero-argument kernel result");
    }
    gpuDestroyContext();

    gpuCreateContext();
    expectError([&] { setKernelArgPointerVoid(reinterpret_cast<void *>(start)); },
                "Invalid GPU kernel pointer");
    gpuDestroyContext();
    std::cout << "kernel argument guards PASS" << std::endl;
}
