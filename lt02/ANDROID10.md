# Android 10 (Lineage 17.1) on the 6.6 kernel: what the userspace asks of the kernel

Stage U1 (`lt02/u1.config`) is the kernel meant to start the Lineage 17.1 userspace of the SM-T210:
`/init` from the 17.1 system image, which the kernel mounts as root, instead of a stage init of our own. This file answers, with a source
for each answer, what that userspace needs from the 6.6 and where the 6.6 differs. The requirement table
at the end is generated, not written: `lt02/tools/android-reqs.py` against the 17.1 tree's
`kernel/configs/q/android-4.19` (android-base.config, android-recommended.config,
android-recommended-arm.config and the ARM groups of android-base-conditional.xml) and the U1 `.config`.

Summary of the table: 370 requirements; 241 present and met in U1, 108 present and not met, 5 renamed,
16 removed. Of the mandatory android-base.config only `DEVMEM` is not met: U1 keeps `/dev/mem` on for
register reads during the bring-up (Android asks for it off). The unmet ones are android-recommended.config,
most of them USB HID and game controller drivers this tablet does not need; the few that matter are below.

## Explicit answers

- **ashmem**: still in the ACK 6.6, `drivers/staging/android/ashmem.c`, `CONFIG_ASHMEM`
  (`drivers/staging/android/Kconfig:4`), on in U1. The 17.1 libcutils opens `/dev/ashmem`
  (`system/core/libcutils/ashmem-dev.cpp:48`) and uses memfd only when `sys.use_memfd` says so
  (`ashmem-dev.cpp:105`), so ashmem is what it will use.
- **binder**: the three nodes the 17.1 opens, `/dev/binder` (servicemanager,
  `frameworks/native/cmds/servicemanager/service_manager.c:391`), `/dev/hwbinder` (hwservicemanager,
  through libhwbinder) and `/dev/vndbinder` (`vndservicemanager.rc:1`), come as misc devices from
  `CONFIG_ANDROID_BINDER_DEVICES="binder,hwbinder,vndbinder"` (`drivers/android/Kconfig:28`, also the
  default). U1 leaves binderfs off: Android 10 does not mount it.
- **sdcardfs**: not in the ACK 6.6 (no `fs/sdcardfs`). The Android 10 sdcard daemon has no FUSE path
  left ("The older FUSE-based design that used to live here has been removed",
  `system/core/sdcard/sdcard.cpp:86`): it mounts the emulated storage with sdcardfs or esdfs only. So on
  U1 there is no `/sdcard`. Fixing it means porting sdcardfs to the 6.6 or moving to an Android 11+
  userspace (FUSE in MediaProvider); DraVee's decision.
- **SELinux**: the 17.1 policy is version 30 (`system/sepolicy/policy_version.mk:4`); the 6.6 loads up
  to 33 (`security/selinux/include/security.h:52`), so it loads. secilc builds it without `-U allow`
  (`system/sepolicy/Android.mk:627`), and its default is to deny the classes the kernel has and the
  policy does not (those added in 5.x and 6.x, such as `lockdown` and `perf_event`). To check at the
  first boot: the avc denials on unknown classes, and whether any blocks the boot.
- **cgroups**: the 17.1 `system/core/libprocessgroup/profiles/cgroups.json` names the controllers
  blkio, cpu, cpuacct, cpuset, memory and schedtune. schedtune never was upstream and the 6.6 has
  `UCLAMP_TASK` in its place (`init/Kconfig:812`): the task profiles that write schedtune will fail.
  Expected to be logged, not fatal; to check at the first boot.
- **Block device names**: the 17.1 fstab mounts `/dev/block/platform/sdhci-pxav3.2/by-name/...`
  (`device/samsung/lt02wifi/rootdir/fstab.pxa988:6-11`), the platform device name of the vendor 3.4.
  The Android 10 ueventd names the link after the platform device path
  (`system/core/init/devices.cpp:359`, `/dev/block/platform/<path>/by-name/<partition>`), which on the
  6.6 comes from the DT: the eMMC host sits under the `soc` and `axi@d4200000` buses
  (`arch/arm/boot/dts/marvell/pxa988.dtsi:43`, `:123`), so `soc/d4200000.axi/d4281000.mmc` (not yet
  read on the tablet: `readlink /sys/block/mmcblk0` on a D7 or later stage settles it). It also makes
  `/dev/block/by-name/<partition>` for a device in `androidboot.boot_devices` (`devices.cpp:361-372`).
  So the 17.1 ramdisk fstab paths do not exist on U1. The copy at the root of the system image, which
  the second stage mounts `/cache`, `/data` and `/efs` from (`mount_all /fstab.pxa988`,
  `rootdir/init.pxa988.rc:76`), names them `/dev/block/mmcblk0pN` (the partition table is the same on
  both kernels, D7; `rootdir/fstab.pxa988.system` in the 17.1 device tree). U1 no longer boots the
  ramdisk (below), so its first stage reads that same root copy, whose `/system` has no
  `first_stage_mount`: the first stage of Android 10 finds a `first_stage_mount` device by its GPT name
  (`init/first_stage_mount.cpp:678`, the basename of the path), and would wait for a partition named
  `mmcblk0p14` that never appears. The 3.4 still boots the ramdisk, whose copy keeps the 3.4 names and
  the flag.
- **Discard on the eMMC**: the 17.1 `/data` mounts with `discard`. The vendor 3.4 had erase on for every
  SDHCI host (`drivers/mmc/host/sdhci.c:3227`, `MMC_CAP_ERASE`) and its only quirk for this chip,
  `M8G1WA`, is `MMC_QUIRK_MOVINAND_TLC` (`drivers/mmc/card/block.c:1956`), which serialises requests
  for speed and touches no erase. So the chip has taken the 17.1's trims for its whole life on the 3.4,
  and the 6.6 picks the same command (discard, else trim, else erase) for the same request.
- **Root on the system image**: the 17.1 is system-as-root, and its boot ramdisk held only the first
  stage `/init`, `fstab.pxa988` and empty mount points; that init mounted SYSTEM and pivoted into it.
  The root of the system image has all of it (`/init -> /system/bin/init`, `fstab.pxa988`, `/dev`,
  `/mnt`, `/apex`, `/debug_ramdisk`), so U1 has the kernel mount SYSTEM as root and run `/init`
  (`root=/dev/mmcblk0p14 rootfstype=ext4 rootwait rootflags=ro init=/init`, `lt02/tools/pack-u1.sh`),
  with initrd support off and an empty boot.img ramdisk. The Sbl appends `rw` to the arguments, after
  ours, and the last of `ro`/`rw` sets the mount flag, so the read-only part comes from `rootflags=ro`:
  the 6.6 mount code takes `ro` in the option string as a superblock flag (`vfs_parse_sb_flag()`,
  `fs/fs_context.c`). `CONFIG_CMDLINE` with `CMDLINE_EXTEND` would not help, as this tree puts it
  before the bootargs (`drivers/of/fdt.c`). The first stage init runs from the system root as from the
  ramdisk: its mounts land on directories the system root has, the fstab has nothing for it to mount
  ("First stage mount skipped"), and the root it would free is the root it stays on (same `st_dev`,
  `init/first_stage_init.cpp`). Before this the Sbl's ramdisk window (`initrd=0x01100000,1m`) bounded
  the kernel: the decompressor copies the zImage past the decompressed image, and on 23/10 that copy
  overwrote the ramdisk in gzip ("Initramfs unpacking failed: invalid magic") and put the DTB inside
  it in XZ ("INITRD ... overlaps in-use memory region"). With no ramdisk nothing bounds it there.
- **Coming back to TWRP with nobody at the keys**: the D stages had a watchdog in their own init; with
  the Android init nothing arms one. `lt02_bootguard.deadline=<s>` makes the boot guard start the
  CP_TIMERS2 watchdog at its probe and stop it only when the boot disarms the guard, which the 17.1
  does at `sys.boot_completed=1` (`device/samsung/lt02wifi/configs/debug/bootlog.rc:24-25`). A
  userspace that hangs or loops resets into TWRP at the deadline; a kernel hang that stops the timer
  interrupt, within 60 s. A fatal error of the 17.1 init reboots to "bootloader"
  (`system/core/init/reboot_utils.cpp:36`), which the guard also sends to the recovery. The Android
  arguments go in through the DT bootargs, since the Sbl ignores the boot.img command line;
  `lt02/tools/pack-u1.sh <u1 output dir> [deadline]` packs them, each argument explained in its
  header. `androidboot.lt02_kernel=6.6` turns on the 17.1's `kernel66.rc` (adb over
  configfs on `ci_hdrc.0`), and while the guard is armed any restart lands in TWRP, so a userspace
  that reboots by itself cannot loop through fresh deadlines.

- **GPU**: the GC1000 (rev 5037) runs through etnaviv: the island driver
  (`drivers/pmdomain/marvell/pxa988-gc-power.c`) powers it as the vendor's `gc_pwr()` does, the clock
  driver gives its core and bus clocks (`lt02/CLOCKS.md`), and the board DT turns the node on; the DRM
  render node is `/dev/dri/renderD128`. The 17.1 swaps its Marvell blobs for Mesa 18.0.2 (etnaviv),
  minigbm and drm_hwcomposer on simpledrm when `androidboot.lt02_kernel=6.6` is on the command line
  (`device/samsung/lt02wifi` `kernel66.rc` and its `patches/`). simpledrm also takes ABGR8888 and
  ARGB8888, alpha ignored, which is what Android composes in. With all of it the 17.1 reached
  `sys.boot_completed=1` on 21/10 (`boot66/u1-f67e910151a2/teste-4`, 134 s).

- **The consoles and the hard hangs**: every printk line goes through each console with interrupts
  off. fbcon on simpledrm took ~13 ms a line and the ramoops console, as a device mapping, ~5 ms
  (3000 `/dev/kmsg` lines: 58 s; 20 s without fbcon; 2.4 s with ramoops write-combined and no
  fbcon). A permissive Android boot logs thousands of lines (logd copies each SELinux denial into
  the kernel log), and most U1 hard hangs came in the middle of such floods: 7 in ~18 runs of 200
  to 300 s. With ramoops write-combined (mem-type 0), fbcon released when the 17.1 init starts and
  `ro.logd.auditd.dmesg=false` (the 17.1 `kernel66.rc`), 0 hangs in the next 17 runs, 16 of them to
  the 300 s deadline and 15 with the boot completed (`boot66/u1-1342b9dc9e06/ciclos.csv`,
  `lt02_bootguard.hold=1` keeping the deadline past the boot); at the old rate, 16 clean long runs
  in a row had a 0.04% chance. The mechanism of the hang itself is still unknown: what changed is the time spent
  with interrupts off, not a fixed bug.

- **SMP and the clocks**: the second Cortex-A9 starts through the boot ROM's warm reset vector
  (`CIU_CA9_WARM_RESET_VECTOR`, the ARM entry without the Thumb bit clang puts on
  `secondary_startup_arm`) and the APMU core 1 resets; the TWD gives the local timers. boot_completed
  went from 127 s to 65 s. The cores already run at 1205 MHz on both kernels (`lt02/tools/clocks-soc.py`
  decodes the PLL and divider registers), so cpufreq is about power, not speed (below). The GPU runs at the
  vendor's boot rates, 416 MHz core and 312 MHz bus.

- **CPU frequency** (2026-10-22): cpufreq-dt over the `cpu` clock of `clk-of-pxa988.c` with the
  vendor's four points for this chip, 312/624 MHz from PLL1 624, 1066 from PLL2 and 1205 from PLL3P,
  changed with the vendor's `core_fc_seq()` (`lt02/CLOCKS.md`). The voltage follows the point since
  the DDR device's rail (the entry on the DDR and the rail below). The kernel boots on
  performance, as the vendor's userspace governor kept 1205 MHz, and the 17.1 switches to ondemand
  at boot completed, sampling every 20 ms (2 ticks at HZ=100, the 6.6's minimum; the 3.4 took 10).
  The private timers count core/8 and follow each change through the `twd` clock. Measured on the
  tablet (`lt02/tools/cpufreq-pontos.sh`, `logs/medidas/cpufreq-pontos.csv`): the registers read
  back each point; an md5 of 64 MiB takes 2290 ms at 312, 1090 at 624, 700 at 1066 and 590 at 1205;
  a 5 s sleep takes 5030 to 5100 ms at every point (fork and exec of sleep included).
  `lt02/tools/cpufreq-estresse.sh`: 48000 changes through every pair of points in 20.7 s with both
  cores busy, no driver error, no lockup, the tablet's clock within 0.02 s of the PC's over the run.
  Idle under ondemand, the cores spend most of the time at 312 MHz.

- **Thermal zone, GPU at 624 MHz and a 1248 MHz point** (2026-10-22, DraVee: "Sim, com o controle
  termico (e tente fazer um pouco de overclock ate na CPU tambem, mas nao seja exagerado)"). The
  PXA988 sensor (`drivers/thermal/pxa988_thermal.c`, 80 to 117.5 C in 2.5 C steps, 80 below that) is
  the `soc-thermal` zone with the vendor's trips: 85 C passive on the cpufreq and etnaviv cooling
  devices, 110 C critical, and the block's own reset past 117.5. Emulated 90 C slows the cores to
  1066 MHz and the GPU to its first step; back to the sensor, both return. Under 3 min of both cores
  at 1205 MHz and under 8 min at 1248 with the GPU scrolling, the sensor never left 80 C. The GPU
  core then runs at the vendor's top step, 624 MHz, and the cores get 1248 MHz from PLL1 (+3.6%, no
  PLL programmed, the same 1313 mV; a change to or from it goes through 1066 because PLL3CR[18]
  picks PLL3P or PLL1 under the same source). Measured: md5 of 64 MiB in 570 ms at 1248 (590 at
  1205); 936 md5 of a random 64 MiB file over 8 min at 1248 on both cores, all with the right hash;
  20007 changes through every pair of the five points with no error. Scrolling
  (`medidas.csv` `u1-9017-gpu624-oc`): 30.85 fps (27.1 before), SurfaceFlinger frame-to-frame p50
  16 ms (33), app p90 61 ms (65).

- **DDR frequency and the rail voltage** (2026-10-22, DraVee: "Tensao do DVFS: Sim, pode"). The LPDDR2
  is a devfreq device (`drivers/devfreq/pxa988-ddr.c`) on the `ddr` clock, 156/312/533 MHz with the
  bootloader's timing tables, following the cores through the passive governor: 156 with them at
  312, 312 at 624, 533 from 1066 up. The same driver is the rail, as the vendor's `dvfs-pxa988.c`:
  one BUCK1 voltage for the cores, the DDR and the GPU, the highest level any of them needs
  (`freqs_cmb_ax`), the levels from the fused profile (profile 7 on this tablet: 1050/1137.5/1225/
  1312.5 mV in BUCK1 steps), written to BUCK1's first level register over the power I2C. Up before
  a change, down after it, and down only once 100 ms pass with no consumer needing more: a change
  on the I2C takes 1.1 ms idle and 2.2 ms with both cores busy, so without the delay every
  frequency change through two levels cost 2131 us in `lt02/tools/cpufreq-estresse.sh`; with it,
  560 (506 with the rail held). `lt02/tools/trilho-descida.sh` checks both halves on the tablet.
  The L1/L2 SRAM timing follows the point (`lt02/CLOCKS.md`): the 1205 MHz values the bootloader
  leaves are, by the vendor's own comment, not for a slow point at 1050 mV. Idle, the screen off,
  the rail sits at 1050 mV; the GPU at 624 MHz needs 1225, the cores at 1205/1248 or the DDR at 533
  need 1312.5. Measured: 200000 changes through every pair of points with both cores checking md5,
  plus 120 s each at 312 and 624 MHz on 1050 mV: 1122 runs, no error; `cpufreq-pontos.sh` reads
  the vendor's SRAM timing back at every point. The standard load on the final kernel
  (`u1-2a98b1a594a7`, `medidas.csv` `u1-2a98-final-3`, `-4`, `u1-2a98-gpuauto-5`, the tablet idle a
  few minutes after boot): scrolling 29.9 to 30.3 fps (30.85 in the one run before the rail, the
  runs of one build spread about 0.5), cold start of Settings 783 to 811 ms (820). Holding the GPU
  island on gives 27.8, so its power cycling (28 times in a run) costs nothing measurable.
  `lt02/tools/boots-android.sh`: 8 boots into Android in a row, all complete, 56 to 60 s each.

  The vendor's own way to change the voltage, the PMU's DVC (four BUCK1 level registers picked by
  the DVC1/DVC2 pins, GPIO43/44 in AF6, a write to `PMUM_DVC_AP` and 20 to 50 us), was tried the
  same day and is not used: with the levels written as the vendor writes them (`DVC_WR`, levels
  1 and 2 swapped at the PMIC) and `DVCR_VC_EN` set, the SoC hung at the next frequency change of
  the cores or the DDR, even with the level held at 3, and once within a second of turning it on
  with the DDR at 533 MHz: no kernel line, the watchdog reset, the PMIC's power-down log empty. The
  vendor's kernel, running it in TWRP, also votes level 2 for the CP and the DSP, sets the LPM
  auto voltage bits and never goes below level 2 (1225 mV); what of that the PMIC needs to follow
  the pins is not known. Patches, logs and the registers of both kernels:
  `~/Arquivo/Android/lt02wifi/saidas/t210-u1/dvc-falha/`.

- **I2C1 and the touch**: every transfer to the Zinitix touch hung (ICR kept START|TB, ISR bit 11 set,
  both lines high, 5 s timeout, five tries per transfer): an enabled PXA910-type unit takes the edges of
  the touch LDO switching on or off for another master's START. The vendor driver only enables the unit
  for each transfer, and `mrvl,i2c-unit-off-idle` does the same; each open of the touch had cost the
  InputReader 25 s (boot 130 s, back to 67 s).

- **Backlight**: from board R0.3 the PWM that drives the TPS61165 comes from the VX5B3D bridge, register
  0x164 over I2C1 in the bridge's generic long write packets (`drivers/video/backlight/vx5b3d_bl.c`),
  named `panel` for the 17.1's `lights.mrvl.so`.

- **Battery**: `stc3115_battery` (ST's GasGauge algorithm as the vendor runs it, keeping the chip's RAM
  in the vendor's layout so the 3.4 in TWRP restores a current state of charge) and `smb347-charger` for
  the SMB358 with USB values, polled (no interrupt line) and with automatic recharge back on (the 3.4
  leaves it off and recharged in software).

- **Storage**: the 17.1's `sdcard` only mounts sdcardfs or esdfs; the 6.6 has neither (and the 3.4's
  sdcardfs refuses the options). The device's `patches/system_core/0001` brings back the Android 8.1 FUSE
  daemon for that case; the 6.6 needs `CONFIG_FUSE_FS` only.

- **Performance and the display**: on the 17.1's standard load (`tools/aparelho-medir-desempenho.sh`:
  three cold starts of Settings, twenty scrolls) the 6.6 beats the 3.4 with its blobs: cold start 1106 ms
  (1259), SurfaceFlinger 23.0 fps while scrolling (21.4), app frame p50 38 ms (44), p99 85 ms (109).
  The bottleneck is the display path: during the scrolls the SurfaceFlinger thread spends 7.3 s of 12 s
  in the kernel, in `drm_fb_memcpy` under `simpledrm_primary_plane_helper_atomic_update`, copying every
  frame (2.4 MB, read from a write-combined etnaviv buffer) into the framebuffer the panel scans
  (sysrq-l stacks). The LCD controller scans from `LCD_CFG_GRA_START_ADDR0` (0xd420b0f4, 0x17000000,
  pitch 0x1000) and has a frame done interrupt, so a driver for it can flip between buffers without
  the copy. Both ways out were measured on the same base (21/10, `medidas.csv`): a cached source
  synced by etnaviv's dma-buf begin_cpu_access (`3a64baddc`) makes the copy fast but moves the time
  into the L2 range invalidation (`l2c210_inv_range`), 7.7 s, no gain (21.4 fps); `pxa988-lcd`
  (`drivers/gpu/drm/tiny/pxa988-lcd.c`) keeps the controller as the Sbl leaves it and flips by the
  graphics layer's address, with the vendor's DUMB_FRAMEDONE interrupt (SPI 41) as the vblank, 60.665 Hz
  measured at probe. With the 17.1's minigbm allocating the composition target on it (contiguous, GEM
  DMA, imported into etnaviv), the GPU renders into what the panel scans: SurfaceFlinger 0.9 s of
  kernel time, 27.5 fps while scrolling, app frame p50 29 ms (38), cold start 860 ms (951).
  `lt02/tools/drmgrab` reads the scanned frame back through the card (GETFB, MAP_DUMB).

- **Battery temperature**: the 88PM800's GPADC1, through a 31 uA bias, reads the battery thermistor,
  which the vendor's sec_battery reports (`lt02_temp_table`); the STC3115's own sensor, which the
  gauge algorithm uses, read 2.6 C above it. `88pm800-gpadc` sets the GPADC page up as the vendor
  does (the Sbl leaves GPADC1 out of the measurement rounds) and the gauge reports the thermistor:
  27.1 C at the end of a 6.6 run and 27.1 C in TWRP right after.

## The recommended options that matter here, and what U1 does with them

- On in U1 (`u1.config`, "Android 10 recommended" block): `INPUT_EVDEV` (Android reads touch and keys
  through evdev; without it there is no input at all), `INPUT_UINPUT`, `POWER_SUPPLY` (the battery
  service reads `/sys/class/power_supply`), `PSI` (lmkd), `KEYS` (init's keyring calls) and
  `TMPFS_POSIX_ACL`.
- Later, with their hardware: `CPU_FREQ` and `CPU_FREQ_GOV_SCHEDUTIL` (no PXA988 cpufreq driver yet),
  `DM_CRYPT` (the 17.1 `/data` is `encryptable=footer`, optional, and was not encrypted on #13),
  `VFAT_FS`/`MSDOS_FS` (the SD card, SDH1 not enabled yet), `USB_EHCI_HCD` (host mode).
- Not needed on this tablet: the USB HID, joystick and USB tablet drivers, the tracing and debug options
  (`KPROBES`, `SCHEDSTATS`, `PM_DEBUG`, ...), `F2FS_FS` (the partitions are ext4), `OVERLAY_FS`.

## What allnoconfig drops (`lt02/tools/allno-drops.sh u1`)

`lt02/build.sh` starts from allnoconfig, which answers n to every bool whatever its default and writes the
string defaults of that all-n world, which olddefconfig then keeps. The Android configs above list what
Android adds to a defconfig, not the defconfig defaults it takes for granted, so the requirement table
cannot see these. Two of them stopped U1 boots on 21/10, each fixed in `u1.config`:

- `CONFIG_LSM` without `selinux` (the DAC default): SELinux built but never started, and the 17.1 init
  aborted when selinuxfs would not mount. Fixed in 20109657f.
- `COMPAT_32BIT_TIME` (default y on 32-bit, `arch/Kconfig:1227`): the Android 10 bionic on ARM32 has
  only the 32-bit time syscalls (futex, ppoll, nanosleep, clock_*), so they all returned ENOSYS and the
  second stage init aborted. Fixed in ed92b8df8.

`allno-drops.sh` builds the fragment over alldefconfig and lists what is on there and off in the stage
(`lt02/tools/config-drops.py`, test `test-config-drops.sh`). For U1 at ed92b8df8 it lists 57, judged:

- Not used by the 17.1: `PID_NS` and `UTS_NS` (no 17.1 rc asks for `namespace pid`, the zygote unshares
  only the mount namespace, `com_android_internal_os_Zygote.cpp:689`, `:1356`), `DNOTIFY` (inotify is
  on), `LEGACY_PTYS` (devpts is), `DEVPORT`, `HW_RANDOM` (no PXA988 RNG driver), `HWMON` and
  `POWER_SUPPLY_HWMON`, `LDISC_AUTOLOAD`, `BLOCK_LEGACY_AUTOLOAD`.
- Off on purpose: `COMPAT_BRK` (off randomises the heap start, as Android wants), `LEGACY_TIOCSTI`
  (terminal input injection), `ATAGS` (the decompressor folds the Sbl's ATAGs into the DT through
  `ARM_ATAG_DTB_COMPAT`; every 6.6 stage booted without the kernel parsing ATAGs).
- Later, with their work: `INPUT_KEYBOARD` (the power and volume keys through gpio-keys, not in the DT
  yet), `MQ_IOSCHED_DEADLINE` and `MQ_IOSCHED_KYBER` (without them the eMMC queue runs with "none";
  a performance pass), `SLAB_MERGE_DEFAULT` (memory), `SYMBOLIC_ERRNAME` (error names in the log).
- No hardware here: the PS/2 serio, keyboard and mouse drivers (`SERIO*`, `KEYBOARD_ATKBD`,
  `MOUSE_PS2*`, `INPUT_MOUSE`, `INPUT_VIVALDIFMAP`), the HID vendor quirks (`HID_A4TECH` to
  `HID_REDRAGON`), `INPUT_FF_MEMLESS`.
- Build and menu switches with no effect on the image: `WERROR`, `STANDALONE`,
  `PREVENT_FIRMWARE_BUILD`, `LOCALVERSION_AUTO`, `SECTION_MISMATCH_WARN_ONLY`, `LD_ORPHAN_WARN_LEVEL`,
  `RUNTIME_TESTING_MENU`, `VIRTIO_MENU`, `VHOST_MENU`, `HAVE_OPTPROBES` (kprobes are off), and the ACK
  ABI padding `ANDROID_KABI_RESERVE` and `ANDROID_VENDOR_OEM_DATA`.

## Requirement table (generated, `lt02/tools/android-reqs.py`)

| symbol | Android 10 asks | asked in | 6.6 | u1 | verdict |
|---|---|---|---|---|---|
| `DEVMEM` | n | android-base.config:2 | drivers/char/Kconfig:310 | y | present, not met in u1 |
| `FHANDLE` | n | android-base.config:3 | init/Kconfig:1551 | n | present |
| `NFSD` | n | android-base.config:4 | fs/nfsd/Kconfig:2 | n | present |
| `NFS_FS` | n | android-base.config:5 | fs/nfs/Kconfig:2 | n | present |
| `SYSVIPC` | n | android-base.config:6 | init/Kconfig:388 | n | present |
| `USELIB` | n | android-base.config:7 | init/Kconfig:457 | n | present |
| `ADVISE_SYSCALLS` | y | android-base.config:8 | init/Kconfig:1704 | y | present |
| `AIO` | y | android-base.config:9 | init/Kconfig:1687 | y | present |
| `ANDROID` | y | android-base.config:10 | drivers/android/Kconfig:2 (menu "Android", no config ANDROID) | - | removed: nothing: the binder options depend on nothing |
| `ANDROID_BINDER_DEVICES` | "binder,hwbinder,vndbinder" | android-base.config:11 | drivers/android/Kconfig:28 | "binder,hwbinder,vndbinder" | present |
| `ANDROID_BINDER_IPC` | y | android-base.config:12 | drivers/android/Kconfig:4 | y | present |
| `ASHMEM` | y | android-base.config:13 | drivers/staging/android/Kconfig:4 | y | present |
| `AUDIT` | y | android-base.config:14 | init/Kconfig:467 | y | present |
| `BINFMT_ELF` | y | android-base.config:15 | fs/Kconfig.binfmt:5 | y | present |
| `BINFMT_SCRIPT` | y | android-base.config:16 | fs/Kconfig.binfmt:99 | y | present |
| `BLK_DEV_INITRD` | y | android-base.config:17 | init/Kconfig:1313 | y | present |
| `BLK_DEV_LOOP` | y | android-base.config:18 | drivers/block/Kconfig:143 | y | present |
| `BLOCK` | y | android-base.config:19 | block/Kconfig:5 | y | present |
| `BPF_SYSCALL` | y | android-base.config:20 | kernel/bpf/Kconfig:26 | y | present |
| `CGROUPS` | y | android-base.config:21 | init/Kconfig:929 | y | present |
| `CGROUP_BPF` | y | android-base.config:22 | init/Kconfig:1153 | y | present |
| `CGROUP_CPUACCT` | y | android-base.config:23 | init/Kconfig:1136 | y | present |
| `CGROUP_FREEZER` | y | android-base.config:24 | init/Kconfig:1087 | y | present |
| `CGROUP_SCHED` | y | android-base.config:25 | init/Kconfig:997 | y | present |
| `CROSS_MEMORY_ATTACH` | y | android-base.config:26 | init/Kconfig:447 | y | present |
| `CRYPTO_AES` | y | android-base.config:27 | crypto/Kconfig:406 | y | present |
| `CRYPTO_CBC` | y | android-base.config:28 | crypto/Kconfig:716 | y | present |
| `CRYPTO_ECB` | y | android-base.config:29 | crypto/Kconfig:752 | y | present |
| `CRYPTO_GCM` | y | android-base.config:30 | crypto/Kconfig:893 | y | present |
| `CRYPTO_HMAC` | y | android-base.config:31 | crypto/Kconfig:1001 | y | present |
| `CRYPTO_MD5` | y | android-base.config:32 | crypto/Kconfig:1017 | y | present |
| `CRYPTO_NULL` | y | android-base.config:33 | crypto/Kconfig:249 | y | present |
| `CRYPTO_SHA1` | y | android-base.config:34 | crypto/Kconfig:1074 | y | present |
| `CRYPTO_SHA256` | y | android-base.config:35 | crypto/Kconfig:1081 | y | present |
| `CRYPTO_SHA512` | y | android-base.config:36 | crypto/Kconfig:1091 | y | present |
| `DEFAULT_SECURITY_SELINUX` | y | android-base.config:37 | security/Kconfig:249 | y | present |
| `DM_VERITY` | y | android-base.config:38 | drivers/md/Kconfig:556 | y | present |
| `EMBEDDED` | y | android-base.config:39 | init/Kconfig:1500 | - | renamed: EXPERT |
| `EPOLL` | y | android-base.config:40 | init/Kconfig:1642 | y | present |
| `EVENTFD` | y | android-base.config:41 | init/Kconfig:1667 | y | present |
| `FILE_LOCKING` | y | android-base.config:42 | fs/Kconfig:119 | y | present |
| `FUSE_FS` | y | android-base.config:43 | fs/fuse/Kconfig:2 | y | present |
| `FUTEX` | y | android-base.config:44 | init/Kconfig:1627 | y | present |
| `HARDENED_USERCOPY` | y | android-base.config:45 | security/Kconfig:162 | y | present |
| `HIGH_RES_TIMERS` | y | android-base.config:46 | kernel/time/Kconfig:191 | y | present |
| `IKCONFIG` | y | android-base.config:47 | init/Kconfig:704 | y | present |
| `IKCONFIG_PROC` | y | android-base.config:48 | init/Kconfig:716 | y | present |
| `INET6_ESP` | y | android-base.config:49 | net/ipv6/Kconfig:66 | y | present |
| `INET6_IPCOMP` | y | android-base.config:50 | net/ipv6/Kconfig:106 | y | present |
| `INET6_XFRM_MODE_TRANSPORT` | y | android-base.config:51 | net/xfrm/xfrm_input.c:407 | - | removed: built into XFRM |
| `INET6_XFRM_MODE_TUNNEL` | y | android-base.config:52 | net/xfrm/xfrm_input.c:349 | - | removed: built into XFRM |
| `INET` | y | android-base.config:53 | net/Kconfig:96 | y | present |
| `INET_DIAG_DESTROY` | y | android-base.config:54 | net/ipv4/Kconfig:456 | y | present |
| `INET_ESP` | y | android-base.config:55 | net/ipv4/Kconfig:355 | y | present |
| `INET_UDP_DIAG` | y | android-base.config:56 | net/ipv4/Kconfig:440 | y | present |
| `INET_XFRM_MODE_TRANSPORT` | y | android-base.config:57 | net/xfrm/xfrm_input.c:389 | - | removed: built into XFRM |
| `INET_XFRM_MODE_TUNNEL` | y | android-base.config:58 | net/xfrm/xfrm_input.c:349 | - | removed: built into XFRM |
| `INOTIFY_USER` | y | android-base.config:59 | fs/notify/inotify/Kconfig:2 | y | present |
| `IP6_NF_FILTER` | y | android-base.config:60 | net/ipv6/netfilter/Kconfig:186 | y | present |
| `IP6_NF_IPTABLES` | y | android-base.config:61 | net/ipv6/netfilter/Kconfig:69 | y | present |
| `IP6_NF_MANGLE` | y | android-base.config:62 | net/ipv6/netfilter/Kconfig:221 | y | present |
| `IP6_NF_MATCH_RPFILTER` | y | android-base.config:63 | net/ipv6/netfilter/Kconfig:147 | y | present |
| `IP6_NF_RAW` | y | android-base.config:64 | net/ipv6/netfilter/Kconfig:231 | y | present |
| `IP6_NF_TARGET_REJECT` | y | android-base.config:65 | net/ipv6/netfilter/Kconfig:196 | y | present |
| `IPV6` | y | android-base.config:66 | net/ipv6/Kconfig:7 | y | present |
| `IPV6_MIP6` | y | android-base.config:67 | net/ipv6/Kconfig:116 | y | present |
| `IPV6_MULTIPLE_TABLES` | y | android-base.config:68 | net/ipv6/Kconfig:241 | y | present |
| `IPV6_OPTIMISTIC_DAD` | y | android-base.config:69 | net/ipv6/Kconfig:43 | y | present |
| `IPV6_ROUTER_PREF` | y | android-base.config:70 | net/ipv6/Kconfig:25 | y | present |
| `IPV6_ROUTE_INFO` | y | android-base.config:71 | net/ipv6/Kconfig:35 | y | present |
| `IPV6_VTI` | y | android-base.config:72 | net/ipv6/Kconfig:154 | y | present |
| `IP_ADVANCED_ROUTER` | y | android-base.config:73 | net/ipv4/Kconfig:15 | y | present |
| `IP_MULTICAST` | y | android-base.config:74 | net/ipv4/Kconfig:5 | y | present |
| `IP_MULTIPLE_TABLES` | y | android-base.config:75 | net/ipv4/Kconfig:63 | y | present |
| `IP_NF_ARPFILTER` | y | android-base.config:76 | net/ipv4/netfilter/Kconfig:325 | y | present |
| `IP_NF_ARPTABLES` | y | android-base.config:77 | net/ipv4/netfilter/Kconfig:311 | y | present |
| `IP_NF_ARP_MANGLE` | y | android-base.config:78 | net/ipv4/netfilter/Kconfig:335 | y | present |
| `IP_NF_FILTER` | y | android-base.config:79 | net/ipv4/netfilter/Kconfig:173 | y | present |
| `IP_NF_IPTABLES` | y | android-base.config:80 | net/ipv4/netfilter/Kconfig:119 | y | present |
| `IP_NF_MANGLE` | y | android-base.config:81 | net/ipv4/netfilter/Kconfig:252 | y | present |
| `IP_NF_MATCH_ECN` | y | android-base.config:82 | net/ipv4/netfilter/Kconfig:143 | y | present |
| `IP_NF_MATCH_TTL` | y | android-base.config:83 | net/ipv4/netfilter/Kconfig:163 | y | present |
| `IP_NF_NAT` | y | android-base.config:84 | net/ipv4/netfilter/Kconfig:209 | y | present |
| `IP_NF_RAW` | y | android-base.config:85 | net/ipv4/netfilter/Kconfig:287 | y | present |
| `IP_NF_SECURITY` | y | android-base.config:86 | net/ipv4/netfilter/Kconfig:298 | y | present |
| `IP_NF_TARGET_MASQUERADE` | y | android-base.config:87 | net/ipv4/netfilter/Kconfig:224 | y | present |
| `IP_NF_TARGET_NETMAP` | y | android-base.config:88 | net/ipv4/netfilter/Kconfig:231 | y | present |
| `IP_NF_TARGET_REDIRECT` | y | android-base.config:89 | net/ipv4/netfilter/Kconfig:240 | y | present |
| `IP_NF_TARGET_REJECT` | y | android-base.config:90 | net/ipv4/netfilter/Kconfig:183 | y | present |
| `L2TP` | y | android-base.config:91 | net/l2tp/Kconfig:6 | y | present |
| `MAGIC_SYSRQ` | y | android-base.config:92 | arch/um/Kconfig:169 | y | present |
| `MD` | y | android-base.config:93 | drivers/md/Kconfig:6 | y | present |
| `MEMBARRIER` | y | android-base.config:94 | init/Kconfig:1714 | y | present |
| `MEMCG` | y | android-base.config:95 | init/Kconfig:958 | y | present |
| `MEMCG_SWAP` | y | android-base.config:96 | init/Kconfig:958, mm/Kconfig:15 | - | removed: MEMCG with SWAP account swap |
| `MMU` | y | android-base.config:97 | arch/alpha/Kconfig:50 | y | present |
| `MODULES` | y | android-base.config:98 | kernel/module/Kconfig:2 | y | present |
| `MODULE_UNLOAD` | y | android-base.config:99 | kernel/module/Kconfig:131 | y | present |
| `MODVERSIONS` | y | android-base.config:100 | kernel/module/Kconfig:160 | y | present |
| `MULTIUSER` | y | android-base.config:101 | init/Kconfig:1517 | y | present |
| `NET` | y | android-base.config:102 | net/Kconfig:6 | y | present |
| `NETDEVICES` | y | android-base.config:103 | drivers/net/Kconfig:6 | y | present |
| `NETFILTER` | y | android-base.config:104 | net/Kconfig:147 | y | present |
| `NETFILTER_XT_MATCH_BPF` | y | android-base.config:105 | net/netfilter/Kconfig:1170 | y | present |
| `NETFILTER_XT_MATCH_COMMENT` | y | android-base.config:106 | net/netfilter/Kconfig:1205 | y | present |
| `NETFILTER_XT_MATCH_CONNLIMIT` | y | android-base.config:107 | net/netfilter/Kconfig:1239 | y | present |
| `NETFILTER_XT_MATCH_CONNMARK` | y | android-base.config:108 | net/netfilter/Kconfig:1248 | y | present |
| `NETFILTER_XT_MATCH_CONNTRACK` | y | android-base.config:109 | net/netfilter/Kconfig:1258 | y | present |
| `NETFILTER_XT_MATCH_HASHLIMIT` | y | android-base.config:110 | net/netfilter/Kconfig:1334 | y | present |
| `NETFILTER_XT_MATCH_HELPER` | y | android-base.config:111 | net/netfilter/Kconfig:1349 | y | present |
| `NETFILTER_XT_MATCH_IPRANGE` | y | android-base.config:112 | net/netfilter/Kconfig:1376 | y | present |
| `NETFILTER_XT_MATCH_LENGTH` | y | android-base.config:113 | net/netfilter/Kconfig:1406 | y | present |
| `NETFILTER_XT_MATCH_LIMIT` | y | android-base.config:114 | net/netfilter/Kconfig:1415 | y | present |
| `NETFILTER_XT_MATCH_MAC` | y | android-base.config:115 | net/netfilter/Kconfig:1425 | y | present |
| `NETFILTER_XT_MATCH_MARK` | y | android-base.config:116 | net/netfilter/Kconfig:1434 | y | present |
| `NETFILTER_XT_MATCH_OWNER` | y | android-base.config:117 | net/netfilter/Kconfig:1477 | y | present |
| `NETFILTER_XT_MATCH_PKTTYPE` | y | android-base.config:118 | net/netfilter/Kconfig:1506 | y | present |
| `NETFILTER_XT_MATCH_POLICY` | y | android-base.config:119 | net/netfilter/Kconfig:1485 | y | present |
| `NETFILTER_XT_MATCH_QUOTA2` | y | android-base.config:120 | net/netfilter/Kconfig:1528 | y | present |
| `NETFILTER_XT_MATCH_QUOTA` | y | android-base.config:121 | net/netfilter/Kconfig:1518 | y | present |
| `NETFILTER_XT_MATCH_SOCKET` | y | android-base.config:122 | net/netfilter/Kconfig:1597 | y | present |
| `NETFILTER_XT_MATCH_STATE` | y | android-base.config:123 | net/netfilter/Kconfig:1615 | y | present |
| `NETFILTER_XT_MATCH_STATISTIC` | y | android-base.config:124 | net/netfilter/Kconfig:1626 | y | present |
| `NETFILTER_XT_MATCH_STRING` | y | android-base.config:125 | net/netfilter/Kconfig:1635 | y | present |
| `NETFILTER_XT_MATCH_TIME` | y | android-base.config:126 | net/netfilter/Kconfig:1658 | y | present |
| `NETFILTER_XT_MATCH_U32` | y | android-base.config:127 | net/netfilter/Kconfig:1672 | y | present |
| `NETFILTER_XT_TARGET_CLASSIFY` | y | android-base.config:128 | net/netfilter/Kconfig:835 | y | present |
| `NETFILTER_XT_TARGET_CONNMARK` | y | android-base.config:129 | net/netfilter/Kconfig:847 | y | present |
| `NETFILTER_XT_TARGET_CONNSECMARK` | y | android-base.config:130 | net/netfilter/Kconfig:857 | y | present |
| `NETFILTER_XT_TARGET_CT` | y | android-base.config:131 | net/netfilter/Kconfig:869 | y | present |
| `NETFILTER_XT_TARGET_IDLETIMER` | y | android-base.config:132 | net/netfilter/Kconfig:926 | y | present |
| `NETFILTER_XT_TARGET_MARK` | y | android-base.config:133 | net/netfilter/Kconfig:973 | y | present |
| `NETFILTER_XT_TARGET_NFLOG` | y | android-base.config:134 | net/netfilter/Kconfig:1000 | y | present |
| `NETFILTER_XT_TARGET_NFQUEUE` | y | android-base.config:135 | net/netfilter/Kconfig:1010 | y | present |
| `NETFILTER_XT_TARGET_SECMARK` | y | android-base.config:136 | net/netfilter/Kconfig:1111 | y | present |
| `NETFILTER_XT_TARGET_TCPMSS` | y | android-base.config:137 | net/netfilter/Kconfig:1121 | y | present |
| `NETFILTER_XT_TARGET_TPROXY` | y | android-base.config:138 | net/netfilter/Kconfig:1077 | y | present |
| `NETFILTER_XT_TARGET_TRACE` | y | android-base.config:139 | net/netfilter/Kconfig:1099 | y | present |
| `NET_CLS_ACT` | y | android-base.config:140 | net/sched/Kconfig:678 | y | present |
| `NET_CLS_BPF` | y | android-base.config:141 | net/sched/Kconfig:538 | y | present |
| `NET_CLS_U32` | y | android-base.config:142 | net/sched/Kconfig:492 | y | present |
| `NET_EMATCH` | y | android-base.config:143 | net/sched/Kconfig:568 | y | present |
| `NET_EMATCH_U32` | y | android-base.config:144 | net/sched/Kconfig:611 | y | present |
| `NET_IPGRE_DEMUX` | y | android-base.config:145 | net/ipv4/Kconfig:180 | y | present |
| `NET_IPVTI` | y | android-base.config:146 | net/ipv4/Kconfig:304 | y | present |
| `NET_KEY` | y | android-base.config:147 | net/xfrm/Kconfig:111 | y | present |
| `NET_SCHED` | y | android-base.config:148 | net/sched/Kconfig:6 | y | present |
| `NET_SCH_HTB` | y | android-base.config:149 | net/sched/Kconfig:48 | y | present |
| `NET_SCH_INGRESS` | y | android-base.config:150 | net/sched/Kconfig:347 | y | present |
| `NF_CONNTRACK` | y | android-base.config:151 | net/netfilter/Kconfig:82 | y | present |
| `NF_CONNTRACK_AMANDA` | y | android-base.config:152 | net/netfilter/Kconfig:233 | y | present |
| `NF_CONNTRACK_EVENTS` | y | android-base.config:153 | net/netfilter/Kconfig:157 | y | present |
| `NF_CONNTRACK_FTP` | y | android-base.config:154 | net/netfilter/Kconfig:248 | y | present |
| `NF_CONNTRACK_H323` | y | android-base.config:155 | net/netfilter/Kconfig:260 | y | present |
| `NF_CONNTRACK_IRC` | y | android-base.config:156 | net/netfilter/Kconfig:280 | y | present |
| `NF_CONNTRACK_NETBIOS_NS` | y | android-base.config:157 | net/netfilter/Kconfig:298 | y | present |
| `NF_CONNTRACK_PPTP` | y | android-base.config:158 | net/netfilter/Kconfig:332 | y | present |
| `NF_CONNTRACK_SANE` | y | android-base.config:159 | net/netfilter/Kconfig:351 | y | present |
| `NF_CONNTRACK_SECMARK` | y | android-base.config:160 | net/netfilter/Kconfig:123 | y | present |
| `NF_CONNTRACK_TFTP` | y | android-base.config:161 | net/netfilter/Kconfig:376 | y | present |
| `NF_CT_NETLINK` | y | android-base.config:162 | net/netfilter/Kconfig:387 | y | present |
| `NF_CT_PROTO_DCCP` | y | android-base.config:163 | net/netfilter/Kconfig:198 | y | present |
| `NF_CT_PROTO_SCTP` | y | android-base.config:164 | net/netfilter/Kconfig:211 | y | present |
| `NF_CT_PROTO_UDPLITE` | y | android-base.config:165 | net/netfilter/Kconfig:222 | y | present |
| `NF_NAT` | y | android-base.config:166 | net/netfilter/Kconfig:428 | y | present |
| `NF_SOCKET_IPV4` | y | android-base.config:167 | net/ipv4/netfilter/Kconfig:13 | y | present |
| `NF_SOCKET_IPV6` | y | android-base.config:168 | net/ipv6/netfilter/Kconfig:9 | y | present |
| `NO_HZ` | y | android-base.config:169 | kernel/time/Kconfig:184 | y | present |
| `PACKET` | y | android-base.config:170 | net/packet/Kconfig:6 | y | present |
| `PM_WAKELOCKS` | y | android-base.config:171 | kernel/power/Kconfig:165 | y | present |
| `POSIX_TIMERS` | y | android-base.config:172 | init/Kconfig:1564 | y | present |
| `PPP` | y | android-base.config:173 | drivers/net/ppp/Kconfig:6 | y | present |
| `PPPOL2TP` | y | android-base.config:174 | drivers/net/ppp/Kconfig:177 | y | present |
| `PPP_BSDCOMP` | y | android-base.config:175 | drivers/net/ppp/Kconfig:38 | y | present |
| `PPP_DEFLATE` | y | android-base.config:176 | drivers/net/ppp/Kconfig:57 | y | present |
| `PPP_MPPE` | y | android-base.config:177 | drivers/net/ppp/Kconfig:85 | y | present |
| `PPTP` | y | android-base.config:178 | drivers/net/ppp/Kconfig:166 | y | present |
| `PREEMPT` | y | android-base.config:179 | kernel/Kconfig.preempt:51 | y | present |
| `PROC_FS` | y | android-base.config:180 | fs/proc/Kconfig:2 | y | present |
| `PROFILING` | y | android-base.config:181 | init/Kconfig:1925 | y | present |
| `QFMT_V2` | y | android-base.config:182 | fs/quota/Kconfig:59 | y | present |
| `QUOTA` | y | android-base.config:183 | fs/quota/Kconfig:6 | y | present |
| `QUOTACTL` | y | android-base.config:184 | fs/quota/Kconfig:69 | y | present |
| `RTC_CLASS` | y | android-base.config:185 | drivers/rtc/Kconfig:13 | y | present |
| `RT_GROUP_SCHED` | y | android-base.config:186 | init/Kconfig:1022 | y | present |
| `SCHED_DEBUG` | y | android-base.config:187 | lib/Kconfig.debug:1253 | y | present |
| `SECCOMP` | y | android-base.config:188 | arch/Kconfig:581 | y | present |
| `SECCOMP_FILTER` | y | android-base.config:189 | arch/Kconfig:598 | y | present |
| `SECURITY` | y | android-base.config:190 | security/Kconfig:54 | y | present |
| `SECURITY_NETWORK` | y | android-base.config:191 | security/Kconfig:75 | y | present |
| `SECURITY_PERF_EVENTS_RESTRICT` | y | android-base.config:192 | kernel/events/core.c:437, :13442 | - | removed: perf_event_paranoid (default 2) and perfmon_capable() |
| `SECURITY_SELINUX` | y | android-base.config:193 | security/selinux/Kconfig:2 | y | present |
| `SHMEM` | y | android-base.config:194 | init/Kconfig:1676 | y | present |
| `SIGNALFD` | y | android-base.config:195 | init/Kconfig:1649 | y | present |
| `SND` | y | android-base.config:196 | sound/Kconfig:42 | y | present |
| `SOUND` | y | android-base.config:197 | sound/Kconfig:2 | y | present |
| `STACKPROTECTOR` | y | android-base.config:198 | arch/Kconfig:635 | y | present |
| `STACKPROTECTOR_STRONG` | y | android-base.config:199 | arch/Kconfig:659 | y | present |
| `STAGING` | y | android-base.config:200 | drivers/staging/Kconfig:2 | y | present |
| `STRICT_KERNEL_RWX` | y | android-base.config:201 | arch/Kconfig:1323 | y | present |
| `STRICT_MODULE_RWX` | y | android-base.config:202 | arch/Kconfig:1339 | y | present |
| `SUSPEND` | y | android-base.config:203 | kernel/power/Kconfig:2 | y | present |
| `SYNC_FILE` | y | android-base.config:204 | drivers/dma-buf/Kconfig:4 | y | present |
| `SYSFS` | y | android-base.config:205 | fs/sysfs/Kconfig:2 | y | present |
| `TASKSTATS` | y | android-base.config:206 | init/Kconfig:604 | y | present |
| `TASK_IO_ACCOUNTING` | y | android-base.config:207 | init/Kconfig:639 | y | present |
| `TASK_XACCT` | y | android-base.config:208 | init/Kconfig:630 | y | present |
| `TIMERFD` | y | android-base.config:209 | init/Kconfig:1658 | y | present |
| `TTY` | y | android-base.config:210 | drivers/tty/Kconfig:2 | y | present |
| `TUN` | y | android-base.config:211 | drivers/net/Kconfig:381 | y | present |
| `UID_SYS_STATS` | y | android-base.config:212 | drivers/misc/Kconfig:496 | y | present |
| `UNIX` | y | android-base.config:213 | net/unix/Kconfig:6 | y | present |
| `USB` | y | android-base.config:214 | drivers/usb/Kconfig:44 | y | present |
| `USB_CONFIGFS` | y | android-base.config:215 | drivers/usb/gadget/Kconfig:231 | y | present |
| `USB_CONFIGFS_F_ACC` | y | android-base.config:216 | drivers/usb/gadget/Kconfig:532 | - | renamed: ANDROID_USB_CONFIGFS_F_ACC |
| `USB_CONFIGFS_F_AUDIO_SRC` | y | android-base.config:217 | drivers/usb/gadget/Kconfig:426 | - | removed: no f_audio_source in the ACK 6.6 (USB_CONFIGFS_F_UAC2 is the upstream audio function) |
| `USB_CONFIGFS_F_FS` | y | android-base.config:218 | drivers/usb/gadget/Kconfig:383 | y | present |
| `USB_CONFIGFS_F_MIDI` | y | android-base.config:219 | drivers/usb/gadget/Kconfig:445 | y | present |
| `USB_CONFIGFS_UEVENT` | y | android-base.config:220 | drivers/usb/gadget/Kconfig:243 | - | renamed: ANDROID_USB_CONFIGFS_UEVENT |
| `USB_GADGET` | y | android-base.config:221 | drivers/usb/gadget/Kconfig:17 | y | present |
| `USB_SUPPORT` | y | android-base.config:222 | drivers/usb/Kconfig:29 | y | present |
| `XFRM_INTERFACE` | y | android-base.config:223 | net/xfrm/Kconfig:42 | y | present |
| `XFRM_STATISTICS` | y | android-base.config:224 | net/xfrm/Kconfig:71 | y | present |
| `XFRM_USER` | y | android-base.config:225 | net/xfrm/Kconfig:22 | y | present |
| `CORE_DUMP_DEFAULT_ELF_HEADERS` | n | android-recommended.config:2 | fs/Kconfig.binfmt:77 | y | present, not met in u1 |
| `INPUT_MOUSE` | n | android-recommended.config:3 | drivers/input/mouse/Kconfig:5 | n | present |
| `KSM` | n | android-recommended.config:4 | mm/Kconfig:754 | n | present |
| `LEGACY_PTYS` | n | android-recommended.config:5 | drivers/tty/Kconfig:122 | n | present |
| `NF_CONNTRACK_SIP` | n | android-recommended.config:6 | net/netfilter/Kconfig:364 | n | present |
| `PM_WAKELOCKS_GC` | n | android-recommended.config:7 | kernel/power/Kconfig:178 | y | present, not met in u1 |
| `VT` | n | android-recommended.config:8 | drivers/tty/Kconfig:13 | y | present, not met in u1 |
| `BACKLIGHT_LCD_SUPPORT` | y | android-recommended.config:9 | drivers/video/backlight/Kconfig:136 | - | removed: BACKLIGHT_CLASS_DEVICE with no menu above it |
| `BLK_DEV_DM` | y | android-recommended.config:10 | drivers/md/Kconfig:217 | y | present |
| `BLK_DEV_RAM` | y | android-recommended.config:11 | drivers/block/Kconfig:222 | n | present, not met in u1 |
| `BLK_DEV_RAM_SIZE` | 8192 | android-recommended.config:12 | drivers/block/Kconfig:251 | n | present, not met in u1 |
| `COMPACTION` | y | android-recommended.config:13 | mm/Kconfig:658 | y | present |
| `CONFIGFS_FS` | y | android-recommended.config:14 | fs/configfs/Kconfig:2 | y | present |
| `COREDUMP` | y | android-recommended.config:15 | fs/Kconfig.binfmt:171 | y | present |
| `CPU_FREQ` | y | android-recommended.config:16 | drivers/cpufreq/Kconfig:4 | n | present, not met in u1 |
| `CPU_FREQ_GOV_SCHEDUTIL` | y | android-recommended.config:17 | drivers/cpufreq/Kconfig:196 | n | present, not met in u1 |
| `DM_BOW` | y | android-recommended.config:18 | drivers/md/Kconfig:692 | n | present, not met in u1 |
| `DM_CRYPT` | y | android-recommended.config:19 | drivers/md/Kconfig:286 | n | present, not met in u1 |
| `DM_UEVENT` | y | android-recommended.config:20 | drivers/md/Kconfig:544 | n | present, not met in u1 |
| `DM_VERITY_FEC` | y | android-recommended.config:21 | drivers/md/Kconfig:599 | n | present, not met in u1 |
| `DRAGONRISE_FF` | y | android-recommended.config:22 | drivers/hid/Kconfig:298 | n | present, not met in u1 |
| `ELF_CORE` | y | android-recommended.config:23 | init/Kconfig:1602 | y | present |
| `ENABLE_DEFAULT_TRACERS` | y | android-recommended.config:24 | kernel/trace/Kconfig:516 | n | present, not met in u1 |
| `ENERGY_MODEL` | y | android-recommended.config:25 | kernel/power/Kconfig:340 | n | present, not met in u1 |
| `EXT4_ENCRYPTION` | y | android-recommended.config:26 | fs/crypto/Kconfig:2 | - | renamed: FS_ENCRYPTION (fscrypt, shared by ext4 and f2fs) |
| `EXT4_FS` | y | android-recommended.config:27 | fs/ext4/Kconfig:29 | y | present |
| `EXT4_FS_SECURITY` | y | android-recommended.config:28 | fs/ext4/Kconfig:84 | y | present |
| `F2FS_FS` | y | android-recommended.config:29 | fs/f2fs/Kconfig:2 | n | present, not met in u1 |
| `F2FS_FS_ENCRYPTION` | y | android-recommended.config:30 | fs/crypto/Kconfig:2 | - | renamed: FS_ENCRYPTION |
| `F2FS_FS_SECURITY` | y | android-recommended.config:31 | fs/f2fs/Kconfig:66 | n | present, not met in u1 |
| `FTRACE` | y | android-recommended.config:32 | kernel/trace/Kconfig:182 | y | present |
| `GREENASIA_FF` | y | android-recommended.config:33 | drivers/hid/Kconfig:1108 | n | present, not met in u1 |
| `HIDRAW` | y | android-recommended.config:34 | drivers/hid/Kconfig:45 | n | present, not met in u1 |
| `HID_A4TECH` | y | android-recommended.config:35 | drivers/hid/Kconfig:97 | n | present, not met in u1 |
| `HID_ACRUX` | y | android-recommended.config:36 | drivers/hid/Kconfig:115 | n | present, not met in u1 |
| `HID_ACRUX_FF` | y | android-recommended.config:37 | drivers/hid/Kconfig:120 | n | present, not met in u1 |
| `HID_APPLE` | y | android-recommended.config:38 | drivers/hid/Kconfig:128 | n | present, not met in u1 |
| `HID_BELKIN` | y | android-recommended.config:39 | drivers/hid/Kconfig:172 | n | present, not met in u1 |
| `HID_CHERRY` | y | android-recommended.config:40 | drivers/hid/Kconfig:200 | n | present, not met in u1 |
| `HID_CHICONY` | y | android-recommended.config:41 | drivers/hid/Kconfig:206 | n | present, not met in u1 |
| `HID_CYPRESS` | y | android-recommended.config:42 | drivers/hid/Kconfig:282 | n | present, not met in u1 |
| `HID_DRAGONRISE` | y | android-recommended.config:43 | drivers/hid/Kconfig:288 | n | present, not met in u1 |
| `HID_ELECOM` | y | android-recommended.config:44 | drivers/hid/Kconfig:323 | n | present, not met in u1 |
| `HID_EMS_FF` | y | android-recommended.config:45 | drivers/hid/Kconfig:306 | n | present, not met in u1 |
| `HID_EZKEY` | y | android-recommended.config:46 | drivers/hid/Kconfig:347 | n | present, not met in u1 |
| `HID_GENERIC` | y | android-recommended.config:47 | drivers/hid/Kconfig:83 | y | present |
| `HID_GREENASIA` | y | android-recommended.config:48 | drivers/hid/Kconfig:1102 | n | present, not met in u1 |
| `HID_GYRATION` | y | android-recommended.config:49 | drivers/hid/Kconfig:495 | n | present, not met in u1 |
| `HID_HOLTEK` | y | android-recommended.config:50 | drivers/hid/Kconfig:380 | n | present, not met in u1 |
| `HID_KENSINGTON` | y | android-recommended.config:51 | drivers/hid/Kconfig:529 | n | present, not met in u1 |
| `HID_KEYTOUCH` | y | android-recommended.config:52 | drivers/hid/Kconfig:447 | n | present, not met in u1 |
| `HID_KYE` | y | android-recommended.config:53 | drivers/hid/Kconfig:454 | n | present, not met in u1 |
| `HID_LCPOWER` | y | android-recommended.config:54 | drivers/hid/Kconfig:535 | n | present, not met in u1 |
| `HID_LOGITECH` | y | android-recommended.config:55 | drivers/hid/Kconfig:583 | n | present, not met in u1 |
| `HID_LOGITECH_DJ` | y | android-recommended.config:56 | drivers/hid/Kconfig:591 | n | present, not met in u1 |
| `HID_MAGICMOUSE` | y | android-recommended.config:57 | drivers/hid/Kconfig:671 | n | present, not met in u1 |
| `HID_MICROSOFT` | y | android-recommended.config:58 | drivers/hid/Kconfig:706 | n | present, not met in u1 |
| `HID_MONTEREY` | y | android-recommended.config:59 | drivers/hid/Kconfig:713 | n | present, not met in u1 |
| `HID_MULTITOUCH` | y | android-recommended.config:60 | drivers/hid/Kconfig:719 | n | present, not met in u1 |
| `HID_NTRIG` | y | android-recommended.config:61 | drivers/hid/Kconfig:793 | n | present, not met in u1 |
| `HID_ORTEK` | y | android-recommended.config:62 | drivers/hid/Kconfig:819 | n | present, not met in u1 |
| `HID_PANTHERLORD` | y | android-recommended.config:63 | drivers/hid/Kconfig:831 | n | present, not met in u1 |
| `HID_PETALYNX` | y | android-recommended.config:64 | drivers/hid/Kconfig:856 | n | present, not met in u1 |
| `HID_PICOLCD` | y | android-recommended.config:65 | drivers/hid/Kconfig:861 | n | present, not met in u1 |
| `HID_PRIMAX` | y | android-recommended.config:66 | drivers/hid/Kconfig:969 | n | present, not met in u1 |
| `HID_PRODIKEYS` | y | android-recommended.config:67 | drivers/hid/Kconfig:242 | n | present, not met in u1 |
| `HID_ROCCAT` | y | android-recommended.config:68 | drivers/hid/Kconfig:982 | n | present, not met in u1 |
| `HID_SAITEK` | y | android-recommended.config:69 | drivers/hid/Kconfig:990 | n | present, not met in u1 |
| `HID_SAMSUNG` | y | android-recommended.config:70 | drivers/hid/Kconfig:1001 | n | present, not met in u1 |
| `HID_SMARTJOYPLUS` | y | android-recommended.config:71 | drivers/hid/Kconfig:1123 | n | present, not met in u1 |
| `HID_SONY` | y | android-recommended.config:72 | drivers/hid/Kconfig:1031 | n | present, not met in u1 |
| `HID_SPEEDLINK` | y | android-recommended.config:73 | drivers/hid/Kconfig:1057 | n | present, not met in u1 |
| `HID_SUNPLUS` | y | android-recommended.config:74 | drivers/hid/Kconfig:1085 | n | present, not met in u1 |
| `HID_THRUSTMASTER` | y | android-recommended.config:75 | drivers/hid/Kconfig:1167 | n | present, not met in u1 |
| `HID_TIVO` | y | android-recommended.config:76 | drivers/hid/Kconfig:1140 | n | present, not met in u1 |
| `HID_TOPSEED` | y | android-recommended.config:77 | drivers/hid/Kconfig:1145 | n | present, not met in u1 |
| `HID_TWINHAN` | y | android-recommended.config:78 | drivers/hid/Kconfig:524 | n | present, not met in u1 |
| `HID_UCLOGIC` | y | android-recommended.config:79 | drivers/hid/Kconfig:463 | n | present, not met in u1 |
| `HID_WACOM` | y | android-recommended.config:80 | drivers/hid/Kconfig:1220 | n | present, not met in u1 |
| `HID_WALTOP` | y | android-recommended.config:81 | drivers/hid/Kconfig:469 | n | present, not met in u1 |
| `HID_WIIMOTE` | y | android-recommended.config:82 | drivers/hid/Kconfig:1234 | n | present, not met in u1 |
| `HID_ZEROPLUS` | y | android-recommended.config:83 | drivers/hid/Kconfig:1265 | n | present, not met in u1 |
| `HID_ZYDACRON` | y | android-recommended.config:84 | drivers/hid/Kconfig:1278 | n | present, not met in u1 |
| `INPUT` | y | android-recommended.config:85 | drivers/input/Kconfig:8 | y | present |
| `INPUT_EVDEV` | y | android-recommended.config:86 | drivers/input/Kconfig:146 | n | present, not met in u1 |
| `INPUT_JOYSTICK` | y | android-recommended.config:87 | drivers/input/joystick/Kconfig:5 | n | present, not met in u1 |
| `INPUT_MISC` | y | android-recommended.config:88 | drivers/input/misc/Kconfig:5 | n | present, not met in u1 |
| `INPUT_TABLET` | y | android-recommended.config:89 | drivers/input/tablet/Kconfig:5 | n | present, not met in u1 |
| `INPUT_UINPUT` | y | android-recommended.config:90 | drivers/input/misc/Kconfig:534 | n | present, not met in u1 |
| `ION` | y | android-recommended.config:91 | drivers/dma-buf/Kconfig:68, drivers/dma-buf/heaps/Kconfig:11 | - | removed: DMA-BUF heaps (DMABUF_HEAPS, DMABUF_HEAPS_SYSTEM): the 17.1 gralloc and codecs that allocate from /dev/ion need them instead |
| `JOYSTICK_XPAD` | y | android-recommended.config:92 | drivers/input/joystick/Kconfig:294 | n | present, not met in u1 |
| `JOYSTICK_XPAD_FF` | y | android-recommended.config:93 | drivers/input/joystick/Kconfig:309 | n | present, not met in u1 |
| `JOYSTICK_XPAD_LEDS` | y | android-recommended.config:94 | drivers/input/joystick/Kconfig:316 | n | present, not met in u1 |
| `KALLSYMS` | y | android-recommended.config:95 | init/Kconfig:1726 | y | present |
| `KALLSYMS_ALL` | y | android-recommended.config:96 | init/Kconfig:1747 | n | present, not met in u1 |
| `KEYS` | y | android-recommended.config:97 | security/keys/Kconfig:6 | n | present, not met in u1 |
| `KPROBES` | y | android-recommended.config:98 | arch/Kconfig:61 | n | present, not met in u1 |
| `KPROBE_EVENTS` | y | android-recommended.config:99 | kernel/trace/Kconfig:694 | n | present, not met in u1 |
| `LOGIG940_FF` | y | android-recommended.config:100 | drivers/hid/Kconfig:640 | n | present, not met in u1 |
| `LOGIRUMBLEPAD2_FF` | y | android-recommended.config:101 | drivers/hid/Kconfig:630 | n | present, not met in u1 |
| `LOGITECH_FF` | y | android-recommended.config:102 | drivers/hid/Kconfig:616 | n | present, not met in u1 |
| `MEDIA_SUPPORT` | y | android-recommended.config:103 | drivers/media/Kconfig:12 | n | present, not met in u1 |
| `MISC_FILESYSTEMS` | y | android-recommended.config:104 | fs/Kconfig:300 | y | present |
| `MSDOS_FS` | y | android-recommended.config:105 | fs/fat/Kconfig:38 | n | present, not met in u1 |
| `NET_SCH_NETEM` | y | android-recommended.config:106 | net/sched/Kconfig:195 | n | present, not met in u1 |
| `OVERLAY_FS` | y | android-recommended.config:107 | fs/overlayfs/Kconfig:2 | n | present, not met in u1 |
| `PANIC_TIMEOUT` | 5 | android-recommended.config:108 | arch/powerpc/Kconfig:327 | 5 | present |
| `PANTHERLORD_FF` | y | android-recommended.config:109 | drivers/hid/Kconfig:837 | n | present, not met in u1 |
| `PERF_EVENTS` | y | android-recommended.config:110 | init/Kconfig:1864 | n | present, not met in u1 |
| `PM_DEBUG` | y | android-recommended.config:111 | kernel/power/Kconfig:196 | n | present, not met in u1 |
| `PM_WAKELOCKS_LIMIT` | 0 | android-recommended.config:112 | kernel/power/Kconfig:172 | 100 | present, not met in u1 |
| `POWER_SUPPLY` | y | android-recommended.config:113 | drivers/power/supply/Kconfig:2 | n | present, not met in u1 |
| `PSI` | y | android-recommended.config:114 | init/Kconfig:648 | n | present, not met in u1 |
| `PSTORE` | y | android-recommended.config:115 | fs/pstore/Kconfig:2 | y | present |
| `PSTORE_CONSOLE` | y | android-recommended.config:116 | fs/pstore/Kconfig:37 | y | present |
| `PSTORE_RAM` | y | android-recommended.config:117 | fs/pstore/Kconfig:68 | y | present |
| `REFCOUNT_FULL` | y | android-recommended.config:118 | lib/refcount.c:13 | - | removed: refcount_t always saturates and warns (the full checks are the only ones) |
| `SCHEDSTATS` | y | android-recommended.config:119 | lib/Kconfig.debug:1266 | n | present, not met in u1 |
| `SCHED_TUNE` | y | android-recommended.config:120 | init/Kconfig:812 | - | removed: UCLAMP_TASK (the 17.1 cgroups.json still names a schedtune controller) |
| `SDCARD_FS` | y | android-recommended.config:121 | fs/ (no sdcardfs), lineage-17.1 system/core/sdcard/sdcard.cpp:86 | - | removed: nothing in the ACK 6.6: the 17.1 sdcard daemon has no FUSE path left, so emulated storage needs sdcardfs ported or a newer userspace |
| `SMARTJOYPLUS_FF` | y | android-recommended.config:122 | drivers/hid/Kconfig:1132 | n | present, not met in u1 |
| `TABLET_USB_ACECAD` | y | android-recommended.config:126 | drivers/input/tablet/Kconfig:15 | n | present, not met in u1 |
| `TABLET_USB_AIPTEK` | y | android-recommended.config:127 | drivers/input/tablet/Kconfig:28 | n | present, not met in u1 |
| `TABLET_USB_GTCO` | y | android-recommended.config:128 | drivers/hid/hid-quirks.c:752 (hid_ignore_list) | - | removed: the gtco driver is gone; HID ignores those tablets |
| `TABLET_USB_HANWANG` | y | android-recommended.config:129 | drivers/input/tablet/Kconfig:41 | n | present, not met in u1 |
| `TABLET_USB_KBTAB` | y | android-recommended.config:130 | drivers/input/tablet/Kconfig:52 | n | present, not met in u1 |
| `TASK_DELAY_ACCT` | y | android-recommended.config:131 | init/Kconfig:618 | n | present, not met in u1 |
| `TMPFS` | y | android-recommended.config:132 | fs/Kconfig:174 | y | present |
| `TMPFS_POSIX_ACL` | y | android-recommended.config:133 | fs/Kconfig:188 | n | present, not met in u1 |
| `UHID` | y | android-recommended.config:134 | drivers/hid/Kconfig:63 | n | present, not met in u1 |
| `UPROBE_EVENTS` | y | android-recommended.config:135 | kernel/trace/Kconfig:733 | n | present, not met in u1 |
| `USB_ANNOUNCE_NEW_DEVICES` | y | android-recommended.config:136 | drivers/usb/core/Kconfig:5 | n | present, not met in u1 |
| `USB_EHCI_HCD` | y | android-recommended.config:137 | drivers/usb/host/Kconfig:147 | n | present, not met in u1 |
| `USB_HIDDEV` | y | android-recommended.config:138 | drivers/hid/usbhid/Kconfig:35 | n | present, not met in u1 |
| `USB_USBNET` | y | android-recommended.config:139 | drivers/net/usb/Kconfig:133 | n | present, not met in u1 |
| `VFAT_FS` | y | android-recommended.config:140 | fs/fat/Kconfig:63 | n | present, not met in u1 |
| `ARM_CRYPTO` | y | android-recommended-arm.config:2 | arch/arm/crypto/Kconfig:3 | - | removed: the arm crypto options are in a plain menu |
| `CRYPTO_AES_ARM_CE` | y | android-recommended-arm.config:3 | arch/arm/crypto/Kconfig:189 | y | present |
| `CRYPTO_SHA2_ARM_CE` | y | android-recommended-arm.config:4 | arch/arm/crypto/Kconfig:117 | y | present |
| `KERNEL_MODE_NEON` | y | android-recommended-arm.config:5 | arch/arm/Kconfig:1785 | y | present |
| `NEON` | y | android-recommended-arm.config:6 | arch/arm/Kconfig:1778 | y | present |
| `AEABI` | y | android-base-conditional.xml:13 | arch/arm/Kconfig:1242 | y | present |
| `CPU_SW_DOMAIN_PAN` | y | android-base-conditional.xml:17 | arch/arm/Kconfig:1320 | y | present |
| `DEVKMEM` | n | android-base-conditional.xml:21 | drivers/char/Kconfig:310 (DEVMEM only) | - | removed: /dev/kmem is gone (Android asks for n: met) |
| `OABI_COMPAT` | n | android-base-conditional.xml:25 | arch/arm/Kconfig:1259 | n | present |
| `OF` | y | android-base-conditional.xml:125 | drivers/of/Kconfig:5 | y | present |

370 requirements: 241 present and met in u1, 108 present and not met, 5 renamed, 16 removed.
