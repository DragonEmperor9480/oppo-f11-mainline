# FPC1511 / Trustonic Kinibi Fingerprint Support (Fedora 45 KDE Mobile)

The OPPO F11 (`CPH1911`) uses a rear capacitive FPC1511 sensor wired through the Trustonic Kinibi TEE (`tee-fp` platform driver, compatible `"fpc,fpc1511"`).

## Components

- **`fpc1511-worker.c` (`fpc1511-worker`)** — Native `UFW1`/`UFF1` worker using `/dev/mobicore-user` and `/dev/tee_fp`, speaking to Trustonic TA `04010000000000000000000000000005.tlbin` and persisting encrypted templates under `/var/lib/phonewave-fingerprint/fpc/user_0.db`.
- **`trustonic-daemon.service`** — Runs `trustonic-daemon` with Trustonic TAs/DRs under `/usr/lib/modules/$(uname -r)/firmware/trustonic` and calibration blob `/var/lib/phonewave-fingerprint/calibration/Store_1.tf`.
- **`fpc1511-resident.service`** — Keeps the `fpc1511-worker serve` session resident on `/run/phonewave-fingerprint/worker.sock`.
- **`f11-fp-enroll-auth` (`f11-fp-enroll-auth.socket` + `f11-fp-enroll-auth@.service`)** — Root-only `NXEA1`/`NXER1` broker listening on `/run/fingerprint-enroll/enroll.sock` that obtains a signed 69-byte `HardwareAuthToken` (`HAT`) from `trustonic-gatekeeper-worker` (Gatekeeper TA `07061000000000000000000000000000.tlbin`) during `fprintd-enroll`.
- **`fprintd-10-f11-uff.conf`** — `/etc/systemd/system/fprintd.service.d/10-f11-uff.conf` drop-in allowing `/dev/mobicore-user`, `/dev/tee_fp`, `RestrictRealtime=no`, and bind-mounting `/usr/lib/modules/%v` to `/run/phonewave-fingerprint/tail`.
- **`libfprint-uff/`** — `denialwm/phonewave` `uff` driver + patches against `libfprint v1.94.100`, with `"fpc,fpc1511"` added to `uff.c`'s `id_table`.

## Building `libfprint-2.so.2.0.0` (`uff` + `fpc,fpc1511`) on Fedora 45

```sh
dnf install -y gcc gcc-c++ meson ninja-build glib2-devel libgusb-devel pixman-devel openssl-devel libgudev-devel
git clone --branch v1.94.100 --depth 1 https://gitlab.freedesktop.org/libfprint/libfprint.git
cd libfprint
git apply ../0001-fix-tests-without-introspection.patch ../0002-platform-device-discovery.patch \
          ../0003-build-uff-driver.patch ../0004-allow-close-while-suspended.patch
cp ../uff.c libfprint/drivers/uff.c
cp ../test-uff-suspend.c tests/test-uff-suspend.c
meson setup build --prefix=/usr --libdir=lib64 -Ddrivers=default \
  -Dintrospection=false -Ddoc=false -Dinstalled-tests=false -Dudev_rules=disabled -Dudev_hwdb=disabled
ninja -C build libfprint/libfprint-2.so.2.0.0
# Keep any .orig backup outside /usr/lib64 so ldconfig does not re-point libfprint-2.so.2 to it
install -m 755 build/libfprint/libfprint-2.so.2.0.0 /usr/lib64/libfprint-2.so.2.0.0
ln -sf libfprint-2.so.2.0.0 /usr/lib64/libfprint-2.so.2
ldconfig
```

## Enabling PAM & Services

```sh
systemctl enable --now trustonic-daemon.service fpc1511-resident.service f11-fp-enroll-auth.socket
systemctl restart fprintd.service
authselect enable-feature with-fingerprint
```
