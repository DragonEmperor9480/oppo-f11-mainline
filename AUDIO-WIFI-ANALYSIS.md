# OPPO F11 (CPH1911 / OP4883, MT6771) — Audio & Wi-Fi/BT Analysis

Kernel: `/run/media/shura/sata_ssd/spartan-linux/linux-mt6771`, branch `mt6771-oppo-op4883` (`v7.4-rc7`).
Closest port: `github.com/Alt4Fh/realme-rmx1831-postmarketos` (Realme U1, MT6771).
Stock references: `mainline-port/live.dts`, `mainline-port/dtbo9.dts`, `kernel/oppo/mt6771`, `backup/vendor.bin`.

---

## 1. Audio (Speaker, Earpiece, Headset, Mics)

### Live Hardware Finding (Critical)
Probing the speaker amp on the live device (`f11ssh 'S i2cget -f -y 3 0x35 0x03 w'`) returns **`0x941a`** — big-endian revision **`0x1a94` = NXP TFA9894 (N1A1 / V14)**, **not** TFA9890 (`0x80`).

- **Mainline `tfa989x` (`sound/soc/codecs/tfa989x.c`) does NOT support TFA9894:** `tfa989x.c` is TFA1-only (`0x80` TFA9890, `0x12` TFA9895, `0x97` TFA9897; `SYS_CTRL=0x09`, `I2SREG=0x04`). TFA9894 is **TFA2** (`SYS_CTRL=0x00`, `0x01`, `AUDFS=0x02`, `0x20..0x24` TDM block — see `kernel/oppo/mt6771/sound/soc/codecs/tfa98xx-v6/tfa9894_tfafieldnames.h`).
- Note: `oppo6771_defconfig` enables `CONFIG_SND_SOC_ALSACODEC_TFA9890=y` (`sound/soc/codecs/tfa98xx-v6/`), which handles both `0x80` and `0x94` at runtime for project `18561` (`tfa98xx_v6.c:2545-2552, 3563-3572`). That is why `SmartPa_AudioParam.xml` mentions `tfa9890` while this board actually carries `0x1a94`.

### Feasibility
- **Headphones, Earpiece, Int/Back/Headset Mics, Jack/Button Detection (MT6358 + ACCDET):** **Small patch.** Reuses Realme U1 patches `0014` and `0018`, plus a refreshed `0013` card.
- **Speaker Amp (TFA9894 `0x1a94`):** **Small-to-medium driver patch.** Needs either:
  1. **Recommended:** A minimal TFA9894 DSP-bypass ASoC codec driver (~200 LOC, no `.cnt` firmware needed) modeled on `tfa989x.c`, using the `0x1a94` init table (`tfa_init_v6.c:1637-1655`) and TFA9894 TDM/SYS_CTRL registers (`tfa9894_tfafieldnames.h`, `tfa_dsp_v6.c:2670` bypass path), **or**
  2. Stripped-down forward-port of `tfa98xx-v6` (heavy, requires `tfa98xx.cnt`).

### Hardware Map (Verified from Stock)
| Function | Hardware / Pin / Register | Source |
|---|---|---|
| PMIC Codec | MT6358 via `pwrap` (`mt6358-sound`) | `mt6358.dtsi` |
| MTKAIF pins | `GPIO136..143` (`AUD_CLK/SYNC/DAT_MOSI0..1`, `MISO0..1`) | `oppo6771_18561_audio_extend.dtsi`, `mt8183-pinfunc.h` |
| AFE <-> SmartPA I2S | **I2S3 TX:** `GPIO170` (`I2S3_BCK`), `GPIO171` (`I2S3_LRCK`), `GPIO172` (`I2S3_DO`); **I2S0 RX:** `GPIO174` (`I2S0_DI`) | `oppo6771_18561_audio_extend.dtsi:125-156`, `live.dts:1727-1773` |
| Speaker Amp | TFA9894 (`0x1a94`) @ `i2c3` `0x35`; active-high reset on **`GPIO156`** (Realme U1 uses `GPIO153`); `lk` leaves `GPIO156` out/low | `live.dts:284, 1675-1693, 1926-1934`, `tfa98xx_v6.c:3279-3288` |
| Earpiece | Internal MT6358 **`Receiver`** output (`RCV Mux` -> `Voice Playback`) | `vendor.bin:/etc/audio_param/AudioParamOptions.xml` (`RCV_PATH_INT=yes`), `/etc/audio_device.xml` (`Voice_Amp_Switch`), `mt6358.c:609-628` |
| Main Mic (bottom) | Analog MEMS (`SPH1642HT5H_REV_B`) on `IN_ADC1` -> MT6358 **`AIN0`** | `vendor.bin:/etc/audio_device.xml` (`builtin_Mic_Mic1`), `MicInfo_AudioParam.xml` |
| Back/Sub Mic | Analog MEMS on `IN_ADC3` -> MT6358 **`AIN2`** | `vendor.bin:/etc/audio_device.xml` (`builtin_Mic_Mic2`/`BackMic`) |
| Headset Mic | `IN_ADC2` -> MT6358 **`AIN1`** | `vendor.bin:/etc/audio_device.xml` (`headset_mic_input`) |
| Headset Detection | MT6358 ACCDET (`mic-vol=<7>`, `mic-mode=<1>`, `eint-level-pol=<8>`, `pwm-deb-setting=<0x500 0x500 1 0x1f0 0x800 0x800 0x20 0x44>`, `three-key-thr=<0 82 170 306>`) | `oppo6771_18561_audio_extend.dtsi:41-69`, `live.dts:4035-4051` |

### Exact Patches & v7.4-rc7 Notes
Tested `git apply --check` against `mt6771-oppo-op4883` (`v7.4-rc7`):
1. **`0014-asoc-mt8183-fix-runtime-pm-regcache-order.patch`** — **applies cleanly** to `sound/soc/mediatek/mt8183/mt8183-afe-pcm.c`.
2. **`0018-asoc-mt6358-add-accdet.patch`** — **applies cleanly** to `mt6397-core.c`, `include/linux/mfd/mt6358/core.h`, `sound/soc/codecs/`, `arch/arm64/boot/dts/mediatek/mt6358.dtsi`.
   - `mediatek,mt6358-auxadc` (`MT6358_AUXADC_ACCDET`) is already in mainline `v7.4-rc7` (`drivers/iio/adc/mt6359-auxadc.c`), so `0016` is not needed for ACCDET.
3. **`0013-asoc-mt8183-add-mt6771-tfa9890-card.patch`** — **fails at line 803** because `v7.4` converted `devm_kzalloc(...)` to `devm_kzalloc_obj(&pdev->dev, *priv)` in `sound/soc/mediatek/mt8183/mt8183-mt6358-ts3a227-max98357.c`.
   - Needs a 1-line context refresh.
   - For OPPO F11, add DAPM widgets/routes for `"Earpiece"` (`{"Earpiece", NULL, "Receiver"}`) and `"Int Mic"` / `"Back Mic"` (`{"AIN0", NULL, "Int Mic"}`, `{"AIN2", NULL, "Back Mic"}`), and match `tfa9894`'s DAI name (or keep `"tfa989x-hifi"` in a new `tfa9894` driver / allow `"tfa9894-hifi"`).
4. **TFA9894 (`0x1a94`) register init (DSP bypass):**
   - From `tfa_init_v6.c:1637-1655` (unlocked via `0x0F = 0x5A6B`, `val = read(0xFB)`, `0xA0 = val ^ 0x005A`):
     `0x00=0xa245`, `0x01=0x15da`, `0x02=0x5288` (`AUDFS` [3:0] = `8` = 48 kHz), `0x52=0xbe17`, `0x53=0x0dbe`, `0x56=0x05c3`, `0x57=0x0344`, `0x61=0x0032`, `0x71=0x00cf`, `0x72=0x34a9`, `0x73=0x38c8`, `0x76=0x0067`, `0x80=0x0000`, `0x81=0x5799`, `0x82=0x0104`.
   - TDM/I2S (`0x20..0x24`): configure standard 2-slot I2S (`TDME=1`, `TDMSPKE=1`, `TDMSLOTS=1` [2 slots], `TDMSLLN=15`/`31`, `TDMSSIZE=15`, `TDMSPKS=0`) and DSP bypass (`0x00`: `CFE=0`, `AMPC=0`, `AMPE=1`, `PWDN=0`; `0x01`: `AMPINSEL=0`, `MANSCONF=1`).

### Kconfig (`mainline-port/configs/bringup.config`)
```kconfig
CONFIG_SND=y
CONFIG_SND_SOC=y
CONFIG_SND_SOC_MT8183=y
CONFIG_SND_SOC_MT8183_MT6358_TS3A227E_MAX98357A=y
CONFIG_SND_SOC_MT6358=y
CONFIG_SND_SOC_MT6358_ACCDET=y
CONFIG_IIO=y
CONFIG_MEDIATEK_MT6359_AUXADC=y
# Plus CONFIG_SND_SOC_TFA9894=y (new) or CONFIG_SND_SOC_TFA989X=y if extended
```

### DT Snippet (`mt6771-oppo-cph1911.dts`)
`dtbo9` injects `tfa98xx@35` (`nxp,tfa98xx`) under `&i2c3` and targets `&accdet`. Keep `accdet: accdet {}` in `oppo-dtbo-stubs` (the real node under `&pmic` is labeled `mt6358accdet`), and place `speaker_amp: audio-codec@35` directly in `&i2c3` so it claims address `0x35` before the overlay node (overlay child gets harmless `-EBUSY`).

```dts
/ {
	sound: mt6771-sound {
		compatible = "mediatek,mt6771_mt6358_tfa9890";
		mediatek,platform = <&afe>;
		mediatek,speaker-codec = <&speaker_amp>;
		mediatek,accdet = <&mt6358accdet>;
		pinctrl-names = "default";
		pinctrl-0 = <&aud_pins_default>;
		status = "okay";
	};

	bt-sco {
		compatible = "linux,bt-sco";
		#sound-dai-cells = <0>;
	};
};

&i2c3 {
	speaker_amp: audio-codec@35 {
		compatible = "nxp,tfa9894";
		reg = <0x35>;
		vddd-supply = <&mt6358_vio18_reg>;
		pinctrl-names = "default";
		pinctrl-0 = <&tfa9894_pins>;
		#sound-dai-cells = <0>;
	};
};

&mt6358codec {
	Avdd-supply = <&mt6358_vaud28_reg>;
};

&mt6358accdet {
	mediatek,mic-vol = <7>;
	mediatek,mic-mode = <1>;
	mediatek,eint-level-pol = <8>;
	mediatek,eint-comp-vth = <1>;
	mediatek,eint-use-ext-res = <3>;
	mediatek,pwm-deb-setting = <0x500 0x500 1 0x1f0 0x800 0x800 0x20 0x44>;
	mediatek,three-key-thr = <0 82 170 306>;
	status = "okay";
};

&pio {
	aud_pins_default: audio-pins {
		pins-aud {
			pinmux = <PINMUX_GPIO136__FUNC_AUD_CLK_MOSI>,
				 <PINMUX_GPIO137__FUNC_AUD_SYNC_MOSI>,
				 <PINMUX_GPIO138__FUNC_AUD_DAT_MOSI0>,
				 <PINMUX_GPIO139__FUNC_AUD_DAT_MOSI1>,
				 <PINMUX_GPIO140__FUNC_AUD_CLK_MISO>,
				 <PINMUX_GPIO141__FUNC_AUD_SYNC_MISO>,
				 <PINMUX_GPIO142__FUNC_AUD_DAT_MISO0>,
				 <PINMUX_GPIO143__FUNC_AUD_DAT_MISO1>,
				 <PINMUX_GPIO170__FUNC_I2S3_BCK>,
				 <PINMUX_GPIO171__FUNC_I2S3_LRCK>,
				 <PINMUX_GPIO172__FUNC_I2S3_DO>,
				 <PINMUX_GPIO174__FUNC_I2S0_DI>;
		};
	};

	tfa9894_pins: tfa9894-pins {
		pins-rst {
			pinmux = <PINMUX_GPIO156__FUNC_GPIO156>;
			output-low;
		};
	};
};
```

### Firmware & UCM2
- **Firmware:** Not required in DSP-bypass mode. (If ever porting `tfa98xx-v6`, stock looks for `/odm/firmware/tfa/tfa/tfa9894/tfa98xx.cnt`; this is **not** in `backup/vendor.bin`, and `backup/odm.bin` has a non-standard wrapper starting with `nversionrelease`.)
- **UCM2:** Reuse Realme U1's `mt6771_mt6358_tfa9890.conf` + `HiFi.conf` (`/usr/share/alsa/ucm2/conf.d/mt6771_mt6358_tfa9890/`):
  - `Speaker` (`hw:${CardId},0`): `I2S3_CH1/2 DL1_CH1/2`, `Speaker Switch`.
  - `Headphones` (`hw:${CardId},0`): `ADDA_DL_CH1/2 DL1_CH1/2`, `HPL/HPR Mux = 'Audio Playback'`, `Headphone Switch`, `JackControl "Headphone Jack"`.
  - `Earpiece` (add for F11 on `hw:${CardId},0`): `ADDA_DL_CH1/2 DL1_CH1/2`, `RCV Mux = 'Voice Playback'`, `Earpiece Switch`.
  - `Mic` (`hw:${CardId},5`): `PGA L/R Mux = 'AIN0'` (bottom mic). Add `Back Mic` (`AIN2`) if needed.
  - `Headset` (`hw:${CardId},5`): `PGA L/R Mux = 'AIN1'`, `Headset Mic Switch`, `JackControl "Headset Mic Jack"`.

---

## 2. Wi-Fi / Bluetooth / GPS / FM (CONSYS MT6631)

### Feasibility
- **Mainline driver (`mt76`):** **Not feasible.**
- **Out-of-tree WMT/CONSYS port:** **Small-to-medium port** — Realme U1 (`Alt4Fh/realme-rmx1831-postmarketos`) already ported the MT6771 CONSYS stack to Linux **7.3-rc3** (`LLVM=1`) as `mtk-consys-7.3.tar.gz`, with working `wlan0` and BlueZ HCI (`mtk_bt_hci.ko`).
- **Stock note:** `backup/vendor.bin:/lib/modules/` uses **`wlan_drv_gen3.ko`** (alongside `wmt_drv.ko`, `wmt_chrdev_wifi.ko`, `bt_drv.ko`, `gps_drv.ko`, `fmradio_drv.ko`), not `gen2`. That matches `mtk-consys-7.3` (`DMTK_WCN_WLAN_GEN3`, `DCONFIG_MTK_COMBO_CHIP='"CONSYS_6771"'`).
- **USB Wi-Fi via OTG fallback:** **Small patch** (`0020-usb-mtu3-set-phy-mode-on-otg-switch.patch` + charger 5 V boost).

### Required Patches on `mtk-consys-7.3` for F11 + v7.4-rc7
1. **`ndo_do_ioctl` removal in `v7.4-rc7`:**
   - `include/linux/netdevice.h` removed `ndo_do_ioctl` in `v7.4`.
   - In `mtk-consys-7.3`: replace `.ndo_do_ioctl = wlanDoIOCTL` (`src/wlan/core/gen3/os/linux/gl_init.c:1702`) and `.ndo_do_ioctl = p2pDoIOCTL` (`src/wlan/core/gen3/os/linux/gl_p2p.c:456`) with `.ndo_siocdevprivate` (`int (*)(struct net_device *, struct ifreq *, void __user *, int)`).
2. **`lk` `/reserved-memory` conflict (critical):**
   - Realme U1 (`0003`) declares `consys_mem: consys-reserve-memory` in `/reserved-memory` and sets `memory-region = <&consys_mem>;` on `&consys`.
   - On OPPO F11, `/reserved-memory` in our DTB **must stay empty** because `lk` injects `consys-reserve-memory` (`compatible = "mediatek,consys-reserve-memory"`, `0x200000` bytes) at boot (`live.dts:652-658`).
   - Patch `mtk_73_consys_init_of()` (`src/common/mtk_73_adapter.c:27-44`) to fall back to `of_find_compatible_node(NULL, NULL, "mediatek,consys-reserve-memory")` when `memory-region` is not present.
3. **Userspace:** Build `wmt_loader.c` (`device-realme-rmx1831/wmt_loader.c`) and start via systemd (`modprobe` `mtk_btif`, `wmt_drv`, `wmt_chrdev_wifi`, `wlan_drv_gen3`, run `wmt_loader --daemon --wifi`, then `modprobe mtk_bt_hci`).

### Kconfig (`mainline-port/configs/bringup.config`)
```kconfig
CONFIG_MODULES=y
CONFIG_CFG80211=m
CONFIG_CFG80211_WEXT=y
CONFIG_BT=m
CONFIG_BT_BREDR=y
CONFIG_BT_LE=y
```

### DT Snippet (`mt6771-oppo-cph1911.dts`)
Remove the dummy `consys: consys {}` stub from `oppo-dtbo-stubs` (so `dtbo9` `fragment@7` cleanly applies `gps_lna` pinctrl onto `&consys`), and add inside `/ { soc { ... }; };`:
```dts
btif: btif@1100c000 {
	compatible = "mediatek,btif";
	reg = <0 0x1100c000 0 0x1000>,
	      <0 0x11000a80 0 0x80>,
	      <0 0x11000b00 0 0x80>;
	interrupts = <GIC_SPI 114 IRQ_TYPE_LEVEL_LOW>,
		     <GIC_SPI 139 IRQ_TYPE_LEVEL_LOW>,
		     <GIC_SPI 140 IRQ_TYPE_LEVEL_LOW>;
	clocks = <&infracfg CLK_INFRA_BTIF>,
		 <&infracfg CLK_INFRA_AP_DMA>;
	clock-names = "btifc", "apdmac";
};

consys: consys@18070000 {
	compatible = "mediatek,mt6771-consys";
	reg = <0 0x18070000 0 0x1000>,
	      <0 0x10007000 0 0x0100>,
	      <0 0x10001000 0 0x1000>,
	      <0 0x10006000 0 0x1000>;
	interrupts = <GIC_SPI 289 IRQ_TYPE_LEVEL_LOW>,
		     <GIC_SPI 291 IRQ_TYPE_LEVEL_LOW>;
	power-domains = <&spm MT8183_POWER_DOMAIN_CONN>;
	/* No memory-region: lk injects mediatek,consys-reserve-memory */
	mediatek,pmic = <&pmic>;
	vcn18-supply = <&mt6358_vcn18_reg>;
	vcn28-supply = <&mt6358_vcn28_reg>;
	vcn33-supply = <&mt6358_vcn33_reg>;
};

wifi: wifi@180f0000 {
	compatible = "mediatek,wifi";
	reg = <0 0x180f0000 0 0x1100>,
	      <0 0x10212180 0 0x006c>,
	      <0 0x10001000 0 0x1000>,
	      <0 0x180e0000 0 0x0070>;
	interrupts = <GIC_SPI 290 IRQ_TYPE_LEVEL_LOW>,
		     <GIC_SPI 118 IRQ_TYPE_LEVEL_LOW>;
	clocks = <&infracfg CLK_INFRA_CQ_DMA>;
	clock-names = "wifi-dma";
	hardware-values = <0x00000788>,
			  <0x000a5800>,
			  <0x000a5800>;
};
```

### Firmware Files & Stock Location
All required CONSYS firmware files are intact in `backup/vendor.bin:/firmware/` (extractable via `debugfs -R "dump /firmware/<file> ..."` into `/lib/firmware/`):
- `ROMv4_be_patch_1_0_hdr.bin` (229,332 B)
- `ROMv4_be_patch_1_1_hdr.bin` (314,120 B)
- `WIFI_RAM_CODE_6759` (481,120 B)
- `WMT_SOC.cfg` (166 B — identical to Realme U1's)
- Optional (BT/FM/Wi-Fi cfg): `BT_FW.cfg`, `wifi_fw.cfg`, `mt6631_fm_v1_coeff.bin`, `mt6631_fm_v1_patch.bin`
- (`gen3/os/linux/platform.c` defines `mt6771_wifi_nvram.bin`/`mt6771_wifi_custom.bin`, but `nvram_read` is `#if 0`'d out in `mtk-consys-7.3`.)

### Fallback: USB Wi-Fi via OTG
Apply Realme U1 `0020-usb-mtu3-set-phy-mode-on-otg-switch.patch`, switch `CONFIG_USB_MTU3_DUAL_ROLE=y`, set `dr_mode = "otg"` + `usb-role-switch`, and wire the charger IC's 5 V `vbus-supply` (depends on item 3).
