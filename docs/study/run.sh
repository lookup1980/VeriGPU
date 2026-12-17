#!/usr/bin/env bash
# Run from a clean checkout. All groups share one program image, so run serially.
set -euo pipefail
cd "$(dirname "$0")/../.."
image=docker.io/hughperkins/chip_design@sha256:0446de60be1f68881358a3962512698d1e407fa77b48a6b8971ae73f7b14fdee
group=${1:-all}
case "$group" in
    all|py|sv|verilator|cpp) ;;
    *) echo "Usage: $0 [all|py|sv|verilator|cpp]" >&2; exit 2 ;;
esac
export VERIGPU_SEED=${VERIGPU_SEED:-42}
logs=build/study/logs
mkdir -p "$logs"
podman image exists "$image" || podman pull "$image"
container=(podman run --rm -v "$PWD:/work" -w /work -e VERIGPU_SEED --ulimit core=0:0)
if [[ $group == all || $group == py ]]; then
    "${container[@]}" "$image" python -m pip install --disable-pip-version-check \
        --target build/study/py --upgrade pytest==8.3.5 pluggy==1.5.0 tomli==2.5.0 \
        iniconfig==2.1.0 packaging==26.2 exceptiongroup==1.3.2 typing-extensions==4.13.2
fi

run_case() {
    local log="$logs/$1.log"
    shift
    echo "Running $log"
    "${container[@]}" --network=none -e PYTHONPATH=/work:/work/build/study/py \
        "$image" timeout 300 "$@" >"$log" 2>&1 || { tail -40 "$log" >&2; return 1; }
    if grep -Eq '^(ERROR|FATAL|default: HALT)| fail=1' "$log"; then
        tail -40 "$log" >&2
        return 1
    fi
}

check_count() {
    local count
    count=$(grep -c "^$2" "$logs/$1.log" || true)
    if [[ "$count" != "$3" ]]; then
        echo "$1: expected $3 occurrences of '$2', found $count" >&2
        return 1
    fi
}

programs=(examples/direct/*.asm)
if [[ $group == all || $group == py ]]; then
    run_case pytest python -m pytest -v test/py
    tail -1 "$logs/pytest.log"
fi
if [[ $group == all || $group == sv ]]; then
    run_case sv bash test/behav/run_sv_unit_tests.sh
    check_count sv 'Running test/' 9
    run_case asm bash test/behav/run_examples.sh
    check_count asm 'output verified' "${#programs[@]}"
fi
if [[ $group == all || $group == verilator ]]; then
    run_case vtor bash test/behav/run_verilator_unit_tests.sh
    check_count vtor 'finished' 2
    run_case asm-vtor bash test/behav/run_examples_verilator.sh
    check_count asm-vtor 'output verified' "$((3 * ${#programs[@]}))"
fi
if [[ $group == all || $group == cpp ]]; then
    run_case float-convert bash test/cpp/test_float_convert/run.sh
    run_case float-bits python -c '
import struct
rows = open("build/study/logs/float-convert.log").read().splitlines()[-9:]
values = [1.2, 3.5, 0.123, -2.5, 1., 2., 4., 4.2, 4.5]
assert len(rows) == len(values)
for value, row in zip(values, rows):
    x, y, dec, hx, bits = row.split()
    assert float(x) == float(y) == value
    assert int(dec) == int(hx, 16) == int(bits, 2) == int.from_bytes(struct.pack(">f", value), "big")
print("9 float conversions verified")'
    run_case runtime bash src/gpu_runtime/build-cmake.sh
    run_case kernel-guards bash test/cpp/test_kernel_args/run.sh
    for source in examples/cpp_single_source/*.cpp; do
        name=$(basename "$source" .cpp)
        run_case "cpp-$name" bash examples/cpp_single_source/run.sh "$name"
    done
    check_count cpp-kernel_args 'kernel_args PASS$' 1
    check_count cpp-sum_ints 'sum_ints.cpp returned result 31$' 10
fi
echo "PASS $group (Verilator seed $VERIGPU_SEED)"
