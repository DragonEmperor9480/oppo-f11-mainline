#!/usr/bin/env python3
"""
Userspace bring-up tool for the OPPO F11 touch controller: Synaptics TD4330
(TouchComm over SPI, "zeroflash": firmware is loaded by the host at every
reset). Talks to the chip through spidev and the GPIO character device, so
the protocol can be worked out without rebuilding the kernel.

Wiring (from the stock device tree):
  SPI3 chip select 0, mode 3, 9.6 MHz (bootloader: 1 MHz)
  GPIO1  = ATTN (interrupt), active low
  GPIO42 = touch reset, active low
  (GPIO45 is the LCD reset: never touched here)

usage (as root):
  tcmproto.py bind             bind spidev to the touch SPI device
  tcmproto.py probe            read the bootloader's RMI PDT (no reset)
  tcmproto.py gpio             show ATTN level
  tcmproto.py reset            pulse the touch reset, then probe
  tcmproto.py load FW.img      reset, download firmware + configs, identify
  tcmproto.py events [secs]    print touch reports (after load)
"""
import ctypes, fcntl, glob, os, struct, sys, time, zlib

GPIO_ATTN, GPIO_RESET = 1, 42
SPI_HZ, UBL_HZ = 9600000, 1000000


def _IOC(d, t, nr, size):
    return (d << 30) | (size << 16) | (t << 8) | nr


# ---------------------------------------------------------------- spidev
class SpiIocTransfer(ctypes.Structure):
    _fields_ = [("tx_buf", ctypes.c_uint64), ("rx_buf", ctypes.c_uint64),
                ("len", ctypes.c_uint32), ("speed_hz", ctypes.c_uint32),
                ("delay_usecs", ctypes.c_uint16), ("bits_per_word", ctypes.c_uint8),
                ("cs_change", ctypes.c_uint8), ("tx_nbits", ctypes.c_uint8),
                ("rx_nbits", ctypes.c_uint8), ("word_delay_usecs", ctypes.c_uint8),
                ("pad", ctypes.c_uint8)]


SPI_IOC_WR_MODE = _IOC(1, ord('k'), 1, 1)


def SPI_IOC_MESSAGE(n):
    return _IOC(1, ord('k'), 0, ctypes.sizeof(SpiIocTransfer) * n)


def touch_spi_dev():
    """The SPI device whose DT node is the touchscreen (Oppo's overlay node)."""
    for d in glob.glob('/sys/bus/spi/devices/spi*'):
        try:
            if 'oppo,tp_noflash' in open(d + '/of_node/compatible').read():
                return d
        except OSError:
            pass
    sys.exit('touch SPI device not found (is spi3 enabled?)')


class Spi:
    def __init__(self):
        d = touch_spi_dev()
        nodes = glob.glob(d + '/spidev/spidev*')
        if not nodes:
            sys.exit(f'{d} is not bound to spidev: run "tcmproto.py bind"')
        self.fd = os.open('/dev/' + os.path.basename(nodes[0]), os.O_RDWR)
        fcntl.ioctl(self.fd, SPI_IOC_WR_MODE, struct.pack('B', 3))

    def xfer(self, segs):
        """segs: list of (tx_bytes, speed_hz, delay_us). Returns rx per seg.
        All segments share one chip-select assertion."""
        arr = (SpiIocTransfer * len(segs))()
        keep = []
        for i, (tx, hz, dly) in enumerate(segs):
            tb = ctypes.create_string_buffer(bytes(tx), len(tx))
            rb = ctypes.create_string_buffer(len(tx))
            keep.append((tb, rb))
            arr[i].tx_buf = ctypes.addressof(tb)
            arr[i].rx_buf = 0 if os.environ.get('TXONLY') and hz == SPI_HZ and tx[0] != 0xff else ctypes.addressof(rb)
            arr[i].len = len(tx)
            arr[i].speed_hz = hz
            arr[i].delay_usecs = dly
            arr[i].bits_per_word = 8
        fcntl.ioctl(self.fd, SPI_IOC_MESSAGE(len(segs)), arr)
        return [rb.raw for _, rb in keep]

    # RMI register access used by the micro-bootloader (uBL, RMI F35):
    # 2-byte address, bit 15 set for reads; 1 MHz with 20 us byte delays.
    def rmi_read(self, addr, n):
        segs = [(bytes([(addr >> 8) | 0x80]), UBL_HZ, 20),
                (bytes([addr & 0xff]), UBL_HZ, 20)]
        segs += [(b'\xff', UBL_HZ, 20)] * n
        return b''.join(self.xfer(segs)[2:])

    def rmi_write(self, addr, data):
        return self.xfer([(bytes([(addr >> 8) & 0x7f, addr & 0xff]) + bytes(data), UBL_HZ, 0)])

    # TouchComm (application firmware)
    def read(self, n):
        return self.xfer([(b'\xff' * n, SPI_HZ, 0)])[0]

    def write(self, data):
        self.xfer([(bytes(data), SPI_HZ, 0)])


# ---------------------------------------------------------- GPIO cdev v2
class Gpio:
    GET_LINE = _IOC(3, 0xB4, 0x07, 592)
    GET_VALUES = _IOC(3, 0xB4, 0x0E, 16)
    SET_VALUES = _IOC(3, 0xB4, 0x0F, 16)
    INPUT, OUTPUT = 1 << 2, 1 << 3

    def __init__(self):
        """Use the SoC pin controller: the gpiochip with 192 lines."""
        self.chip = None
        for c in sorted(glob.glob('/dev/gpiochip*')):
            fd = os.open(c, os.O_RDWR)
            info = bytearray(68)
            try:
                fcntl.ioctl(fd, _IOC(2, 0xB4, 0x01, 68), info)   # CHIPINFO
            finally:
                os.close(fd)
            if struct.unpack_from('<I', info, 64)[0] == 192:
                self.chip = c
        if not self.chip:
            sys.exit('SoC gpiochip (192 lines) not found')

    def request(self, line, flags, value=0):
        req = bytearray(592)
        struct.pack_into('<I', req, 0, line)                 # offsets[0]
        req[256:256 + 9] = b'tcmproto\0'                     # consumer
        struct.pack_into('<Q', req, 288, flags)              # config.flags
        if flags & self.OUTPUT:                              # initial value attr
            struct.pack_into('<I', req, 288 + 8, 1)          # num_attrs
            # attrs[0]: id=2 (OUTPUT_VALUES), values, mask
            struct.pack_into('<IIQQ', req, 288 + 32, 2, 0, value & 1, 1)
        struct.pack_into('<I', req, 288 + 272, 1)            # num_lines
        fd = os.open(self.chip, os.O_RDWR)
        try:
            fcntl.ioctl(fd, self.GET_LINE, req)
        finally:
            os.close(fd)
        return struct.unpack_from('<i', req, 588)[0]

    def get(self, lfd):
        buf = bytearray(struct.pack('<QQ', 0, 1))
        fcntl.ioctl(lfd, self.GET_VALUES, buf)
        return struct.unpack('<QQ', buf)[0] & 1

    def set(self, lfd, v):
        fcntl.ioctl(lfd, self.SET_VALUES, bytearray(struct.pack('<QQ', v & 1, 1)))


# ---------------------------------------------------------------- helpers
def hexs(b, n=48):
    b = bytes(b)
    return ' '.join(f'{x:02x}' for x in b[:n]) + (' ...' if len(b) > n else '')


def bind():
    d = touch_spi_dev()
    name = os.path.basename(d)
    if glob.glob(d + '/spidev/spidev*'):
        print(f'{name} already bound to spidev')
        return
    open(d + '/driver_override', 'w').write('spidev')
    open('/sys/bus/spi/drivers_probe', 'w').write(name)
    print(f'{name} ->', [os.path.basename(x) for x in glob.glob(d + '/spidev/*')])


def probe(spi):
    """Read the RMI page description table of the micro-bootloader."""
    pdt = spi.rmi_read(0x00e9, 6)
    print('PDT @0xe9:', hexs(pdt))
    q, c, ctl, data, ver, fn = pdt
    print(f'  function F${fn:02x}: query={q:#04x} cmd={c:#04x} ctrl={ctl:#04x} data={data:#04x}')
    if fn != 0x35:
        print('  not the F35 micro-bootloader (already running firmware, or no response)')
        print('  raw TouchComm read:', hexs(spi.read(16)))
        return None
    query = spi.rmi_read(q, 8)
    print('  F35 query:', hexs(query))
    return pdt


def reset(gpio):
    lfd = gpio.request(GPIO_RESET, Gpio.OUTPUT, 1)
    gpio.set(lfd, 0)
    time.sleep(0.02)
    gpio.set(lfd, 1)
    time.sleep(0.012)            # RESET_TO_HDL_DELAY_MS
    return lfd


def attn(gpio):
    lfd = gpio.request(GPIO_ATTN, Gpio.INPUT)
    v = gpio.get(lfd)
    os.close(lfd)
    return v


# ----------------------------------------------------- firmware image file
def parse_image(path):
    d = open(path, 'rb').read()
    if d[:4] == b'FwUp':              # Oppo wrapper: 80-byte header
        d = d[80:]
    magic, n = struct.unpack_from('<II', d, 0)     # header: magic, num_of_areas
    assert magic == 0x4818472b, 'bad image magic'
    areas = {}
    for i in range(n):
        off = struct.unpack_from('<I', d, 8 + 4 * i)[0]
        amagic = struct.unpack_from('<I', d, off)[0]
        if amagic != 0x7c05e516:
            continue
        ident = d[off + 4:off + 20].split(b'\0')[0].strip().decode()
        flags, addr, length, csum = struct.unpack_from('<IIII', d, off + 20)
        content = d[off + 36:off + 36 + length]
        ok = (zlib.crc32(content) & 0xffffffff) == csum
        areas[ident] = content
        print(f'  area {ident:14s} len={length:6d} crc {"ok" if ok else "BAD"}')
    return areas


# ---------------------------------------------------------- TouchComm I/O
def tcm_read_msg(spi, timeout=1.0):
    """Read one message: returns (code, payload) or (None, raw)."""
    end = time.time() + timeout
    while time.time() < end:
        hdr = spi.read(4)
        if hdr[0] == 0xa5 and hdr[1] != 0x00:
            code, length = hdr[1], hdr[2] | hdr[3] << 8
            if length == 0:
                return code, b''
            body = spi.read(length + 3)          # a5 03 <payload> 5a
            if body[0] != 0xa5 or body[1] != 0x03:
                return code, b'?' + body
            return code, body[2:2 + length]
        time.sleep(0.005)
    return None, hdr


MAX_WRITE = 1024        # identify report: max_write_size


def tcm_cmd(spi, cmd, payload=b'', timeout=2.0):
    """Send a command (split into MAX_WRITE chunks, continuation chunks
    start with CMD_CONTINUE_WRITE) and wait for its status response."""
    stream = bytes([len(payload) & 0xff, len(payload) >> 8]) + bytes(payload)
    space = MAX_WRITE - 1
    for i in range(0, len(stream), space):
        spi.write(bytes([cmd if i == 0 else 0x01]) + stream[i:i + space])
    end = time.time() + timeout
    while time.time() < end:
        code, data = tcm_read_msg(spi, timeout=end - time.time())
        if code is None:
            break
        if code < 0x10:                  # status code: response to us
            return code, data
        print(f'    (report {code:#04x} while waiting: {hexs(data, 24)})')
    return None, b''


def download_configs(spi, areas, status):
    """Host download of the touch and display configs (CMD_DOWNLOAD_CONFIG)
    until the firmware stops asking. status: firmware_status bits
    (bit1 need_disp_config, bit2 need_app_config)."""
    for _ in range(6):
        if status & 0x4:
            cfg, kind, name = areas['APP_CONFIG'], 1, 'touch'
            cfg += b'\0' * (-len(cfg) % 8)
        elif status & 0x2:
            cfg, kind, name = areas['DISPLAY'], 2, 'display'
        else:
            print('all configs downloaded')
            return True
        code, data = tcm_cmd(spi, 0x30, bytes([1, kind]) + cfg, timeout=3)
        print(f'  {name} config ({len(cfg)} B): status {code}, fw_status {hexs(data)}')
        if code != 0x01 or len(data) < 2:
            return False
        status = data[0] | data[1] << 8
    return False


def main():
    a = sys.argv[1:] or ['probe']
    if a[0] == 'bind':
        return bind()
    if a[0] == 'gpio':
        return print('ATTN (gpio1) =', attn(Gpio()))
    spi = Spi()
    if a[0] == 'probe':
        probe(spi)
    elif a[0] == 'reset':
        gpio = Gpio()
        os.close(reset(gpio))
        time.sleep(0.1)
        probe(spi)
    elif a[0] == 'load':
        areas = parse_image(a[1])
        gpio = Gpio()
        rfd = reset(gpio)
        pdt = probe(spi)
        if not pdt:
            return
        ctrl = pdt[2]
        app = areas['F35_APP_CODE']
        print(f'writing {len(app)} bytes of application firmware')
        spi.rmi_write(ctrl + 18, b'\x04')               # F35_WRITE_FW_TO_PMEM
        spi.rmi_write(ctrl + 22, app)
        time.sleep(0.02)
        code, data = tcm_read_msg(spi, 1.0)
        print('after download:', hex(code) if code else None, hexs(data))
        code, data = tcm_read_msg(spi, 1.0)          # HDL status report
        print('hdl status:', hex(code) if code else None, hexs(data))
        if code != 0x1b:
            return
        if not download_configs(spi, areas, data[0] | data[1] << 8):
            return
        # the firmware restarts in application mode; show what it says,
        # then any touch reports
        end = time.time() + (float(a[2]) if len(a) > 2 else 20)
        while time.time() < end:
            code, data = tcm_read_msg(spi, 0.5)
            if code:
                print(f'report {code:#04x}: {hexs(data, 40)}')
        os.close(rfd)
    elif a[0] == 'cmd':                  # cmd CODE [hexpayload]
        code, data = tcm_cmd(spi, int(a[1], 0), bytes.fromhex(a[2]) if len(a) > 2 else b'')
        print('status', code, 'len', len(data), hexs(data, 64))
    elif a[0] == 'events':
        secs = float(a[1]) if len(a) > 1 else 10
        tcm_cmd(spi, 0x02)            # identify: wakes the report stream
        end = time.time() + secs
        last = None
        while time.time() < end:
            code, data = tcm_read_msg(spi, 0.5)
            if code == 0x11:
                fingers = decode_touch(data)
                if fingers != last:
                    print(f'{time.time():.2f}', fingers or 'no touch', flush=True)
                    last = fingers
            elif code:
                print(f'report {code:#04x}: {hexs(data, 40)}', flush=True)


def decode_touch(data):
    """Touch report for this firmware's report config (CMD 0x25):
    27-byte header, then per active object index:4 class:4 x:12 y:12,
    bit fields LSB first."""
    out = []
    for o in range(27, len(data) - 3, 4):
        v = int.from_bytes(data[o:o + 4], 'little')
        idx, cls, x, y = v & 0xf, (v >> 4) & 0xf, (v >> 8) & 0xfff, (v >> 20) & 0xfff
        if cls:
            out.append((idx, cls, x, y))
    return out


if __name__ == '__main__':
    main()
