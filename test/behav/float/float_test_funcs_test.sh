#!/bin/bash

set -ex
set -o pipefail

iverilog -g2012 src/assert.sv src/const.sv src/float/float_params.sv test/lib/float_test_funcs.sv test/behav/float/float_test_funcs_test.sv
./a.out
