#!/bin/bash

set -ex
set -o pipefail

iverilog -Wall -g2012 src/assert.sv src/mem_small.sv src/const.sv src/global_mem_controller.sv test/behav/mem_delayed_test.sv
./a.out
