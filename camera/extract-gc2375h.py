#!/usr/bin/env python3
"""Convert the project-specific GC2375H standby writes to CCI format."""
from pathlib import Path
import re

here = Path(__file__).resolve().parent
src = (here.parents[1] / "kernel/oppo/mt6771/drivers/misc/mediatek/imgsensor/"
       "src/mt6771/camera_project/oppo6771/gc2375h_mipi_raw")
source = (src / "gc2375hmipi_Sensor.c").read_text()
header = (src / "gc2375hmipi_Sensor.h").read_text()
constants = dict(re.findall(r"^#define\s+(\w+)\s+(0x[\da-fA-F]+)", header, re.M))
output = ["/* SPDX-License-Identifier: GPL-2.0-only */",
          "/* Generated from OPPO gc2375hmipi_Sensor.c by extract-gc2375h.py. */",
          "static const struct cci_reg_sequence gc2375h_init[] = {"]
page = 0
for fn in ("sensor_init", "preview_setting"):
    body = source.split(f"static void {fn}(void)\n{{", 1)[1].split("\n}", 1)[0]
    body = re.sub(r"/\*.*?\*/|//[^\n]*", "", body, flags=re.S)
    for line in body.splitlines():
        if not line.strip() or "LOG_INF" in line:
            continue
        match = re.fullmatch(r"write_cmos_sensor\((\w+),\s*(\w+)\);", line.strip())
        if not match:
            raise ValueError(line)
        addr, val = (int(constants.get(t, t), 0) for t in match.groups())
        if addr == 0xfe:
            page = val
        if page == 0 and addr == 0xef and val:
            if fn != "preview_setting" or val != 0x90:
                raise ValueError("unexpected stream command")
            continue
        output.append(f"\t{{ CCI_REG8(0x{addr:02x}), 0x{val:02x} }},")
if page:
    raise ValueError("bank zero required")
output.append("};")
(here / "gc2375h-regs.h").write_text("\n".join(output) + "\n")
print(len(output)-4, "standby writes")
