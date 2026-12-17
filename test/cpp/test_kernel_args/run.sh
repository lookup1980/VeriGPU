#!/usr/bin/env bash
# Run after building the Linux runtime with the single-source toolchain.
set -euo pipefail
cd "$(dirname "$0")/../../.."
runtime=$PWD/build/runtime-linux
out=build/test_kernel_args
mkdir -p "$out"
g++ -std=c++14 -Isrc/gpu_runtime test/cpp/test_kernel_args/check_runtime.cpp \
    -L"$runtime" -lverigpu_runtime -o "$out/check_runtime"
VERIGPUDIR="$PWD" LD_LIBRARY_PATH="$runtime" "$out/check_runtime"

# Produce real Clang host and device signatures. A compiler/linker failure
# cannot count as a passing rejection by the IR patcher.
reject_signature() {
    local name=$1 params=$2 args=$3 reason=$4
    local base="$out/$name"
    cat > "$base.cpp" <<SOURCE
#include "gpu_runtime.h"
__global__ void invalid($params) {}
int main() { invalid<<<dim3(1), dim3(1)>>>($args); }
SOURCE
    for target in host device; do
        clang++-14 -std=c++11 -x cuda -nocudainc -nocudalib --cuda-"$target"-only \
            -Isrc/gpu_runtime -S -emit-llvm "$base.cpp" -o "$base-$target.ll"
    done
    # Rejection happens before assembly or execution.
    echo halt > "$base.s"
    if "$runtime/patch_hostside" --devicellfile "$base-device.ll" --deviceriscvfile "$base.s" \
        --hostrawfile "$base-host.ll" --hostpatchedfile "$base-patched.ll" > "$base.log" 2>&1; then
        echo "Unexpectedly accepted $name" >&2
        exit 1
    fi
    grep -F "exception: $reason" "$base.log" || { cat "$base.log"; exit 1; }
}
reject_signature nine 'int,int,int,int,int,int,int,int,int' '1,2,3,4,5,6,7,8,9' 'Kernel requires more than 8'
reject_signature wide 'long long' '7' 'Unsupported or mismatched kernel argument 0'
reject_signature double 'double' '1.5' 'Unsupported or mismatched kernel argument 0'
echo 'kernel signature guards PASS'
