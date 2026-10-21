#!/usr/bin/env python3
"""The PXA988 core, L2, DDR and AXI clocks, from register values.

Decodes what the vendor 3.4's get_cur_cpu_op() and get_cur_ddr_axi_op()
compute (arch/arm/mach-mmp/acpuclock-pxa988.c:980-1075, clock-pxa988.c
:360-390 and :692-720) from the registers lt02/tools/regread prints, so the
6.6, which has no cpufreq yet, can be compared with the vendor kernel:

  APMU_CCSR 0xd428280c   core, L2 (l2_clk_div), bus_mc, BIU, DDR, AXI dividers
  APMU_PLL_SEL_STATUS 0xd42828c4   core (apclksel), DDR and AXI sources
  MPMU_PLL2CR 0xd4050034, APB_SPARE PLL2 0xd4090104   PLL2 and PLL2P
  MPMU_PLL3CR 0xd405001c, APB_SPARE PLL3 0xd4090108   PLL3P (bit 18: core on PLL3P)

Every divider field holds the divider minus one. Prints one line per clock,
in MHz, with the source.

usage: lt02/tools/clocks-soc.py <regread output>   ("0xADDR 0xVALUE" lines)
"""
import re
import sys

REGS = {
    'ccsr': 0xd428280c, 'pllsel': 0xd42828c4, 'pll2cr': 0xd4050034,
    'pll2sw': 0xd4090104, 'pll3cr': 0xd405001c, 'pll3sw': 0xd4090108,
}
# pll_post_div_tbl, clock-pxa988.c:149: register value -> divider
POST_DIV = {0: 1, 2: 2, 4: 3, 5: 4, 7: 6, 8: 8}


def bits(v, lo, n):
    return (v >> lo) & ((1 << n) - 1)


def pll(cr_fbd_lo, cr_refd_lo, cr, sw):
    """vco, single-ended and differential outputs of PLL2 or PLL3, in MHz"""
    refd = bits(cr, cr_refd_lo, 5) or 1
    vco = 26 * bits(cr, cr_fbd_lo, 9) / refd
    try:
        return vco, vco / POST_DIV[bits(sw, 4, 4)], vco / POST_DIV[bits(sw, 8, 4)]
    except KeyError as e:
        sys.exit(f'clocks-soc: post divider select {e} not in the vendor table')


def decode(r):
    ccsr, sel = r['ccsr'], r['pllsel']
    _, pll2, pll2p = pll(10, 19, r['pll2cr'], r['pll2sw'])
    _, _, pll3p = pll(5, 0, r['pll3cr'], r['pll3sw'])
    ap = bits(sel, 2, 2)
    if ap == 1 and bits(r['pll3cr'], 18, 1):
        core_src, core_name = pll3p, 'PLL3P'
    else:
        core_src, core_name = {0: (624, 'PLL1 624'), 1: (1248, 'PLL1 1248'),
                               2: (pll2, 'PLL2'), 3: (pll2p, 'PLL2P')}[ap]
    pclk = core_src / (bits(ccsr, 0, 3) + 1)
    l2 = pclk / (bits(ccsr, 9, 3) + 1)
    src = {0: (416, 'PLL1 416'), 1: (624, 'PLL1 624'), 2: (pll2, 'PLL2'), 3: (pll2p, 'PLL2P')}
    ddr_src, ddr_name = src[bits(sel, 4, 2)]
    axi_src, axi_name = src[bits(sel, 6, 2)]
    return [('core', pclk, core_name), ('l2', l2, 'core'),
            ('ddr', ddr_src / (bits(ccsr, 12, 3) + 1) / 2, ddr_name),
            ('axi', axi_src / (bits(ccsr, 15, 3) + 1), axi_name)]


def main(argv):
    if len(argv) != 1:
        sys.exit(__doc__)
    vals = {int(a, 16): int(v, 16) for a, v in
            re.findall(r'(0x[0-9a-fA-F]{8})\s+(0x[0-9a-fA-F]{8})', open(argv[0]).read())}
    missing = [n for n, a in REGS.items() if a not in vals]
    if missing:
        sys.exit(f'clocks-soc: no value for {", ".join(missing)}')
    for name, mhz, source in decode({n: vals[a] for n, a in REGS.items()}):
        print(f'{name} {mhz:.0f} MHz ({source})')


if __name__ == '__main__':
    main(sys.argv[1:])
