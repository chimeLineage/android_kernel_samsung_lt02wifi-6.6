// SPDX-License-Identifier: GPL-2.0-only
/*
 * USB 2.0 PHY of the Marvell PXA988/PXA986, the "UTMI" PHY next to the USB
 * device controller. Its registers are 16 bits wide every 4 bytes, a layout
 * of its own (neither the PXA910 nor the 28 nm PXA1928 PHY); the values are
 * the ones the vendor 3.4 kernel writes (arch/arm/mach-mmp/pxa988.c:622,
 * fields from include/mach/regs-usb.h), and read back from that kernel with
 * the gadget running they match one for one (SM-T210, 2026-10-20).
 *
 * A register outside the PHY block proper, 0x104 past its base, powers the
 * PHY by pin; the vendor writes it before anything else and clears its low
 * bits on exit.
 */

#include <linux/bits.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/phy/phy.h>
#include <linux/platform_device.h>

#define PHY_PLL_REG0		0x04
#define PHY_PLL_REG1		0x08
#define PHY_TX_REG0		0x10
#define PHY_TX_REG1		0x14
#define PHY_TX_REG2		0x18
#define PHY_RX_REG0		0x20
#define PHY_RX_REG1		0x24
#define PHY_RX_REG2		0x28
#define PHY_ANA_REG0		0x30
#define PHY_ANA_REG1		0x34
#define PHY_DIG_REG0		0x3c
#define PHY_DIG_REG1		0x40
#define PHY_CHARGER_REG0	0x58
#define PHY_POWER		0x104	/* "power up PHY by PIN", pxa988.c:638 */

#define PHY_POWER_ON		0x10901003
#define PHY_POWER_OFF		0x10901000

/* PHY_PLL_REG0 */
#define PLLVDD18(x)		(((x) & 0x3) << 14)
#define REFDIV(x)		(((x) & 0x1f) << 9)
#define FBDIV(x)		((x) & 0x1ff)
/* PHY_PLL_REG1 */
#define PU_PLL			BIT(13)
#define PLL_LOCK_BYPASS		BIT(12)
#define ICP(x)			(((x) & 0x7) << 8)
#define KVCO(x)			(((x) & 0x7) << 4)
#define PLLCAL12(x)		((x) & 0x3)
/* PHY_TX_REG0 */
#define IMPCAL_VTH(x)		(((x) & 0x7) << 8)
#define EXT_HS_RCAL(x)		(((x) & 0xf) << 4)
#define EXT_FS_RCAL(x)		((x) & 0xf)
/* PHY_TX_REG1 */
#define TXVDD15(x)		(((x) & 0x3) << 10)
#define TXVDD12(x)		(((x) & 0x3) << 8)
#define LOWVDD_EN		BIT(7)
#define AMP(x)			(((x) & 0x7) << 4)
#define CK60_PHSEL(x)		((x) & 0xf)
/* PHY_TX_REG2 */
#define DRV_SLEWRATE(x)		(((x) & 0x3) << 10)
#define IMP_CAL_DLY(x)		(((x) & 0x3) << 8)
#define FSDRV_EN(x)		(((x) & 0xf) << 4)
#define HSDEV_EN(x)		((x) & 0xf)
/* PHY_RX_REG0 */
#define PHASE_FREEZE_DLY	BIT(15)
#define ACQ_LENGTH(x)		(((x) & 0x3) << 12)
#define SQ_LENGTH(x)		(((x) & 0x3) << 10)
#define DISCON_THRESH(x)	(((x) & 0x3) << 8)
#define SQ_THRESH(x)		(((x) & 0xf) << 4)
#define INTPI(x)		((x) & 0x3)
/* PHY_RX_REG1 */
#define EARLY_VOS_ON_EN		BIT(13)
#define RXDATA_BLOCK_EN		BIT(12)
#define EDGE_DET_EN		BIT(11)
#define RXDATA_BLOCK_LENGTH(x)	(((x) & 0x3) << 6)
#define EDGE_DET_SEL(x)		(((x) & 0x3) << 4)
#define S2TO3_DLY_SEL(x)	((x) & 0x3)
/* PHY_RX_REG2 */
#define USQ_FILTER		BIT(8)
#define SQ_BUFFER_EN		BIT(5)
#define RXVDD18(x)		(((x) & 0x3) << 2)
#define RXVDD12(x)		((x) & 0x3)
/* PHY_ANA_REG0 */
#define BG_VSEL(x)		(((x) & 0x3) << 8)
#define TOPVDD18(x)		(((x) & 0x3) << 4)
/* PHY_ANA_REG1 */
#define PU_ANA			BIT(14)
#define SEL_LPFR		BIT(12)
#define V2I(x)			(((x) & 0x7) << 8)
#define R_ROTATE_SEL		BIT(7)
/* PHY_DIG_REG0 */
#define FS_EOP_MODE		BIT(13)
#define FORCE_END_EN		BIT(10)
#define SYNCDET_WINDOW_EN	BIT(8)
#define CLK_SUSPEND_EN		BIT(7)
#define FIFO_FILL_NUM(x)	((x) & 0xf)
/* PHY_DIG_REG1 */
#define FS_RX_ERROR_MODE2	BIT(15)
#define FS_RX_ERROR_MODE1	BIT(14)
#define FS_RX_ERROR_MODE	BIT(13)
#define ARC_DPDM_MODE		BIT(10)

struct pxa988_usb_phy {
	void __iomem *base;
};

/* The vendor's register writes, in its order (pxa988.c:641-673) */
static const struct {
	u16 offset;
	u16 val;
} pxa988_usb_phy_seq[] = {
	{ PHY_PLL_REG0, PLLVDD18(0x1) | REFDIV(0xd) | FBDIV(0xf0) },
	{ PHY_PLL_REG1, PU_PLL | PLL_LOCK_BYPASS | ICP(0x1) | KVCO(0x3) | PLLCAL12(0x3) },
	{ PHY_TX_REG0, IMPCAL_VTH(0x1) | EXT_HS_RCAL(0x8) | EXT_FS_RCAL(0x8) },
	{ PHY_TX_REG1, TXVDD15(0x1) | TXVDD12(0x3) | LOWVDD_EN | AMP(0x4) | CK60_PHSEL(0x4) },
	{ PHY_TX_REG2, DRV_SLEWRATE(0x2) | IMP_CAL_DLY(0x2) | FSDRV_EN(0xf) | HSDEV_EN(0xf) },
	{ PHY_RX_REG0, PHASE_FREEZE_DLY | ACQ_LENGTH(0x2) | SQ_LENGTH(0x2) |
		       DISCON_THRESH(0x2) | SQ_THRESH(0x8) | INTPI(0x1) },
	{ PHY_RX_REG1, EARLY_VOS_ON_EN | RXDATA_BLOCK_EN | EDGE_DET_EN |
		       RXDATA_BLOCK_LENGTH(0x2) | EDGE_DET_SEL(0x1) | S2TO3_DLY_SEL(0x2) },
	{ PHY_RX_REG2, USQ_FILTER | SQ_BUFFER_EN | RXVDD18(0x1) | RXVDD12(0x1) },
	{ PHY_ANA_REG0, BG_VSEL(0x1) | TOPVDD18(0x1) },
	{ PHY_ANA_REG1, PU_ANA | SEL_LPFR | V2I(0x6) | R_ROTATE_SEL },
	{ PHY_DIG_REG0, FS_EOP_MODE | FORCE_END_EN | SYNCDET_WINDOW_EN |
			CLK_SUSPEND_EN | FIFO_FILL_NUM(0x6) },
	{ PHY_DIG_REG1, FS_RX_ERROR_MODE2 | FS_RX_ERROR_MODE1 | FS_RX_ERROR_MODE |
			ARC_DPDM_MODE },
	{ PHY_CHARGER_REG0, 0 },
};

static int pxa988_usb_phy_init(struct phy *phy)
{
	struct pxa988_usb_phy *p = phy_get_drvdata(phy);
	int i;

	writel(PHY_POWER_ON, p->base + PHY_POWER);
	for (i = 0; i < ARRAY_SIZE(pxa988_usb_phy_seq); i++)
		writew(pxa988_usb_phy_seq[i].val, p->base + pxa988_usb_phy_seq[i].offset);
	return 0;
}

static int pxa988_usb_phy_exit(struct phy *phy)
{
	struct pxa988_usb_phy *p = phy_get_drvdata(phy);

	/* power down the PLL and the analog part, then the pin (pxa988.c:683) */
	writew(readw(p->base + PHY_PLL_REG1) & ~PU_PLL, p->base + PHY_PLL_REG1);
	writew(readw(p->base + PHY_ANA_REG1) & ~PU_ANA, p->base + PHY_ANA_REG1);
	writel(PHY_POWER_OFF, p->base + PHY_POWER);
	return 0;
}

static const struct phy_ops pxa988_usb_phy_ops = {
	.init	= pxa988_usb_phy_init,
	.exit	= pxa988_usb_phy_exit,
	.owner	= THIS_MODULE,
};

static int pxa988_usb_phy_probe(struct platform_device *pdev)
{
	struct phy_provider *provider;
	struct pxa988_usb_phy *p;
	struct phy *phy;

	p = devm_kzalloc(&pdev->dev, sizeof(*p), GFP_KERNEL);
	if (!p)
		return -ENOMEM;

	p->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(p->base))
		return PTR_ERR(p->base);

	phy = devm_phy_create(&pdev->dev, pdev->dev.of_node, &pxa988_usb_phy_ops);
	if (IS_ERR(phy))
		return PTR_ERR(phy);
	phy_set_drvdata(phy, p);

	provider = devm_of_phy_provider_register(&pdev->dev, of_phy_simple_xlate);
	return PTR_ERR_OR_ZERO(provider);
}

static const struct of_device_id pxa988_usb_phy_of_match[] = {
	{ .compatible = "marvell,pxa988-usb-phy" },
	{ }
};
MODULE_DEVICE_TABLE(of, pxa988_usb_phy_of_match);

static struct platform_driver pxa988_usb_phy_driver = {
	.probe	= pxa988_usb_phy_probe,
	.driver	= {
		.name		= "pxa988-usb-phy",
		.of_match_table	= pxa988_usb_phy_of_match,
	},
};
module_platform_driver(pxa988_usb_phy_driver);

MODULE_DESCRIPTION("Marvell PXA988 USB 2.0 PHY");
MODULE_LICENSE("GPL");
