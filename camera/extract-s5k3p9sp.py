#!/usr/bin/env python3
"""Extract the F11 front sensor's SRAM patch and preview script from OPPO source."""
import re
import struct
from pathlib import Path

root = Path(__file__).resolve().parents[2]
source = root / 'kernel/oppo/mt6771/drivers/misc/mediatek/imgsensor/src/common/v1_1/s5k3p9sp_mipi_raw/s5k3p9spmipiraw_Sensor.c'
text = re.sub(r'//[^\n]*|/\*.*?\*/', '', source.read_text(), flags=re.S)

def words(name):
    data = text.split(name+'[] = {', 1)[1].split('}', 1)[0]
    return [int(v.strip(), 0) for v in data.split(',') if v.strip()]

def registers(data):
    return [(int(a,16), int(v,16)) for a,v in re.findall(
        r'write_cmos_sensor_16_16\((0x\w+),\s*(0x\w+)\)',data)]

# The Android driver sends an array of little-endian words as one I2C
# message. Keep the 0x6f12 data-port address at the start of the patch.
patch = b''.join(struct.pack('<H',x) for x in words('uTnpArrayInit'))
init = text.split('static void sensor_init(void)',1)[1].split('#else',1)[0]
pre, post = map(registers,init.split('iWriteRegI2C('))
preview = words('addr_data_pair_preview')
mode = list(zip(preview[::2],preview[1::2],strict=True))
assert patch[:2] == b'\x6f\x12' and pre[-1] == (0x602a,0x3f4c)
assert pre[:2] == [(0x6028,0x4000),(0x6010,1)]
assert [dict(mode)[x] for x in (0x034c,0x034e,0x340,0x342,0x0114)] == [2320,1744,2608,7152,0x300]
assert all(reg!=0x0100 for reg,_ in pre+post+mode)
print('bytes, pre, post, mode:',len(patch),len(pre),len(post),len(mode))
out = root/'mainline-port/firmware/camera'
out.mkdir(exist_ok=True)
(out/'s5k3p9sp.bin').write_bytes(patch)
# The sensor's embedded code stays outside the kernel tree.
with (Path(__file__).parent/'s5k3p9sp-regs.h').open('w') as f:
    f.write('/* SPDX-License-Identifier: GPL-2.0-only */\n')
    f.write('/* Samsung S5K3P9SP register settings from OPPO MT6771. */\n')
    for name,values in [('bootstrap',pre[2:]),('global',post),('preview',mode)]:
        f.write(f'\nstatic const struct cci_reg_sequence s5k3p9sp_{name}[] = {{\n')
        for reg,value in values:
            f.write(f'\t{{ CCI_REG16(0x{reg:04x}), 0x{value:04x} }},\n')
        f.write('};\n')
