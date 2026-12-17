#include "gpu_runtime.h"
#include <cstdint>
#include <iostream>

__global__ void sum_ints(uint32_t *in, uint32_t count, uint32_t *out) {
    uint32_t sum = 0;
    for (uint32_t i = 0; i < count; ++i) {
        sum += in[i];
    }
    *out = sum;
}

// Clang gives this record distinct type identities in host and device IR.
struct Results { uint32_t words[8]; };

// Return all eight argument registers, including the output address itself.
__global__ void echo_eight(Results *result, uint32_t b, uint32_t c, uint32_t d,
                           uint32_t e, uint32_t f, float g, float h) {
    uint32_t *out = result->words;
    out[0] = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(out));
    out[1] = b;
    out[2] = c;
    out[3] = d;
    out[4] = e;
    out[5] = f;
    __builtin_memcpy(&out[6], &g, sizeof(g));
    __builtin_memcpy(&out[7], &h, sizeof(h));
}

__global__ void no_args() {}

template <size_t N>
static void checkOutput(uint32_t *out, const uint32_t (&expected)[N]) {
    uint32_t actual[N];
    for (size_t i = 0; i < N; ++i) {
        actual[i] = ~expected[i];  // A missing read must never pass.
    }
    gpuCopyFromDevice(actual, out, sizeof(actual));
    for (size_t i = 0; i < N; ++i) {
        if (actual[i] != expected[i]) {
            std::cerr << "kernel_args buffer " << out << " word " << i
                      << std::hex << " expected 0x" << expected[i] << " got 0x" << actual[i] << std::endl;
            std::exit(EXIT_FAILURE);
        }
    }
}

static const uint32_t sentinel = 0xdeadbeef;

template <size_t N = 1>
static void resetOutput(uint32_t *out) {
    uint32_t words[N];
    for (auto &word : words) {
        word = sentinel;
    }
    gpuCopyToDevice(out, words, sizeof(words));
    checkOutput(out, words);
}

static void checkSum(uint32_t *in, uint32_t count, uint32_t *out,
                     uint32_t expected, uint32_t *untouched = nullptr) {
    resetOutput(out);
    if (untouched) {
        resetOutput(untouched);
    }
    sum_ints<<<dim3(1), dim3(1)>>>(in, count, out);
    checkOutput(out, {expected});
    if (untouched) {
        checkOutput(untouched, {sentinel});
    }
}

static void checkEight() {
    auto out = static_cast<uint32_t *>(gpuMalloc(8 * sizeof(uint32_t)));
    const uint32_t expected[] = {
        static_cast<uint32_t>(reinterpret_cast<uintptr_t>(out)),
        0x7ff, 0x800, 0xffffffff, 0x12345678, 0x87654321, 0x3fc00000, 0x80000000
    };
    resetOutput<8>(out);
    echo_eight<<<dim3(1), dim3(1)>>>(reinterpret_cast<Results *>(out),
                                    0x7ff, 0x800, 0xffffffff, 0x12345678,
                                    0x87654321, 1.5f, -0.0f);
    checkOutput(out, expected);
}

int main() {
    gpuCreateContext();
    const uint32_t values[] = {3, 1, 7, 9, 11};
    auto in = static_cast<uint32_t *>(gpuMalloc(sizeof(values)));
    auto a = static_cast<uint32_t *>(gpuMalloc(sizeof(uint32_t)));
    gpuCopyToDevice(in, values, sizeof(values));

    // Change only the length, then only the input, then only the output.
    checkSum(in, 5, a, 31);
    checkSum(in, 2, a, 4);
    const uint32_t other[] = {10, 20};
    auto in2 = static_cast<uint32_t *>(gpuMalloc(sizeof(other)));
    auto b = static_cast<uint32_t *>(gpuMalloc(sizeof(uint32_t)));
    gpuCopyToDevice(in2, other, sizeof(other));
    checkSum(in2, 2, a, 30, b);
    checkSum(in2, 2, b, 30, a);

    for (int i = 0; i < 32; ++i) {
        if (i % 2 == 0) {
            checkSum(in, 5, a, 31, b);
        } else {
            checkSum(in, 2, b, 4, a);
        }
    }

    // Switch signatures, then reuse the cached sum kernel.
    checkEight();
    no_args<<<dim3(1), dim3(1)>>>();
    no_args<<<dim3(1), dim3(1)>>>();
    checkSum(in, 5, b, 31, a);
    gpuDestroyContext();

    // Give the same kernel a different allocation layout in a fresh context.
    gpuCreateContext();
    auto out = static_cast<uint32_t *>(gpuMalloc(sizeof(uint32_t)));
    auto fresh = static_cast<uint32_t *>(gpuMalloc(sizeof(other)));
    gpuCopyToDevice(fresh, other, sizeof(other));
    checkSum(fresh, 2, out, 30);
    gpuDestroyContext();
    std::cout << "kernel_args PASS" << std::endl;
}
