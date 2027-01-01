# OPPO F11 (CPH1911, MT6771) — mainline hardware support status

Kernel: `spartan-linux/linux-mt6771`, branch `mt6771-oppo-op4883` (v7.4-rc7 base).
The F11 runs Denial Mobile on ext4 userdata. Photo1 uses the v55
ramdisk and a private build directory under `rear-camera/out-oppo`.
See [the sleep and camera hardware log](sleep-camera/README.md) for
tested revisions, module requirements and recovery information.
Last updated 2026-12-19.

### Older Fedora builds

v51 and v52 share the release string `7.4.0-rc7+`. v52 builds CRC16 into
the kernel, so leaving v51's `kernel/lib/crc/crc16.ko` installed breaks
Bluetooth. The phone has matching archives in `~/f11/v51-modules.tar.gz`
and `~/f11/v52-modules.tar.gz`. For a v51 rollback, restore the v51 archive
under `/lib/modules/7.4.0-rc7+/` and run `depmod -a` before rebooting v51.
Keep the separate CONSYS modules in `updates/`.

The MT6771 is a near-copy of the MT8183 (Chromebooks), so most SoC blocks can
reuse mainline MT8183 drivers. The phone-specific radios are the problem.

## Works now

| Part | Notes |
|---|---|
| 8 CPU cores (4x A53 + 4x A73), 6 GB RAM | all online, ~5.4 GB usable |
| CPU frequency scaling | `mediatek-cpufreq`, verified at 1,989 MHz (A53) and 2,106 MHz (A73) on this handset |
| Thermal management | Hottest of six calibrated SoC sensors controls charging and CPU/GPU throttling. See [thermal notes](PENDING-FIXES-TEMP.md#4-thermal-management) |
| Accelerometer and gyroscope | LSM6DSM on SPI1. Fedora reports tilt and orientation. v49 corrects the 180° offset observed in both portrait and landscape. |
| Ambient light and proximity | TSL2540 and STK3331 on I²C1. Fedora reports estimated lux and near/far. The physical proximity threshold needs verification. See [sensor tests](PENDING-FIXES-TEMP.md#5-motion-light-and-proximity). |
| Magnetometer | AK09918 on I²C1 provides raw three-axis readings. Fedora does not expose a compass heading. |
| Display | `mediatek-drm` DSI0 + own JDI TD4330 command-mode panel driver |
| Touchscreen | own Synaptics TouchComm SPI driver (TD4330 TDDI on SPI3) |
| GPU | Panfrost (Mali-G72 MP3), verified at 900 MHz on this handset |
| Backlight | TI LM3697 on i2c3 @0x36 (`leds-lm3697` + `led-backlight`); boost-ctl must be 0x04 |
| Keys | power (MT6358), volume-up = PMIC home key, volume-down = GPIO94 |
| Vibration motor | MT6358 VIBR and `regulator-haptic`. Fedora feedbackd recognizes it. A gyroscope capture confirmed vibration. |
| Rear flashlight | AW3642 on I²C4 at 0x63. Verified standby, torch mode and brightness register changes. Plasma LED name is `aw3642:white:torch`. |
| eMMC | `mtk-sd` HS400, ~187 MB/s |
| Audio | MT6358 codec + AFE + TFA9894 amp + ACCDET, UCM2 in `ucm2/` |
| Wi-Fi (2.4 + 5 GHz), Bluetooth | `consys/mtk-consys-7.3` with Realme firmware and the handset's Wi-Fi NVRAM and Bluetooth address. WPA2 only. Bluetooth address verified after power cycling the radio. |
| USB device mode | `mtu3` + `g_cdc`: serial shell + USB ethernet (`usb0`, 172.16.42.1), SSH |
| Battery level, charging | bq27411 gauge (i2c6 0x55) + bq25601d charger (i2c11 0x6b), v42 detects the tested PC (500 mA) and wall adapter (1.5 A) and monitors cell temperature. See [charging notes](PENDING-FIXES-TEMP.md#3-battery-and-charging) |
| PMIC, regulators | MT6358 via pwrap |
| Fedora 45 KDE Mobile | Plasma Mobile on KWin, screen off/on via power key (`prepare-fedora.sh` handles USB net, SSH, WPA2-PSK fallback, UCM2, Panfrost, and fingerprint PAM/services) |
| Rear fingerprint | FPC1511 capacitive (`tee-fp` + Trustonic Kinibi TEE + `libfprint` `uff` driver + `fprintd` + `f11-fp-enroll-auth` Gatekeeper HAT broker); verified `fprintd-enroll` / `fprintd-verify` on Fedora 45 KDE Mobile |
| Watchdog, pstore/ramoops | `mtk-wdt`; ramoops from lk's cmdline params |

## Mainline driver exists — mostly device-tree work

| Part | Chip | Mainline driver |
|---|---|---|
| microSD | MSDC1 | Host enabled in v50 at up to 50 MHz. No card responded during testing. See [slot notes](PENDING-FIXES-TEMP.md#6-vibration-flashlight-and-microsd). |
| I2C buses | SoC | `i2c-mt65xx` |

## Possible, with real porting work

| Part | Why it's harder |
|---|---|
| Front camera | S5K3P9SP preview runs at 30 fps on SC1d. Orientation and smoothness confirmed. [Color tuning](sleep-camera/README.md#front-camera-color-follow-up) and standard camera app integration pending. |
| Rear cameras | RC2 confirmed Samsung S5KGM1SP and GC5035. AF1 adds [center and tap autofocus](rear-camera/README.md#rear-autofocus) at 2000×1500 and 30 fps. Photo1 saves [12 MP portrait JPEGs](rear-camera/README.md#rear-still-photos). [Automatic white balance](rear-camera/README.md#rear-color-and-automatic-white-balance) runs in preview and stills. See the [rear camera checklist](rear-camera/README.md#rear-camera-checklist) for tuning, depth, video and app integration. |
| System suspend | Timed s2idle wake passed. Deep hung and required a restart. USB and radios need preparation. Keep automatic suspend disabled. |
| USB host (OTG) | Needs the charger's 5 V boost enabled + role switching (Realme patch 0020) |
| GPS, FM | Same CONSYS stack as Wi-Fi/BT; not attempted |

## Not realistic on mainline

| Part | Why |
|---|---|
| Cellular modem / SIM | MediaTek CCCI modem, unsupported |
| In-display fingerprint | Goodix optical (SPI0), proprietary |
| VOOC fast charge | Proprietary MCU (n76e/stm8s) protocol; normal charging only |

## Suggested order

1. ~~eMMC + distro, display, touch, GPU, keys, backlight, audio, Wi-Fi/BT, battery/charging~~ done
2. ~~Thermal management and full CPU/GPU speeds~~ done in v44
3. ~~I²C scan and sensor drivers~~ done in v48
4. USB host

## Board quirks found so far

- lk ASSERTs unless a `compatible = "mediatek,scp"` node exists (dummy, disabled).
- lk hangs if the DTB has any fixed-`reg` node in `/reserved-memory`; it injects all carve-outs itself (`mblock-*`). Keep it empty.
- Peripheral SPIs are active-low → root `interrupt-parent` must be sysirq@c530a80.
- USB D+/D- pass through the VOOC switch: GPIO166 high = VOOC MCU, low = SoC; GPIO97 = charger-ID switch. lk leaves both in mode 8; `init` sets them GPIO/out/low. Also forces `U3D_MISC_CTRL` VBUS-valid if still unattached — whether that part is needed is not yet verified.
- First power-on after a BROM flash may land in stock recovery (RTC flag); choose Reboot.
