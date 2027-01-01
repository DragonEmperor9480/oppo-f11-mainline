#!/usr/bin/env python3
"""Run the driver's actual identification routine with stub CCI operations."""
from pathlib import Path
import subprocess
import tempfile

source = (Path(__file__).resolve().parent / "out-oppo/source/drivers/media/i2c/f11-rear.c").read_text()
fn = source[source.index("static int rear_identify("):source.index("static int rear_ctrl(")]
harness = r"""
#include <stdint.h>
#include <assert.h>
typedef uint64_t u64;
typedef uint16_t u16;
static int s5kgm1sp, gc5035;
struct rear_sensor { int *mode; void *map; };
#define CCI_REG8(a) (a)
static int step, fail;
static int bus(int reg, int val) {
    static int regs[] = {0,1,0xf0,0xf1};
    static int vals[] = {-1,-1,-1,-1};
    assert(step < 4 && regs[step] == reg && vals[step] == val);
    return step++ == fail ? -5 : 0;
}
static void cci_read(void *m,int reg,u64 *val,int *rc) {
    static int data[] = {0x08,0xd1,0x50,0x35};
    if (*rc) return;
    *rc = bus(reg,-1);
    if (!*rc) *val = data[step-1];
}
"""
main = r"""
int main(void) {
    for (int k=0;k<2;k++) {
        struct rear_sensor s = { k ? &gc5035 : &s5kgm1sp, 0 };
        int start=k?2:0, end=k?4:2;
        u16 id=0;
        step=start; fail=-1;
        assert(!rear_identify(&s,&id) && step==end && id==(k?0x5035:0x08d1));
        for (fail=start;fail<end;fail++) {
            step=start;
            assert(rear_identify(&s,&id)==-5 && step==fail+1);
        }
    }
}
"""
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp)/"ids"
    subprocess.run(["cc", "-Wall", "-Werror", "-x", "c", "-", "-o", exe],
                   input=harness + fn + main, text=True, check=True)
    subprocess.run([exe], check=True)
print("Both simulated IDs and four bus error paths passed")
