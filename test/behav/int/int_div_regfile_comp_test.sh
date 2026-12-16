#!/bin/bash
set -eo pipefail

# The original test_divu_modu program now includes multiplication.
mkdir -p build
python run.py --name test_divu_modu_mul
