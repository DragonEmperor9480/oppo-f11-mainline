# Oppo F11 mainline port: pending fixes (temporary handoff)

Temporary file for an outside analysis. The goal is a report or concrete fixes (DT snippets, patches, links to existing ports) for each item below. Delete it once the work is folded back in.

## Context

- **Device:** OPPO F11, CPH1911, codename OP4883, OPPO project 18561.
- **SoC:** MediaTek MT6771 (Helio P70): 4x A53 + 4x A73, Mali-G72 MP3. 6 GiB RAM, eMMC.
- **Kernel:** mainline v7.4-rc7. Worktree `/run/media/shura/sata_ssd/spartan-linux/linux-mt6771`, branch `mt6771-oppo-op4883`.
  - `arch/arm64/boot/dts/mediatek/mt6771.dtsi` does `#include "mt8183.dtsi"` and then overrides it. MT6771's register map and pins are almost identical to MT8183's.
  - Board DT: `arch/arm64/boot/dts/mediatek/mt6771-oppo-cph1911.dts`.
- **Userspace:** Fedora 45 KDE Mobile (Plasma Mobile, KWin 6.8, Mesa 26.2, PipeWire).
- **Closest existing port:** Realme U1 (RMX1831, also MT6771), github.com/Alt4Fh/realme-rmx1831-postmarketos. Its patches include:
  - 0013 `asoc-mt8183-add-mt6771-tfa9890-card`
  - 0014 `asoc-mt8183-fix-runtime-pm-regcache-order`
  - 0016 `power-and-auxadc-battery-capacity`
  - 0018 `asoc-mt6358-add-accdet`
  - 0020 `usb-mtu3-set-phy-mode-on-otg-switch`
  - 0021 `i2c-mt65xx-add-ch-offset-support` (needed for I2C4)
  - 0015 and 0017 (sensors)
  - OPPO 18611, a sibling board, is in that repo too.
- **Stock references:**
  - Live stock DT: `mainline-port/live.dts`. Overlay: `mainline-port/dtbo9.dts`.
  - OPPO vendor kernel 4.14: `kernel/oppo/mt6771` plus vendor modules in `kernel/oppo/modules` (both read-only).
  - Partition backups: `backup/` (`vendor.bin` and `system.bin` are truncated).
- **Constraints:**
  - Prefer mainline drivers, then existing ports, and write from scratch only as a last resort.
  - The bootloader (lk) merges OPPO's overlay into our DTB, which adds vendor child nodes such as `i2c_bl_lm3697@36`, `tfa98xx@35` and `nfc@08` under real buses. That's harmless, but it can cause -EBUSY address clashes.
  - `/reserved-memory` in our DTB must stay empty, because lk injects its own carve-outs.

## Already working (no action needed)

- Display: mediatek-drm, DSI0, own TD4330 panel driver.
- Touch: own Synaptics TouchComm SPI driver.
- GPU: Panfrost.
- CPU and GPU frequency scaling with thermal cooling (v44).
- eMMC HS400.
- USB gadget (network and serial).
- MT6358 PMIC regulators.
- Keys: power, volume-up through the PMIC home key, volume-down on GPIO94.
- LM3697 backlight on i2c3 at 0x36 (needs boost-ctl 0x04).
- Audio (v33).
- Wi-Fi 2.4 + 5 GHz and Bluetooth (v34 + consys modules).

---

## 1. Audio: done

Fixed by Gemini (image v33): Realme machine card, TFA9894 amp, ACCDET, regcache fix, UCM2 in `ucm2/`.

## 2. Wi-Fi / Bluetooth: done (GPS, FM not attempted)

- Out-of-tree `mtk-consys-7.3` (from the Realme U1 port) in `consys/mtk-consys-7.3`, started by `f11-consys.service`.
- Needs Realme's 2019-04-10 CONSYS firmware; OPPO's 2020 firmware makes the N9 assert with this driver.
- 5 GHz needs the phone's own NVRAM (`nvdata` APCFG/APRDEB/WIFI) pushed by `wmt_loader` before power-on.
- WPA3-SAE isn't supported by the firmware; the driver no longer advertises it, so WPA2/WPA3 networks connect with WPA2.
- Bluetooth uses the handset's public address with CONSYS commit `df333ad`.
  The first six bytes of `/APCFG/APRDEB/BT_Addr` in this phone's
  `backup/nvdata.bin` are in display order. The local private copy is
  `firmware/consys-f11-nvram/mt6771_bt_bdaddr.bin`. Keep it out of Git.
  For a reinstall, copy those six bytes to the phone as
  `/lib/firmware/mt6771_bt_bdaddr.bin` (root, mode 0600) and install the
  rebuilt `mtk_bt_hci.ko` in `/lib/modules/$(uname -r)/updates/`.
  Run `depmod -a` and reload the module. The driver reverses the bytes
  for HCI and reapplies them on power-up. Without the file this phone
  falls back to the placeholder.
- The controller and BlueZ both matched the backup after a module reload
  and a Bluetooth off/on cycle. The old module is saved on the phone at
  `~/f11/mtk_bt_hci.ko.before-bdaddr`.

## 3. Battery and charging

v42 boots with one battery (`bq27411-0`, I2C6 0x55) and one USB charger
(`bq256xx-charger`, I2C11 0x6b). The charger references the gauge via
`ti,external-fuel-gauge`. The old voltage override in `udev/` is for v39/v40 only.

- The driver rechecks the BQ25601D on charger IRQ and every five seconds.
  Standard charging ports (CDP/DCP) get up to 1.5 A input. SDP, unknown and
  non-standard sources get 500 mA. Use `f11-charge-status` on the phone
  to see the data connection, chip classification and limits together.
- v41 saw both sources as unknown. v42 enables `CONFIG_EXTCON` and routes
  D+/D- to the detector via the MediaTek USB2 PHY while the MTU3 gadget
  releases its pull-up. The BQ25601D repeats detection using REG07 bit 7
  and signals when the gadget can reconnect. Keep the initramfs VBUS
  fixup for now. The MTU3 extcon binding is deprecated upstream.
- Verified on the phone with PC → unplug → wall brick → unplug → PC.
  REG08 showed SDP (0x34), DCP (0x74), then SDP again. REG00 showed
  0x04 (500 mA), 0x0e (1.5 A), then 0x04. USB Ethernet returned.
  During wall detection the chip briefly selected 0x17 (2.4 A) while
  charge status was inactive. The input limit is distinct from actual
  current draw. CDP and non-standard wall adapters remain untested.
- Normal battery charge limits are 1.5 A and 4.368 V (reported 4.359 V).
  At 40 °C or higher or 10 °C or lower, the driver halves the charge
  current and caps voltage at 4.1 V before hardware rounding. Charging
  stops at 45 °C and above or 0 °C and below. Recovery requires a margin
  of more than 2 °C. A missing temperature reading requests charge disable.
- These are conservative port settings, distinct from the stock profile
  in `live.dts`. Boundary and fault paths were simulated. Real battery
  heating and hardware shutdown under I2C failure remain untested.
  The monitor needs a running kernel. Revisit it before enabling suspend.
- VOOC remains disabled. Battery charge current differs from input current
  because the system also consumes power.

## 4. Thermal management

v43 enabled the MT6771 AUXADC thermal driver and cooling maps at the old
clock limits. The driver uses factory eFuse calibration. Under
`/sys/class/thermal/thermal_zone*/`, find the zone whose `type` is
`cpu-thermal`. Its `temp` is the hottest of six channels in millidegrees
Celsius. The battery temperature guard from v42 operates separately.

The following thresholds were chosen for this port.

| Hottest SoC sensor | Action |
| --- | --- |
| 60 °C | Reduce the 1.5 A battery charge limit to 720 mA |
| 68 °C | Throttle both CPU clusters and the GPU in steps |
| 78 °C | Pause charging and apply stronger CPU and GPU limits |
| 90 °C | Request critical shutdown |

v44 uses fixed operating points for this handset's V5_T CPU and segment 4
GPU. Check the speed bins before using this image on another F11. The PLL
registers confirmed 1,989 MHz on the A53s, 2,106 MHz on the A73s and 900 MHz
on the GPU. The original frequency minimums were restored after the test.

During a short eight-thread test the hottest sensor reached 68.6 °C.
Both CPU limits dropped to 1,924 MHz, the GPU limit dropped to 850 MHz
and the charge limit was 720 mA. Normal limits returned within three
seconds of stopping the load. Temporarily lowering the passive thresholds
also verified that charging paused and resumed. All thresholds were
restored. Critical shutdown and sustained high load remain untested.

## 5. Motion, light and proximity

v45 enabled I²C1 on GPIO81 and GPIO84. A read-only scan before binding
drivers found three devices. v48 places them in an `i2c-bus` child so
the kernel skips the vendor clients added by lk, including a duplicate
at 0x0c. Direct access works without the stock SCP firmware.

| Part | Bus | Identification | Tested behavior |
| --- | --- | --- | --- |
| ST LSM6DSM | SPI1, GPIO161–164, INT1 on GPIO4 | WHO_AM_I 0x6a | Both accelerometer and gyro axes, buffered orientation and tilt |
| ams TSL2540 | I²C1 0x39 | Revision 0x61, ID 0xe4 | Visible and IR counts, estimated lux |
| Sensortek STK3331 | I²C1 0x47 | ID 0x5e | Polled raw proximity and near/far reporting |
| AKM AK09918 | I²C1 0x0c | WIA 0x48 0x0c | Raw magnetic field axes only |

The motion sensor returned 0xff in SPI mode 0. Mode 3 worked from
250 kHz through 4 MHz. The FIFO interrupt counter increased on GPIO4.
The original OPPO direction 7 matrix in v48 produced upside-down portrait
and reversed landscape on the display. v49 rotates that matrix 180°
around Z. The output axes are now (Y, X, −Z), preserving face-up and
face-down detection. On v49, Fedora reported right-up, normal, left-up
and normal in sequence during the rotation test. The DSI-1 output
uses `InTabletMode`. The previous KWin settings are backed up on the
phone in `~/f11/kwinoutputconfig-before-v48.json`.

The light driver comes from [Altaf's Realme U1 port](https://github.com/Alt4Fh/realme-rmx1831-postmarketos).
Its cover-glass correction is an estimate. Under steady lighting the
sensor reported 14 lux at 64× gain and 13 lux at 16×. The original
64× gain was restored. Automatic brightness is a separate desktop setting.

The STK3331 uses its wait state to sample about ten times per second.
Uncovered readings were 9–11 counts. The provisional near threshold is
30. Temporarily increasing receiver gain produced a near event at 46,
and restoring it produced a far event at 11. This tests the reporting
path. Verify the actual range with a hand over the earpiece before
relying on it for call blanking.

Run `tools/f11ssh 'S timeout 45 monitor-sensor'` from `mainline-port`
while rotating the phone and covering and uncovering the top bezel.
Read `in_proximity_raw` and `in_proximity_nearlevel` under
`/sys/bus/iio/devices/iio:device*/` to check the threshold. IIO device
numbers may change at boot. Use the `name` attribute to identify a device.

## 6. Vibration, flashlight and microSD

- v50 enabled the MT6358 VIBR supply at 2.8–3 V. A 350 ms force feedback
  pulse switched it from disabled to 3 V and back off. On v51, the gyro
  recorded a Z-axis standard deviation of about 5 counts at rest, 171
  during vibration and 5 afterwards. The test restored all buffer and
  sampling settings. Fedora tags the event device with `FEEDBACKD_TYPE=vibra`.
- I²C4 uses the AP channel at offset 0x100 and firmware ID 4. The driver
  is adapted from [Altaf's Realme U1 port](https://github.com/Alt4Fh/realme-rmx1831-postmarketos).
  VCAMIO powers the interface. Address 0x63 returned AW3642 ID 0x36.
  v51 exposes `/sys/class/leds/aw3642:white:torch/brightness` from 0 to 18.
  The maximum maps to OPPO's continuous torch code 17. The enable register
  changed from 0x03 to 0x0b and back to 0x03 in a brief test. Camera strobe
  is intentionally omitted. Check the Plasma tile visually on the phone.
- The microSD host at 11240000 registered as mmc1. It uses four data
  lines, VMCH and VMC at 3 V, GPIO3 active high for card detection and
  a 50 MHz ceiling. FAT and exFAT are built in. GPIO3 stayed high and
  CMD8 and CMD55 timed out during boot. No insertion interrupt or
  `mmcblk1` appeared. Confirm GPIO3 transitions with a known-good card
  and empty tray, then check enumeration and read access before UHS work.

## 7. Smaller items

- **LM3697 PWM/CABC:** stock sets `0x1c=0x0d`. Our driver leaves PWM input off. Is the panel's CABC PWM output (DCS 0x53/0x55) wired to it?
- **USB host / OTG.**
- **Panel/touch dt-bindings** for upstreaming.
- **ramoops:** registers from lk cmdline params, but the DT node gives -22.
- **spi0 (fingerprint bus):** probe error "No 'mediatek,pad-select' property".
- **Not planned:** cameras (MTK ISP), modem (CCCI), fingerprint (Goodix optical) — all unsupported.

## Wanted output format

For each item:
- Feasibility: works now / small patch / big port / not feasible.
- Exact sources: links or local paths.
- Concrete DT, Kconfig and patch suggestions against the v7.4 tree above.
- Required firmware files and where they live in stock images.
