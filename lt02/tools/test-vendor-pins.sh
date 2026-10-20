#!/bin/bash
# Host test of lt02/tools/vendor-pins.py on a synthetic board file and header:
# #ifdef/#else blocks, an alias redefined per array (the last one before the
# array's end wins), parenthesised and _DRV MFP_CFG defines, a raw MFP_PIN_,
# comments; an unknown macro must fail.
set -u
K=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d "$K/lt02/.test.XXXXXX") || exit 1
trap 'rm -rf "$T"' EXIT
P="python3 $K/lt02/tools/vendor-pins.py"
cat > "$T/mfp.h" <<'EOF'
#define GPIO001_GPIO_1		MFP_CFG(GPIO1, AF0)
#define GPIO002_UART		MFP_CFG(GPIO2, AF3)
#define GPIO003_GPIO_INPUT	(MFP_CFG(GPIO3, AF0) | MFP_LPM_INPUT)
#define SM_SCLK_MMC3_CLK	MFP_CFG_DRV(SM_SCLK, AF1, DS02X)
#define ND_CLE_SM_OEN_MMC3_CMD	MFP_CFG(DF_CLE_SM_OEn, AF1)
EOF
cat > "$T/pins.c" <<'EOF'
static unsigned long old_pins[] __initdata = {
#define GPIO001_ALIAS	(GPIO001_GPIO_1 | MFP_PULL_HIGH)
	GPIO001_ALIAS,
};
#define GPIO001_ALIAS	(GPIO001_GPIO_1 | MFP_PULL_FLOAT)
static unsigned long new_pins[] __initdata = {
	GPIO001_ALIAS | MFP_LPM_INPUT,	/* KEY */
	/*
	 * a block comment
	 */
#ifdef CONFIG_X
	GPIO002_UART,	/* only with X */
#else
	GPIO003_GPIO_INPUT,
#endif
	//GPIO002_UART,
	SM_SCLK_MMC3_CLK | MFP_LPM_DRIVE_HIGH,
	ND_CLE_SM_OEN_MMC3_CMD,
	MFP_PIN_GPIO126,	// raw pin
};
#define GPIO001_ALIAS	(GPIO001_GPIO_1 | MFP_PULL_LOW)
static unsigned long bad_pins[] __initdata = {
	GPIO099_NOWHERE,
};
EOF
cat > "$T/want" <<'EOF'
| pad | AF | macro | flags | vendor comment | condition |
|---|---|---|---|---|---|
| GPIO1 | 0 | GPIO001_ALIAS | MFP_PULL_FLOAT MFP_LPM_INPUT | KEY |  |
| GPIO2 | 3 | GPIO002_UART |  | only with X | #ifdef CONFIG_X |
| GPIO3 | 0 | GPIO003_GPIO_INPUT | MFP_LPM_INPUT |  | #ifdef CONFIG_X (else) |
| SM_SCLK | 1 | SM_SCLK_MMC3_CLK | MFP_DS02X MFP_LPM_DRIVE_HIGH |  |  |
| DF_CLE_SM_OEn | 1 | ND_CLE_SM_OEN_MMC3_CMD |  |  |  |
| GPIO126 |  | MFP_PIN_GPIO126 |  | raw pin |  |
EOF
falhas=0
if $P "$T/pins.c" "$T/mfp.h" new_pins > "$T/got" 2> "$T/err" && diff -u "$T/want" "$T/got"; then
    echo "ok   table with aliases, #if blocks and raw pins"
else
    echo "FAIL table"; cat "$T/err"; falhas=$((falhas + 1))
fi
if $P "$T/pins.c" "$T/mfp.h" bad_pins > /dev/null 2> "$T/err"; then
    echo "FAIL unknown macro was accepted"; falhas=$((falhas + 1))
elif grep -q 'GPIO099_NOWHERE' "$T/err"; then
    echo "ok   unknown macro fails and is named"
else
    echo "FAIL unknown macro failed without naming it"; cat "$T/err"; falhas=$((falhas + 1))
fi
if $P "$T/pins.c" "$T/mfp.h" no_such_pins > /dev/null 2>&1; then
    echo "FAIL missing array was accepted"; falhas=$((falhas + 1))
else
    echo "ok   missing array fails"
fi
[ $falhas = 0 ] && echo "vendor-pins: PASSED" || { echo "vendor-pins: $falhas failure(s)"; exit 1; }
