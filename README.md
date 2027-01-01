# OPPO F11 (CPH1911, MT6771) — Mainline Linux & Fedora KDE Mobile Support

Companion repository containing initramfs sources, boot packing scripts, ALSA UCM2 profiles, udev/NetworkManager rules, cellular modem FSD (`mtk-ccci-fsd`), fingerprint daemon work, camera tuning/scripts, and hardware bringup documentation for the OPPO F11 on mainline Linux 7.4 (`Fedora 45 KDE Mobile`).

## Related Repositories

- **Kernel (`mt6771-oppo-op4883`):** https://github.com/Dragon-s-Playground/linux/tree/mt6771-oppo-op4883
- **CONSYS Wi-Fi/BT modules (`mtk-consys-7.3`):** https://github.com/DragonEmperor9480/mtk-consys-7.3

## Layout

- `initramfs-src/`, `tools/`, `configs/` — BusyBox USB rescue + Fedora Btrfs/ext4 rootfs switcher (`prepare-fedora.sh`), `boot.img` packer (`mkimg.py`, `mkcpio.py`), and kernel config baselines.
- `ucm2/` — ALSA UCM2 configuration (`mt6771_mt6358_tfa9890`).
- `udev/` — Charger voltage/torch udev rules and Fedora NetworkManager override (`86-f11-usb-managed.rules`, `10-f11-usb-managed.conf`, `f11-usb.nmconnection`) for `g_cdc` `usb0` (`172.16.42.1/24`).
- `modem/` — `mtk-ccci-fsd` NVRAM proxy, systemd/udev units, `mtk_ccci_6771` out-of-tree source (also integrated in-tree in the kernel repo), and `dmail` patch.
- `fp/` — FPC1511 / Trustonic fingerprint stack (`fpc1511-worker.c`, systemd units, `f11-fp-enroll-auth` Gatekeeper HAT broker, `fprintd` override, and `libfprint-uff/` `fpc,fpc1511` patches).
- `rear-camera/`, `sleep-camera/`, `camera/` — Front/rear camera register extractors, sensor `.bin` tables, V4L2 test tools, and capture scripts.
- `SUPPORT-STATUS.md` & `*.md` — Hardware status and subsystem research notes.
