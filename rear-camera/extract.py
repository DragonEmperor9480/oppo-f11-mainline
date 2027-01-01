"""Generate local big-endian register/value pairs from the OPPO camera tree."""
from pathlib import Path
import re
from struct import pack

root = Path(__file__).resolve().parent
vendor = root.parents[1] / "kernel/oppo/mt6771/drivers/misc/mediatek/imgsensor/src/mt6771/camera_project/oppo6771"


def source(name):
    path, = vendor.glob(f"{name}_mipi_raw/*Sensor.c")
    return re.sub(r"/\*.*?\*/|//[^\n]*", "", path.read_text(), flags=re.S)


def samsung(mode="preview"):
    text = source("s5kgm1sp")
    pairs = []
    for name in ("init", mode):
        body = text.split(f"addr_data_pair_{name}[] = {{", 1)[1].split("};", 1)[0]
        items = [int(t, 0) for t in body.strip().rstrip(",").split(",")]
        if len(items) % 2:
            raise ValueError("unpaired register")
        pairs.extend(zip(items[::2], items[1::2]))
    regs = dict(pairs)
    assert (regs[0x034c], regs[0x034e]) == ((4000, 3000) if mode == "capture" else (2000, 1500))
    if mode == "capture":
        # Keep the image-only output used by the F11 CAMSV preview route.
        # The stock capture auxiliary data setting triggers IMGO_ERR.
        if (regs[0x0d02], regs[0x0114]) != (0x0101, 0x0301):
            raise ValueError("unexpected GM1SP capture output settings")
        image_only = {0x0d02: 0x0001, 0x0114: 0x0300}
        pairs = [(a, image_only.get(a, v)) for a, v in pairs]
    assert 0x100 not in regs
    return b"".join(pack(">HH", *pair) for pair in pairs)


def galaxycore():
    text = source("gc5035")
    pairs = []
    page = 0
    for name in ("sensor_init", "preview_setting"):
        body = text.split(f"static void {name}(void)\n{{", 1)[1].split("\n}", 1)[0]
        # Project 18561 uses IMAGE_HV_MIRROR. Retain the first branch.
        body = re.sub(r"if \(imgsensor.mirror == IMAGE_HV_MIRROR[^\n]*\n\s*(write_cmos_sensor[^;]+;)(?:\s*else[^\n]*\n\s*write_cmos_sensor[^;]+;)+", r"\1", body)
        for line in body.splitlines():
            if not line.strip() or "LOG_INF" in line:
                continue
            m = re.fullmatch(r"write_cmos_sensor\((\w+),\s*(\w+)\);", line.strip())
            if not m:
                raise ValueError(line)
            addr, val = (int(t, 0) for t in m.groups())
            if addr == 0xfe:
                page = val
            if not page and addr == 0x3e and val != 1:
                raise ValueError("streaming write")
            pairs.append((addr, val))
    assert page == 1 and (0x17, 0x83) in pairs
    return b"".join(pack("BB", *pair) for pair in pairs)


for name, data in [("s5kgm1sp", samsung()), ("gc5035", galaxycore()), ("s5kgm1sp-12mp", samsung("capture"))]:
    print(name, len(data), "bytes")
    (root / (name + ".bin")).write_bytes(data)
