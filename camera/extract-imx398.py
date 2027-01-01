#!/usr/bin/env python3
"""Extract OPPO MT6771 IMX398 standby and non-HDR preview data offline."""
from pathlib import Path
import re

here = Path(__file__).resolve().parent
vendor = here.parents[1] / "kernel/oppo/mt6771"
source = vendor / ("drivers/misc/mediatek/imgsensor/src/mt6771/camera_project/"
                   "oppo6771/imx398_mipi_raw/imx398mipiraw_Sensor.c")
text = re.sub(r"/\*.*?\*/|//[^\n]*", "", source.read_text(), flags=re.S)
output = ["/* SPDX-License-Identifier: GPL-2.0-only */",
          "/* Copyright (C) 2016 MediaTek Inc. */",
          "/* Generated from OPPO's MT6771 imx398mipiraw_Sensor.c by extract-imx398.py. */"]
registers = {}
for mode in ("init", "preview"):
    body = text.split(f"addr_data_pair_{mode}_imx398[] = {{", 1)[1].split("};", 1)[0]
    items = [int(s, 0) for s in body.strip().rstrip(",").split(",")]
    if not items or len(items) % 2:
        raise ValueError(f"invalid {mode} register table")
    output += ["", f"static const struct cci_reg_sequence imx398_{mode}[] = {{"]
    for addr, val in zip(items[::2], items[1::2]):
        if not (0 <= addr <= 65535 and 0 <= val <= 255) or (addr == 0x100 and val):
            raise ValueError(f"invalid or streaming write in {mode} at {addr:#x}")
        registers[addr] = val
        output.append(f"\t{{ CCI_REG8(0x{addr:04x}), 0x{val:02x} }},")
    output.append("};")
    print(mode, len(items) // 2, "writes")


def pair(addr):
    return registers[addr] << 8 | registers[addr + 1]


for reg, expected in [(0x136, 24 << 8), (0x34c, 2328), (0x34e, 1748),
                      (0x340, 1920), (0x342, 5536)]:
    if pair(reg) != expected:
        raise ValueError(f"register {reg:#x} gives {pair(reg)}, expected {expected}")
if registers[0x114] != 3:
    raise ValueError("expected four lanes")
print("2328x1748, 4 lanes, total link rate", pair(0x820), "Mbps")
(here / "imx398-regs.h").write_text("\n".join(output) + "\n")
