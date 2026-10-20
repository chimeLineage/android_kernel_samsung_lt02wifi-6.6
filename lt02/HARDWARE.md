# SM-T210 (lt02wifi) hardware map for the 6.6 port

Everything here was read from the vendor 3.4 kernel of the SM-T210
(`kernel/samsung/lt02` at 285eef98396b, under `arch/arm/mach-mmp/` unless a
path says otherwise) and from its boot logs. Paths and line numbers point at
that tree. "In the DT" means `pxa988.dtsi` / `pxa986-samsung-lt02wifi.dts`
already describe it; everything else is still to be written. Facts marked
"to confirm" need the read-only dump of a running vendor kernel.

## Board revision

The bootloader passes `board_id=0x05`. `board_id_setup()` (board-lt02.c:146)
maps 5 to `LT02_R0_5`, and `board-lt02-pins.c:616` picks `lt02_r0_3_pins` for
anything above `LT02_R0_2`. Revision checks in board-lt02.c that matter
here: the touch controller moved to hardware I2C1 from R0.3
(`lt02_i2c2_r03_info`), and the touch LDO moved to GPIO96 from R0.1.

## SoC blocks

Vendor IRQ n is GIC SPI n - 32 (`IRQ_PXA988_START` is 32, include/mach/irqs.h).

| block | base | SPI | source | state |
|---|---|---|---|---|
| SCU / GIC CPU / TWD | 0xd1dfe000 (+0x100, +0x600) | PPI 13 (TWD) | include/mach/addr-map.h | in the DT (TWD unused) |
| GIC distributor | 0xd1dff000 | | addr-map.h | in the DT |
| PL310 L2 | 0xd1dfb000 | | pxa988.c:521-534 | in the DT |
| APB timer (TIMERS1) | 0xd4014000 | 13 | pxa988.c:560, regs-timers.h | in the DT, 3.25 MHz |
| watchdog (CP_TIMERS2) | 0xd4080000 | 35 | reset.c:330, regs-timers.h | |
| UART1 (console ttyS1) | 0xd4017000 | 27 | pxa988.c:834 | in the DT, disabled |
| UART2 (GPS) | 0xd4018000 | 28 | pxa988.c:835 | in the DT, disabled |
| I2C0 | 0xd4011000 | 7 | pxa988.c:837 | no devices on the lt02 |
| I2C1 (CI2C_2 on GPIO87/88) | 0xd4010800 | 33 | pxa988.c:838 | bridge + touch |
| I2C2 (power) | 0xd4037000 | 54 | pxa988.c:839 | PMIC, codec, charger |
| GPIO | 0xd4019000 (0x800) | 49 | pxa988.c:600 | |
| MFPR (pinmux) | 0xd401e000 | | plat-pxa/mfp.c:38 | |
| PWM4 | 0xd401ac00 | | pxa988.c:843 | backlight id 4 |
| SDH1 (SD card) | 0xd4280000 | 39 | pxa988.c:844 | |
| SDH2 (Wi-Fi SDIO) | 0xd4280800 | 39 | pxa988.c:845 | |
| SDH3 (eMMC) | 0xd4281000 | 39 | pxa988.c:846 | |
| LCD controller | 0xd420b000 (0x1fc) | 41 | pxa988.c:853 | |
| DSI | to confirm | 53 | irqs.h:174 | |
| USB UDC / PHY | 0xd4208000 / 0xd4207000 | 44 | include/mach/regs-usb.h:15-21 | |
| GPU (Vivante GC1000 rev 5037) | 0xc0400000 (0x2000) | 8 | gpu_mem.c, entry "988" | |
| camera (CCIC) | 0xd420a000 | 42 | pxa988.c:857 | out of scope |
| APBC / APMU / MPMU / CIU | 0xd4015000 / 0xd4282800 / 0xd4050000 / 0xd4282c00 | | addr-map.h | clock driver |

## Memory

1 GiB at 0. The vendor kernel logs `Memory: 95MB 239MB 648MB = 982MB total`;
the holes are its reservations (pxa988.c:456 `pxa988_reserve()`):

| range | use | 6.6 |
|---|---|---|
| 0x00000000 + 1 MiB | OBM (bootloader) scratch, clobbered on every reboot | kernel loads here; no reservation |
| 0x06000000 + 32 MiB | communication processor (`cpmem`) | reserved, no-map |
| 0x08000000 + 1 MiB | low power and reset handler page | reserved, no-map |
| 0x08100000 + 1 MiB | RAM console, ECC 128/16 (pxa988.c:331) | ramoops, same layout |
| 0x09000000 + 112 MiB | ION carveout (`ioncarv=` on the bootloader command line) | free RAM |
| 0x17000000 + 8 MiB | framebuffer (`disp_start_addr=`) | reserved, simple-framebuffer |

## Power: 88PM800 and 88PM805

On I2C2: 88PM800 at 0x30 (IRQ SPI 4), 88PM805 audio codec at 0x38 (IRQ
GPIO124) (board-lt02.c:1404). Regulators for R0.1 and later
(board-lt02-regulators.c:186-224, consumers in `regulator_supplies_lt02_r0_1`):

| regulator | range (uV) | always on / boot on | consumer |
|---|---|---|---|
| BUCK1 | 600000-3950000 | 1 / 1 | vcc_main (CPU) |
| BUCK2, BUCK3 | 600000-3950000 | 1 / 1 | v_buck2, v_buck3 |
| BUCK4 | 600000-3950000 | #if-dependent (190/192) | v_rf_vdd |
| BUCK5 | 600000-3950000 | 0 / 0 | v_cam_c |
| LDO3 | 1200000-3300000 | 1 / 1 | v_analog_2v8 |
| LDO5 | 1200000-3300000 | 1 / 1 | v_usb_3v1 |
| LDO9 | 1200000-3300000 | 0 / 0 | v_wib_3v3 (Wi-Fi) |
| LDO12 / LDO13 | 1200000-3300000 | 0 / 0 | vqmmc / vmmc of sdhci-pxav3.0 (SD card) |
| LDO14 | 1200000-3300000 | 0 / 1 | v_ldo14_3v (LVDS 3.3 V) |
| LDO16 / LDO17 | 1200000-3300000 | 0 / 1 | v_lvds_1v2 / v_lvds_1v8 (bridge) |
| LDO18, LDO19 | 1700000-3300000 | 1 / 1 | v_ldo18, v_gps_1v8 |

The voltages the bootloader and the vendor kernel actually set are to
confirm from `/sys/class/regulator`.

## Display

- Panel: 1024x600 at 60 Hz, hsync 20, left 150, right 150, vsync 3, upper 15,
  lower 15 (onboard/lcd_tc35876x_boeot_wsvga_mipi.c:200-208), so about
  51 MHz pixel clock.
- DSI: 4 lanes, 24 bpp, burst with sync events (same file, :175-180).
- Bridge: Toshiba TC358765 (DSI to LVDS) at 0x64 on I2C1
  (board-lt02.c:315, :1699). Mainline has `tc358764`, the single-link sibling;
  whether its init sequence fits the 765 is to check against the vendor
  register writes in the panel file.
- GPIOs: bridge reset GPIO18 (panel file :819); GPIO97 is `lcd_internal_ldo_en`
  in the panel file (:842) and "LCD BL EN" in the pin table; GPIO98 is
  `v_sys_lcd` (:843), marked unused from rev 0.1 in the pin table.
- Backlight: TPS61165 through the out-of-tree `pwm-tps61165` driver, PWM id 4
  (board-lt02.c:2988). No mainline driver.
- The bootloader leaves the panel lit with a 32 bpp buffer at 0x17000000 and
  the vendor kernel keeps using it (drivers/video/pxa168fb.c:2085,
  `skip_power_on`).

## Touch

Zinitix BT532 at 0x20 on I2C1 from R0.3 (board-lt02.c:1697-1711), interrupt
GPIO94, LDO enable GPIO96 (board-lt02.c:1578-1617). Mainline: `zinitix.c`,
compatible `zinitix,bt532`.

## Storage and Wi-Fi

| host | use | details (board-lt02.c:2076-2150) |
|---|---|---|
| SDH3 | eMMC | 8 bit, 1.8 V DDR, permanent, clk_delay_cycles 0xF |
| SDH1 | SD card | card detect GPIO90 (inverted), UHS disabled, LDO12/LDO13 |
| SDH2 | Marvell SD8787 Wi-Fi/BT over SDIO | power-down GPIO123, reset GPIO34, keep power in suspend, LDO9 |

## Keys, USB switch, battery

- gpio-keys (board-lt02.c:2339-2362): volume up GPIO0, volume down GPIO1,
  home GPIO13.
- FSA9480 USB switch at 0x25 on i2c-gpio (SDA GPIO50, SCL GPIO49), interrupt
  GPIO93 (board-lt02.c:1436-1460). Mainline: `extcon-fsa9480`.
- SMB358 charger at 0x6A on I2C2 (board-lt02-battery.c:37, :873;
  include/linux/battery/charger/smb358_charger.h:25). Mainline:
  `smb347-charger` with `summit,smb358`. Charger interrupt / VSYS_OK on GPIO5.
- STC3115 fuel gauge at 0x70 on i2c-gpio (SDA GPIO52, SCL GPIO51)
  (board-lt02-battery.c:847-882). No mainline driver.

## Sensors (optional)

On i2c-gpio SDA GPIO36, SCL GPIO35 (board-lt02.c:1246-1257, :3277-3282):
BMA2x2 accelerometer 0x10, BMM050 magnetometer 0x12, GP2A proximity/light
0x39 (proximity output on GPIO92, `p_out` in board-lt02.c). The ASP01 grip sensor sits on another i2c-gpio
(GPIO53/54).

## Pins

`pins-r0_3.md` lists all 132 entries of `lt02_r0_3_pins` with pad, alternate
function and flags, generated by `tools/vendor-pins.py` (host test:
`tools/test-vendor-pins.sh`). The register values the vendor kernel writes
come from `plat-pxa/mfp.c` and are to confirm from the MFPR dump.
