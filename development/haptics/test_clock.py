"""Host arithmetic regression for the exact Mach timer helpers in the board patch."""
from pathlib import Path
import subprocess
import tempfile

patch = Path(__file__).with_name("socrates-mach-clock.patch").read_text()
helpers = patch[patch.index("+uint32_t ml_timebase_scale_num ="):patch.index(" /*\n  * user_cont_hwclock_allowed()")]
assert all(line.startswith("+") for line in helpers.splitlines())
source = """
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
""" + "\n".join(line[1:] for line in helpers.splitlines()) + """
int main(void) {
    assert(socrates_mach_ticks(19200000) == 19200000);
    assert(socrates_timer_ticks(UINT32_MAX) == UINT32_MAX);
    ml_timebase_scale_den = 4;
    ml_timebase_scale_num = 5;
    assert(socrates_mach_ticks(400) == 500); // 48 kHz frame
    for (uint64_t sec = 0; sec <= 86400; ++sec)
        assert(socrates_mach_ticks(sec * 19200000) == sec * 24000000);
    for (uint32_t delta = 0; delta <= 1000000; ++delta) {
        uint32_t ticks = socrates_timer_ticks(delta);
        assert(socrates_mach_ticks(ticks) >= delta);
        if (ticks) assert(socrates_mach_ticks(ticks - 1) < delta);
    }
    assert(socrates_timer_ticks(INT32_MAX) == 1717986918u);
    assert(socrates_timer_ticks(UINT32_MAX) == INT32_MAX);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "timer"
    subprocess.run(["cc", "-std=c11", "-Wall", "-Werror", "-x", "c", "-", "-o", exe],
                   input=source, text=True, check=True)
    subprocess.run([exe], check=True)
print("PASS: Mach clock, 48 kHz frames, 24 h drift, timer rounding and saturation")
