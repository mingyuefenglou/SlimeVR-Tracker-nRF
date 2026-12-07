#!/usr/bin/env python3
"""Exercise the live power-loop battery fragment and filter, with hardware leaves stubbed."""
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
SRC = HERE.parents[2] / "src/system"
power = (SRC / "power.c").read_text()
filter_source = (SRC / "power_battery.c").read_text()
# Keep the filter's real state, functions, and configuration branches.
filter_source = re.sub(r'^#include[^\n]*\n', '', filter_source, flags=re.MULTILINE)
# Thread-lifetime locals live at translation-unit scope in this single-thread harness.
start = power.index('\tint battery_mV =')
end = power.index('\n\t/* Register power thread', start)
locals_source = power[start:end]
start = power.index('\t\tbool docked = dock_read();')
end = power.index('\n\t}', power.index('(void)k_sem_take(&power_wake_sem, K_MSEC(100));', start))
iteration = 'static void power_iteration(void) {\n' + power[start:end] + '\n}'

with tempfile.TemporaryDirectory(prefix='tracker-battery-sampling-') as directory:
    temporary = Path(directory)
    # nini：抽取的 power 迭代引用我方「充电静默 + USB 通讯防睡」符号（power.c 文件作用域、
    # 不在 battery_mV 起的 locals 抽取里）——测试替身，语义取「无 USB、未进入充电静默」。
    nini_stubs = (
        '#define CHARGING_QUIET_DELAY_MS (3 * 60 * 1000)\n'
        'static int64_t charged_since_ms;\n'
        'static bool charging_quiet;\n'
        'static bool usb_comms_active(void) { return false; }\n'
    )
    (temporary / 'production.inc').write_text(nini_stubs + filter_source + '\n' + locals_source + '\n' + iteration)
    for pmic in (0, 1):
        binary = temporary / f'battery-sampling-{pmic}'
        subprocess.run(shlex.split(os.environ.get('CC', 'cc')) + [
            '-std=gnu11', '-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter',
            '-g', '-O1', '-fsanitize=address,undefined', '-fno-omit-frame-pointer',
            '-fno-pie', '-no-pie', f'-DTEST_PMIC={pmic}', f'-I{temporary}',
            str(HERE / 'test.c'), '-o', str(binary)], check=True)
        scenarios = ['cadence', 'filter', 'warmup', 'outlier', 'failure', 'dock', 'low', 'debounce']
        if not pmic:
            scenarios += ['edges', 'settle']
        for scenario in scenarios:
            subprocess.run([str(binary), scenario], check=True)
