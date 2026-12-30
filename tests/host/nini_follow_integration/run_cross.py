#!/usr/bin/env python3
"""Link tracker nini_follow.c and receiver nini_channel.c and run a shared-air model."""
from pathlib import Path
import os
import shlex
import subprocess
import sys

HERE = Path(__file__).resolve().parent
TRACKER_APP = HERE.parents[2]  # Tracker/app
NINI_ROOT = TRACKER_APP.parents[1]  # /root/NINI_SLIME_5883
RECEIVER_APP = Path(os.environ.get("RECEIVER_APP_DIR",
				   str(NINI_ROOT / "Receiver/app")))
RECEIVER_CONN = RECEIVER_APP / "src/connection"
TRACKER_CONN = TRACKER_APP / "src/connection"


def main():
    if not (RECEIVER_CONN / "nini_channel.c").exists():
        print(f"SKIP: receiver source not found at {RECEIVER_CONN}")
        return 0
    binary = Path("/tmp") / f"nini_cross_{os.getpid()}"
    compiler = shlex.split(os.environ.get("CC", "cc"))
    flags = [
        "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
        "-Wno-unused-function", "-Wno-unused-variable", "-Wno-unused-parameter",
        "-I", str(TRACKER_CONN),
        "-I", str(RECEIVER_CONN),
        str(HERE / "test_cross.c"),
        str(TRACKER_CONN / "nini_follow.c"),
        str(RECEIVER_CONN / "nini_channel.c"),
        "-o", str(binary),
    ]
    try:
        subprocess.run(compiler + flags, check=True)
        subprocess.run([str(binary)], check=True)
    finally:
        try:
            binary.unlink()
        except FileNotFoundError:
            pass


if __name__ == "__main__":
    main()
