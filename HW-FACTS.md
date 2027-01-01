# OP4883 / CPH1911 (MT6771) hardware facts for mainline bring-up
Source: live FDT from /sys/firmware/fdt (after lk fixups), /proc/iomem, stock boot.img. Files: live.dtb/live.dts, stock_appended.dts, live_meminfo.txt

## Memory
- DRAM: 6 GiB, reg = <0x0 0x40000000 0x1 0x80000000>  (0x40000000 .. 0x1_C0000000)

## lk-reserved regions (must be reserved in mainline, no-map unless noted)
| name | base | size |
|---|---|---|
| ram_console | 0x54400000 | 0x10000 |
| pstore | 0x54410000 | 0xe0000 |
| minirdump | 0x544f0000 | 0x10000 |
| atf-reserved | 0x54600000 | 0x50000 |
| SPM-reserved | 0x75ec0000 | 0x10000 |
| framebuffer (lk) | 0x766d0000 | 0x2c30000 |
| tee-reserved | 0x79300000 | 0x6900000 |
| tee-secmem | 0x7fc00000 | 0x200000 |
| SSPM-reserved | 0x7ff00000 | 0xc0000 |
| log_store (map) | 0x7ffc0000 | 0x40000 |
| ap_md_c_smem (map) | 0x86000000 | 0x1600000 |
| ap_md_nc_smem (map) | 0x88000000 | 0x100000 |
| md_mem_usage (map) | 0x8c000000 | 0x10000000 |
| SCP-reserved | 0x9ce00000 | 0x700000 |
| ccci_tag_mem (map) | 0x9d5e0000 | 0x10000 |
| vpu_binary | 0x9d5f0000 | 0x2a10000 |
| atf-log-reserved | 0xbfe00000 | 0x40000 |
| dramc-rk0 | 0xbffff000 | 0x1000 |
| dramc-rk1 | 0x1_bffff000 | 0x1000 |

## Display (lk leaves panel lit)
- Panel 1080x2340, 32bpp (lk log: frame = 10108800 B = 1080*2340*4)
- lk logo buffer padded 1088x2368 (10305536 B) -> try stride 4352 first, 4320 second
- Framebuffer region 0x766d0000 (size 0x2c30000); displayed buffer offset within region = TBD (try base first)

## Peripherals matching MT8183 addresses
- UART0 0x11002000 (console ttyS0 @ 921600), UART1 0x11003000, UART2 0x11004000
- eMMC: 11230000.mmc ; disp_ovl0 0x14008000
- CPUs: 4x Cortex-A53 + 4x Cortex-A73 (same as MT8183)

## Boot image (lk) format
- header v2, page 2048, kernel 0x40080000, ramdisk 0x55000000, tags/dtb 0x54000000
- kernel = Image.gz + appended DTB ; header dtb section = same DTB wrapped in Android DT table (magic d7b7ab1e, 64-byte header+entry)
- stock bootargs: console=tty0 console=ttyS0,921600n1 ... (lk appends androidboot.* and more)
