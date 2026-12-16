#!/bin/bash
set -eo pipefail

log=$(mktemp)
trap 'rm -f "$log"' EXIT

for test_script in test/behav/{float,int}/*_test.sh test/behav/mem_delayed_test.sh; do
    echo "Running $test_script"
    bash "$test_script" 2>&1 | tee "$log"
    if grep -q ERROR "$log"; then
        exit 1
    fi
done
echo "PASS"
