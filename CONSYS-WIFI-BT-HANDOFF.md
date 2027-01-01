# OPPO F11 (CPH1911 / OP4883, MT6771) — Wi-Fi & Bluetooth (`mtk-consys-7.3`) Progress & Debug Handoff

**Date:** 2026-12-17  
**Target:** Mainline Linux `v7.4-rc7+` (`mt6771-oppo-op4883` branch) + Fedora 45 KDE Mobile  
**Current Status:**
- **Audio (TFA9894 + MT6358 + ACCDET + UCM2, `v33`):** Complete and verified working on hardware.
- **Wi-Fi / Bluetooth (`mtk-consys-7.3` CONSYS MT6631, `v34`):** Kernel/DT/firmware/loader bring-up is complete and WMT boots CONSYS N9 (`0x0788`), downloads both ROM patches, calibrates the A-die (`MT6631 ECO 8B01`), and enables co-clock. **Blocker:** Both Wi-Fi start (`wlanAdapterStart`) and BT `func_on` (`OPID(3) type(0)`, even on a clean boot without Wi-Fi) trigger a CONSYS Andes N9 CPU exception (`{asser_type=4} PC=0x9`).

---

## 1. Environment & Artifacts Already Built/Installed

### Kernel & Boot Image (`v34`)
- **Kernel tree:** `/run/media/shura/sata_ssd/spartan-linux/linux-mt6771` on branch `mt6771-oppo-op4883` (clean working tree):
  - `9a589135274b` `ASoC: mediatek: mt8183: Add MT6771 TFA989x/MT6358 machine card`
  - `7baaf8f116be` `arm64: dts: mediatek: mt6771-oppo-cph1911: Enable audio`
  - `f50fc75f09b9` `arm64: dts: mediatek: mt6771-oppo-cph1911: Enable CONSYS Wi-Fi/BT`
- **Build output dir:** `/run/media/shura/sata_ssd/spartan-linux/out-oppo` (`ARCH=arm64 LLVM=1`, `7.4.0-rc7+`). Never modify `/run/media/shura/sata_ssd/spartan-linux/linux` or `out`.
- **Boot image:** `/run/media/shura/sata_ssd/Projects/oppo-f11/mainline-port/mainline-boot-v34.img` (`7702528` bytes, already flashed and booted on `/dev/disk/by-partlabel/boot`).
- **Config additions (`mainline-port/configs/bringup.config`):**
  `CONFIG_MODULES=y`, `CONFIG_MODULE_UNLOAD=y`, `CONFIG_CFG80211=m`, `CONFIG_NL80211_TESTMODE=y`, `CONFIG_CFG80211_WEXT=y`, `CONFIG_CFG80211_DEFAULT_PS=y`, `CONFIG_BT=m`, `CONFIG_BT_BREDR=y`, `CONFIG_BT_RFCOMM=m`, `CONFIG_BT_RFCOMM_TTY=y`, `CONFIG_BT_BNEP=m`, `CONFIG_BT_HIDP=m`, `CONFIG_BT_LE=y`, `CONFIG_RFKILL=y`, `CONFIG_RTC_CLASS=y`, `CONFIG_CRYPTO_AES=y`, `CONFIG_CRYPTO_CCM=y`, `CONFIG_CRYPTO_GCM=y`, `CONFIG_CRYPTO_CMAC=y`.
- **DTS (`arch/arm64/boot/dts/mediatek/mt6771-oppo-cph1911.dts`):**
  - `/reserved-memory`: `consys_mem: consys-reserve-memory` (`compatible = "mediatek,consys-reserve-memory"`, `no-map`, `size = <0 0x200000>`, `alignment = <0 0x200000>`, `alloc-ranges = <0 0x40000000 0 0x80000000>`). Note: `lk` did **not** hang (`reserved_memory_conflict_check` passed); Linux placed it at `0xbfc00000..0xbfdfffff`.
  - `&pmic` regulators: `mt6358_vcn18_reg`, `mt6358_vcn28_reg`, `mt6358_vcn33_reg`.
  - `soc/btif@1100c000` (`mediatek,btif`, IRQs `114/139/140`, `clocks = <&infracfg CLK_INFRA_BTIF>, <&infracfg CLK_INFRA_AP_DMA>`).
  - `soc/consys@18070000` (`mediatek,mt6771-consys`, regs `0x18070000`, `0x10007000`, `0x10001000`, `0x10006000`, `power-domains = <&spm MT8183_POWER_DOMAIN_CONN>`, `memory-region = <&consys_mem>`, `mediatek,pmic = <&pmic>`, `vcn18/28/33-supply`, `wifi_ant_swap_gpio = <&pio 153 0>`). Stock `dtbo9` `fragment@7` cleanly merges onto it.
  - `soc/wifi@180f0000` (`mediatek,wifi`, regs `0x180f0000`, `0x10212180`, `0x10001000`, `0x180e0000`, IRQs `290/118`, `clocks = <&infracfg CLK_INFRA_CQ_DMA>`, `hardware-values = <0x788>, <0xa5800>, <0xa5800>`).

### Out-of-tree `mtk-consys-7.3`, `wmt_loader`, & Firmware
- **Working module source:** `/home/shura/.gemini/antigravity-cli/brain/0edbc09a-bb68-465d-9dbd-49614fd61875/scratch/build/mtk-consys-7.3`
- **Original unmodified tarball (from Realme RMX1831 reference):**
  - Source archive: `/home/shura/.gemini/antigravity-cli/brain/0edbc09a-bb68-465d-9dbd-49614fd61875/scratch/ext/rmx1831/device/testing/linux-postmarketos-mediatek-mt6771/mtk-consys-7.3.tar.gz` (also extracted to `/tmp/orig_consys/mtk-consys-7.3`).
- **Modifications currently applied in `scratch/build/mtk-consys-7.3`:**
  1. `compat/mtk_rtc.h`: shim wrapping `<linux/mfd/mt6397/rtc_misc.h>`.
  2. `src/common/mtk_73_adapter.c`: added `of_find_compatible_node(NULL, NULL, "mediatek,consys-reserve-memory")` fallback; added `emi_mpu_set_protection()` invoking ATF SMC `0xC2000262UL` (`MTK_SIP_KERNEL_EMIMPU_SET`) per dgroup.
  3. `compat/mt_emi_api.h` + `compat/mtk_73_compat.h`: defined `CONFIG_MTK_EMI 1` and declared `struct emi_region_info_t` / `emi_mpu_set_protection()`.
  4. `src/common/common_main/linux/osal.c`: guarded `pLock->wake_lock` against `NULL` in `osal_wake_lock_count` (fixes NULL deref Oops at `+0x14` because `wakeup_source_register()` returns `NULL` when `CONFIG_PM_SLEEP=n`).
  5. `src/wlan/core/gen3/os/linux/{gl_init.c,gl_p2p.c,gl_cfg80211.c,gl_p2p_cfg80211.c,include/gl_cfg80211.h,include/gl_p2p_ioctl.h}`: `v7.4` API updates (`ndo_siocdevprivate`, `enum nl80211_key_type key_type`).
- **Staging & deployed modules:** Built against `out-oppo` (`ARCH=arm64 LLVM=1`) into `scratch/modroot` and installed on the phone under `/lib/modules/7.4.0-rc7+/` (`updates/mtk_btif.ko`, `wmt_drv.ko`, `wmt_chrdev_wifi.ko`, `wlan_drv_gen3.ko`, `bt_drv.ko`, `mtk_bt_hci.ko`, plus in-tree `cfg80211.ko`, `bluetooth.ko`, etc.; `depmod -a` already run).
- **`wmt_loader`:** Statically built at `scratch/build/wmt_loader`, installed on phone at `/usr/local/bin/wmt_loader`.
- **Firmware installed on phone (`/lib/firmware/` from `mainline-port/firmware/consys/`, extracted from `backup/vendor.bin:/firmware/`):**
  - `ROMv4_be_patch_1_1_hdr.bin` (`314120` B)
  - `ROMv4_be_patch_1_0_hdr.bin` (`229332` B)
  - `WIFI_RAM_CODE_6759` (`481120` B)
  - `WMT_SOC.cfg` (`166` B), `BT_FW.cfg` (`410` B), `wifi_fw.cfg` (`144` B)
  - `mt6631_fm_v1_coeff.bin` (`1092` B), `mt6631_fm_v1_patch.bin` (`1028` B)
- **Stock KO references on host:** `/tmp/stock_wmt_drv.ko` and `/tmp/stock_wlan_gen3.ko` (extracted from `backup/vendor.bin`).
- **Phone SSH helper:** `mainline-port/tools/f11ssh` (sudo password `f11`).

---

## 2. What Already Works (Observed on Live Phone)

1. **`mtk_btif` + `wmt_drv` + `wmt_loader`:**
   - Probes `18070000.consys`, resolves `gConEmiPhyBase = 0xbfc00000` (`size = 0x200000`), binds `MT6358 PMIC regmap`, requests `BTIF_WAKEUP_IRQ` (IRQ 289, mapped IRQ 256).
   - `emi_mpu_set_protection` succeeds (`ret = 0`) for region 26 (`0xbfc70000..0xbfdfffff`, `dgroup=1 apc=0x00b6db6d`, `dgroup=0 apc=0x80b6da28`) and region 25 (`0xbfc00000..0xbfc7ffff`, `dgroup=1 apc=0x00b6db6d`, `dgroup=0 apc=0x00b6da28` / `0x00b6da2d`).
   - `wmt_loader` opens `/dev/wmtdetect`, sets chip ID `0x6771` (`26481`), configures STP over BTIF (`0x23`), and sets patches `ROMv4_be_patch_1_1_hdr.bin` & `ROMv4_be_patch_1_0_hdr.bin`.
   - `CONSYS` powers on (`chipId=0x00000788`), downloads both ROM patches (`314090` B / 315 frags and `229302` B / 230 frags `ok`), runs A-die calibration (`Calibration start` -> `Calibration end`), enables co-clock (`co-clock enabled.`).
   - Live `/dev/mem` read of CONSYS EMI paged trace (`0xbfc80400`) proves CONSYS N9 actively read/wrote EMI cleanly during WMT init:
     `[CONNSYS][WIFI]ADie ChipID(6631)ECO(8B01)` and `[CONNSYS][WIFI]RomCal Time total(750)Avg(83)`.
   - Live `/dev/mem` read also verified:
     - `SPM 0x10006000`: `0x0=0x3` (PWRON_CONFG bit0=1), `0x180=0xdeafff6e`, `0x184=0xdea07f6e`, `0x32c=0x10d` (CONN MTCMOS ON).
     - `INFRA 0x10001000`: `0x220=0x600098`, `0x228=0x7f9098` (CONN AXI protect bits 13 & 14 cleared), `0x380=0x25fe` (`CONSYS_EMI_MAPPING` = `0xbfc00000`), `0xf00=0x1c01224`.
     - `GPIO 0x10005000`: `0x3e0=0x11111118`, `0x3f0=0x11111111` (matches `stock_wmt_drv.ko`).
     - `AFE 0x180b6000`: `0x38=0xc1df0`, `0x54=0x110a2000` (matches `stock_wmt_drv.ko`).
     - `CONSYS 0x18070000`: `0x0=0x8a00`, `0x4=0x8a00`, `0x8=0x788`, `0x140=0xffff0003`.
     - `/sys/class/regulator`: `vcn18` enabled (`1800000 uV`, `users=1`), `vcn33` enabled (`3500000 uV`, `users=1`), `vcn28` disabled after cal (co-clock mode).

---

## 3. Exact Failure Signatures (Still Reproducing)

### Failure A: Wi-Fi (`echo 1 > /dev/wmtWifi` or `wmt_loader --wifi`)
1. `wlan_drv_gen3` probes `180f0000.wifi` (`glLoadNvram`: `Nvram not available` warning — F11 doesn't have `mt6771_wifi_nvram.bin`).
2. `nicpmSetDriverOwn`: `DRIVER OWN, status=1 count=20`, reads `Chip ID[6771] Version[E1]`.
3. `WIFI_RAM_CODE_6759` (`481120` B) parsed into 4 sections:
   - `sec[0]`: `off=0x000058 len=0x006dc0 dst=0x020a1000 kidx=0 enc=1` (HIF download)
   - `sec[1]`: `off=0x006e18 len=0x006e10 dst=0x000a5800 kidx=0 enc=1` (HIF download)
   - `sec[2]`: `off=0x00dc28 len=0x0551e0 dst=0xf0000000 kidx=0 enc=0` (`memcpy_toio` to `gConEmiPhyBase + 0x0`)
   - `sec[3]`: `off=0x062e08 len=0x012940 dst=0xf0055800 kidx=0 enc=0` (`memcpy_toio` to `gConEmiPhyBase + 0x55800`)
4. `wlanImageQueryStatus()` passes and prints `[wlan]wlanAdapterStart:(INIT INFO) FW download end`, then calls `wlanConfigWifiFunc(prAdapter, FALSE, 0)` (`INIT_CMD_ID_WIFI_START`).
5. **30 ms later (`32.730780`):** `conn2ap_btif0_wakeup_out_b EIRQ handler` -> Andes N9 assert dump:
   `{asser_type=4} ITYPE=0x1 EVA=0x98002 PC=0x9 PSW=0xA IPC=0x98002 IPSW=0x9 LP=0x81BA R0=0x48 R1=0x9448C R2=0x2000000 R3=0x1000000 R8=0x209179C WIFI_ST=0xFFFFFFFF FM_ST=0x2091458 CUR_TASK=0`.
   Then `Waiting for Ready bit timeout, Device to Host MailBox 0x38`.

### Failure B: Bluetooth (`modprobe bt_drv && modprobe mtk_bt_hci`)
Verified on a **clean reboot without loading `wlan_drv_gen3`**:
1. `mtk_bt_hci` registers `hci0` and calls `mtk_wcn_wmt_func_ctrl`: `OPID(3) type(0) start`.
2. WMT powers on CONSYS, downloads both ROM patches, completes `Calibration end` (`39.494s`), enables co-clock (`39.497s`), sends `OPCODE_FUNC_CTRL(BT, ON)`.
3. **~411 ms later (`39.911108`):** CONSYS N9 asserts:
   `{asser_type=4} ITYPE=0x10 EVA=0x30020 PC=0x9 PSW=0xA IPC=0x1 IPSW=0x9 LP=0x1 R0=0x1 R1=0x20A0000 R2=0x30000 R3=0x20B484C R4=0x9 R5=0x80 R6=0x2097EBF`.
   Followed by `WMT firwmare no rx event, trigger f/w assert. sub-driver type:0, state(1)` and whole-chip reset.

---

## 4. Key Findings from Comparing Against `stock_wmt_drv.ko`, `stock_wlan_gen3.ko`, & Realme RMX1831

1. **`consys_ic_ops` disassembly (`/tmp/stock_wmt_drv.ko` `.rela.data` `0x1f8..0x3e0` -> `.text 0x3910..0x5008`):**
   - Stock `consys_hw_vcn18_ctrl` (`0x405c`), `consys_vcn28_hw_mode_ctrl` (`0x4260`), `consys_hw_vcn28_ctrl` (`0x428c`), `consys_hw_bt/wifi_vcn33_ctrl` (`0x43b0`/`0x43b8` are no-op `return 0`), `consys_afe_reg_setting` (`0x3e90`), `consys_emi_mpu_set_region_protection` (`0x43c8`), `consys_emi_set_remapping_reg` (`0x44bc`), `consys_set_if_pinmux` (`0x4c68`) **all match `mt6771.c`**.
   - **`consys_hw_power_ctrl` DIFFERS:**
     - `stock_wmt_drv.ko` (`0x3994`) calls `clk_prepare` / `clk_enable(clk_scp_conn_main)` (which invokes `spm_mtcmos_ctrl_conn()` in `clk-mt6771-pg.c`).
     - `mt6771.h` has `#define CONSYS_PWR_ON_OFF_API_AVAILABLE 0`, whereas **every other SoC in `mtk-consys-7.3`** (`mt6580`, `mt6735`, `mt6739`, `mt6755`, `mt6757`, `mt6761`, `mt6763`, `mt6765`, `mt6768`, `mt6779`) sets it to `1`.
     - As a result, `mt6771.c` bypasses `pm_runtime_resume_and_get(&consys_pdev->dev)` (`/sys/devices/platform/soc/18070000.consys/power/runtime_status` shows `suspended`!), skips unlocking `0x10006000` (`CONSYS_PWRON_CONFG_EN`), logs `conn already ON (0x0000010d), cycling OFF first`, and toggles `0x1000632c` manually.
2. **Non-fatal DTS/driver warnings observed in `dmesg`:**
   - `mtk_wmt 18070000.consys: there are no valid maps for state default` & `pin_config_group_set op failed for group 169` (`dtbo9` `consys_default` / `gpslna` pin 169).
   - `ant swap pin number:-2` (`wifi_ant_swap_gpio` lookup in `mt6771.c` — check property name expected by `of_get_named_gpio`).
   - `failed to parse 'coex_wmt_antsel_invert_support'` / `'coex_wmt_epa_elna'` (absent from OPPO `WMT_SOC.cfg`, harmless).
3. **Kernel config & firmware differences vs Realme RMX1831 (`scratch/ext/rmx1831`):**
   - **Firmware versions differ:**
     - OPPO `vendor.bin`: `ROMv4_be_patch_1_0_hdr.bin` (`229332` B), `ROMv4_be_patch_1_1_hdr.bin` (`314120` B), `WIFI_RAM_CODE_6759` (`481120` B), `WMT_SOC.cfg` (`166` B), no `mt6771_wifi_nvram.bin`.
     - `firmware-realme-rmx1831-1.tar.gz`: `ROMv4_be_patch_1_0_hdr.bin` (`229294` B), `ROMv4_be_patch_1_1_hdr.bin` (`314122` B), `WIFI_RAM_CODE_6759` (`477536` B), `WMT_SOC.cfg` (`165` B), `mt6771_wifi_nvram.bin` (`1026` B), `mt6771_wifi_custom.bin` (`6` B).
   - **Kconfig differences (`out-oppo/.config` vs `rmx1831`):**
     - `CONFIG_PM_SLEEP` / `CONFIG_PM_GENERIC_DOMAINS_SLEEP`: unset in `out-oppo`, `y` in RMX1831.
     - `CONFIG_CMA` / `CONFIG_DMA_CMA`: unset in `out-oppo`, `y` in RMX1831 (`cma=128M`).
     - `CONFIG_INTERCONNECT_MTK` / `CONFIG_INTERCONNECT_MTK_MT8183` / `CONFIG_MTK_DVFSRC` / `CONFIG_MTK_DEVAPC`: unset in `out-oppo`, `y` in RMX1831.

---

## 5. Ranked Next Debugging Steps for Claude

1. **Decode why N9 hits `PC=0x9` at `0x30020` (BT) and `0x98002` (Wi-Fi) before changing kernel:**
   - Notice `bt` assert `EVA=0x30020`, `ITYPE=0x10`, `R1=0x20A0000`, `R2=0x30000`, `R3=0x20B484C` — CONSYS N9 is reading/copying BT firmware (`0x20A0000..0x20B484C`, ~84 KB) into `0x30000` (BT ILM/SRAM) or branching into `0x30020`, and Wi-Fi fails at `0x98002` (`R1=0x9448C`, `R8=0x209179C`). Both `0x30000` (BT) and `0x98000` (Wi-Fi) are subsystem memories/CPUs inside CONSYS!
   - Inspect `CONSYS` EMI paged dump (`0xbfc88400`, 32 KB) and `0xbfc90400` (`full_dump` if enabled, or enable `coredump mode` via `wmt_loader` / `/dev/stpwmt` ioctl) or trace `0x1000632c`, `0x18070000..0x18070200` right before/during `BT func_on`.
2. **Test `CONSYS_PWR_ON_OFF_API_AVAILABLE = 1` (plus `0x10006000` / `clk-mt6771-pg.c` comparison):**
   - Compare `clk-mt6771-pg.c` (`spm_mtcmos_ctrl_conn`) vs mainline `mt8183-pm-domains.h` (`MT8183_POWER_DOMAIN_CONN`) and `mtk-pm-domains.c` (`scpsys_power_on`) register-for-register: check if `CONN` needs any extra `INFRA_TOPAXI_PROTECTEN_1` (`0x250`/`0x254`), `WAY_EN`, or `0x10006000 = 0x0b160001` write.
   - Try flipping `CONSYS_PWR_ON_OFF_API_AVAILABLE` to `1` in `mt6771.h` (`pm_runtime_resume_and_get(&consys_pdev->dev)`), rebuild `wmt_drv.ko` only (fast, no kernel rebuild needed) and test BT/Wi-Fi.
3. **Check `EMI` Region 25/26 vs `DRAM_OFFSET` (`0x40000000`) & `mt_emi_api`:**
   - Even though ATF returned `ret=0` for `start=0xbfc00000`, verify against `kernel/oppo/mt6771/drivers/misc/mediatek/emi/submodule/mpu_v1.c` whether ATF `MTK_SIP_KERNEL_EMIMPU_SET` (`0xC2000262`) compares raw physical addresses or subtracts `DRAM_OFFSET` (`0x40000000`), and verify `D0..D7` APC bit shifts (`apc=0x00b6da2d` blocked AP reads of `0xbfc00000` in `/dev/mem`; verify D2 CONSYS isn't blocked on Region 25/26 or by another pre-existing region like `region 31`).
   - Also remember `orig_consys` on RMX1831 does **not** enable `CONFIG_MTK_EMI`, yet we reproduced the exact same `PC=0x9` both with and without `CONFIG_MTK_EMI`. So EMI MPU is unlikely to be the sole cause, though verifying Region 31 / `EMI_CONM` is worthwhile.
4. **Cross-check `MT6358` PMIC / `clk_buf` / `BT_FW` / NVRAM & RMX1831 differences:**
   - Verify what `MT6358_LDO_VCN18_OP_EN` (`0x1c5a`), `MT6358_LDO_VCN33_OP_EN` (`0x1d1e`), `MT6358_LDO_VCN33_CON0_0` (`0x1d1c`), `MT6358_LDO_VCN33_CON0_1` (`0x1d2a`, note mainline `mt6358-regulator.c:657` disables `VCN33_WIFI`), and `MT6358_TOP_SPI_CON1` (`0x44e`) actually read back via regmap on the phone after `wmt_loader`.
   - Test with RMX1831's firmware set (`firmware-realme-rmx1831-1.tar.gz` including `mt6771_wifi_nvram.bin` + `mt6771_wifi_custom.bin`) in `/lib/firmware` (keeping a backup of OPPO's `vendor.bin` files) to rule out firmware/NVRAM mismatch vs OPPO `vendor.bin`.
   - Check `BT_FW.cfg` / `wifi_fw.cfg` / `WMT_SOC.cfg` differences vs stock Android init (`vendor/etc/init/` in `backup/vendor.bin`) — check if stock Android passes any extra `wmt_loader` / property / `.cfg` / `/dev/stpwmt` ioctl or calibration step (e.g., `mt6631` `WMT_CTRL_...` or `co_clock_flag` / `ant_swap` / `xtal` config).
   - If still stuck, test enabling `CONFIG_PM_SLEEP=y` + `CONFIG_CMA=y` + `CONFIG_DMA_CMA=y` (matching `rmx1831`) and `CONFIG_DEBUG_FS=y` in `bringup.config` (gives live `/sys/kernel/debug/pm_genpd`, `clk_summary`, and `regmap/*/registers`).

---

## 6. Constraints & Safety Notes
- **Commit policy:** `git commit -s` (`DragonEmperor9480 <amruteshnaregal1234@gmail.com>`), **never** add `Co-Authored-By:`, do **not** push.
- **Read-only dirs:** `kernel/oppo/mt6771`, `kernel/oppo/modules`, `scratch/ext/*`.
- **Whole-chip reset side note:** Once `region=26` (`apc[0]=0x80b6da28`) sets the EMI MPU `LOCK` bit, ATF rejects changes to region 26 until reboot (`reboot` cleanly resets EMI MPU state between experiments).
