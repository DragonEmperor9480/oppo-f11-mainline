# F11 rear cameras on Denial Mobile

Photo1 build 54 (kernel commits `94f6c90654c8` and `005e2c5b5ace`) adds 12 MP stills.
AF1 build 53 (kernel `f783180cdb9b`) adds rear autofocus on top of RC2.
RC2 build 52, kernel commit `aee4ad0f5bf2`, booted on 2026-12-18.
The Android boot arguments confirm project 18561. Its EEPROM table names
a different sensor pair. Use these actual hardware readings on this phone.

| Camera | Device | ID | Result |
|---|---|---|---|
| Main | Samsung S5KGM1SP 4-002d | 0x08d1 | CSI0 to SENINF pad 0 and CAMSV1, 2000×1500 preview and 4000×3000 stills, GBRG8 |
| Depth | GalaxyCore GC5035 2-0037 | 0x5035 | Driver bound with 1.2 V VCAMD. No CSI route yet |
| Front | Samsung S5K3P9SP 4-0010 | 0x3109 | CSI2 to CAMSV3, 2320×1744 GRBG8 |

Use **F11 Rear Camera** or **F11 Front Camera**. Both launchers share a
camera lock. Close one before starting the other. Depth fusion and Android ISP tuning remain open.

## Rear still photos

Open **F11 Rear Camera**, tap the subject to focus and press **Take photo**.
The shutter waits for a running focus scan. Preview pauses for about 0.8–0.9 s
and resumes automatically. Photos land in `~/Pictures/Camera/` as quality 95
JPEGs. The app rotates clockwise to fixed portrait (3000×4000). Confirm
real-world orientation and color on the phone. Landscape rotation is pending.

The app keeps the lens open, uses `test-photo` for the 576 MHz still mode
and restores 600 MHz preview with `test-rear`. A worker interpolates GBRG
pixels, applies the preview color settings at shutter time and publishes the completed JPEG with a
hard link to avoid overwriting existing photos. Raw frames stay in memory.

On build 54, three raw frames totaled 36,000,000 bytes. Two consecutive
JPEGs decoded with FFmpeg at 3000×4000. Mode changes took 823 and 908 ms.
A blocked Pictures directory produced two save errors with no partial files
and preview continued. The production launcher ran at 29.4 fps and the lens
suspended after exit. The host test `../sleep-camera/test-photo.c` checks
synthetic Bayer colors and rotation, including edges.

To reproduce Photo1 use `extract.py`, `build-focus` at the Photo1 kernel
revision, `package-photo1` and `build-rear`. Verify `sha256sum -c SHA256SUMS-photo1`.
Use the corrected `s5kgm1sp-12mp.bin`. The original capture table caused
CAMSV DMA errors (0x10000). Capture now matches preview at 0x0d02 (0x0001)
and 0x0114 (0x0300). The AF1-only installer checks the corrected firmware.
The phone's AF1 boot backup is `/var/tmp/photo1.VKIdL4/boot-af1.bin`.
Keep `test-photo`, `test-rear`, `meter-rear`, `rear-preview` and
`viewfinder-rear` in `~/sc1`. Install `f11-rear.desktop` under
`~/.local/share/applications/`. Production builds omit `F11_SHUTTER_TEST`.

## Rear color and automatic white balance

The 2026-12-19 app update runs on Photo1 without kernel changes. In
`../sleep-camera/color.inc`, the capture thread estimates red and blue
gains relative to green every sixth frame. It samples 8×8 patches, subtracts
a black level of 16, rejects dark, clipped and extreme colors and takes
weighted median channel ratios. Well-exposed patches get more weight than
shadows, capped at 64 per patch. Fewer than 48 usable patches leave gains unchanged.
Initial fallback gains are 1.65 for red and blue. After the first measurement
each update blends 22% of the new estimate into the previous gains.

Preview and JPEG share a highlight roll-off, sRGB transfer curve and a
16% saturation boost. Each JPEG takes a private copy of the preview tables.
This is an initial tuning pass. Large areas of one color can bias the estimate.
A neutral target and a color chart under multiple lights are still needed
to validate the gains and fit a sensor-specific color matrix.

Run `F11_COLOR_DEBUG=1 ~/sc1/rear-preview auto auto 150` to log gain
estimates. In a dim scene the production build drew 150/150 frames at
30.1 fps with no skips, red gain 1.55–1.58 and blue gain 1.89–1.92.
Two temporary 3000×4000 JPEGs decoded successfully. Host test
`../sleep-camera/test-color.c` covers synthetic light changes, rejection,
neutral rendering and frozen shutter settings. Build with `./build-rear`.
The previous binary is `~/sc1/viewfinder-rear.photo1` on the phone.

A same-frame comparison of the original and weighted estimates using
`../sleep-camera/check-balance.c` measured center RGB 146/166/175 and
162/166/170 respectively. This diagnostic reads a stream of 2000×1500
GBRG8 frames on stdin, prints statistics for the central fifth on each axis
and ignores dark and clipped green samples. The comparison measures
channel spread in one scene. Target reflectance and illumination were
unverified. Do not use these numbers as fixed gains.

## Preview tests

The rear test counted 9,000,000 bytes for three frames. Repeated frames
had different checksums. The metered viewfinder drew 149 of 150 frames
at 30.1 capture fps, with no skipped buffers. The front test passed before
and after rear capture with 12,138,240 bytes each time. Use media entity
names because /dev/video numbering changed after adding CAMSV1.

## Rear autofocus

Open **F11 Rear Camera**. The first scan targets the center. Tap a subject
inside the image to refocus. Yellow indicates a scan, green indicates a
verified contrast peak and orange indicates low or unstable contrast.
Keep the subject still for about two seconds. Focus stays fixed until
the next tap. Continuous tracking remains future work.

The stock lens table in the local ARM64 libcameracustom.so maps GM1SP
module 0x0600 to AK7374. The module EEPROM on I2C4 at 0x50 begins with
06 00. The little-endian words at 0x94 and 0x92 give 119 and 895.
Use this range only for the tested module. The kernel exposes the lens as
`ak7375 4-000c` through the shared AK73xx driver, with VLDO28 at 2.8 V
and VCAMIO at 1.8 V. The position control uses ten bits.

The viewfinder measures green-channel contrast in the selected region,
refines the best coarse result and checks the final position. It reverts
to the previous position when contrast is too weak or the peak moves.
The final test locked at 143 with a 0.143 final score against a 0.148
peak. It drew 150 of 150 frames at 30.1 fps. Closing the app suspended
the VCM and disabled VLDO28. Front capture still returned 12,138,240
bytes for three frames. A controlled near/far chart test is pending.

To repeat, run `F11_AF_DEBUG=1 ~/sc1/rear-preview auto auto 150` in the
phone session. Host test `../sleep-camera/test-focus.c` uses a mock lens
to test corner taps, travel limits, low contrast and an unstable subject.
Use `build-focus`, `package-af1` and `build-rear` for this revision.
The AF1 installer targets the exact RC2 image and must not be rerun on
AF1. The full RC2 backup is `/var/tmp/af1.iENP1K/boot-rc2.bin` on the
phone. The previous launcher and viewfinder are in ~/sc1 with .rc2 suffixes.

## Rear camera checklist

Last checked on Photo1, 2026-12-19. Next priority is image quality. Keep the current 30 fps preview as the baseline.

### Verified on the phone

- [x] Read the main and depth sensor IDs and bind both kernel drivers.
- [x] Stream 2000×1500 main-camera frames and display them in F11 Rear Camera.
- [x] Set exposure and analogue gain manually or meter once at launch.
- [x] Switch back to the front camera after closing the rear preview.

### Focus and still photos

- [x] Identify the actuator and power supply. Implement center and tap autofocus.
- [ ] Check repeated near and distant targets with a stationary chart.
- [ ] Evaluate continuous tracking for video.
- [x] Capture 4000×3000 frames, restore preview and decode saved JPEGs.
- [ ] Confirm physical pixel binning and verify orientation with a real scene.
- [ ] Rotate photos according to phone orientation.
- [ ] Investigate full 48 MP capture. The project-specific OPPO
      `s5kgm1spmipiraw_Sensor.c` has a 4000×3000 capture table. An
      8000×6000 sensor output mode remains unconfirmed.
- [ ] Synchronize the flash with exposure and test for partially lit frames.

### Image quality

- [ ] Confirm rear orientation, Bayer order and black level on the display.
- [ ] Add continuous auto-exposure and test transitions between shade and sun.
- [x] Apply automatic white balance and tone correction to preview and JPEG.
- [ ] Compare neutral targets in daylight and indoor lighting.
- [ ] Check available calibration data and tune color correction and tone curves.
- [ ] Tune noise reduction and sharpening while preserving detail and preview speed.
- [ ] Investigate HDR support and test scenes with bright and dark areas.

### Depth, video and apps

- [ ] Route the GC5035 through CSI and verify depth-camera streaming.
- [ ] Calibrate and synchronize both rear sensors for portrait mode and depth fusion.
- [ ] Add video recording and verify saved clips play back at the intended frame rate.
- [ ] Integrate with Denial's native Camera app and test switching cameras.

After changes, repeat `~/sc1/test-rear`, `~/sc1/rear-preview auto auto 150`
and `~/sc1/test-front` in sequence. Record frame counts, preview speed and
any regressions against the RC2 results above.

## Reproduction and recovery

Run `python3 extract.py` against the local OPPO project source to generate
the register files. `build` uses the private output tree and `package-rc2`
uses the v55 ramdisk. Verify image and file hashes before deployment.
`install-rc2` only supports a verified RC1 source image. Do not rerun it
on RC2. The SC1d and RC1 full boot backups on the phone are respectively
`/var/tmp/rc1.dFtapL/boot-sc1d.bin` and `/var/tmp/rc2.M5CYxg/boot-rc1.bin`.
The release string and installed modules are unchanged. The temporary
modem test stopped on reboot.

`build-rear` compiles the GTK viewfinder from the shared sleep-camera
source with F11_REAR defined. The phone uses ~/sc1/{test-rear,meter-rear,
rear-preview,viewfinder-rear,report2}. The desktop entry is installed
under ~/.local/share/applications. `python3 test-ids.py` checks both ID
reads and all four simulated read failures.

## Historical RC1 identification attempt

RC1 returned -ENXIO at both initial addresses. The temporary probe read
0x08d1 at 0x2d. Depth power-up failed until RC2 supplied the VCAMD
regulator constraint. The original candidates below are historical only.

RC1 build 51 adds CONFIG_VIDEO_F11_REAR to the SC1d config. Both fixed
preview sensor implementations are built in. The rear nodes describe
control wiring only. The existing front media graph stays intact.

| Sensor candidate | Bus | Expected ID | Method | Preview |
|---|---|---|---|---|
| Sony IMX398 | 4-001a | 0x0398 | OTP page 31, 0x0a29 and high nibble of 0x0a2a | 2328×1748 RAW10 |
| GalaxyCore GC2375H | 2-0017 | 0x2375 | 0xf0 and 0xf1 | 1600×1200 RAW10 |

The 18561 table specifies this pair. The general stock DT also lists
GM1SP and GC5035. Avoid speculative writes to the shared address 4-0010.
If either module fails to identify, check power and clock delivery before
probing alternates. A device directory on its own does not prove a match.

Run build and package from this directory. The installer is pinned to
the SC1d and RC1 hashes. Regenerating the image requires reviewing its
hash before an installation. Keep the SC1d module tree and ramdisk.
The installer saves the full boot partition and verifies readback.
Coordinate reboot with any running modem test. Run report after reboot
and check for both ID log lines and driver bindings. test-ids.py tests
register ordering, ID assembly and error propagation with simulated I/O.

