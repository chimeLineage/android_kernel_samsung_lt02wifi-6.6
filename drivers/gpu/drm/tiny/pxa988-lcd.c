// SPDX-License-Identifier: GPL-2.0-only
/*
 * The graphics layer of the Marvell PXA988 LCD controller, as the bootloader
 * of the Samsung Galaxy Tab 3 7.0 (SM-T210) leaves it running: no mode set,
 * no clocks or panel touched; frames flip by the layer's DMA start address.
 *
 * simpledrm copies every frame into the buffer the controller scans, 2.4 MB
 * a frame read from the GPU's buffer: on the SM-T210 that was most of the
 * SurfaceFlinger's time (7.1 s of kernel time in 12 s of scrolling, 21/10),
 * and making the source cached only moved it to the cache invalidation.
 * Here the controller scans the GPU's output itself: buffers are contiguous
 * (GEM DMA), the GPU renders into them through a PRIME import, and a flip
 * writes LCD_CFG_GRA_START_ADDR0, which the controller takes at the next
 * frame, as the vendor's pxa168fb pan_display does. The vblank is the
 * vendor's end of frame interrupt (DUMB_FRAMEDONE, display_done_imask(0)).
 *
 * With the display off the controller keeps fetching, and a released frame
 * would be freed under it: it goes back to the bootloader's framebuffer, a
 * reserved region nothing frees, cleared to black the first time (the
 * backlight is off by then).
 *
 * The mode is the one the controller runs (active and total sizes from its
 * registers, the refresh measured from that interrupt at probe), and the
 * layer stays in the bootloader's RGBA888 format, refused with an error if it
 * is anything else, with red and blue set per frame by SWAPRB. Set, as the
 * bootloader leaves it, the layer reads B, G, R, A from memory (DRM's
 * [AX]RGB8888): the vendor's PIX_FMT_RGBA888, red at bit 16, gets
 * swaprb = ((pix_fmt & 1) ^ 1) ^ panel_rbswap with panel_rbswap 0
 * (set_dma_control0(), drivers/video/pxa168fb_common.c of its 3.4). Clear,
 * R, G, B, A ([AX]BGR8888, Android's RGBA_8888).
 */
#include <linux/aperture.h>
#include <linux/bitfield.h>
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/ktime.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/platform_device.h>

#include <drm/drm_atomic_helper.h>
#include <drm/drm_drv.h>
#include <drm/drm_fb_dma_helper.h>
#include <drm/drm_fbdev_dma.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_framebuffer.h>
#include <drm/drm_gem_dma_helper.h>
#include <drm/drm_gem_framebuffer_helper.h>
#include <drm/drm_managed.h>
#include <drm/drm_modes.h>
#include <drm/drm_panel.h>
#include <drm/drm_probe_helper.h>
#include <drm/drm_simple_kms_helper.h>
#include <drm/drm_vblank.h>

#define LCD_CFG_GRA_START_ADDR0		0x00f4
#define LCD_CFG_GRA_PITCH		0x00fc
#define LCD_SPU_GRA_OVSA_HPXL_VLN	0x0100
#define LCD_SPU_GRA_HPXL_VLN		0x0104
#define LCD_SPUT_V_H_TOTAL		0x0114
#define LCD_SPU_V_H_ACTIVE		0x0118
#define LCD_SPU_DMA_CTRL0		0x0190
#define LCD_SPU_DMA_CTRL1		0x0194
#define LCD_SPU_IRQ_ENA			0x01c0
#define LCD_SPU_IRQ_ISR			0x01c4

#define DMA_CTRL0_GRA_ENA		BIT(8)
#define DMA_CTRL0_GRA_SWAPRB		BIT(12)
#define DMA_CTRL0_GRA_FORMAT		GENMASK(19, 16)
#define DMA_CTRL0_GRA_FORMAT_RGBA888	4
#define DMA_CTRL1_ALPHA_MODE		GENMASK(17, 16)
/* the graphic layer's per pixel alpha (FB_GRA_PATH_ALPHA in the vendor's pxa168fb) */
#define DMA_CTRL1_ALPHA_MODE_GRA	1
/* the vendor's display_done_imask(0) */
#define IRQ_DUMB_FRAMEDONE		BIT(22)

/* how long the probe times frames to know the refresh */
#define REFRESH_SAMPLE_MS		500

struct pxa988_lcd {
	struct drm_device drm;
	struct drm_simple_display_pipe pipe;
	struct drm_connector connector;
	void __iomem *regs;
	spinlock_t irq_lock;		/* SPU_IRQ_ENA read-modify-write */
	struct drm_display_mode mode;
	u32 scan_addr;			/* what the bootloader scanned */
	u32 scan_pitch;
	size_t scan_size;
	void *scan_vaddr;		/* that framebuffer, where an off display parks */
	bool scan_cleared;
	/* while the probe measures: frames seen, when the first and last ended */
	bool measuring;
	unsigned int frames;
	ktime_t first_end, last_end;
};

static struct pxa988_lcd *to_lcd(struct drm_device *drm)
{
	return container_of(drm, struct pxa988_lcd, drm);
}

static void lcd_irq_enable(struct pxa988_lcd *lcd, bool on)
{
	unsigned long flags;
	u32 ena;

	spin_lock_irqsave(&lcd->irq_lock, flags);
	ena = readl(lcd->regs + LCD_SPU_IRQ_ENA);
	if (on) {
		/* a stale end of frame would fire at once */
		writel(~IRQ_DUMB_FRAMEDONE, lcd->regs + LCD_SPU_IRQ_ISR);
		ena |= IRQ_DUMB_FRAMEDONE;
	} else {
		ena &= ~IRQ_DUMB_FRAMEDONE;
	}
	writel(ena, lcd->regs + LCD_SPU_IRQ_ENA);
	spin_unlock_irqrestore(&lcd->irq_lock, flags);
}

static irqreturn_t pxa988_lcd_irq(int irq, void *data)
{
	struct pxa988_lcd *lcd = data;
	u32 isr = readl(lcd->regs + LCD_SPU_IRQ_ISR) & readl(lcd->regs + LCD_SPU_IRQ_ENA);

	if (!(isr & IRQ_DUMB_FRAMEDONE))
		return IRQ_NONE;
	/* writing 0 clears a status bit, 1 leaves it (the vendor's irq_status_clear()) */
	writel(~IRQ_DUMB_FRAMEDONE, lcd->regs + LCD_SPU_IRQ_ISR);

	if (READ_ONCE(lcd->measuring)) {
		ktime_t now = ktime_get();

		if (!lcd->frames++)
			lcd->first_end = now;
		lcd->last_end = now;
	} else {
		drm_crtc_handle_vblank(&lcd->pipe.crtc);
	}
	return IRQ_HANDLED;
}

static int pxa988_lcd_get_modes(struct drm_connector *connector)
{
	struct pxa988_lcd *lcd = to_lcd(connector->dev);
	struct drm_display_mode *mode = drm_mode_duplicate(connector->dev, &lcd->mode);

	if (!mode)
		return 0;
	mode->type |= DRM_MODE_TYPE_PREFERRED;
	drm_mode_probed_add(connector, mode);
	return 1;
}

static const struct drm_connector_helper_funcs pxa988_lcd_connector_helper_funcs = {
	.get_modes = pxa988_lcd_get_modes,
};

static const struct drm_connector_funcs pxa988_lcd_connector_funcs = {
	.reset = drm_atomic_helper_connector_reset,
	.fill_modes = drm_helper_probe_single_connector_modes,
	.destroy = drm_connector_cleanup,
	.atomic_duplicate_state = drm_atomic_helper_connector_duplicate_state,
	.atomic_destroy_state = drm_atomic_helper_connector_destroy_state,
};

static enum drm_mode_status pxa988_lcd_mode_valid(struct drm_simple_display_pipe *pipe,
						  const struct drm_display_mode *mode)
{
	struct pxa988_lcd *lcd = to_lcd(pipe->crtc.dev);

	return drm_mode_equal(mode, &lcd->mode) ? MODE_OK : MODE_BAD;
}

static int pxa988_lcd_check(struct drm_simple_display_pipe *pipe,
			    struct drm_plane_state *plane_state,
			    struct drm_crtc_state *crtc_state)
{
	struct drm_framebuffer *fb = plane_state->fb;

	if (!fb)
		return 0;
	/* the layer's DMA takes a 64-bit aligned address and pitch */
	if (fb->pitches[0] & 7 || fb->offsets[0] & 7)
		return -EINVAL;
	return 0;
}

static void pxa988_lcd_enable(struct drm_simple_display_pipe *pipe,
			      struct drm_crtc_state *crtc_state,
			      struct drm_plane_state *plane_state)
{
	drm_crtc_vblank_on(&pipe->crtc);
}

/* red and blue in the order the frame's format has them (top of the file) */
static void pxa988_lcd_set_order(struct pxa988_lcd *lcd, u32 format)
{
	u32 ctrl = readl(lcd->regs + LCD_SPU_DMA_CTRL0);
	u32 want = ctrl & ~DMA_CTRL0_GRA_SWAPRB;

	if (format == DRM_FORMAT_XRGB8888 || format == DRM_FORMAT_ARGB8888)
		want |= DMA_CTRL0_GRA_SWAPRB;
	if (want != ctrl)
		writel(want, lcd->regs + LCD_SPU_DMA_CTRL0);
}

/* the controller back on the bootloader's framebuffer, black, in its order */
static void pxa988_lcd_park(struct pxa988_lcd *lcd)
{
	if (!lcd->scan_cleared) {
		memset(lcd->scan_vaddr, 0, lcd->scan_size);
		/* the black in memory before the controller is pointed at it */
		wmb();
		lcd->scan_cleared = true;
	}
	pxa988_lcd_set_order(lcd, DRM_FORMAT_XRGB8888);
	writel(lcd->scan_pitch, lcd->regs + LCD_CFG_GRA_PITCH);
	writel(lcd->scan_addr, lcd->regs + LCD_CFG_GRA_START_ADDR0);
}

/*
 * The controller takes the parked address at the end of the frame it is in,
 * and the commit frees the old frame right after: wait for that end first.
 */
static void pxa988_lcd_disable(struct drm_simple_display_pipe *pipe)
{
	struct drm_crtc *crtc = &pipe->crtc;

	pxa988_lcd_park(to_lcd(crtc->dev));
	drm_crtc_wait_one_vblank(crtc);
	drm_crtc_vblank_off(crtc);
}

static void pxa988_lcd_update(struct drm_simple_display_pipe *pipe,
			      struct drm_plane_state *old_state)
{
	struct pxa988_lcd *lcd = to_lcd(pipe->crtc.dev);
	struct drm_plane_state *state = pipe->plane.state;
	struct drm_crtc *crtc = &pipe->crtc;
	struct drm_pending_vblank_event *event = crtc->state->event;

	/*
	 * A display switched off by DPMS (what the drm_hwcomposer does) keeps
	 * its plane, visible, and this runs after disable(): stay parked.
	 */
	if (crtc->state->active && state->fb && state->visible) {
		pxa988_lcd_set_order(lcd, state->fb->format->format);
		writel(state->fb->pitches[0], lcd->regs + LCD_CFG_GRA_PITCH);
		writel(drm_fb_dma_get_gem_addr(state->fb, state, 0),
		       lcd->regs + LCD_CFG_GRA_START_ADDR0);
	} else {
		pxa988_lcd_park(lcd);
	}

	if (event) {
		crtc->state->event = NULL;
		spin_lock_irq(&crtc->dev->event_lock);
		if (crtc->state->active && drm_crtc_vblank_get(crtc) == 0)
			drm_crtc_arm_vblank_event(crtc, event);
		else
			drm_crtc_send_vblank_event(crtc, event);
		spin_unlock_irq(&crtc->dev->event_lock);
	}
}

static int pxa988_lcd_enable_vblank(struct drm_simple_display_pipe *pipe)
{
	lcd_irq_enable(to_lcd(pipe->crtc.dev), true);
	return 0;
}

static void pxa988_lcd_disable_vblank(struct drm_simple_display_pipe *pipe)
{
	lcd_irq_enable(to_lcd(pipe->crtc.dev), false);
}

static const struct drm_simple_display_pipe_funcs pxa988_lcd_pipe_funcs = {
	.mode_valid = pxa988_lcd_mode_valid,
	.check = pxa988_lcd_check,
	.enable = pxa988_lcd_enable,
	.disable = pxa988_lcd_disable,
	.update = pxa988_lcd_update,
	.enable_vblank = pxa988_lcd_enable_vblank,
	.disable_vblank = pxa988_lcd_disable_vblank,
};

static const u32 pxa988_lcd_formats[] = {
	DRM_FORMAT_XRGB8888,
	DRM_FORMAT_ARGB8888,
	DRM_FORMAT_XBGR8888,
	DRM_FORMAT_ABGR8888,
};

static const struct drm_mode_config_funcs pxa988_lcd_mode_config_funcs = {
	.fb_create = drm_gem_fb_create,
	.atomic_check = drm_atomic_helper_check,
	.atomic_commit = drm_atomic_helper_commit,
};

DEFINE_DRM_GEM_DMA_FOPS(pxa988_lcd_fops);

static const struct drm_driver pxa988_lcd_driver = {
	.driver_features = DRIVER_MODESET | DRIVER_GEM | DRIVER_ATOMIC,
	.name = "pxa988-lcd",
	.desc = "Marvell PXA988 LCD controller",
	.date = "20261021",
	.major = 1,
	.minor = 0,
	.fops = &pxa988_lcd_fops,
	DRM_GEM_DMA_DRIVER_OPS,
};

/* The mode the controller runs, the refresh counted from its interrupt */
static int pxa988_lcd_read_mode(struct pxa988_lcd *lcd, int irq)
{
	struct device *dev = lcd->drm.dev;
	struct drm_display_mode *m = &lcd->mode;
	u32 active = readl(lcd->regs + LCD_SPU_V_H_ACTIVE);
	u32 total = readl(lcd->regs + LCD_SPUT_V_H_TOTAL);
	u32 ctrl = readl(lcd->regs + LCD_SPU_DMA_CTRL0);
	u32 ctrl1 = readl(lcd->regs + LCD_SPU_DMA_CTRL1);
	u32 src = readl(lcd->regs + LCD_SPU_GRA_HPXL_VLN);
	u32 pos = readl(lcd->regs + LCD_SPU_GRA_OVSA_HPXL_VLN);
	unsigned int frames;
	s64 span_us;
	int hz_x1000;

	if (!(ctrl & DMA_CTRL0_GRA_ENA) ||
	    FIELD_GET(DMA_CTRL0_GRA_FORMAT, ctrl) != DMA_CTRL0_GRA_FORMAT_RGBA888)
		return dev_err_probe(dev, -ENODEV,
				     "graphics layer not as the bootloader leaves it: DMA_CTRL0 %#x\n",
				     ctrl);
	/* a per pixel alpha would show an X8 frame with X = 0 as nothing */
	if (FIELD_GET(DMA_CTRL1_ALPHA_MODE, ctrl1) == DMA_CTRL1_ALPHA_MODE_GRA)
		return dev_err_probe(dev, -ENODEV,
				     "graphics layer blends by pixel alpha: DMA_CTRL1 %#x\n",
				     ctrl1);
	if (src != active || pos)
		return dev_err_probe(dev, -ENODEV,
				     "graphics layer %#x at %#x, not the whole %#x\n",
				     src, pos, active);

	m->hdisplay = active & 0xffff;
	m->vdisplay = active >> 16;
	m->htotal = total & 0xffff;
	m->vtotal = total >> 16;
	if (!m->hdisplay || !m->vdisplay || m->htotal < m->hdisplay || m->vtotal < m->vdisplay)
		return dev_err_probe(dev, -ENODEV, "timings active %#x total %#x\n",
				     active, total);
	/* no porch registers read: sync placed after the active area */
	m->hsync_start = m->hdisplay + 1;
	m->hsync_end = m->hsync_start + 1;
	m->vsync_start = m->vdisplay + 1;
	m->vsync_end = m->vsync_start + 1;

	/*
	 * Frames over the time between the first and the last end of frame,
	 * both stamped in the interrupt: counting over a sleep was a frame off
	 * either way, 2 Hz at this length.
	 */
	lcd->frames = 0;
	WRITE_ONCE(lcd->measuring, true);
	lcd_irq_enable(lcd, true);
	msleep(REFRESH_SAMPLE_MS);
	lcd_irq_enable(lcd, false);
	/* a handler already running on the other CPU still counts, not a vblank */
	synchronize_irq(irq);
	WRITE_ONCE(lcd->measuring, false);
	frames = lcd->frames;
	if (frames < 5)
		return dev_err_probe(dev, -ENODEV,
				     "%u end of frame interrupts in %d ms on IRQ %d\n",
				     frames, REFRESH_SAMPLE_MS, irq);
	span_us = ktime_us_delta(lcd->last_end, lcd->first_end);
	hz_x1000 = div64_s64((s64)(frames - 1) * 1000 * USEC_PER_SEC, span_us);

	m->clock = DIV_ROUND_CLOSEST_ULL((u64)m->htotal * m->vtotal * hz_x1000, 1000000);
	m->type = DRM_MODE_TYPE_DRIVER;
	drm_mode_set_name(m);
	dev_info(dev, "%ux%u, total %ux%u, %d.%03d Hz (%u frames in %lld us), scanning %#x\n",
		 m->hdisplay, m->vdisplay, m->htotal, m->vtotal, hz_x1000 / 1000,
		 hz_x1000 % 1000, frames - 1, span_us, lcd->scan_addr);
	return 0;
}

static int pxa988_lcd_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	enum drm_panel_orientation orientation;
	struct pxa988_lcd *lcd;
	struct drm_device *drm;
	struct resource *res;
	int irq, ret;
	u32 ena;

	lcd = devm_drm_dev_alloc(dev, &pxa988_lcd_driver, struct pxa988_lcd, drm);
	if (IS_ERR(lcd))
		return PTR_ERR(lcd);
	drm = &lcd->drm;
	spin_lock_init(&lcd->irq_lock);

	lcd->regs = devm_platform_get_and_ioremap_resource(pdev, 0, &res);
	if (IS_ERR(lcd->regs))
		return PTR_ERR(lcd->regs);
	irq = platform_get_irq(pdev, 0);
	if (irq < 0)
		return irq;
	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret)
		return ret;

	lcd->scan_addr = readl(lcd->regs + LCD_CFG_GRA_START_ADDR0);
	lcd->scan_pitch = readl(lcd->regs + LCD_CFG_GRA_PITCH);

	/*
	 * The handler takes the end of frame only and the line is level: any
	 * other source the bootloader left on would hold it ("nobody cared")
	 */
	ena = readl(lcd->regs + LCD_SPU_IRQ_ENA);
	if (ena)
		dev_info(dev, "interrupts %#x left on by the bootloader, now off\n", ena);
	writel(0, lcd->regs + LCD_SPU_IRQ_ENA);
	writel(0, lcd->regs + LCD_SPU_IRQ_ISR);
	ret = devm_request_irq(dev, irq, pxa988_lcd_irq, 0, dev_name(dev), lcd);
	if (ret)
		return ret;
	ret = pxa988_lcd_read_mode(lcd, irq);
	if (ret)
		return ret;
	lcd->scan_size = (size_t)lcd->mode.vdisplay * lcd->scan_pitch;
	lcd->scan_vaddr = devm_memremap(dev, lcd->scan_addr, lcd->scan_size, MEMREMAP_WC);
	if (IS_ERR(lcd->scan_vaddr))
		return dev_err_probe(dev, PTR_ERR(lcd->scan_vaddr),
				     "cannot map the bootloader's framebuffer at %#x\n",
				     lcd->scan_addr);

	ret = drmm_mode_config_init(drm);
	if (ret)
		return ret;
	drm->mode_config.min_width = lcd->mode.hdisplay;
	drm->mode_config.max_width = lcd->mode.hdisplay;
	drm->mode_config.min_height = lcd->mode.vdisplay;
	drm->mode_config.max_height = lcd->mode.vdisplay;
	drm->mode_config.preferred_depth = 24;
	drm->mode_config.funcs = &pxa988_lcd_mode_config_funcs;

	drm_connector_helper_add(&lcd->connector, &pxa988_lcd_connector_helper_funcs);
	ret = drm_connector_init(drm, &lcd->connector, &pxa988_lcd_connector_funcs,
				 DRM_MODE_CONNECTOR_DSI);
	if (ret)
		return ret;
	/* How the panel sits in the device, for the console and the compositors */
	ret = of_drm_get_panel_orientation(dev->of_node, &orientation);
	if (ret)
		return dev_err_probe(dev, ret, "invalid rotation\n");
	ret = drm_connector_set_panel_orientation(&lcd->connector, orientation);
	if (ret)
		return ret;
	ret = drm_simple_display_pipe_init(drm, &lcd->pipe, &pxa988_lcd_pipe_funcs,
					   pxa988_lcd_formats, ARRAY_SIZE(pxa988_lcd_formats),
					   NULL, &lcd->connector);
	if (ret)
		return ret;
	ret = drm_vblank_init(drm, 1);
	if (ret)
		return ret;
	drm_mode_config_reset(drm);

	/* simpledrm drove the bootloader's framebuffer until now */
	ret = aperture_remove_conflicting_devices(lcd->scan_addr, lcd->scan_size,
						  pxa988_lcd_driver.name);
	if (ret)
		return dev_err_probe(dev, ret, "simpledrm handover failed\n");

	platform_set_drvdata(pdev, drm);
	ret = drm_dev_register(drm, 0);
	if (ret)
		return ret;
	/*
	 * The console moves from simpledrm's framebuffer, gone with the handover,
	 * to one of ours; without it fbcon falls back to the dummy console and the
	 * screen keeps the last frame simpledrm drew
	 */
	drm_fbdev_dma_setup(drm, 32);
	return 0;
}

static int pxa988_lcd_remove(struct platform_device *pdev)
{
	struct drm_device *drm = platform_get_drvdata(pdev);

	drm_dev_unregister(drm);
	drm_atomic_helper_shutdown(drm);
	return 0;
}

static const struct of_device_id pxa988_lcd_of_match[] = {
	{ .compatible = "marvell,pxa988-lcd" },
	{ }
};
MODULE_DEVICE_TABLE(of, pxa988_lcd_of_match);

static struct platform_driver pxa988_lcd_platform_driver = {
	.driver = {
		.name = "pxa988-lcd",
		.of_match_table = pxa988_lcd_of_match,
	},
	.probe = pxa988_lcd_probe,
	.remove = pxa988_lcd_remove,
};
module_platform_driver(pxa988_lcd_platform_driver);

MODULE_DESCRIPTION("Marvell PXA988 LCD controller, graphics layer");
MODULE_LICENSE("GPL");
