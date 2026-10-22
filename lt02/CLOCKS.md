# PXA988 clocks of the SM-T210 (lt02wifi) 6.6 port

Every clock `drivers/clk/mmp/clk-of-pxa988.c` registers, one line each.
Sources point at the vendor 3.4 kernel of the board
(`~/Arquivo/Android/lt02wifi/src/lineage-17.1/kernel/samsung/lt02`, branch
lineage-17.1 `da1fdc6a`), under `arch/arm/mach-mmp/` (`regs-*.h` and
`addr-map.h` are in `include/mach/`). IDs are in
`include/dt-bindings/clock/marvell,pxa988.h`; the controller is
`clock-controller@d4050000` in `pxa988.dtsi`.

Bases (addr-map.h:34-43): MPMU 0xd4050000, APMU 0xd4282800 (AXI 0xd4200000
+ 0x82800), APBC 0xd4015000, APBCP 0xd403b000, APB spare 0xd4090000 (the PLL2
and PLL3 software control registers at + 0x104 and + 0x108).

APB register bits (regs-apbc.h:156-163): b0 APBCLK (bus clock), b1 FNCLK
(function clock), b2 RST (reset), b4-6 FNCLKSEL (function clock selection;
the vendor clears `APBC_FNCLKSEL(7)`, three bits).

## Clocks

| clock (ID) | register | bits | rate | DT consumer | 3.4 source |
|---|---|---|---|---|---|
| `clk_32k` (1) | fixed | | 32000 Hz | parent of `rtc_clk` | clock-pxa988.c:3326-3327 (rate of "rtc") |
| `clk_3m25` (2) | fixed | | 3.25 MHz | parent of `timers1_clk` | pxa988.c:564-567 ("timer clock source to be 3.25MHz") |
| `clk_13m` (3) | fixed | | 13 MHz | parent of `gpio_clk`, `pwm34_apb` | clock-pxa988.c:3313-3314, :3340-3341 |
| `clk_14m7` (4) | fixed | | 14.7456 MHz | parent of `uart1_clk`, `uart2_clk` | clock-pxa988.c:3309-3312 |
| `clk_33m` (5) | fixed | | 33 MHz | parent of `i2c0_clk`..`i2c2_clk` | clock-pxa988.c:3100-3119 (`twsi_clk_getrate()`: selection 0 = 33 MHz) |
| `pll1_416` (6) | fixed | | 416 MHz | SDH source 0 | clock-pxa988.c:179-183, :111-113 |
| `pll1_624` (7) | fixed | | 624 MHz | SDH source 1 | clock-pxa988.c:185-189, :111-113 |
| `uart1_clk` (20) | APBC + 0x000 | b0 b1 b2, FNCLKSEL b4-6 = 1 | 14.7456 MHz | `serial@d4017000` (`&uart1`) | regs-apbc.h:80; clock-pxa988.c:3309-3310, `apbc_clk_enable()` :225 |
| `uart2_clk` (21) | APBC + 0x004 | b0 b1 b2, FNCLKSEL b4-6 = 1 | 14.7456 MHz | `serial@d4018000` (`&uart2`) | regs-apbc.h:81; clock-pxa988.c:3311-3312 |
| `gpio_clk` (22) | APBC + 0x008 | b0 b1 b2, FNCLKSEL b4-6 = 0 | 13 MHz | none yet (no GPIO node) | regs-apbc.h:82; clock-pxa988.c:3313-3314 |
| `pwm34_apb` (no ID) | APBC + 0x014 | b0 APBCLK, b2 RST | passes `clk_13m` | parent of `pwm4_clk` | regs-apbc.h:85; clock-pxa988.c:2741-2792 (`pwm_clk_enable()`, "pwm3" uses the APBCLK of "pwm2", :2767-2770) |
| `pwm4_clk` (23) | APBC + 0x018 | b1 FNCLK, b2 RST, FNCLKSEL b4-6 = 0 | 13 MHz | none yet (backlight, PWM id 4) | regs-apbc.h:86; clock-pxa988.c:3340-3341, :2741-2792 |
| `rtc_clk` (24) | APBC + 0x028 | b0 b1 b2, FNCLKSEL b4-6 = 0, b7 register access (`rtc_pe`) | 32000 Hz | none yet (RTC node; today `samsung,rtc-clock` in lt02_bootguard) | regs-apbc.h:90; clock-pxa988.c:3302, :3326-3327; 3.4 runs it at 0x83 (`boot66/regs-34-twrp/regs-34.txt`) |
| `i2c0_clk` (25) | APBC + 0x02c | b0 b1 b2, FNCLKSEL b4-6 = 0 | 33 MHz | none (I2C0 has no devices) | regs-apbc.h:91; clock-pxa988.c:3164-3175, `twsi_clk_init()` :3036, `twsi_clk_enable()` :3121 |
| `i2c1_clk` (26) | APBC + 0x060 | b0 b1 b2, FNCLKSEL b4-6 = 0 | 33 MHz | none yet (I2C1: LVDS bridge, touch) | regs-apbc.h:106; clock-pxa988.c:3177-3188 |
| `i2c2_clk` (27) | APBCP + 0x028 | b0 b1 b2, selection b3-4 = 0 | 33 MHz | none yet (power I2C: 88PM800; today a 33 MHz `fixed-clock` in the board dts) | regs-apbc.h:109 (`APBC_PXA988_PWRTWSI`); clock-pxa988.c:3190-3201, field `{PWRTWSI, 3, 0x3}` at :3199 |
| `timers1_clk` (28) | APBC + 0x034 | b0 b1 b2, FNCLKSEL b4-6 = 3 | 3.25 MHz | `timer@d4014000` | regs-apbc.h:93 (`APBC_PXA988_TIMERS`); pxa988.c:564-567; the block is the vendor TIMERS1 (regs-timers.h:16, time.c:53) |
| `wdt_clk` (29) | MPMU + 0x200 | b0 b1 b2 | none: the 3.4 gives no rate | none (restart path) | regs-mpmu.h:50 (`MPMU_WDTPCR`); reset.c:345-348 (0x7 then 0x3) |
| `sdh_axi_clk` (40) | APMU + 0x054 | b3 AXI clock; b0 all-hosts reset kept at 1 | none (bus clock) | "core" of the three SD hosts | regs-apmu.h:38; clock-pxa988.c:974-991 |
| `sdh1_mix` (no ID) | APMU + 0x054 | source b6, divider b8-10 (value + 1), change request b11 | 416 / 2 = 208 MHz | parent of `sdh1_clk` | clock-pxa988.c:982-986, :1070-1088 ("SDcard 208M") |
| `sdh1_clk` (41) | APMU + 0x054 | b1 + b4 function clock | 208 MHz | "io" of the SD card host at 0xd4280000 | clock-pxa988.c:981, `sdhc_clk_enable()` :1038 |
| `sdh2_mix` (no ID) | APMU + 0x058 | source b6 = 1, divider b8-10 = 6 | 624 / 7 = 89.1 MHz | parent of `sdh2_clk` | regs-apmu.h:39; clock-pxa988.c:1090-1108 ("Wifi 89.1M") |
| `sdh2_clk` (42) | APMU + 0x058 | b1 + b4 | 89.1 MHz | "io" of the Wi-Fi host at 0xd4280800 | clock-pxa988.c:981, :1038 |
| `sdh3_mix` (no ID) | APMU + 0x0e0 | source b6 = 0, divider b8-10 = 1 | 208 MHz | parent of `sdh3_clk` | regs-apmu.h:56 (`APMU_SDH2` for PXA988); clock-pxa988.c:1110-1128 ("Emmc 208M") |
| `sdh3_clk` (43) | APMU + 0x0e0 | b1 + b4 | 208 MHz | "io" of the eMMC host at 0xd4281000 | clock-pxa988.c:981, :1038 |
| `usb_clk` (44) | APMU + 0x05c | b3 AXI clock, b0 out of reset; on 0x9, off 0x0 | none (bus clock) | the USB device controller at 0xd4208000 | regs-apmu.h:40; clock-pxa988.c:3013-3028, :3346 ("UDCCLK"); 0x9 on 3.4 with the gadget up (TWRP) |
| `gc_mix` (no ID) | APMU + 0x0cc | source b6-7 (0 pll1_416, 1 pll1_624; 2-3 PLL2, not modelled), divider b12-14 (value + 1), change request b15 | source 0, divider 1: 416 MHz, programmed at init (the bootloader leaves 416 / 2 = 208) | parent of `gc_clk` | clock-pxa988.c:1486-1500, :1829-1844, mux periph_mux_sel :1130-1135 |
| `gc_clk` (45) | APMU + 0x0cc | b4 function + b5 AHB register clocks | 624 MHz, the vendor's top step (it scales 156-624 MHz, 156 idle: APMU_GC 0x00163840 on 3.4), since 2026-10-22 under the soc-thermal zone (416 before) | "core" of the GC1000 at 0xc0400000 | `gc_clk_enable()` :1737 |
| `gc_bus_mix` (no ID) | APMU + 0x0cc | source b20-21, divider b17-19, change request b16 | source 1, divider 2: 624 / 2 = 312 MHz, programmed at init | parent of `gc_bus_clk` | clock-pxa988.c:1496-1500, :1614-1625 |
| `gc_bus_clk` (46) | APMU + 0x0cc | b3 AXI clock | 312 MHz | "bus" of the GC1000 | `gc_aclk_enable()`, clock-pxa988.c:1546 |
| `cpu` (60) | MPMU + 0x008 FCCR (source b29-31), APMU + 0x004 CCR (core b0-2, BUS_MC b3-5, BIU b6-8, L2 b9-11, request b24, allow b27, read status clear b31), + 0x00c CCSR (same dividers, AP/CP read status b25/b24), + 0x0a0 ISR (AP FC done b1), + 0x0c4 PLL_SEL (apclksel b2-3), MPMU + 0x01c PLL3CR b18 (source 1 is PLL3P); CIU 0xd4282c00 + 0x0c8/0x0cc, the L1/L2 SRAM timing (RTC/WTC) | 312 (PLL1 624 / 2), 624 (PLL1 624), 1066 (PLL2), 1205 (PLL3P, where the bootloader leaves it), 1248 MHz (PLL1 1248: source 1 with PLL3CR[18] clear, DraVee's mild overclock, reached through 1066) | both Cortex-A9s, through the OPP table of `pxa988.dtsi` and cpufreq-dt | acpuclock-pxa988.c:481-512 (`pxa988_op_array_z3ax_lpddr533`), `core_fc_seq()` :1284, `get_fc_lock()` :924, `put_fc_lock()` :958 |
| `thermal_clk` (30) | APBC + 0x058 (DROTS) | APB clock layout, selection 0 | 13 MHz | the thermal sensor at 0xd4013200 | clock-pxa988.c:3330 ("THERMALCLK") |
| `ddr` (62) | MPMU + 0x008 FCCR (ddrclksel, axiclksel1:0), APMU + 0x004 CCR (DDR and bus dividers, DDR and bus FC requests), + 0x0b0 MC_HW_SLP_TYPE (timing table index b3-5, table FC disable b6), + 0x0c4 PLL_SEL (the same selections, read back) | 156 (pll1_624 / 2 / 2, table 1, AXI 78), 312 (pll1_624 / 2, table 3, AXI 156), 533 MHz (PLL2P, table 5, AXI 266); the bootloader leaves 533 and programs the tables | the LPDDR2 controller, through the devfreq device of `drivers/devfreq/pxa988-ddr.c` | `ddr_axi_fc_seq()`, acpuclock-pxa988.c:1656; `lpddr533_axi_oparray_z3ax` |
| `twd` (61) | APMU + 0x104 CC2SR (peri_clk_div b0-2, 1 at every point: checked at init, never written) | core / 8: 150.58 MHz at 1205 (26 MHz x 139 / 3 / 8) | the private timers (`timer@d1dfe600`) | acpuclock-pxa988.c:1022 (A0: periphclk = pclk / 4 / (div + 1)) |

Vendor numbering: the device table counts UARTs, I2C, PWM and SD hosts as
the DT does (pxa988.c:834-846: uart1 0xd4017000, pwm4 0xd401ac00, sdh1-3);
the clock registers count PWM and SDH from 0. PWM4 is the vendor clock
"pwm3"; SDH1-SDH3 are `APMU_SDH0`, `APMU_SDH1`, `APMU_SDH2`.

## How the driver programs them

- At init, each APB clock's selection is set to the vendor value. When it
  has to change, the clock is gated first (FNCLK, 10 us, APBCLK), as
  `twsi_clk_init()` does, and a `pxa988-clk: <clock>: function clock
  selection X -> Y, gated` line goes to the log. A selection already right
  is not touched.
- APB clocks are `clk-apbc`: prepare does the vendor `apbc_clk_enable()`
  sequence (FNCLK, 10 us, APBCLK, 10 us, RST released); unprepare clears
  FNCLK, then APBCLK. RTC also sets b7 (`APBC_POWER_CTRL`).
- PWM4: the bus gate sets APBCLK and releases RST in the PWM3 register;
  the PWM4 gate sets FNCLK with selection 0 and releases RST in its own.
  Disable clears FNCLK and the selection, then APBCLK, as
  `pwm_clk_disable()`.
- SDH: at init, a host whose source or divider differs from the vendor's
  gets both written with the change request bit, as `sdhc_clk_init()`
  does, and a `pxa988-clk: <clock>: source .. divider ..` line. The mix
  clock reads the rate back from the register. The PLL1 outputs are not
  rate-settable (no `CLK_SET_RATE_PARENT` on the mix).
- CPU: no PLL is programmed and the voltage is not the clock's: the DDR
  device's rail raises it before a change up and lowers it after a change
  down, through the cpufreq transition notifier. At init the
  driver checks peri_clk_div is 1 and computes each point's source from the
  PLL registers (PLL2 single-ended and PLL3 differential outputs, the
  vendor's `pll_post_div_tbl`); a point more than 0.1% away from its name,
  or whose PLL is off, stays out with a `pxa988-clk: cpu: N MHz left out`
  line. A change is `core_fc_seq()`: under a spinlock with the interrupts
  off, the AP takes the AP-CP lock (a read of CCSR, until AP read status is
  set and CP clear), checks the CP's vote, clears a stale FC done, writes the
  source to FCCR and the dividers with the request to CCR, waits up to 1 ms
  for FC done, clears the request and releases the lock (read status clear
  pulse). The point is read back from CCSR and PLL_SEL; any other result is
  an error with the registers in the log. The L1/L2 SRAM timing (RTC/WTC,
  CIU + 0xc8/0xcc) follows the point as in `core_fc_seq()`: the vendor's
  `cpu_rtcwtc_ax` values (0x88888888/0x8444 up to 800 MHz,
  0x99999999/0x9555 up to 1066, 0xaaaaaaaa/0xa555 above, 1248 included)
  go in before a change up and after a change down, inside the lock, the
  later one for the point the core runs at; init writes the current
  point's. A slower point with a faster point's timing needs more than its
  own voltage (the vendor's comment, acpuclock-pxa988.c:1261), and since the
  rail the slow points run at 1050 mV.
- DDR and AXI: one change, `ddr_axi_fc_seq()`, under the same lock and AP-CP
  protocol as the core: sources to FCCR, the timing table index to
  MC_HW_SLP_TYPE (table changes on), dividers and the DDR and bus requests to
  CCR, the wait for FC done, the requests cleared. The memory controller runs
  the table the bootloader programmed for the index (the vendor kernel never
  writes them on the A0 stepping). The point is read back from PLL_SEL and
  CCSR, as for the core.
- TWD: a child of `cpu`, so the private timers hear every change through
  the clock notifier of `smp_twd.c` and reprogram their clock events. Its
  rate is the exact one of the PLL behind the point, divided by 8.
- Nothing is disabled for being unused: APB clocks have no `is_enabled`,
  the gates are `CLK_IGNORE_UNUSED`. The bootloader's state stays until a
  driver takes the clock.
- The driver ends with `pxa988-clk: 28 clocks registered` in the log (the
  28 IDs of the table above: 24 on 2026-10-21 with the GPU clocks, then the
  cpu, twd, thermal and ddr clocks on 2026-10-22), after `pxa988-clk: cpu at
  1205 MHz, TWD at 150583333 Hz` and `pxa988-clk: ddr at 533 MHz`; a smaller
  number comes with a `failed to register` line naming the clock. Without
  the APB spare or the CIU block mapped there is no cpu clock, and the log
  says which.
- The GPU clocks get their rates at init, 624 MHz core (the vendor's top
  step, since 2026-10-22 under the soc-thermal zone; 416 before) and 312 MHz
  bus, written as the vendor writes them: source, divider and frequency
  change request together, powered or not, then up to 500 us for the request
  to clear. The island is the power domain's
  (`drivers/pmdomain/marvell/pxa988-gc-power.c`).
- The timer clock is enabled from `time_init()`, before
  `calibrate_delay()`: the 10 us steps of the enable sequence are much
  shorter there. The vendor `pxa988_timer_init()` writes the register
  with no delay at all (pxa988.c:565-567).

## Consumers, for the nodes still to write

- sdhci-pxav3 takes its rate from "io" (`sdhci_pltfm_clk_get_max_clock()`
  on `clk_io`): `clocks = <&soc_clocks PXA988_CLK_SDHn>, <&soc_clocks
  PXA988_CLK_SDH_AXI>; clock-names = "io", "core";`.
- i2c-pxa, gpio-pxa, rtc-sa1100 and pwm-pxa take one unnamed clock.
- The power I2C (88PM800) node: `clocks = <&soc_clocks PXA988_CLK_I2C2>`
  replaces the `pwr_twsi_clk` fixed-clock. The RTC node: `clocks =
  <&soc_clocks PXA988_CLK_RTC>` replaces the `samsung,rtc-clock` poke.

## Where it differs from the 3.4, and what is left out

- The 3.4 sets the SDH change request again on every enable
  (`sdhc_clk_enable()`, clock-pxa988.c:1038-1043); here it is set at init
  (when the values change) and by the mix clock's `set_rate`, which polls
  it until it clears. Whether a request issued while the host clock is
  gated applies, and whether b11 clears by itself, is unproven: read
  APMU + 0x054/0x058/0x0e0 on the device once an SD host driver runs.
- `sdhc_reset_all()` (the all-hosts reset pulse of the 3.4 `clk_misc_init()`)
  is not done; the AXI gate only keeps b0 at 1.
- RTC rate: the vendor table says 32000; the crystal is probably 32768.
  rtc-sa1100 does not use the rate.
- The watchdog clock has no rate: the 3.4 never states one. A watchdog
  driver needs it measured first.
- No reset controller: RST is released by the clocks' enable, as in the 3.4.
- Not registered (not needed by the boot now): LCD/DSI, VPU,
  camera, SSP, keypad, the other PWMs and the CP-side clocks.
- No binding YAML for `marvell,pxa988-clock` yet: `make dtbs_check` will
  report the compatible as undocumented.
