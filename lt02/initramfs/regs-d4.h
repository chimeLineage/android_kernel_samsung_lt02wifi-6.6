/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * The registers stage D4 dumps at boot, to compare the power, clock gating,
 * cache and DDR controller state the bootloader leaves (what 6.6 runs on) with
 * what the vendor 3.4 kernel programs (read from TWRP, which runs it, by
 * lt02/tools/regs-twrp.sh from this same list). Addresses are physical, from
 * the vendor arch/arm/mach-mmp/include/mach (addr-map.h, regs-mpmu.h,
 * regs-apmu.h, regs-ciu.h, regs-mcu.h) and the PL310 and Cortex-A9 SCU TRMs.
 *
 * R(name, address): one 32-bit register. B(name, address, bytes): a block of
 * consecutive registers, dumped as name+offset. One entry per line, in this
 * exact form: the shell side parses it with a regular expression. The DMCU
 * entries are only the offsets regs-mcu.h defines: its holes answer with an
 * external abort (0xc0100040 does, read on 3.4), and so do the TrustZone ones
 * (0xc0100120), secure only.
 */
R("MPMU_CPCR", 0xd4050000)
R("MPMU_CPSR", 0xd4050004)
R("MPMU_FCCR", 0xd4050008)
R("MPMU_VRCR", 0xd4050018)
R("MPMU_CWUCRM", 0xd405004c)
R("MPMU_APCR", 0xd4051000)
R("MPMU_APSR", 0xd4051004)
R("MPMU_ACGR", 0xd4051024)
R("MPMU_AWUCRS", 0xd4051048)
R("MPMU_AWUCRM", 0xd405104c)
R("APBC_RTC", 0xd4015028)
R("APMU_CC_SP", 0xd4282800)
R("APMU_CC_PJ", 0xd4282804)
R("APMU_DM_CC_SP", 0xd4282808)
R("APMU_DM_CC_PJ", 0xd428280c)
R("APMU_SP_IDLE_CFG", 0xd4282814)
R("APMU_IDLE_CFG", 0xd4282818)
R("APMU_SQU_CLK_GATE_CTRL", 0xd428281c)
R("APMU_PWR_STBL_TIMER", 0xd4282884)
R("APMU_DEBUG", 0xd4282888)
R("APMU_MC_HW_SLP_TYPE", 0xd42828b0)
R("APMU_CA9MP_IDLE_CFG1", 0xd42828e4)
R("APMU_CA9MP_IDLE_CFG0", 0xd4282920)
R("APMU_CA9_CORE0_IDLE_CFG", 0xd4282924)
R("APMU_CA9_CORE1_IDLE_CFG", 0xd4282928)
R("CIU_MCB_CONF0", 0xd4282c1c)
R("CIU_MC_CONF", 0xd4282c40)
R("CIU_CS_CONF", 0xd4282c4c)
R("CIU_AXI2MC_CTRL", 0xd4282c5c)
R("CIU_MCB_CONF1", 0xd4282c70)
R("CIU_MCB_CONFIG2", 0xd4282c8c)
R("CIU_CA9_CONF_L2C", 0xd4282cb4)
R("CIU_CA9_CONF_SCU", 0xd4282cb8)
R("CIU_CA9_CONF_MISC", 0xd4282cbc)
R("CIU_CA9_CONF_SRAM_0", 0xd4282cc8)
R("CIU_CA9_CONF_SRAM_1", 0xd4282ccc)
R("CIU_CA9_CORE0_CONF", 0xd4282cd0)
R("CIU_CA9_CORE1_CONF", 0xd4282ce0)
R("SCU_CTRL", 0xd1dfe000)
R("SCU_CONFIG", 0xd1dfe004)
R("SCU_PWR_STATUS", 0xd1dfe008)
R("SCU_DIAG", 0xd1dfe030)
R("L2C_CTRL", 0xd1dfb100)
R("L2C_AUX_CTRL", 0xd1dfb104)
R("L2C_TAG_LATENCY", 0xd1dfb108)
R("L2C_DATA_LATENCY", 0xd1dfb10c)
R("L2C_DEBUG_CTRL", 0xd1dfbf40)
R("L2C_PREFETCH_CTRL", 0xd1dfbf60)
R("L2C_POWER_CTRL", 0xd1dfbf80)
B("DMCU", 0xc0100000, 0x40)
B("DMCU_CTRL", 0xc0100050, 0x1c)
B("DMCU_TIMING", 0xc0100080, 0x20)
R("DMCU_EXCL_MON_CTRL", 0xc0100100)
R("DMCU_DATA_COH_CTRL", 0xc0100110)
B("DMCU_PRIORITY", 0xc0100140, 0x10)
B("DMCU_SRAM_CTRL", 0xc0100150, 0xc)
B("DMCU_SMR", 0xc0100180, 0x8)
R("DMCU_PHY_CTRL3", 0xc0100220)
B("DMCU_PHY_CTRL7", 0xc0100230, 0x2c)
B("DMCU_PHY_CTRL19", 0xc0100280, 0xc)
