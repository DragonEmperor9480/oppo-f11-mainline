# OPPO F11 (CPH1911 / MT6771) Cellular Modem Research & Bring-Up Plan

**Date:** 2026-12-18
**Target:** OPPO F11 (`CPH1911` / `18561`), MediaTek Helio P70 (`MT6771`, `MD6293`)
**Baseline:** Running mainline `7.4.0-rc7` (`linux-mt6771`) with Denial Mobile rootfs (`/usr/bin/dmail` already installed)

---

## 1. Key Discovery: Phonewave Already Has a Mainline `mtk_ccci` + Userspace Stack

In `denialwm/linux-perpetua` (branch `perpetua/v7.3`) and `denialwm/phonewave`, OnePlus Nord CE 2 5G (`ivan`, MT6877 / `MD6297`) already runs the MediaTek integrated cellular modem on mainline Linux with zero vendor blobs in userspace:

1. **Kernel driver (`drivers/net/wwan/mtk_ccci/`, ~5,000 LoC total):**
   - `mtk_ccci_core.c` — Parses LK `ccci_tag_mem`, maps AP/MD non-cacheable & cacheable SMEM, powers MD1 on/off, performs CCIF SRAM `HS1`/`HS2` runtime feature negotiation, routes control/system/heartbeat messages.
   - `mtk_ccci_ccif.c` — CCIF0 MMIO (`ap_ccif0` + `md_ccif0`) + SMEM ringbuffer transport (`rx_queue_sizes[]`, `tx_queue_sizes[]`, `rx_exp_sizes[]`, `tx_exp_sizes[]`) for control, system, RPC, NVRAM FS, logging, and AT ports.
   - `mtk_ccci_char.c` — Exposes `/dev/ccci_fs` (`CCCI_FS_TX=15`, `CCCI_FS_RX=14`, Q4), `/dev/ttyC0` (`CCCI_UART2_TX=12`, `CCCI_UART2_RX=10`, Q5), `/dev/ttyC1` (`CCCI_MD_LOG_TX=43`, `CCCI_MD_LOG_RX=42`, Q2), and `/dev/ccci_rpc` (`CCCI_RPC_TX=33`, `CCCI_RPC_RX=32`, Q1).
   - `mtk_ccci_rpc.c` — In-kernel RPC responder (`0x4005` SIM EINT attr, `0x4008` RF clock buf, `0x400E` DTSI query `mediatek,md_drdi_rf_set_idx`, `0x4002` MD GPIO numbers, etc.), passing `0x400F` / `0x4010` to `/dev/ccci_rpc`.
   - `mtk_ccci_dpmaif.c` — High-speed IP data plane (`ccmni0..ccmni7` netdevs) for MT6877 `DPMAIF`.
2. **Userspace NVRAM/FS proxy (`phonewave/services/modem/mtk-ccci-fsd/`):**
   - Mounts `/dev/disk/by-partlabel/{nvdata,nvcfg,protect1,protect2}` read-only and layers a `tmpfs` OverlayFS at `/run/mtk-ccci-fsd/merged/` so flash NVRAM is **never** modified.
   - Serves MediaTek FAT-like TLV filesystem RPC on `/dev/ccci_fs` (`Z:`, `X:`, `Y:`, `W:` drives) and `/dev/ccci_rpc`.
   - Triggered automatically by udev rule (`KERNEL=="ccci_fs"`) -> `mtk-ccci-fsd.service`.
3. **Userspace Telephony Daemon (`phonewave/services/modem/dmail/`):**
   - Already installed on F11 at `/usr/bin/dmail` with `dmail(at):` backend compiled in.
   - Expects `/etc/dmail/device.toml` with `[at]` section: `port = "/dev/ttyC0"`, `interface = "ccmni0"`, `modem_sysfs = "..."`.

---

## 2. Live LK Handoff & Partition Verification on OPPO F11 (`172.16.42.1`)

Verified directly on the running mainline F11 (`7.4.0-rc7-f11-sc1+`):

### 2.1 Partitions (`/dev/disk/by-partlabel/`)
All expected MediaTek modem & NVRAM partitions exist and NVRAM partitions are standard `ext4`:
- `md1img` -> `mmcblk0p19` (`backup/md1img.bin`, 100 MiB)
- `nvdata` -> `mmcblk0p11` (`ext4`, 64 MiB)
- `nvcfg` -> `mmcblk0p10` (`ext4`, 32 MiB)
- `protect1` -> `mmcblk0p13` (`ext4`, 8 MiB)
- `protect2` -> `mmcblk0p14` (`ext4`, 8.5 MiB)
- `nvram` -> `mmcblk0p30` (raw data, 64 MiB; read-only Wi-Fi cal / factory NV)
- `proinfo` -> `mmcblk0p18` (raw, 3 MiB)

### 2.2 LK-Injected Device Tree & Reserved Memory
Even with an empty `/reserved-memory` in our mainline DTB, LK already injects all four modem carve-outs (seen in both `/sys/firmware/devicetree/base/reserved-memory/` and `/proc/iomem`) and both `/chosen` properties:
- `mblock-15-ccci_tag_mem` (`compatible = "mediatek,ccci_tag_mem"`): `0x9d5e0000`, size `0x10000` (64 KiB)
- `mblock-16-md_mem_usage`: `0x8c000000`, size `0x10000000` (256 MiB — MD1 ROM/RAM Bank 0 already loaded by LK)
- `mblock-17-ap_md_nc_smem`: `0x88000000`, size `0x00100000` (1 MiB non-cacheable Bank 4 SMEM)
- `mblock-18-ap_md_c_smem`: `0x86000000`, size `0x01600000` (22 MiB cacheable Bank 4 SMEM)
- `/chosen/ccci,modem_info_v2`: `base = 0x9d5e0000`, `size = 0x08f8`, `ver = 3`, `tag_count = 0x11` (17 tags populated by LK!)
- `/chosen/atag,mdinfo`: present (`12` bytes)

*(Note: `/dev/mem` read from userspace returned `EFAULT` on RAM carve-outs due to kernel `devmem` restrictions, so reading `0x9d5e0000` via kernel `memremap(..., MEMREMAP_WB)` inside `mtk_ccci_core` is the right path.)*

---

## 3. Architectural Comparison: `MT6877` (`MD6297`) vs `MT6771` (`MD6293`)

Comparing `linux-perpetua`'s `mtk_ccci` (for `MT6877`/`MD6297`) against OPPO F11's vendor kernel (`kernel/oppo/mt6771/drivers/misc/mediatek/eccci/`, `MT6771`/`MD6293`) and `mainline-port/live.dts`:

### 3.1 What Is Identical (or Drop-In Compatible)
1. **Control / AT / NVRAM FS / RPC Transport = `CCIF0` (`CCIF_HIF_ID`):**
   - `eccci/inc/ccci_hif.h` defines for `MD_GENERATION == 6293`:
     - `MD1_NORMAL_HIF = CCIF_HIF_ID` (control, system, poll/status, `/dev/ccci_fs`, `/dev/ttyC0`, `/dev/ttyC1`, `/dev/ccci_rpc`, IPC/audio)
     - `MD1_NET_HIF = CLDMA_HIF_ID` (**only** `ccmni0..ccmni20` IP data plane uses CLDMA!)
   - **Same MMIO addresses & register offsets as `mtk_ccci_ccif.c`:**
     - `ap_ccif0`: `0x10209000` (`0x1000`), `md_ccif0`: `0x1020a000` (`0x1000`)
     - `APCCIF_CON` (`0x00`), `BUSY` (`0x04`), `START` (`0x08`), `TCHNUM` (`0x0c`), `RCHNUM` (`0x10`), `ACK` (`0x14`), `CHDATA` (`0x100`, 512 bytes)
     - Same `INFRACFG_AO` CCIF0 reset bits (`0x150`/`0x154`, `BIT(8)` for CCIF0).
     - Same 24 CCIF hardware channels (`RINGQ_BASE=0`, `RINGQ_SRAM=15`, `RINGQ_EXP_BASE=15`, `CCIF_CH_NUM=24`).
   - **Wait: Important CCIF Ringbuffer Queue Count Difference (`8` vs `16`)!**
     - In `mt6771` (`ccci_hif_ccif.h` / `ccci_hif_ccif.c`), `QUEUE_NUM = 8` (queues `0..7`), whereas `mtk_ccci_ccif.c` (`MD6297`) configures `16` queues (`Q0..Q6`, `Q8`). In `6293`, Q0..Q6 sizes match `mtk_ccci` Q0..Q6 byte-for-byte, and total `SMEM_USER_CCISM_MCU` = `721 KiB` + `SMEM_USER_CCISM_MCU_EXP` = `121 KiB`. Defining only 8 queues (and omitting Q8 in `6293` mode) prevents overflowing `SMEM_USER_CCISM_MCU` (`721 KiB`)!
2. **All 9 Required `infracfg` Modem Clocks Already Exist in Mainline `mt8183-clk.h`!**
   - Verified in `drivers/clk/mediatek/clk-mt8183.c` & `include/dt-bindings/clock/mt8183-clk.h`:
     - `CLK_INFRA_CLDMA_BCLK` (`54`)
     - `CLK_INFRA_CCIF_AP` (`45`), `CLK_INFRA_CCIF_MD` (`48`)
     - `CLK_INFRA_CCIF1_AP` (`37`), `CLK_INFRA_CCIF1_MD` (`38`)
     - `CLK_INFRA_CCIF2_AP` (`92`), `CLK_INFRA_CCIF2_MD` (`93`)
     - `CLK_INFRA_CCIF3_AP` (`94`), `CLK_INFRA_CCIF3_MD` (`95`)
3. **MT6358 Regulators Already Exist in `mt6358.dtsi` & `mt6358-regulator.c`:**
   - `mt6358_vmodem_reg` (`buck_vmodem`), `mt6358_vsim1_reg` (`ldo_vsim1`), `mt6358_vsim2_reg` (`ldo_vsim2`), `mt6358_vrf12_reg`, `mt6358_vrf18_reg`, `mt6358_vpa_reg`.

### 3.2 Critical Differences Between `MT6771` (`MD6293`) and `MT6877` (`MD6297`)

#### Diff 1: Power-On, SPM MTCMOS, PLL Init, and Reset Release (NO ATF CCCI SMC on MT6771!)
- **On MT6877 (`MD6297`):** TF-A implements `MTK_SIP_KERNEL_CCCI_CONTROL` (`0xC2000505`) to check LK BROM (`MD_CHECK_DONE`), power-cycle, set flight mode, and release MD1 reset (`MD_KERNEL_BOOT_UP`).
- **On MT6771 (`MD6293`):**
  - `md_start_platform()` is a **no-op weak dummy** in vendor `eccci/modem_sys1.c` — LK already loaded `md1img` into `0x8c000000` (`256 MiB`) and there is **no ATF CCCI SMC**.
  - `md1` power domain is NOT in `mt8183-pm-domains.h` (because MT8183 has no cellular modem). Moreover, vendor `clk-mt6771-pg.c` (`spm_mtcmos_ctrl_md1`) uses sequences NOT identically matched by mainline `scpsys_modem_pwrseq_on`:
    - `MD1_PWR_CON = SPM_REG(0x0320)`, `PWR_STATUS = 0x0180` (`BIT(0)`), `PWR_STATUS_2ND = 0x0184` (`BIT(0)`)
    - `MD_SRAM_ISO_CON = SPM_REG(0x0394)` (`BIT(0)`), `MD_EXTRA_PWR_CON = SPM_REG(0x0398)` (`BIT(0)`)
    - `INFRA_TOPAXI_PROTECTEN` (`0x220/0x228/0x2A0/0x2A4`): step1 `BIT(7)`, step2_0 `BIT(3)|BIT(4)`
    - `INFRA_TOPAXI_PROTECTEN_1` (`0x250/0x258/0x2A8/0x2AC`): step2_1 `BIT(6)`
  - AP directly performs MD1 bring-up in `md_cd_power_on()` + `md_cd_let_md_go()` (`eccci/mt6771/md_sys1_platform.c`):
    1. Clear `topckgen + 0x0` (`CLK_MODE`) bits 8 & 9.
    2. Ensure `buck_vmodem` (`mt6358_vmodem_reg`) & DCXO RF clock buffer (`clk_buf` — verify LK leaves XO_BUF1 active or clear `PMIC_XO_BB_LPM_CEL` via PMIC regmap).
    3. Assert `spm_mtcmos_ctrl_md1(ON)` sequence.
    4. `md1_pre_access_md_reg()`: clear `INFRA_AP2MD_DUMMY_REG` (`infracfg + 0x370` bit 0) and set `INFRA_MD2PERI_PROT` (`0x2A8` bit 6).
    5. Enable MD `srcclkena` (`infracfg + 0xF0C`: `(val & ~0xFF) | 0x21`).
    6. Initialize MD1 PLLs (`md1_pll_init()`):
       - `apmixedsys + 0x0` bit 1 (26M square1 LPF)
       - `MDTOP_PLLMIXED` (`0x20140000`, `0x1000`) & `MDTOP_CLKSW` (`0x20150000`, `0x1000`) register writes + PLL ready polling + writing `0x62930000` at `MDTOP_PLLMIXED + 0xF00`.
    7. Disable MD WDT during boot: write `WDT_MD_MODE_KEY` (`0x55000030`) to `MD_RGU_BASE` (`0x200F0100 + 0x0`).
    8. Release MD1 CPU: write `1` to `MD_BOOT_VECTOR_EN` (`0x20000024`), then `md1_post_access_md_reg()` (set `INFRA_PERI2MD_PROT` `0x2A0` bit 7, clear `INFRA_MD2PERI_PROT` `0x2AC` bit 6, set `INFRA_AP2MD_DUMMY_REG` `0x370` bit 0).
  - Boot status progress can be read from `MD1_CFG_BOOT_STATS0` (`0x1020E300`) and `MD1_CFG_BOOT_STATS1` (`0x1020E304`)!

#### Diff 2: SMEM Non-Cacheable Table & Cacheable MD Address Mapping
- **`md1_6293_noncacheable_fat[]` vs `md6297_nc_template[]`:**
  - In `6293`: `MDCCCI_DBG` (2K @ 0), `MDSS_DBG` (**10K** @ 2K), `RESERVED` (**46K** @ 12K), `RUNTIME_DATA` (4K @ 58K), `FORCE_ASSERT` (1K @ 62K), `DBM` (guard+160B @ 64K-176 = `63K+848`, surrounded by `0x44444444` guard words), `CCISM_SCP` (32K @ 64K), `CCB_CTRL` (4K @ 96K), `NETD` (4K @ 100K), `USB` (4K @ 104K), `AUDIO` (52K @ 108K), `CCISM_MCU` (721K @ 160K), `CCISM_MCU_EXP` (121K @ 881K).
- **Cacheable SMEM MD-view offset (`ccci_modem.c:905`):**
  - On `6297`, uses LK tag `md1_smem_cahce_offset` (default `0x8000000`).
  - On `6293`, vendor code explicitly uses `0x40000000 + (224 * 1024 * 1024)` (`0x0E000000`, total `0x4E000000 + ...`). *(Must verify LK tags at `0x9d5e0000` at runtime once kernel remaps it!)*
- **Runtime features (`config_ap_side_feature`):**
  - On `6293`, `USIP_SHARE_MEMORY`, `MD_WIFI_PROXY_SHARE_MEMORY`, `NVRAM_CACHE_SHARE_MEMORY`, and `MD_MEM_AP_VIEW_INF` are **`NOT_SUPPORT` / absent**, and `MD_GENERATION < 6297` writes `struct ap_query_md_feature` (or `v2_1` only if `MULTI_MD_MPU` requested by MD).

#### Diff 3: Board-Specific OPPO F11 RPC / DT Parameters (`live.dts`)
- `mediatek,md_product_name_model_id = <0x4881>`
- `mediatek,md_drdi_rf_set_idx = <0x1a>` (26 — **must not** default to `ivan`'s `0xfffffff1`)
- SIM hot-plug EINT (`live.dts`):
  - `md1_sim1_hot_plug_eint`: num=`0`, irq_type=`8` (LEVEL_LOW -> pola=0, sens=0), debounce=`100000 us` (`100 ms`), dedicated=`0`, src_pin=`1`, sockettype=`0`
  - `md1_sim2_hot_plug_eint`: num=`1`, irq_type=`8` (LEVEL_LOW -> pola=0, sens=0), debounce=`100000 us` (`100 ms`), dedicated=`0`, src_pin=`2`, sockettype=`0`
- GPIO mapping (`live.dts` `/gpio`):
  - `GPIO_SIM2_SIO = 35`, `GPIO_SIM2_SRST = 36`, `GPIO_SIM2_SCLK = 37`
  - `GPIO_SIM1_SCLK = 38`, `GPIO_SIM1_SRST = 39`, `GPIO_SIM1_SIO = 40`, `GPIO_SIM1_HOT_PLUG = 47`
- Hardware IRQs (`live.dts` `mdcldma@10014000`):
  - `cldma`: `GIC_SPI 173` (`0xad`, `IRQ_TYPE_LEVEL_HIGH`)
  - `ccif0_irq0`: `GIC_SPI 151` (`0x97`, `IRQ_TYPE_LEVEL_LOW` -> check edge/level in GIC/sysirq)
  - `ccif0_irq1`: `GIC_SPI 152` (`0x98`, `IRQ_TYPE_LEVEL_LOW`)
  - `md_wdt`: `GIC_SPI 283` (`0x11b`, `IRQ_TYPE_EDGE_FALLING`)
- Clocks on `mdcldma`: `infra-cldma-bclk`, `infra-ccif-ap`, `infra-ccif-md`, `infra-ccif1-ap`, `infra-ccif1-md`, `infra-ccif2-ap`, `infra-ccif2-md` (plus `CLK_INFRA_CCIF3_AP`/`MD` available if needed).

#### Diff 4: Data Plane = **`CLDMA`** Instead of `DPMAIF`
- MT6771 uses **CLDMA** (`0x10014000` AO + `0x1021b000` PD, `4` UL TX queues + `1` DL RX queue on `MD6293`, using 16-byte `cldma_tgpd`/`cldma_rgpd` linked descriptors in DMA coherent memory + `ccmni0..ccmni7` netdevs).
- **Major architectural advantage:** Unlike QMI/QRTR modems where everything depends on IPA/BAM, on `MD6293` **CLDMA is ONLY used for IP packets (`ccmni*`)**. MD1 boot, SIM init, NVRAM `mtk-ccci-fsd`, `/dev/ttyC0` AT channel, network registration, signal/operator queries, and SMS all run over **CCIF0** alone!

#### Diff 5: Voice Call Audio (Later Stage)
- Once AT call control works, voice call audio on MT6771 routes PCM/I2S between MD1 and MT6771 AFE (`mt_soc_voice_md1`), which will need AFE MD1/PCM DAI plumbing in ASoC (`sound/soc/mediatek/mt8183` / `mt6771`). SMS + AT + LTE Mobile Data do **not** block on voice audio.

---

## 4. Phased Bring-Up Plan

### Phase 1 — LK Tag Inspection & MD1 Power/CCIF Bring-Up (AT + SIM + Network Registration)
1. **Board DT (`mt6771.dtsi` + `mt6771-oppo-cph1911.dts`):**
   - Expose `buck_vmodem` (`regulator-always-on`) and `ldo_vsim1` / `ldo_vsim2` under `mt6358regulator` (matching PMIC hardware control defaults without breaking boot).
   - Add `modem@10209000` (`compatible = "mediatek,mt6771-ccci"`) with `ap_ccif0`, `md_ccif0`, `md1_cfg_boot` (`0x1020e300`), `md_boot_vector` (`0x20000024` or full `0x20000000` window), `md_rgu` (`0x200f0100`), `md_pllmixed` (`0x20140000`), `md_clksw` (`0x20150000`), phandles to `&topckgen`, `&infracfg`, `&scpsys`, `&apmixedsys`, IRQs (`ccif0_irq0`, `ccif0_irq1`, `md_wdt`), all `CLK_INFRA_CCIF*` + `CLK_INFRA_CLDMA_BCLK`, `mediatek,md_drdi_rf_set_idx = <0x1a>`, and OPPO F11 `sim1`/`sim2` GPIO & EINT properties.
   - Discover `ccci_tag_mem` via `/chosen/ccci,modem_info_v2` (or `mediatek,ccci_tag_mem`) dynamically at runtime so `/reserved-memory` in our mainline DTS stays empty as LK requires.
2. **Adapt `mtk_ccci` (`drivers/net/wwan/mtk_ccci/`) for `MD6293` (`MT6771`):**
   - Implement `MT6771` chip ops alongside `MT6877`:
     - Parse & dump all 17 LK tags from `ccci_tag_mem`.
     - Implement MT6771 SPM MD1 MTCMOS (`spm_mtcmos_ctrl_md1`), `infracfg` bus protect + `srcclkena` + AP2MD dummy bit, `md1_pll_init()`, `WDT_MD_MODE` disable, and `MD_BOOT_VECTOR_EN` release (`md_cd_let_md_go()`).
     - Handle `MD6293` SMEM layout (`md1_6293_noncacheable_fat`, `DBM` guard words, 8 CCIF ringbuffers instead of 16, `6293` cacheable MD-view offset).
     - Populate `mtk_ccci_rpc.c` from DT (`md_drdi_rf_set_idx = 0x1a`, OPPO F11 SIM GPIOs `35..40, 47`, SIM EINT attributes).
     - Build as out-of-tree or modular (`CONFIG_MTK_CCCI=m`) initially so any crash/hang cannot brick boot!
3. **Userspace Bring-Up (`mtk-ccci-fsd` + `dmail`):**
   - Cross-compile `mtk-ccci-fsd` from `phonewave/services/modem/mtk-ccci-fsd/` and deploy to `/usr/bin/mtk-ccci-fsd` + systemd unit + udev rule.
   - Watch MD1 progress from `MD1_CFG_BOOT_STATS0/1` -> `HS1` -> `HS2` -> `/dev/ccci_fs` requests -> `MD1 HANDSHAKE COMPLETE -> READY!`.
   - Verify AT commands on `/dev/ttyC0`: `AT`, `AT+CPIN?` (SIM detect), `AT+CGSN` (IMEI), `AT+CREG?` / `AT+CEREG?` (LTE attach), `AT+CSQ`.
   - Create `/etc/dmail/device.toml` and verify Denial shell/Messages/SMS send & receive.

### Phase 2 — `CLDMA` Data Plane (`ccmni0..ccmni7`) for Mobile Data
1. Add `mtk_ccci_cldma.c` (`0x10014000` AO + `0x1021b000` PD, GIC SPI `173`) implementing `4` TX / `1` RX `TGPD`/`RGPD` DMA descriptor rings + NAPI + `ccmni0..ccmni7` raw-IP `net_device` registration (reusing `DPMAIF`'s clean `ccmni` `net_device_ops` & TX/RX skb framing with `struct ccci_header`).
2. Test PDP context activation & LTE IPv4/IPv6 mobile data through `dmail` (`AT+EIF` -> `ccmni0` / `ccmni1` up + DNS via `systemd-resolved`).

### Phase 3 — Modem Power Management & Voice Call Audio
1. Deep-sleep/suspend coexistence (`ap_ccif0`/`md_wdt` wakeup IRQs, `CLDMA` AO backup & PD restore on s2idle/suspend).
2. ASoC `mt6771` voice PCM DAI routing (`mt_soc_voice_md1`) + `dmail` Voice1 integration.

---

## 5. Bring-Up Results & Verified `MD6293` Implementation Notes

### 5.1 Phase 1 & Phase 2 Verification (`7.4.0-rc7-f11-sc1+` + Jio `405861`)
1. **Kernel Driver (`mainline-port/modem/mtk_ccci_6771/` -> in-tree `linux-mt6771/drivers/net/wwan/mtk_ccci/`):**
   - `MT6771 (MD6293)` boots through CCIF0 `HS1`/`HS2`, `VMODEM` guard, SIM1/SIM2 hotplug EINT RPC, `mediatek,md_product_name_model_id` (`0x4881`), and reaches `MD1 HANDSHAKE COMPLETE -> READY!`.
   - `mtk_ccci_cldma.c` (`AO 0x10014000`, `PD 0x1021b000`, GIC SPI `173`) exposes `ccmni0..ccmni7` (`TXQ0=256`, `RXQ0=512`, `struct lhif_header` RX/TX demux). Both `ccmni0` (`+EIF: 100`) and `ccmni1` (`+EIF: 201`) verified end-to-end with `RPC LHIF_MAPPING acknowledged`.
   - In-tree kernel DT node `modem: modem@10209000` (`compatible = "mediatek,mt6771-ccci"`) added to `mt6771.dtsi` and enabled on `mt6771-oppo-cph1911.dts` (`CONFIG_MTK_CCCI=m`), using `/sys/bus/platform/devices/10209000.modem` (out-of-tree `#54` test build uses `/sys/devices/platform/mtk-ccci-6771`).
2. **`MD6293` (Gen93 LR12A) AT & SIM Behavior Found During Jio Bring-Up:**
   - **Radio Power (`AT+EFUN=1` vs `AT+CFUN=1`):** `AT+CFUN=1` leaves Jio SIM unattached / camped in limited service on `404 71` (`+CEREG: 3`/`4`). `AT+EFUN=1` (and `AT+ESIMS=1`, plus `AT+ESIMPOWER=11` if `+ESIMS: 0` due to `ro.vendor.mtk_sim_card_onoff=3`) brings USIM/ISIM online cleanly (`+ESIMS: 1,29`, `+CPIN: READY`, `IMSI=405861173450487`) and registers on Jio (`+CEREG: 1`, `AT+COPS? -> +COPS: 0,0,"JIO 4G",7`).
   - **Initial Attach (`CID 0`) & RAT Mode:** Overwriting `AT+CGDCONT=0` to `"IP","jionet"` or sending `AT+ERAT=6` when `AT+ERAT?` reports mode `3` (`+ERAT: 7,0,3,4`) breaks Jio attach; keeping `CID 0` at `"IPV4V6",""` preserves immediate attach.
   - **Gen93 PDN Lifecycle (`AT+EAPNACT` / `AT+EPDN`):** `AT+CGACT=1,1` returns `+CME ERROR: 5745` (`AT+CGACT?` stays `1,0`). `AT+EDALLOW=1` followed by `AT+EAPNACT=1,"jionet","default",0` emits `+EIF: 100, ifup, 1, <ip>, 0`, `AT+CGCONTRDP=0` returns DNS (`49.45.0.1`) and MTU `1500`, `AT+EPDN=0,"addr"` queries state (`+CME ERROR: 5842` when down), and `AT+EAPNACT=0,1,1` tears down the bearer (`+EIF: ..., ifdown, 0`).
   - **SMS Init Timing & Framing:** `AT+CMGF=0` / `AT+CNMI=2,2,0,1,0` fail until `+EIND: 1` (`SMS READY`), after which `AT+CSMS=1`, `AT+CMGF=0`, `AT+CSCA?` (`"917019075009", 145`) succeed. Always terminate AT commands on `/dev/ttyC0` with `\r\n` (bare `\r` can misalign MD1's AT parser).
3. **Userspace (`mtk-ccci-fsd` + `dmail`):**
   - `mtk-ccci-fsd` + `/etc/systemd/system/mtk-ccci-fsd.service` + `/etc/udev/rules.d/90-mtk-ccci-fsd.rules` + `/etc/dmail/device.toml` + `dmail` patch (`mainline-port/modem/dmail-mt6771.patch`) running cleanly on F11: `org.dmail.Modem1` `State="registered"` (`"JIO 4G"`, `"4g"`), `org.dmail.Data1` `State="connected"` (`ccmni0` / `ccmni1`, DNS `49.45.0.1`), verified with `ping -I ccmni0 8.8.8.8` and `curl --interface ccmni0 -sI https://example.com` (`HTTP/2 200`).

### 5.2 Git State & Remaining Items (Stop Point)
- **Kernel commits in `linux-mt6771` (`mt6771-oppo-op4883`, pushed to `origin`):**
  - `e37573c7d7b1` — `net: wwan: add MediaTek MT6771 (MD6293) CCCI/CLDMA modem driver`
  - `3009c60fdf38` — `arm64: dts: mediatek: mt6771: enable MD6293 CCCI/CLDMA modem on OPPO F11`
  - Build-verified `Image`, `mediatek/mt6771-oppo-cph1911.dtb`, and `drivers/net/wwan/mtk_ccci/mtk_ccci.ko` (out-of-tree `#54` camera kernel on the phone was left intact).
- **Still pending / not yet working:**
  - **Outgoing SMS on Jio:** `AT+CGSMS=2` (PS/LTE NAS preferred) and `AT+CMGS={len}\r\n` were added to `dmail`, but live Jio SMS send reported still dead after deployment (not further diagnosed yet; likely needs VoLTE/IMS `SMSoIP` or further `CMGS`/Jio NAS SMS inspection).
  - **Voice calls & VoLTE/IMS:** No `MD1` ↔ SoC `AFE` voice PCM DAI routing yet (`mt_soc_voice_md1`), and Jio requires VoLTE/IMS (no 2G/3G CS fallback; `org.dmail.Modem1` `.Ims = "off"`).
  - **Suspend/resume & on-phone `device.toml` note:** S2idle/deep-sleep modem coexistence not implemented yet; when booting a kernel compiled from `linux-mt6771` with the DT node, update `/etc/dmail/device.toml` `modem_sysfs` from `/sys/devices/platform/mtk-ccci-6771` to `/sys/bus/platform/devices/10209000.modem`.
