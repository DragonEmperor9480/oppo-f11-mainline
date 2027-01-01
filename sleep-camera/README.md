# OPPO F11 sleep and camera test build SC1

The installed baseline at build time was v55, kernel 7.4.0-rc7+ build 46.
SC1 uses branch `mt6771-oppo-op4883` at the revision recorded in
`revision`. The test release is `7.4.0-rc7-f11-sc1+`. It uses the same
initramfs and recovery overlay as v55. The shared output directory and
installed system have not been changed by the offline build.

## Reproduce and deploy

- Run `build` and then `package` here. The build uses bubblewrap to mount a
  private copy over out-oppo in the build namespace. It starts from the
  F11 configuration and applies `../configs/sleep-camera.config`.
- `../camera/extract-s5k3p9sp.py` reads the OPPO vendor source and generates
  the SRAM patch and register arrays. Compare the header with the copy
  in drivers/media/i2c before rebuilding if the vendor code changes.
- Verify `sha256sum -c SHA256SUMS`. The module archive contains the new
  release's 21 kernel modules, depmod indexes and front sensor firmware.
  It contains no radio calibration data. Preserve the existing radio data.
- Coordinate testing with the fingerprint developer. Before booting SC1,
  install the module archive relative to / on Denial. Preserve the installed
  release directory. The fingerprint configuration and Trustonic firmware
  are release-relative on this device. Ensure the same two directories
  (`fingerprint` and `firmware`) are present under the SC1 release too.
  Check the current boot hash and save a verified rollback image before
  replacing only boot. Never flash the module archive as a partition.
- If the shared branch or installed image advances, rebase the test on
  the current phone configuration and ramdisk before testing.
- The archive and boot image are local test builds. See the hardware log below.

## Suspend

v55 exports an empty /sys/power/state. Its DT deliberately removes MT8183
CPU idle states. The stock MT6771 sleep implementation coordinates SPM,
SSPM and clock state around a vendor idle call. The stock suspend value
0x1010005 is not a standalone idle state to advertise to cpuidle.

SC1 enables the system suspend framework, PM test support, MT6358 RTC
and charger wake. The charger stops software-managed charging during
system sleep because its temperature worker cannot run then. A failed
stop aborts the transition. Resume immediately queues another gauge check.
Charging can pause if the phone sleeps with power connected. Do not enable
unattended sleep while charging until wake and charging have been tested.

Use `test-sleep report` first on the phone. Check /sys/power/mem_sleep,
RTC time and wakealarm availability. Test the RTC alarm while awake before
depending on it. Run the devices stage before an actual suspend. Verify
USB, display, touch, radios, charger status and temperature monitoring
after each stage. The s2idle and deep stages request a 12 second alarm.
Do not repeat the failed deep test on this firmware without new diagnostics. A
successful s2idle cycle alone does not establish deep sleep. Compare
unplugged discharge over equal screen-off intervals before claiming savings.

## Camera evidence and limits

**Update from [RC2](../rear-camera/README.md)**. The fitted rear pair is
S5KGM1SP at 4-002d and GC5035 at 2-0037. The earlier Sony and GC2375H
candidates below were ruled out by measurements. Do not use their tables
on this phone.

The stock device tree lists alternate sensors. OPPO's MT6771
`imgsensor_hwcfg_mt6771.c` selects the 18531 power sequence for 18561,
with the 18561 EEPROM table naming these candidates. Confirm IDs on the phone.

| Position | Candidate | Expected ID | I2C bus and candidate 7-bit addresses | Reset or PWDN | MCLK |
|---|---|---|---|---|---|
| Rear | IMX398 | 0x0398 | 4 at 0x1a or 0x10 | GPIO101 | GPIO99 |
| Front | S5K3P9SP | 0x3109 | 4 at 0x10 or 0x2d | GPIO109 | GPIO108 |
| Rear depth | GC2375H | 0x2375 | 2 at 0x17 | GPIO102, active-high PWDN | GPIO100 |

Only the front sensor is enabled in SC1. Its digital rail uses GPIO177,
analog VCAMA2 at 2.8 V and shared VCAMIO. The probe reads the chip ID
and powers down. Firmware uploads only when starting a stream. If 0x10
does not match, verify the bus and try 0x2d with only the front rail on.
The stock camera_sub@35 is a generic client, not proof of sensor address.

The 18561 table in the stock ARM64 libcameracustom.so at virtual address
0x1e6014 has rows starting (0,0,0), (1,2,2), (2,1,1). libcam.halsensor.so
maps CSI ports 0/1/2 to receiver indices 0/2/4 and sets the third D-PHY
selector at offset 0x24 with clock lane 2. The front path assumes CSI2,
SENINF5, mux 2 and CAMSV3. Physical data lane order 1,3,0,4, mux output,
raw DMA port and Bayer order are hypotheses. SPI 260 and CAMSV3 base
0x1a052000 come from the F11 stock DT. LARB6 port 13 is CAM_SOC2.

Check dmesg for the ID and media-ctl topology before running `test-front`.
That helper requests three frames, counts bytes and discards the stream.
A byte count cannot prove correct Bayer order or image quality.
No rear camera driver, autofocus, exposure loop, tuning or ISP integration
has been completed. This is a raw capture experiment.

Sources include the local vendor ROM, [OPPO kernel](https://github.com/oppo-source/android_kernel_oppo_mt6771)
and [MT8183 camera drivers](https://github.com/vpavlin/mt8183-camera/tree/c00ad16).
The latter repository is preserved under upstream. The kernel commits
retain original authors and source links.

## Hardware log on Denial Mobile, 2026-12-18

- SC1 build 48 booted from the phone's boot partition with the v55 ramdisk
  and the SC1 module tree. The MT6358 RTC and both system sleep modes
  appeared. The physical front sensor returned 0x3109 at 4-0010.
- SC1b build 49 (revision-b) uses that ID. The media graph linked to
  SENINF sink 2, source 6 and CAMSV3. The CSI bus uses SGRBG10. The
  capture node currently offers GRBG8 for this bus code. Three 2320x1744
  frames produced 12,138,240 bytes and three CAMSV interrupts. A repeat
  had changing checksums but a very narrow brightness range near black.
- An awake RTC alarm fired. The devices test failed with EBUSY at
  11201000.usb with CDC active. Using UDC soft_connect to disconnect
  before suspend and reconnect afterwards allowed the devices test to pass.
  With radios running, a short s2idle cycle triggered a CONSYS firmware
  reset and wlan0 disappeared. Switching Bluetooth and Wi-Fi off first
  and restoring them on resume recovered both radios. The power button
  woke the phone during a subsequent s2idle test.
- Denial ships 70-phone-no-sleep.conf. The test scripts use a transient
  /run override with an explicit freeze or mem state. Run them in a
  detached system service because USB SSH disappears during the test.
  check-deep requires the RTC interrupt counter to advance in s2idle before
  attempting deep sleep. The radio scripts assume Wi-Fi was on initially.
- On the next run the 12-second s2idle test passed. The RTC IRQ count rose
  from 4 to 5. The subsequent journal ends at "PM: suspend entry (deep)"
  at 12:58:24 IST and the phone needed a reboot. The exact failure point
  is unknown. Keep deep sleep disabled in routine use. A future diagnostic
  should isolate the platform, processors and core PM test stages before
  investigating the firmware call.
- SC1c was built offline. SC1d (revision-d, build 50) booted and selects
  [s2idle] deep. Denial still disables automatic suspend. Wi-Fi connected,
  /dev/tee_fp remained present and the battery reported full. The SC1b
  backup is /var/tmp/sc1d.x4KmGm/boot-sc1b.bin and the original v55 boot
  backup is /var/tmp/sc1.4nXBHh/boot-v55.bin. Only boot was replaced.
- SC1d accepts exposure 3–2605 lines and analogue gain 32–1024 (32 is 1x).
  On the phone, test-exposure measured mean pixel values of 16.22 at
  256/32, 18.06 at 2200/32 and 31.63 at 2200/256. A bounded local
  300-frame FFplay test exited successfully. The image needs visual
  verification. No frames were saved. Scripts are in ~/sc1 on Denial.

SC1b through SC1d retain the SC1 module ABI. Their build scripts reuse
the private SC1 output tree. Each revision file identifies the corresponding
kernel source commit. The install scripts are specific to one source boot
hash and one target image. They are not general updaters.

## Using the SC1d camera

Launch **F11 Front Camera** in Denial or run `~/sc1/front-preview` from
a terminal inside the graphical session. Tap **Close camera** to exit. This is a local
viewfinder only. It takes four metering frames on startup to choose
an initial exposure. Close and reopen after a large lighting change.
For manual settings, try `~/sc1/front-preview 2200 256`. The optional
third argument is a frame limit. The GTK 3 viewfinder replaces the hidden FFplay window. It rotates
the transposed Bayer preview 180 degrees to correct the upside-down
portrait image on this handset. It exits on loss of window focus or a
frame timeout. With direct V4L2 memory mapping and a separate capture thread,
the automatic metering test captured 300 frames at 30.0 fps with 299 distinct
window draws and zero skipped camera buffers.

The desktop entry is installed for ezio. It uses front-preview, meter-front,
test-front and the ARM64 viewfinder-fast binary under ~/sc1. The metering code assumes the SC1d GRBG8 DMA
format and measured black level. The gain and exposure are reset on exit.

## Front camera color follow-up

The owner confirmed the orientation and smoothness on 2026-12-18. Colors
still look worse than in stock Android. Leave tuning for a later pass.
The preview assumes GRBG8, averages each 4×4 block, subtracts a fixed black
level of 16 and applies the same square-root curve to all three channels.
Exposure is metered once at startup. The cause of the color cast is unverified.

First check Bayer order and black level using a neutral target and known
red and blue patches. Then test white balance, a calibrated color matrix,
tone mapping and continuous exposure under daylight and indoor lighting.
Check whether the ROM or module EEPROM contains usable calibration data.
Evaluate noise reduction and lens shading separately. Preserve portrait
orientation and repeat the 300-frame test after each change.

## Historical rear sensor candidates before RC2

On 2026-12-18 the running SC1d media graph exposed only the S5K3P9SP
through SENINF and CAMSV3 at /dev/video0. Neither rear module is bound.
The names in the candidate table come from vendor source. Verify power,
clock and reset sequencing, then read the rear module IDs before choosing
drivers. The main candidate shares I2C4 with the front sensor, which
already occupies 0x10. Keep the front sensor powered down during rear
identification and check 0x1a first. A failed probe alone cannot identify
the module. Confirm the CSI route before testing raw capture.

Run `../camera/extract-imx398.py` to generate imx398-regs.h from the
oppo6771 project-specific driver. It checks standby, clock, lane count,
line and frame lengths and output dimensions. There are 1004 initial and
80 preview writes, 2328x1748 and 3192 Mbps total. The vendor identification
routine selects OTP page 0x1f via 0x0a02, starts the read at 0x0a00,
waits 10 ms and combines 0x0a29 and the upper nibble of 0x0a2a. Do not
use these settings until the rear power sequence and module ID are verified.
The depth candidate uses ID registers 0xf0 and 0xf1.
