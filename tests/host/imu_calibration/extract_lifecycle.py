"""Compile actual caller bodies with hardware leaves stubbed by the host tests."""
from pathlib import Path
import re
import sys

root = Path(__file__).resolve().parents[3]


def function(path, name):
    source = (root / path).read_text()
    match = re.search(rf"^(?:static )?(?:void|int) {name}\([^;]*?\)\s*\{{", source, re.M)
    if not match:
        raise RuntimeError(f"Cannot find {name} in {path}")
    start = match.start()
    body = source.index("{", match.start())
    depth = 0
    # Ignore comments and literals when counting braces; preserve the source verbatim.
    tokens = re.compile(r'/\*.*?\*/|//[^\n]*|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|[{}]', re.S)
    for token in tokens.finditer(source, body):
        if token.group() == "{":
            depth += 1
        elif token.group() == "}":
            depth -= 1
            if depth == 0:
                return source[start:token.end()] + "\n"
    raise RuntimeError(f"Unclosed function {name}")


def defines(path, prefix):
    """Pull `#define <prefix>...` lines so tests share the production thresholds."""
    source = (root / path).read_text()
    found = re.findall(rf"^#define {prefix}\w+[^\n]*", source, re.M)
    if not found:
        raise RuntimeError(f"Cannot find {prefix}* defines in {path}")
    return "\n".join(found) + "\n"


out = Path(sys.argv[1])
out.mkdir(parents=True, exist_ok=True)
(out / "clear_resume.inc").write_text(
    function("src/system/system.c", "sys_clear")
    + function("src/sensor/sensor.c", "main_imu_resume")
)
(out / "button.inc").write_text(
    defines("src/system/system.c", "BTN_")  # nini 阶梯手势阈值，与固件同源
    + function("src/system/system.c", "sys_user_shutdown")
    + function("src/system/system.c", "button_thread")
)
(out / "imu_worker.inc").write_text(
    function("src/sensor/calibration/cal_imu.c", "imu_step")
    + function("src/sensor/calibration/cal_imu.c", "imu_failed")
    + function("src/sensor/calibration/cal_imu.c", "sensor_calibrate_imu")
)
