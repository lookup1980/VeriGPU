import argparse
import subprocess
import sys
from pathlib import Path


def run(args):
    args.name = args.name.replace('.asm', '').replace('examples/direct/', '')
    Path('build').mkdir(exist_ok=True)
    program = Path('examples/direct') / f'{args.name}.asm'
    subprocess.run([sys.executable, 'verigpu/assembler.py', '--in-asm', program,
                    '--offset', '128', '--out-hex', 'build/prog.hex'], check=True)
    print(program.read_text())
    if args.verilator:
        command = ['test/behav/verilator/run.sh']
    else:
        subprocess.run((
            'iverilog -Wall -g2012 -pfileline=1 src/assert.sv src/op_const.sv'
            ' src/const.sv src/int/int_div_regfile.sv'
            ' src/float/float_params.sv src/float/float_add_pipeline.sv'
            ' src/int/chunked_add_task.sv src/int/chunked_sub_task.sv '
            ' src/generated/mul_pipeline_cycle_24bit_2bpc.sv src/float/float_mul_pipeline.sv'
            ' src/generated/mul_pipeline_cycle_32bit_2bpc.sv src/int/mul_pipeline_32bit.sv'
            ' src/core.sv test/behav/core_and_mem.sv'
            ' src/mem_large.sv src/global_mem_controller.sv test/behav/core_and_mem_driver.sv'
        ).split(), check=True)
        command = ['./a.out']

    result = subprocess.run(command, stdout=subprocess.PIPE, text=True)
    print(result.stdout, end='')
    result.check_returncode()
    if 'ERROR' in result.stdout or 'default: HALT' in result.stdout:
        raise RuntimeError('Simulation error or unrecognized opcode')

    runs = result.stdout.split('verilator_driver\n')[1:] if args.verilator else [result.stdout]
    if len(runs) != (3 if args.verilator else 1):
        raise RuntimeError(f'Unexpected simulation count: {len(runs)}')
    reference = program.parent / 'expected' / f'{args.name}_expected.txt'
    if reference.exists():
        expected = reference.read_text().strip()
        print('Target prog:', args.name)
        for i, log in enumerate(runs):
            output = '\n'.join(line for line in log.splitlines() if line.startswith(('out ', 'out.s ')))
            if output != expected:
                raise RuntimeError(f'Run {i} output mismatch\nactual:\n{output}\nexpected:\n{expected}')
            print('output verified')


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--name', type=str, required=True, help='eg prog5')
    parser.add_argument('--verilator', action='store_true', help='use verilator')
    args = parser.parse_args()
    run(args)
