#!/usr/bin/env bash
# Optional historical HIP experiment. Only replace libraries in a private wheel copy.
set -euo pipefail
cd "$(dirname "$0")/../.."
image=docker.io/hughperkins/chip_design@sha256:0446de60be1f68881358a3962512698d1e407fa77b48a6b8971ae73f7b14fdee
runtime=build/runtime-linux/libverigpu_runtime.so
[[ -s $runtime ]] || { echo "Run bash docs/study/run.sh cpp first" >&2; exit 1; }
logs=build/study/hip
mkdir -p "$logs"
tmp=$(mktemp -d "$PWD/$logs/wheel.XXXXXX")
trap 'rm -rf -- "$tmp"' EXIT
wheel=torch-1.11.0+rocm4.5.2-cp38-cp38-linux_x86_64.whl
curl -fsSL --retry 2 "https://download-r2.pytorch.org/whl/rocm4.5.2/${wheel/+/%2B}" -o "$tmp/$wheel"
echo "bfb5045cbb7f48e9f1cd5319fa50b9ab85cc15ce9c3000f8f7a7c4c319ae248c  $tmp/$wheel" | sha256sum -c -
unzip -q "$tmp/$wheel" -d "$tmp/site"
podman run --rm -v "$tmp:/deps" "$image" python -m pip install --disable-pip-version-check \
    --target /deps/site numpy==1.23.5 typing-extensions==4.4.0
for name in libamdhip64.so libhsa-runtime64.so libroctx64.so; do
    file="$tmp/site/torch/lib/$name"
    test -f "$file"
    ln -sf "/work/$runtime" "$file"
done
python_hip() {
    podman run --rm --network=none --ulimit core=0:0 -v "$PWD:/work:ro" -w /work \
        -e "PYTHONPATH=/work/${tmp#"$PWD"/}/site" -e OPENBLAS_NUM_THREADS=1 -e OMP_NUM_THREADS=1 \
        "$image" timeout 45 python -Bu "$@"
}
python_hip -c 'import torch, numpy; print(torch.__version__, torch.version.hip, numpy.__version__)'
for name in test_create_tensor test_add; do
    python_hip "examples/pytorch/$name.py" > "$logs/$name.log" 2>&1 || { cat "$logs/$name.log"; exit 1; }
    grep 'hipMemcpyWithStream .*size=12 kind=1' "$logs/$name.log"
done
grep '^hipLaunchKernel ' "$logs/test_add.log"
echo "HIP calls observed. No readback check. hipLaunchKernel is a stub and did not perform addition."
