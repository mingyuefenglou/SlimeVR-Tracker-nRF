#!/usr/bin/env python3
"""Extract test_mode_get/test_mode_user_set and assert LED feedback only on real state change."""
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = Path(os.environ.get("TRACKER_SOURCE_ROOT", HERE.parents[2]))  # Tracker/app
sys.path.insert(0, str(HERE.parent / "harness/python"))
from c_extract import extract_block  # noqa: E402


def function(source, name):
    pattern = r'^[\w \t*]+\b' + re.escape(name) + r'\s*\([^;{}]*\)\s*\{'
    return extract_block(source, pattern)


PRELUDE = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

typedef struct { int v; } atomic_t;
static int atomic_get(const atomic_t *a) { return a->v; }
static int atomic_set(atomic_t *a, int v) { int old = a->v; a->v = v; return old; }

#define LOG_INF(...) ((void)0)

enum { LED_OWNER_SYSTEM = 0 };
enum { LED_SUCCESS = 1 };

static int led_maintenance_calls;
static bool led_maintenance_last;
static int led_request_event_calls;
static int led_request_event_success;
static uint32_t next_request = 1;
static uint32_t next_event = 1;
static uint32_t led_request_id(void) { return next_request++; }
static uint32_t led_event_id(void) { return next_event++; }
static void led_maintenance_publish(int owner, bool active)
{
	(void)owner;
	led_maintenance_calls++;
	led_maintenance_last = active;
}
static int led_request_event(int owner, uint32_t request_id, uint32_t event_id, int semantic)
{
	(void)owner;
	(void)request_id;
	(void)event_id;
	led_request_event_calls++;
	if (semantic == LED_SUCCESS) {
		led_request_event_success++;
	}
	return 0;
}

static atomic_t test_mode_active;
static atomic_t test_mode_target_tps;
'''

TEMPLATE = r'''
int main(void)
{
	assert(!test_mode_get());
	/* 首次开启：一次 LED_SUCCESS + maintenance 发布 */
	test_mode_user_set(true);
	assert(test_mode_get());
	assert(led_request_event_calls == 1 && led_request_event_success == 1);
	assert(led_maintenance_calls == 1 && led_maintenance_last == true);
	/* 重复开启：不再追加 LED 事件（v39 每次调用都会再闪一次） */
	test_mode_user_set(true);
	assert(test_mode_get());
	assert(led_request_event_calls == 1);
	assert(led_maintenance_calls == 2 && led_maintenance_last == true);
	/* 关闭：一次 LED_SUCCESS + maintenance false */
	test_mode_user_set(false);
	assert(!test_mode_get());
	assert(led_request_event_calls == 2 && led_request_event_success == 2);
	assert(led_maintenance_calls == 3 && led_maintenance_last == false);
	/* 重复关闭：不再追加 LED 事件 */
	test_mode_user_set(false);
	assert(!test_mode_get());
	assert(led_request_event_calls == 2);
	assert(led_maintenance_calls == 4 && led_maintenance_last == false);
	printf("test_mode_feedback: all tests passed\n");
	return 0;
}
'''


def main():
    source = (ROOT / "src/system/test_mode.c").read_text()
    parts = [
        PRELUDE,
        function(source, "test_mode_get"),
        function(source, "test_mode_user_set"),
        TEMPLATE,
    ]
    with tempfile.TemporaryDirectory(prefix="tracker-test-mode-feedback-") as directory:
        generated = Path(directory) / "test.c"
        generated.write_text("\n".join(parts))
        binary = Path(directory) / "test"
        compiler = shlex.split(os.environ.get("CC", "cc"))
        subprocess.run(
            compiler + [
                "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                "-Wno-unused-function", "-Wno-unused-variable",
                str(generated), "-o", str(binary),
            ],
            check=True,
        )
        subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()
