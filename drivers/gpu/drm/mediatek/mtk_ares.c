// SPDX-License-Identifier: GPL-2.0-only
/* MT6893 command-mode KMS handoff for the Redmi K40 Gaming. */

#include <linux/backlight.h>
#include <linux/dma-mapping.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/platform_device.h>
#include <linux/regulator/consumer.h>
#include <linux/wait.h>

#include <drm/clients/drm_client_setup.h>
#include <drm/drm_atomic.h>
#include <drm/drm_atomic_helper.h>
#include <drm/drm_damage_helper.h>
#include <drm/drm_drv.h>
#include <drm/drm_fb_dma_helper.h>
#include <drm/drm_fbdev_dma.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_framebuffer.h>
#include <drm/drm_gem_dma_helper.h>
#include <drm/drm_gem_framebuffer_helper.h>
#include <drm/drm_probe_helper.h>
#include <drm/drm_simple_kms_helper.h>
#include <drm/drm_vblank.h>
#include <video/mipi_display.h>

#define OVL_SRC_CON		0x02c
#define OVL_L0_CON		0x030
#define OVL_L0_SIZE		0x038
#define OVL_L0_PITCH		0x044
#define OVL_L0_ADDR		0xf40
#define OVL_L0_ENABLE		BIT(0)
#define OVL_PITCH_MASK		GENMASK(15, 0)
#define OVL_ALPHA_ENABLE	BIT(8)

#define DSI_START		0x000
#define DSI_INTEN		0x008
#define DSI_INTSTA		0x00c
#define DSI_MODE_CTRL		0x014
#define DSI_TXRX_CTRL		0x018
#define DSI_PSCTRL		0x01c
#define DSI_SIZE_CON		0x038
#define DSI_CMDQ_SIZE		0x060
#define DSI_CMDQ0		0x200
#define DSI_CMDQ1		0x204
#define DSI_CMDQ_LONG_PACKET	BIT(1)
#define DSI_CMD_DONE		BIT(1)
#define DSI_TE_READY		BIT(2)
#define DSI_FRAME_DONE		BIT(4)
#define DSI_UNDERRUN		BIT(12)
#define DSI_BUSY		BIT(31)
#define DSI_MODE_MASK		GENMASK(1, 0)
#define DSI_PS_MASK		GENMASK(18, 0)
#define DSI_PS_DSC		(5 << 16)
#define DSI_PS_DCS_COMMAND	(0x2cU << 24)
#define DSI_TXRX_CMD_MODE	0x0001023c
#define DSI_WRITE_MEMORY_START	0x002c3909

#define MMSYS_TRIGGER		0x0f0
#define MMSYS_DITHER_MOUT	0xf50
#define MMSYS_DSI_SEL		0xf54
#define MMSYS_DSC_SOUT		0xf80
#define MMSYS_DITHER_TO_DSC	BIT(3)
#define MMSYS_DSI_FROM_DSC	3
#define MUTEX_EN		0x020
#define MUTEX_MOD0		0x030
#define MUTEX_MOD0_DSC		BIT(29)
#define DSC_CON			0x000
#define DSC_ENABLE		BIT(0)
#define DSC_UFOE_SEL		BIT(16)
#define DSC_PIC_W		0x018
#define DSC_PIC_H		0x01c
#define DSC_SLICE_W		0x020
#define DSC_SLICE_H		0x024
#define DSC_CHUNK_SIZE		0x028
#define DSC_BUF_SIZE		0x02c
#define DSC_MODE		0x030
#define DSC_CFG			0x034
#define DSC_PAD			0x038
#define DSC_ENC_WIDTH		0x03c
#define DSC_OBUF		0x070
#define DSC_PPS0		0x080
#define DSC_SHADOW		0x200
#define DSC_FORCE_COMMIT	BIT(0)
#define DSC_BYPASS_SHADOW	BIT(1)
#define DSC_VERSION_1_1		BIT(5)

#define ARES_WIDTH		1080
#define ARES_HEIGHT		2400
#define ARES_SLICE_HEIGHT	40
#define ARES_LK_PITCH		4352
#define ARES_POLL_US		100
#define ARES_TIMEOUT_US		40000
#define ARES_MAX_BRIGHTNESS	2047

struct mtk_ares {
	struct drm_device drm;
	struct drm_connector connector;
	struct drm_simple_display_pipe pipe;
	void __iomem *ovl;
	void __iomem *dsi;
	void __iomem *mmsys;
	void __iomem *mutex;
	void __iomem *dsc;
	u32 lk_addr;
	u32 lk_layer_con;
	struct drm_framebuffer *scanout;
	wait_queue_head_t te_wait;
	atomic_t te_count;
	struct mutex dsi_lock;
	int brightness;
	bool panel_blanked;
};

static const struct drm_display_mode ares_mode = {
	DRM_MODE("1080x2400", DRM_MODE_TYPE_DRIVER | DRM_MODE_TYPE_PREFERRED,
		 167670, ARES_WIDTH, 1120, 1130, 1150, 0,
		 ARES_HEIGHT, 2420, 2422, 2430, 0, 0),
	.width_mm = 70,
	.height_mm = 152,
};

/* MT6893 encoder PPS words from the ares LK readback, DSC 1.1 at 8 bpp. */
static const u32 ares_dsc_pps[] = {
	0x000c8089, 0x031c0200, 0x052d0020, 0x000c000f,
	0x01460277, 0x10f01800, 0x20000c03, 0x330b0b06,
	0x382a1c0e, 0x69625446, 0x7b797770, 0x00007e7d,
	0x00800880, 0xf8c100a1, 0xe8e3f0e3, 0xe103e0e3,
	0xd943e123, 0xd185d965, 0xd1a7d1a5, 0x0000d1ed,
};

static int mtk_ares_configure_dsc(struct mtk_ares *ares)
{
	void __iomem *dsc = ares->dsc;
	u32 group_width = (ARES_WIDTH / 3 - 1) << 16 | ARES_WIDTH;
	u32 status;
	unsigned int i;
	int ret;

	ret = readl_poll_timeout(ares->dsi + DSI_INTSTA, status,
				 !(status & DSI_BUSY), ARES_POLL_US, ARES_TIMEOUT_US);
	if (ret)
		return ret;

	/* No video stream is running in command mode. Configure between bursts. */
	writel(DSC_UFOE_SEL, dsc + DSC_CON);
	writel(DSC_VERSION_1_1 | DSC_BYPASS_SHADOW, dsc + DSC_SHADOW);
	writel(group_width, dsc + DSC_PIC_W);
	writel((ARES_HEIGHT - 1) << 16 | (ARES_HEIGHT - 1), dsc + DSC_PIC_H);
	writel(group_width, dsc + DSC_SLICE_W);
	writel((ARES_HEIGHT / ARES_SLICE_HEIGHT - 1) << 16 | (ARES_SLICE_HEIGHT - 1),
	       dsc + DSC_SLICE_H);
	writel(ARES_WIDTH, dsc + DSC_CHUNK_SIZE);
	writel(ARES_WIDTH * ARES_SLICE_HEIGHT, dsc + DSC_BUF_SIZE);
	/* One slice, four-line initial delay, as used for ares command mode. */
	writel(0x10400, dsc + DSC_MODE);
	writel(0x22, dsc + DSC_CFG);
	writel(0, dsc + DSC_PAD);
	writel(0, dsc + DSC_ENC_WIDTH);
	writel(0x55d, dsc + DSC_OBUF);
	for (i = 0; i < ARRAY_SIZE(ares_dsc_pps); i++)
		writel(ares_dsc_pps[i], dsc + DSC_PPS0 + i * sizeof(u32));
	writel(DSC_VERSION_1_1 | DSC_BYPASS_SHADOW | DSC_FORCE_COMMIT, dsc + DSC_SHADOW);
	writel(DSC_UFOE_SEL | DSC_ENABLE, dsc + DSC_CON);

	for (i = 0; i < ARRAY_SIZE(ares_dsc_pps); i++) {
		if (readl(dsc + DSC_PPS0 + i * sizeof(u32)) != ares_dsc_pps[i])
			return -EIO;
	}

	/* Keep the upstream DDP route and connect its DITHER output via DSC. */
	writel(MMSYS_DITHER_TO_DSC, ares->mmsys + MMSYS_DITHER_MOUT);
	writel(MMSYS_DSI_FROM_DSC, ares->mmsys + MMSYS_DSI_SEL);
	writel(1, ares->mmsys + MMSYS_DSC_SOUT);
	writel(readl(ares->mutex + MUTEX_MOD0) | MUTEX_MOD0_DSC, ares->mutex + MUTEX_MOD0);

	writel(0, ares->dsi + DSI_MODE_CTRL);
	writel(DSI_TXRX_CMD_MODE, ares->dsi + DSI_TXRX_CTRL);
	writel(DSI_PS_DCS_COMMAND | DSI_PS_DSC | ARES_WIDTH, ares->dsi + DSI_PSCTRL);
	writel(ARES_HEIGHT << 16 | ARES_WIDTH / 3, ares->dsi + DSI_SIZE_CON);

	dev_info(ares->drm.dev, "Programmed DSC 1.1, one %ux%u slice at 8 bpp\n",
		 ARES_WIDTH, ARES_SLICE_HEIGHT);
	return 0;
}

static int mtk_ares_get_modes(struct drm_connector *connector)
{
	struct drm_display_mode *mode = drm_mode_duplicate(connector->dev, &ares_mode);

	if (!mode)
		return 0;
	connector->display_info.width_mm = mode->width_mm;
	connector->display_info.height_mm = mode->height_mm;
	drm_mode_probed_add(connector, mode);
	return 1;
}

static const struct drm_connector_helper_funcs mtk_ares_connector_helpers = {
	.get_modes = mtk_ares_get_modes,
};

static const struct drm_connector_funcs mtk_ares_connector_funcs = {
	.fill_modes = drm_helper_probe_single_connector_modes,
	.destroy = drm_connector_cleanup,
	.reset = drm_atomic_helper_connector_reset,
	.atomic_duplicate_state = drm_atomic_helper_connector_duplicate_state,
	.atomic_destroy_state = drm_atomic_helper_connector_destroy_state,
};

static enum drm_mode_status mtk_ares_mode_valid(struct drm_simple_display_pipe *pipe,
						const struct drm_display_mode *mode)
{
	return drm_mode_equal(mode, &ares_mode) ? MODE_OK : MODE_BAD;
}

static int mtk_ares_plane_check(struct drm_simple_display_pipe *pipe,
				struct drm_plane_state *plane_state,
				struct drm_crtc_state *crtc_state)
{
	const struct drm_framebuffer *fb = plane_state->fb;

	if (fb->pitches[0] > OVL_PITCH_MASK || !IS_ALIGNED(fb->pitches[0], 16) ||
	    !IS_ALIGNED(plane_state->src_x | plane_state->src_y, 1 << 16) ||
	    !IS_ALIGNED(drm_fb_dma_get_gem_addr(plane_state->fb, plane_state, 0), 16))
		return -EINVAL;

	return 0;
}

static irqreturn_t mtk_ares_dsi_irq(int irq, void *data)
{
	struct mtk_ares *ares = data;
	u32 pending = readl(ares->dsi + DSI_INTSTA) & readl(ares->dsi + DSI_INTEN);

	if (!(pending & DSI_TE_READY))
		return IRQ_NONE;
	writel(~(u32)DSI_TE_READY, ares->dsi + DSI_INTSTA);
	drm_crtc_handle_vblank(&ares->pipe.crtc);
	atomic_inc(&ares->te_count);
	wake_up(&ares->te_wait);
	return IRQ_HANDLED;
}

static int mtk_ares_enable_vblank(struct drm_simple_display_pipe *pipe)
{
	struct mtk_ares *ares = container_of(pipe, struct mtk_ares, pipe);

	writel(~(u32)DSI_TE_READY, ares->dsi + DSI_INTSTA);
	writel(DSI_TE_READY, ares->dsi + DSI_INTEN);
	return 0;
}

static void mtk_ares_disable_vblank(struct drm_simple_display_pipe *pipe)
{
	struct mtk_ares *ares = container_of(pipe, struct mtk_ares, pipe);

	writel(0, ares->dsi + DSI_INTEN);
}

static void mtk_ares_dsi_start(struct mtk_ares *ares, u32 instruction, u32 words)
{
	writel(instruction, ares->dsi + DSI_CMDQ0);
	writel(words, ares->dsi + DSI_CMDQ_SIZE);
	writel(0, ares->dsi + DSI_START);
	writel(1, ares->dsi + DSI_START);
}

static int mtk_ares_write_brightness(struct mtk_ares *ares, unsigned int level)
{
	u32 status;
	int ret;

	ret = readl_poll_timeout(ares->dsi + DSI_INTSTA, status,
				 !(status & DSI_BUSY), ARES_POLL_US, ARES_TIMEOUT_US);
	if (ret)
		return ret;

	/* The k10_42_02_0a panel takes DCS 0x51 followed by a big-endian level. */
	writel(MIPI_DCS_SET_DISPLAY_BRIGHTNESS | (level >> 8) << 8 |
	       (level & 0xff) << 16, ares->dsi + DSI_CMDQ1);
	writel(~(u32)DSI_CMD_DONE, ares->dsi + DSI_INTSTA);
	mtk_ares_dsi_start(ares, 3 << 16 | MIPI_DSI_DCS_LONG_WRITE << 8 |
			   DSI_CMDQ_LONG_PACKET, 2);
	return readl_poll_timeout(ares->dsi + DSI_INTSTA, status,
				  (status & DSI_CMD_DONE) && !(status & DSI_BUSY),
				  ARES_POLL_US, ARES_TIMEOUT_US);
}

static int mtk_ares_backlight_update(struct backlight_device *backlight)
{
	struct mtk_ares *ares = bl_get_data(backlight);
	int level = backlight_get_brightness(backlight);
	int ret = 0;

	mutex_lock(&ares->dsi_lock);
	if (!ares->panel_blanked)
		ret = mtk_ares_write_brightness(ares, level);
	if (!ret)
		ares->brightness = level;
	mutex_unlock(&ares->dsi_lock);
	return ret;
}

static const struct backlight_ops mtk_ares_backlight_ops = {
	.update_status = mtk_ares_backlight_update,
};

static void mtk_ares_panel_blank(struct mtk_ares *ares, bool blank)
{
	u32 cmd = blank ? MIPI_DCS_SET_DISPLAY_OFF : MIPI_DCS_SET_DISPLAY_ON;
	u32 status;
	int ret;

	if (blank == ares->panel_blanked)
		return;
	ret = readl_poll_timeout(ares->dsi + DSI_INTSTA, status,
				 !(status & DSI_BUSY), ARES_POLL_US, ARES_TIMEOUT_US);
	if (ret)
		goto timeout;

	/* Low-power DCS short write (channel 0, no parameter). */
	writel(~(u32)DSI_CMD_DONE, ares->dsi + DSI_INTSTA);
	mtk_ares_dsi_start(ares, cmd << 16 | MIPI_DSI_DCS_SHORT_WRITE << 8, 1);
	ret = readl_poll_timeout(ares->dsi + DSI_INTSTA, status,
				 (status & DSI_CMD_DONE) && !(status & DSI_BUSY),
				 ARES_POLL_US, ARES_TIMEOUT_US);
	if (ret)
		goto timeout;

	ares->panel_blanked = blank;
	if (!blank && ares->brightness >= 0 &&
	    mtk_ares_write_brightness(ares, ares->brightness))
		dev_warn_ratelimited(ares->drm.dev, "Could not restore panel brightness\n");
	dev_dbg(ares->drm.dev, "Panel DCS %#x completed\n", cmd);
	return;

timeout:
	dev_warn_ratelimited(ares->drm.dev, "Panel DCS %#x timed out (status %#x)\n",
			     cmd, status);
}

static void mtk_ares_update(struct drm_simple_display_pipe *pipe,
			    struct drm_plane_state *old_state)
{
	struct mtk_ares *ares = container_of(pipe, struct mtk_ares, pipe);
	struct drm_plane_state *state = pipe->plane.state;
	struct drm_framebuffer *fb = state->fb;
	u32 status;
	int ret, te;

	if (!state->visible)
		return;

	ret = readl_poll_timeout(ares->dsi + DSI_INTSTA, status,
				 !(status & DSI_BUSY), ARES_POLL_US, ARES_TIMEOUT_US);
	if (ret)
		goto timeout;

	ret = drm_crtc_vblank_get(&pipe->crtc);
	if (ret) {
		dev_warn_ratelimited(ares->drm.dev, "Cannot enable panel TE: %d\n", ret);
		return;
	}
	te = atomic_read(&ares->te_count);
	ret = wait_event_timeout(ares->te_wait, atomic_read(&ares->te_count) != te,
				 usecs_to_jiffies(ARES_TIMEOUT_US));
	drm_crtc_vblank_put(&pipe->crtc);
	if (!ret) {
		status = readl(ares->dsi + DSI_INTSTA);
		goto timeout;
	}
	writel(~(u32)(DSI_FRAME_DONE | DSI_UNDERRUN), ares->dsi + DSI_INTSTA);

	/* The previous burst is idle; retain the new buffer until scanout stops. */
	if (ares->scanout != fb) {
		drm_framebuffer_get(fb);
		if (ares->scanout)
			drm_framebuffer_put(ares->scanout);
		ares->scanout = fb;
	}
	dma_wmb();
	writel(ares->lk_layer_con & ~OVL_ALPHA_ENABLE, ares->ovl + OVL_L0_CON);
	writel(fb->pitches[0], ares->ovl + OVL_L0_PITCH);
	writel(drm_fb_dma_get_gem_addr(fb, state, 0), ares->ovl + OVL_L0_ADDR);

	/* Follow the vendor trigger loop: TE, mutex, DCS 0x2c, frame done. */
	writel(1, ares->mutex + MUTEX_EN);
	writel(readl(ares->mmsys + MMSYS_TRIGGER) | BIT(0), ares->mmsys + MMSYS_TRIGGER);
	mtk_ares_dsi_start(ares, DSI_WRITE_MEMORY_START, 1);

	ret = readl_poll_timeout(ares->dsi + DSI_INTSTA, status,
				 (status & DSI_FRAME_DONE) && !(status & DSI_BUSY),
				 ARES_POLL_US, ARES_TIMEOUT_US);
	if (ret)
		goto timeout;
	if (status & DSI_UNDERRUN)
		dev_warn_ratelimited(ares->drm.dev, "DSI FIFO underrun\n");
	return;

timeout:
	dev_warn_ratelimited(ares->drm.dev, "DSI update timed out (status %#x)\n", status);
}

static void mtk_ares_enable(struct drm_simple_display_pipe *pipe,
			    struct drm_crtc_state *crtc_state,
			    struct drm_plane_state *plane_state)
{
	struct mtk_ares *ares = container_of(pipe, struct mtk_ares, pipe);

	mtk_ares_panel_blank(ares, false);
	drm_crtc_vblank_on(&pipe->crtc);
}

static void mtk_ares_disable(struct drm_simple_display_pipe *pipe)
{
	struct mtk_ares *ares = container_of(pipe, struct mtk_ares, pipe);
	u32 status;

	drm_crtc_vblank_off(&pipe->crtc);
	mtk_ares_panel_blank(ares, true);
	if (!ares->scanout)
		return;
	if (readl_poll_timeout(ares->dsi + DSI_INTSTA, status,
			       !(status & DSI_BUSY), ARES_POLL_US, ARES_TIMEOUT_US)) {
		dev_warn(ares->drm.dev, "DSI still busy on disable (status %#x)\n", status);
		return;
	}

	/* Keep the pipeline idle, with no pending reads from the Linux buffer. */
	writel(ares->lk_layer_con, ares->ovl + OVL_L0_CON);
	writel(ARES_LK_PITCH, ares->ovl + OVL_L0_PITCH);
	writel(ares->lk_addr, ares->ovl + OVL_L0_ADDR);
	readl(ares->ovl + OVL_L0_ADDR);
	drm_framebuffer_put(ares->scanout);
	ares->scanout = NULL;
}

static const struct drm_simple_display_pipe_funcs mtk_ares_pipe_funcs = {
	.mode_valid = mtk_ares_mode_valid,
	.enable = mtk_ares_enable,
	.disable = mtk_ares_disable,
	.check = mtk_ares_plane_check,
	.update = mtk_ares_update,
	.enable_vblank = mtk_ares_enable_vblank,
	.disable_vblank = mtk_ares_disable_vblank,
};

static const struct drm_mode_config_funcs mtk_ares_mode_config_funcs = {
	.fb_create = drm_gem_fb_create_with_dirty,
	.atomic_check = drm_atomic_helper_check,
	.atomic_commit = drm_atomic_helper_commit,
};

static void mtk_ares_commit_tail(struct drm_atomic_commit *commit)
{
	struct drm_device *drm = commit->dev;
	struct mtk_ares *ares = container_of(drm, struct mtk_ares, drm);
	struct drm_crtc_state *state;
	struct drm_crtc *crtc;
	unsigned long flags;
	int i;

	mutex_lock(&ares->dsi_lock);
	drm_atomic_helper_commit_modeset_disables(drm, commit);
	drm_atomic_helper_commit_modeset_enables(drm, commit);
	drm_atomic_helper_commit_planes(drm, commit, DRM_PLANE_COMMIT_ACTIVE_ONLY);
	mutex_unlock(&ares->dsi_lock);

	/* update() waits for the DSI burst to finish before completing the flip. */
	for_each_new_crtc_in_state(commit, crtc, state, i) {
		spin_lock_irqsave(&drm->event_lock, flags);
		if (state->event) {
			drm_crtc_send_vblank_event(crtc, state->event);
			state->event = NULL;
		}
		spin_unlock_irqrestore(&drm->event_lock, flags);
	}

	drm_atomic_helper_commit_hw_done(commit);
	drm_atomic_helper_cleanup_planes(drm, commit);
}

static const struct drm_mode_config_helper_funcs mtk_ares_commit_helpers = {
	.atomic_commit_tail = mtk_ares_commit_tail,
};

DEFINE_DRM_GEM_DMA_FOPS(mtk_ares_fops);

static const struct drm_driver mtk_ares_drm_driver = {
	.driver_features = DRIVER_GEM | DRIVER_MODESET | DRIVER_ATOMIC,
	.fops = &mtk_ares_fops,
	DRM_GEM_DMA_DRIVER_OPS,
	DRM_FBDEV_DMA_DRIVER_OPS,
	.name = "mtk-ares",
	.desc = "MT6893 ares command-mode KMS",
	.major = 1,
};

static int mtk_ares_map_pipeline(struct platform_device *pdev, struct mtk_ares *ares)
{
	struct resource *lk_fb;

	ares->ovl = devm_platform_ioremap_resource_byname(pdev, "ovl");
	if (IS_ERR(ares->ovl))
		return PTR_ERR(ares->ovl);
	ares->dsi = devm_platform_ioremap_resource_byname(pdev, "dsi");
	if (IS_ERR(ares->dsi))
		return PTR_ERR(ares->dsi);
	ares->mmsys = devm_platform_ioremap_resource_byname(pdev, "mmsys");
	if (IS_ERR(ares->mmsys))
		return PTR_ERR(ares->mmsys);
	ares->mutex = devm_platform_ioremap_resource_byname(pdev, "mutex");
	if (IS_ERR(ares->mutex))
		return PTR_ERR(ares->mutex);
	ares->dsc = devm_platform_ioremap_resource_byname(pdev, "dsc");
	if (IS_ERR(ares->dsc))
		return PTR_ERR(ares->dsc);

	lk_fb = platform_get_resource_byname(pdev, IORESOURCE_MEM, "framebuffer");
	if (!lk_fb || upper_32_bits(lk_fb->start) ||
	    resource_size(lk_fb) != ARES_LK_PITCH * ARES_HEIGHT)
		return -EINVAL;

	ares->lk_addr = readl(ares->ovl + OVL_L0_ADDR);
	ares->lk_layer_con = readl(ares->ovl + OVL_L0_CON);
	if ((readl(ares->dsi + DSI_MODE_CTRL) & DSI_MODE_MASK) ||
	    (readl(ares->dsi + DSI_PSCTRL) & DSI_PS_MASK) != (DSI_PS_DSC | ARES_WIDTH) ||
	    !(readl(ares->dsc + DSC_CON) & DSC_ENABLE) ||
	    (readl(ares->dsc + DSC_SLICE_W) & 0xffff) != ARES_WIDTH ||
	    (readl(ares->dsc + DSC_SLICE_H) & 0xffff) != ARES_SLICE_HEIGHT - 1 ||
	    !(readl(ares->ovl + OVL_SRC_CON) & OVL_L0_ENABLE) ||
	    readl(ares->ovl + OVL_L0_SIZE) != (ARES_HEIGHT << 16 | ARES_WIDTH) ||
	    (readl(ares->ovl + OVL_L0_PITCH) & OVL_PITCH_MASK) != ARES_LK_PITCH ||
	    ares->lk_addr != lk_fb->start)
		return dev_err_probe(&pdev->dev, -ENODEV, "LK command-mode DSC path is not ready\n");

	return 0;
}

static int mtk_ares_probe(struct platform_device *pdev)
{
	static const char * const supplies[] = { "vddi", "dvdd", "vci" };
	static const u32 formats[] = { DRM_FORMAT_XRGB8888 };
	struct device *dev = &pdev->dev;
	struct backlight_properties backlight_props = {
		.type = BACKLIGHT_RAW,
		.max_brightness = ARES_MAX_BRIGHTNESS,
		.brightness = 1023,
	};
	struct backlight_device *backlight;
	struct mtk_ares *ares;
	struct drm_device *drm;
	int irq, ret;

	ares = devm_drm_dev_alloc(dev, &mtk_ares_drm_driver, struct mtk_ares, drm);
	if (IS_ERR(ares))
		return PTR_ERR(ares);
	drm = &ares->drm;

	ret = devm_regulator_bulk_get_enable(dev, ARRAY_SIZE(supplies), supplies);
	if (ret)
		return dev_err_probe(dev, ret, "Failed to hold panel supplies\n");
	ret = mtk_ares_map_pipeline(pdev, ares);
	if (ret)
		return ret;
	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret)
		return ret;

	ret = drmm_mode_config_init(drm);
	if (ret)
		return ret;
	drm->mode_config.min_width = ares_mode.hdisplay;
	drm->mode_config.min_height = ares_mode.vdisplay;
	drm->mode_config.max_width = ares_mode.hdisplay;
	drm->mode_config.max_height = ares_mode.vdisplay;
	drm->mode_config.funcs = &mtk_ares_mode_config_funcs;
	drm->mode_config.helper_private = &mtk_ares_commit_helpers;

	ret = drm_connector_init(drm, &ares->connector, &mtk_ares_connector_funcs,
				 DRM_MODE_CONNECTOR_DSI);
	if (ret)
		return ret;
	drm_connector_helper_add(&ares->connector, &mtk_ares_connector_helpers);
	ret = drm_simple_display_pipe_init(drm, &ares->pipe, &mtk_ares_pipe_funcs,
					   formats, ARRAY_SIZE(formats), NULL, &ares->connector);
	if (ret)
		return ret;
	drm_plane_enable_fb_damage_clips(&ares->pipe.plane);
	drm_mode_config_reset(drm);
	ret = drm_vblank_init(drm, 1);
	if (ret)
		return ret;
	drm_crtc_vblank_off(&ares->pipe.crtc);
	init_waitqueue_head(&ares->te_wait);
	atomic_set(&ares->te_count, 0);
	mutex_init(&ares->dsi_lock);
	/* Keep the LK level until userspace sets the first brightness. */
	ares->brightness = -1;
	irq = platform_get_irq(pdev, 0);
	if (irq < 0)
		return irq;
	writel(0, ares->dsi + DSI_INTEN);
	ret = devm_request_irq(dev, irq, mtk_ares_dsi_irq, 0, dev_name(dev), ares);
	if (ret)
		return dev_err_probe(dev, ret, "Failed to request DSI TE IRQ\n");
	ret = mtk_ares_configure_dsc(ares);
	if (ret)
		return dev_err_probe(dev, ret, "Failed to configure DSC encoder\n");
	backlight = devm_backlight_device_register(dev, "ares-panel", dev, ares,
						   &mtk_ares_backlight_ops, &backlight_props);
	if (IS_ERR(backlight))
		return dev_err_probe(dev, PTR_ERR(backlight), "Failed to register panel brightness\n");
	platform_set_drvdata(pdev, drm);
	ret = drm_dev_register(drm, 0);
	if (ret)
		return ret;
	drm_client_setup_with_fourcc(drm, DRM_FORMAT_XRGB8888);

	return 0;
}

static void mtk_ares_shutdown(struct platform_device *pdev)
{
	drm_atomic_helper_shutdown(platform_get_drvdata(pdev));
}

static const struct of_device_id mtk_ares_of_match[] = {
	{ .compatible = "xiaomi,ares-lk-display" },
	{ }
};

static struct platform_driver mtk_ares_platform_driver = {
	.probe = mtk_ares_probe,
	.shutdown = mtk_ares_shutdown,
	.driver = {
		.name = "mtk-ares-display",
		.of_match_table = mtk_ares_of_match,
		.suppress_bind_attrs = true,
	},
};
builtin_platform_driver(mtk_ares_platform_driver);
