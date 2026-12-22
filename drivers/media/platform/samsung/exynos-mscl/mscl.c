// SPDX-License-Identifier: GPL-2.0-only
/* Exynos 990 MSCL v5.2 V4L2 memory-to-memory driver. */

#include <linux/clk.h>
#include <linux/completion.h>
#include <linux/dma-mapping.h>
#include <linux/dma-fence.h>
#include <linux/file.h>
#include <linux/init.h>
#include <linux/interrupt.h>
#include <linux/iommu.h>
#include <linux/iopoll.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/sync_file.h>
#include <linux/workqueue.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-device.h>
#include <media/v4l2-ioctl.h>
#include <media/v4l2-mem2mem.h>
#include <media/videobuf2-dma-contig.h>

#include "mscl-coeffs.h"

#define MSCL_CFG              0x004
#define MSCL_IRQ_ENABLE       0x008
#define MSCL_IRQ_STATUS       0x00c
#define MSCL_SRC_FMT          0x010
#define MSCL_SRC_Y            0x014
#define MSCL_SRC_C            0x018
#define MSCL_SRC_STRIDE       0x01c
#define MSCL_SRC_POS          0x020
#define MSCL_SRC_SIZE         0x024
#define MSCL_SRC_C_POS        0x028
#define MSCL_DST_FMT          0x030
#define MSCL_DST_Y            0x034
#define MSCL_DST_C            0x038
#define MSCL_DST_STRIDE       0x03c
#define MSCL_DST_SIZE         0x040
#define MSCL_DST_POS          0x044
#define MSCL_H_RATIO          0x050
#define MSCL_V_RATIO          0x054
#define MSCL_ROTATION         0x058
#define MSCL_Y_HCOEF          0x060
#define MSCL_Y_VCOEF          0x0f0
#define MSCL_C_HCOEF          0x140
#define MSCL_C_VCOEF          0x1d0
#define MSCL_CSC_COEF         0x220
#define MSCL_VERSION          0x260
#define MSCL_CLOCK_REQUEST    0x2cc

#define MSCL_START            BIT(0)
#define MSCL_SOFT_RESET       BIT(1)
#define MSCL_IDLE             BIT(2)
#define MSCL_STOP_REQUEST     BIT(3)
#define MSCL_CSC_DST_OFFSET   BIT(9)
#define MSCL_CSC_SRC_OFFSET   BIT(10)
#define MSCL_SRAM_CG          BIT(28)
#define MSCL_CORE_BYPASS      BIT(29)
#define MSCL_FRAME_END        BIT(0)
#define MSCL_IRQ_MASK         0xe0ffffff
#define MSCL_CID_BASE         (V4L2_CTRL_CLASS_USER | 0x2000)
#define MSCL_CID_CSC_EQ       (MSCL_CID_BASE + 101)
#define MSCL_CID_CSC_RANGE    (MSCL_CID_BASE + 102)
#define MSCL_CID_PROTECTION   (MSCL_CID_BASE + 201)

/* Samsung's 4.19 V4L2 ABI uses request_fd's slot for the sync_file fd. */
#define MSCL_CAP_FENCES       0x20000000
#define MSCL_BUF_IN_FENCE     0x00200000
#define MSCL_BUF_OUT_FENCE    0x00400000
#define MSCL_FMT_NV12_P010    v4l2_fourcc('P', 'N', '1', '2')
#define MSCL_FMT_NV12M_P010   v4l2_fourcc('P', 'M', '1', '2')

struct mscl_format {
	u32 fourcc;
	u32 reg;
	u8 bytes;
	u8 planes;
	bool subsampled;
};

static const struct mscl_format mscl_formats[] = {
	{ V4L2_PIX_FMT_BGR32,  0x06, 4, 1, false },
	{ V4L2_PIX_FMT_RGB32,  0x6e, 4, 1, false },
	{ V4L2_PIX_FMT_RGB565, 0x04, 2, 1, false },
	{ V4L2_PIX_FMT_NV12,   0x00, 1, 1, true },
	{ V4L2_PIX_FMT_NV21,   0x10, 1, 1, true },
	{ V4L2_PIX_FMT_NV12M,  0x00, 1, 2, true },
	{ V4L2_PIX_FMT_NV21M,  0x10, 1, 2, true },
	{ V4L2_PIX_FMT_P010,   0xa0, 2, 1, true },
	{ MSCL_FMT_NV12_P010,  0xa0, 2, 1, true },
	{ MSCL_FMT_NV12M_P010, 0xa0, 2, 2, true },
};

struct mscl_frame {
	const struct mscl_format *format;
	struct v4l2_pix_format_mplane pix;
	struct v4l2_rect rect;
};

struct mscl_dev {
	struct device *dev;
	void __iomem *regs;
	struct clk_bulk_data *clocks;
	int nclocks;
	int irq;
	struct completion irq_complete;
	u32 irq_status;
	struct work_struct work;
	struct workqueue_struct *queue;
	struct mutex lock;
	struct v4l2_device v4l2;
	struct video_device video;
	struct v4l2_m2m_dev *m2m;
};

struct mscl_ctx {
	struct v4l2_fh fh;
	struct mscl_dev *mscl;
	struct mscl_frame output;
	struct mscl_frame capture;
	struct v4l2_ctrl_handler controls;
	struct v4l2_ctrl *rotate;
	struct v4l2_ctrl *hflip;
	struct v4l2_ctrl *vflip;
	struct v4l2_ctrl *csc_eq;
	struct v4l2_ctrl *csc_range;
};

struct mscl_buffer {
	struct v4l2_m2m_buffer m2m;
	struct dma_fence *in_fence;
	struct dma_fence *out_fence;
};

static DEFINE_SPINLOCK(mscl_fence_lock);

static const char *mscl_fence_name(struct dma_fence *fence)
{
	return "exynos-mscl";
}

static const struct dma_fence_ops mscl_fence_ops = {
	.get_driver_name = mscl_fence_name,
	.get_timeline_name = mscl_fence_name,
};

static struct mscl_ctx *mscl_context(struct file *file)
{
	return container_of(file_to_v4l2_fh(file), struct mscl_ctx, fh);
}

static struct mscl_buffer *mscl_vb(struct vb2_buffer *vb)
{
	return container_of(to_vb2_v4l2_buffer(vb), struct mscl_buffer, m2m.vb);
}

static struct mscl_frame *mscl_frame(struct mscl_ctx *ctx, enum v4l2_buf_type type)
{
	return V4L2_TYPE_IS_OUTPUT(type) ? &ctx->output : &ctx->capture;
}

static const struct mscl_format *mscl_find_format(u32 fourcc)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(mscl_formats); i++)
		if (mscl_formats[i].fourcc == fourcc)
			return &mscl_formats[i];

	return NULL;
}

static const struct mscl_format *
mscl_try_pix(struct v4l2_pix_format_mplane *pix, bool output)
{
	unsigned int min_size = output ? 16 : 4;
	const struct mscl_format *fmt = mscl_find_format(pix->pixelformat);
	unsigned int stride, size, plane;

	if (!fmt)
		fmt = &mscl_formats[0];

	pix->width = clamp_t(u32, pix->width, min_size, 8192);
	pix->height = clamp_t(u32, pix->height, min_size, 8192);
	if (fmt->subsampled) {
		pix->width = ALIGN(pix->width, 2);
		pix->height = ALIGN(pix->height, 2);
	}

	pix->field = V4L2_FIELD_NONE;
	pix->pixelformat = fmt->fourcc;
	pix->num_planes = fmt->planes;
	if (!pix->colorspace)
		pix->colorspace = fmt->subsampled ? V4L2_COLORSPACE_SMPTE170M :
						  V4L2_COLORSPACE_SRGB;

	stride = clamp_t(u32, pix->plane_fmt[0].bytesperline,
			 pix->width * fmt->bytes, 16384 * fmt->bytes);
	stride = ALIGN(stride, fmt->bytes * (fmt->subsampled ? 2 : 1));
	size = stride * pix->height;
	memset(pix->plane_fmt, 0, sizeof(pix->plane_fmt));
	for (plane = 0; plane < fmt->planes; plane++)
		pix->plane_fmt[plane].bytesperline = stride;
	pix->plane_fmt[0].sizeimage = size;
	if (fmt->planes == 2)
		pix->plane_fmt[1].sizeimage = size / 2;
	else if (fmt->subsampled)
		pix->plane_fmt[0].sizeimage += size / 2;

	return fmt;
}

static int mscl_querycap(struct file *file, void *fh, struct v4l2_capability *cap)
{
	strscpy(cap->driver, "exynos5-scaler", sizeof(cap->driver));
	strscpy(cap->card, "exynos5-scaler:m2m", sizeof(cap->card));
	cap->capabilities |= MSCL_CAP_FENCES;
	return 0;
}

static int mscl_enum_fmt(struct file *file, void *fh, struct v4l2_fmtdesc *desc)
{
	if (desc->index >= ARRAY_SIZE(mscl_formats))
		return -EINVAL;
	desc->pixelformat = mscl_formats[desc->index].fourcc;
	return 0;
}

static int mscl_try_fmt(struct file *file, void *fh, struct v4l2_format *fmt)
{
	mscl_try_pix(&fmt->fmt.pix_mp, V4L2_TYPE_IS_OUTPUT(fmt->type));
	return 0;
}

static int mscl_get_fmt(struct file *file, void *fh, struct v4l2_format *fmt)
{
	fmt->fmt.pix_mp = mscl_frame(mscl_context(file), fmt->type)->pix;
	return 0;
}

static void mscl_frame_set(struct mscl_frame *frame,
			   struct v4l2_pix_format_mplane pix, bool output)
{
	frame->format = mscl_try_pix(&pix, output);
	frame->pix = pix;
	frame->rect = (struct v4l2_rect) { .width = pix.width, .height = pix.height };
}

static int mscl_set_fmt(struct file *file, void *fh, struct v4l2_format *fmt)
{
	struct mscl_ctx *ctx = mscl_context(file);
	struct mscl_frame *frame = mscl_frame(ctx, fmt->type);

	if (vb2_is_busy(v4l2_m2m_get_vq(ctx->fh.m2m_ctx, fmt->type)))
		return -EBUSY;
	if (!mscl_find_format(fmt->fmt.pix_mp.pixelformat))
		return -EINVAL;

	mscl_frame_set(frame, fmt->fmt.pix_mp, V4L2_TYPE_IS_OUTPUT(fmt->type));
	fmt->fmt.pix_mp = frame->pix;
	return 0;
}

static int mscl_get_sel(struct file *file, void *fh, struct v4l2_selection *sel)
{
	struct mscl_frame *frame = mscl_frame(mscl_context(file), sel->type);

	switch (sel->target) {
	case V4L2_SEL_TGT_CROP:
	case V4L2_SEL_TGT_COMPOSE:
		sel->r = frame->rect;
		return 0;
	case V4L2_SEL_TGT_CROP_DEFAULT:
	case V4L2_SEL_TGT_CROP_BOUNDS:
	case V4L2_SEL_TGT_COMPOSE_DEFAULT:
	case V4L2_SEL_TGT_COMPOSE_BOUNDS:
		sel->r = (struct v4l2_rect) {
			.width = frame->pix.width, .height = frame->pix.height,
		};
		return 0;
	default:
		return -EINVAL;
	}
}

static int mscl_set_sel(struct file *file, void *fh, struct v4l2_selection *sel)
{
	struct mscl_ctx *ctx = mscl_context(file);
	struct mscl_frame *frame = mscl_frame(ctx, sel->type);
	struct v4l2_rect *r = &sel->r;
	bool output = V4L2_TYPE_IS_OUTPUT(sel->type);
	unsigned int min_size = output ? 16 : 4;

	if (sel->target != (output ? V4L2_SEL_TGT_CROP : V4L2_SEL_TGT_COMPOSE))
		return -EINVAL;
	if (vb2_is_streaming(v4l2_m2m_get_vq(ctx->fh.m2m_ctx,
			output ? V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE :
				 V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE)))
		return -EBUSY;

	if (r->left < 0 || r->top < 0 || r->width < min_size || r->height < min_size ||
	    r->width > frame->pix.width || r->height > frame->pix.height ||
	    r->left > frame->pix.width - r->width || r->top > frame->pix.height - r->height)
		return -EINVAL;
	if (frame->format->subsampled && ((r->left | r->top | r->width | r->height) & 1))
		return -EINVAL;

	frame->rect = *r;
	return 0;
}

static int mscl_queue_setup(struct vb2_queue *q, unsigned int *nbufs,
			    unsigned int *nplanes, unsigned int sizes[],
			    struct device *alloc_devs[])
{
	struct mscl_frame *frame = mscl_frame(vb2_get_drv_priv(q), q->type);
	unsigned int i;

	if (*nplanes) {
		if (*nplanes != frame->pix.num_planes)
			return -EINVAL;
		for (i = 0; i < *nplanes; i++)
			if (sizes[i] < frame->pix.plane_fmt[i].sizeimage)
				return -EINVAL;
		return 0;
	}

	*nplanes = frame->pix.num_planes;
	for (i = 0; i < *nplanes; i++)
		sizes[i] = frame->pix.plane_fmt[i].sizeimage;
	return 0;
}

static int mscl_buf_prepare(struct vb2_buffer *vb)
{
	struct mscl_frame *frame = mscl_frame(vb2_get_drv_priv(vb->vb2_queue), vb->type);
	unsigned int i;

	for (i = 0; i < frame->pix.num_planes; i++) {
		unsigned int size = frame->pix.plane_fmt[i].sizeimage;
		unsigned int offset = vb->planes[i].data_offset;
		dma_addr_t dma = vb2_dma_contig_plane_dma_addr(vb, i);

		if (offset > vb2_plane_size(vb, i) ||
		    size > vb2_plane_size(vb, i) - offset ||
		    dma > U32_MAX || (u64)dma + offset + size > BIT_ULL(32) ||
		    !IS_ALIGNED(dma + offset, frame->format->bytes))
			return -EINVAL;

		if (V4L2_TYPE_IS_OUTPUT(vb->type) &&
		    vb2_get_plane_payload(vb, i) < size + offset)
			return -EINVAL;

		if (!V4L2_TYPE_IS_OUTPUT(vb->type))
			vb2_set_plane_payload(vb, i, size + offset);
	}
	return 0;
}

static void mscl_buf_queue(struct vb2_buffer *vb)
{
	struct mscl_ctx *ctx = vb2_get_drv_priv(vb->vb2_queue);

	v4l2_m2m_buf_queue(ctx->fh.m2m_ctx, to_vb2_v4l2_buffer(vb));
}

static void mscl_complete_fences(struct vb2_buffer *vb, int status)
{
	struct mscl_buffer *buf = mscl_vb(vb);

	dma_fence_put(buf->in_fence);
	buf->in_fence = NULL;
	if (buf->out_fence) {
		if (status)
			dma_fence_set_error(buf->out_fence, status);
		dma_fence_signal(buf->out_fence);
		dma_fence_put(buf->out_fence);
		buf->out_fence = NULL;
	}
}

static void mscl_buf_cancel(struct vb2_buffer *vb)
{
	mscl_complete_fences(vb, -ECANCELED);
}

static int mscl_wait_input(struct vb2_buffer *vb)
{
	struct dma_fence *fence = mscl_vb(vb)->in_fence;
	long ret;

	if (!fence)
		return 0;
	ret = dma_fence_wait_timeout(fence, false, msecs_to_jiffies(500));
	if (ret <= 0)
		return ret ?: -ETIMEDOUT;
	return min(dma_fence_get_status(fence), 0);
}

static int mscl_qbuf(struct file *file, void *fh, struct v4l2_buffer *buf)
{
	struct v4l2_m2m_ctx *m2m = file_to_v4l2_fh(file)->m2m_ctx;
	struct vb2_queue *queue = v4l2_m2m_get_vq(m2m, buf->type);
	struct vb2_buffer *vb = vb2_get_buffer(queue, buf->index);
	unsigned int flags = buf->flags & (MSCL_BUF_IN_FENCE | MSCL_BUF_OUT_FENCE);
	struct sync_file *sync = NULL;
	struct mscl_buffer *mscl_buf;
	int fd = -1, ret;

	if (!flags)
		return v4l2_m2m_ioctl_qbuf(file, fh, buf);
	if (!vb || vb->state != VB2_BUF_STATE_DEQUEUED ||
	    (buf->flags & V4L2_BUF_FLAG_REQUEST_FD))
		return -EINVAL;
	mscl_buf = mscl_vb(vb);
	if (flags & MSCL_BUF_IN_FENCE) {
		mscl_buf->in_fence = sync_file_get_fence(buf->request_fd);
		if (!mscl_buf->in_fence)
			return -EINVAL;
	}
	if (flags & MSCL_BUF_OUT_FENCE) {
		fd = get_unused_fd_flags(O_CLOEXEC);
		if (fd < 0) {
			ret = fd;
			goto cancel;
		}
		mscl_buf->out_fence = kzalloc_obj(struct dma_fence);
		if (!mscl_buf->out_fence) {
			ret = -ENOMEM;
			goto cancel;
		}
		dma_fence_init(mscl_buf->out_fence, &mscl_fence_ops, &mscl_fence_lock,
			       dma_fence_context_alloc(1), 1);
		sync = sync_file_create(mscl_buf->out_fence);
		if (!sync) {
			ret = -ENOMEM;
			goto cancel;
		}
	}
	buf->flags &= ~flags;
	buf->request_fd = 0;
	ret = v4l2_m2m_ioctl_qbuf(file, fh, buf);
	if (ret)
		goto cancel;
	buf->flags |= flags;
	if (sync) {
		fd_install(fd, sync->file);
		buf->request_fd = fd;
	}
	return 0;

cancel:
	mscl_buf_cancel(vb);
	if (sync)
		fput(sync->file);
	if (fd >= 0)
		put_unused_fd(fd);
	return ret;
}

static void mscl_stop_streaming(struct vb2_queue *q)
{
	struct mscl_ctx *ctx = vb2_get_drv_priv(q);
	struct vb2_v4l2_buffer *vb;

	while ((vb = V4L2_TYPE_IS_OUTPUT(q->type) ?
		     v4l2_m2m_src_buf_remove(ctx->fh.m2m_ctx) :
		     v4l2_m2m_dst_buf_remove(ctx->fh.m2m_ctx))) {
		mscl_buf_cancel(&vb->vb2_buf);
		v4l2_m2m_buf_done(vb, VB2_BUF_STATE_ERROR);
	}
}

static const struct vb2_ops mscl_vb2_ops = {
	.queue_setup = mscl_queue_setup,
	.buf_prepare = mscl_buf_prepare,
	.buf_finish = mscl_buf_cancel,
	.buf_cleanup = mscl_buf_cancel,
	.buf_queue = mscl_buf_queue,
	.stop_streaming = mscl_stop_streaming,
};

static int mscl_init_queue(struct mscl_ctx *ctx, struct vb2_queue *q,
			   enum v4l2_buf_type type)
{
	q->type = type;
	q->io_modes = VB2_MMAP | VB2_DMABUF;
	q->drv_priv = ctx;
	q->buf_struct_size = sizeof(struct mscl_buffer);
	q->ops = &mscl_vb2_ops;
	q->mem_ops = &vb2_dma_contig_memops;
	q->timestamp_flags = V4L2_BUF_FLAG_TIMESTAMP_COPY;
	q->lock = &ctx->mscl->lock;
	q->dev = ctx->mscl->dev;

	return vb2_queue_init(q);
}

static int mscl_init_queues(void *priv, struct vb2_queue *output, struct vb2_queue *capture)
{
	int ret = mscl_init_queue(priv, output, V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE);

	return ret ?: mscl_init_queue(priv, capture, V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE);
}

static unsigned int mscl_filter(u32 ratio)
{
	static const u32 limit[] = { 1048576, 1198372, 1398101, 1677721, 2097152, 2796202 };
	unsigned int n;

	for (n = 0; n < ARRAY_SIZE(limit); n++)
		if (ratio <= limit[n])
			break;
	return n;
}

static void mscl_polyphase(void __iomem *regs, unsigned int base,
			   const u32 *coefficients, unsigned int taps)
{
	unsigned int phase, reg;

	for (phase = 0; phase < 9; phase++)
		for (reg = 0; reg < taps; reg++)
			writel(coefficients[phase * taps + taps - 1 - reg],
			       regs + base + (phase * taps + reg) * sizeof(u32));
}

static u32 mscl_csc(struct mscl_ctx *ctx, void __iomem *regs, bool src_yuv, bool dst_yuv)
{
	const u16 *coefficients = mscl_identity_coef[0];
	bool full = v4l2_ctrl_g_ctrl(ctx->csc_range);
	unsigned int i, index = full;
	u32 cfg = 0;

	switch (v4l2_ctrl_g_ctrl(ctx->csc_eq)) {
	case V4L2_COLORSPACE_REC709:
		index += 2;
		break;
	case V4L2_COLORSPACE_BT2020:
		index += 4;
		break;
	}
	if (src_yuv && !dst_yuv) {
		coefficients = mscl_yuv_to_rgb_coef[index];
		cfg = full ? 0 : MSCL_CSC_SRC_OFFSET;
	} else if (!src_yuv && dst_yuv) {
		coefficients = mscl_rgb_to_yuv_coef[index];
		cfg = full ? 0 : MSCL_CSC_DST_OFFSET;
	}
	for (i = 0; i < 9; i++)
		writel(coefficients[i], regs + MSCL_CSC_COEF + i * sizeof(u32));
	return cfg;
}

static void mscl_write_frame(void __iomem *regs, struct mscl_frame *frame,
			     struct vb2_buffer *vb, bool input)
{
	const struct mscl_format *fmt = frame->format;
	const struct v4l2_rect *r = &frame->rect;
	unsigned int stride = frame->pix.plane_fmt[0].bytesperline;
	dma_addr_t y = vb2_dma_contig_plane_dma_addr(vb, 0) + vb->planes[0].data_offset;
	dma_addr_t c = 0;
	u32 span = stride / fmt->bytes;
	unsigned int shift = fmt->subsampled;

	if (fmt->planes == 2)
		c = vb2_dma_contig_plane_dma_addr(vb, 1) + vb->planes[1].data_offset;
	else if (fmt->subsampled)
		c = y + stride * frame->pix.height;
	if (fmt->subsampled)
		span |= span << 16;

	writel(fmt->reg, regs + (input ? MSCL_SRC_FMT : MSCL_DST_FMT));
	writel(lower_32_bits(y), regs + (input ? MSCL_SRC_Y : MSCL_DST_Y));
	writel(lower_32_bits(c), regs + (input ? MSCL_SRC_C : MSCL_DST_C));
	writel(span, regs + (input ? MSCL_SRC_STRIDE : MSCL_DST_STRIDE));
	writel((r->width << 16) | r->height, regs + (input ? MSCL_SRC_SIZE : MSCL_DST_SIZE));
	if (input) {
		writel((r->left << 18) | (r->top << 2), regs + MSCL_SRC_POS);
		writel(((r->left >> shift) << 18) | ((r->top >> shift) << 2), regs + MSCL_SRC_C_POS);
	} else {
		writel((r->left << 16) | r->top, regs + MSCL_DST_POS);
	}
}

static irqreturn_t mscl_irq(int irq, void *data)
{
	struct mscl_dev *mscl = data;
	u32 status = readl(mscl->regs + MSCL_IRQ_STATUS);

	if (!status)
		return IRQ_NONE;
	writel(status, mscl->regs + MSCL_IRQ_STATUS);
	mscl->irq_status = status;
	complete(&mscl->irq_complete);
	return IRQ_HANDLED;
}

static int mscl_run(struct mscl_ctx *ctx, struct vb2_buffer *input, struct vb2_buffer *output)
{
	struct mscl_dev *mscl = ctx->mscl;
	void __iomem *regs = mscl->regs;
	const struct v4l2_rect *src = &ctx->output.rect;
	const struct v4l2_rect *dst = &ctx->capture.rect;
	bool src_yuv = ctx->output.format->subsampled;
	bool dst_yuv = ctx->capture.format->subsampled;
	u32 hor, ver, chroma_h, chroma_v, cfg, status;
	unsigned int rotation = v4l2_ctrl_g_ctrl(ctx->rotate);
	unsigned int w = src->width, h = src->height;
	int ret;

	if (rotation == 90 || rotation == 270)
		swap(w, h);
	hor = DIV_ROUND_CLOSEST_ULL((u64)w << 20, dst->width);
	ver = DIV_ROUND_CLOSEST_ULL((u64)h << 20, dst->height);
	if (hor < BIT(17) || ver < BIT(17) || hor > BIT(22) || ver > BIT(22))
		return -ERANGE;

	ret = pm_runtime_resume_and_get(mscl->dev);
	if (ret < 0)
		return ret;
	writel(1, regs + MSCL_CLOCK_REQUEST);
	writel(MSCL_SOFT_RESET, regs + MSCL_CFG);
	ret = readl_poll_timeout(regs + MSCL_CFG, status, !(status & MSCL_SOFT_RESET), 2, 10000);
	if (ret)
		goto power_down;

	mscl_write_frame(regs, &ctx->output, input, true);
	mscl_write_frame(regs, &ctx->capture, output, false);
	cfg = mscl_csc(ctx, regs, src_yuv, dst_yuv);
	chroma_h = (hor << dst_yuv) >> src_yuv;
	chroma_v = (ver << dst_yuv) >> src_yuv;
	writel(hor, regs + MSCL_H_RATIO);
	writel(ver, regs + MSCL_V_RATIO);
	mscl_polyphase(regs, MSCL_Y_HCOEF, &mscl_horizontal_coef[mscl_filter(hor)][0][0], 4);
	mscl_polyphase(regs, MSCL_C_HCOEF, &mscl_horizontal_coef[mscl_filter(chroma_h)][0][0], 4);
	mscl_polyphase(regs, MSCL_Y_VCOEF, &mscl_vertical_coef[mscl_filter(ver)][0][0], 2);
	mscl_polyphase(regs, MSCL_C_VCOEF, &mscl_vertical_coef[mscl_filter(chroma_v)][0][0], 2);

	rotation = (4 - rotation / 90) % 4;
	rotation |= v4l2_ctrl_g_ctrl(ctx->hflip) ? BIT(2) : 0;
	rotation |= v4l2_ctrl_g_ctrl(ctx->vflip) ? BIT(3) : 0;
	writel(rotation, regs + MSCL_ROTATION);

	reinit_completion(&mscl->irq_complete);
	writel(readl(regs + MSCL_IRQ_STATUS), regs + MSCL_IRQ_STATUS);
	enable_irq(mscl->irq);
	writel(MSCL_IRQ_MASK, regs + MSCL_IRQ_ENABLE);
	writel(cfg | MSCL_CORE_BYPASS | MSCL_SRAM_CG | MSCL_START, regs + MSCL_CFG);

	if (!wait_for_completion_timeout(&mscl->irq_complete, msecs_to_jiffies(300)))
		ret = -ETIMEDOUT;
	else if (mscl->irq_status != MSCL_FRAME_END)
		ret = -EIO;
	writel(0, regs + MSCL_IRQ_ENABLE);
	disable_irq(mscl->irq);

	if (ret) {
		writel(MSCL_STOP_REQUEST, regs + MSCL_CFG);
		if (readl_poll_timeout(regs + MSCL_CFG, status, status & MSCL_IDLE, 2, 10000))
			dev_warn_ratelimited(mscl->dev, "scaler failed to become idle\n");
		writel(MSCL_SOFT_RESET, regs + MSCL_CFG);
		readl(regs + MSCL_CFG);
		dev_warn_ratelimited(mscl->dev, "scaler job failed: %d\n", ret);
	}

power_down:
	writel(0, regs + MSCL_CLOCK_REQUEST);
	pm_runtime_put_sync(mscl->dev);
	return ret;
}

static void mscl_work(struct work_struct *work)
{
	struct mscl_dev *mscl = container_of(work, struct mscl_dev, work);
	struct mscl_ctx *ctx = v4l2_m2m_get_curr_priv(mscl->m2m);
	struct vb2_v4l2_buffer *src = v4l2_m2m_next_src_buf(ctx->fh.m2m_ctx);
	struct vb2_v4l2_buffer *dst = v4l2_m2m_next_dst_buf(ctx->fh.m2m_ctx);
	int ret;

	ret = mscl_wait_input(&src->vb2_buf);
	if (!ret)
		ret = mscl_wait_input(&dst->vb2_buf);
	if (!ret)
		ret = mscl_run(ctx, &src->vb2_buf, &dst->vb2_buf);
	mscl_complete_fences(&src->vb2_buf, ret);
	mscl_complete_fences(&dst->vb2_buf, ret);

	v4l2_m2m_buf_copy_metadata(src, dst);
	v4l2_m2m_buf_done_and_job_finish(mscl->m2m, ctx->fh.m2m_ctx,
					ret ? VB2_BUF_STATE_ERROR : VB2_BUF_STATE_DONE);
}

static void mscl_device_run(void *priv)
{
	struct mscl_ctx *ctx = priv;

	queue_work(ctx->mscl->queue, &ctx->mscl->work);
}

static const struct v4l2_m2m_ops mscl_m2m_ops = { .device_run = mscl_device_run };

static int mscl_set_ctrl(struct v4l2_ctrl *ctrl)
{
	if (ctrl->id == MSCL_CID_PROTECTION && ctrl->val)
		return -EOPNOTSUPP;
	return 0;
}

static const struct v4l2_ctrl_ops mscl_ctrl_ops = { .s_ctrl = mscl_set_ctrl };

static const struct v4l2_ctrl_config mscl_control_eq = {
	.ops = &mscl_ctrl_ops, .id = MSCL_CID_CSC_EQ, .name = "CSC equation",
	.type = V4L2_CTRL_TYPE_INTEGER, .min = 0, .max = V4L2_COLORSPACE_BT2020, .step = 1,
};

static const struct v4l2_ctrl_config mscl_control_range = {
	.ops = &mscl_ctrl_ops, .id = MSCL_CID_CSC_RANGE, .name = "CSC full range",
	.type = V4L2_CTRL_TYPE_BOOLEAN, .min = 0, .max = 1, .step = 1,
};

static const struct v4l2_ctrl_config mscl_control_protection = {
	.ops = &mscl_ctrl_ops, .id = MSCL_CID_PROTECTION, .name = "Content protection",
	.type = V4L2_CTRL_TYPE_BOOLEAN, .min = 0, .max = 1, .step = 1,
};

static int mscl_open(struct file *file)
{
	struct video_device *video = video_devdata(file);
	struct mscl_dev *mscl = video_get_drvdata(video);
	struct v4l2_pix_format_mplane defaults = { .width = 64, .height = 64 };
	struct mscl_ctx *ctx;
	int ret;

	if (video->num != 50)
		return -ENODEV;

	ctx = kzalloc_obj(*ctx);
	if (!ctx)
		return -ENOMEM;
	ctx->mscl = mscl;
	mscl_frame_set(&ctx->output, defaults, true);
	mscl_frame_set(&ctx->capture, defaults, false);

	v4l2_fh_init(&ctx->fh, video);
	v4l2_ctrl_handler_init(&ctx->controls, 6);
	ctx->rotate = v4l2_ctrl_new_std(&ctx->controls, &mscl_ctrl_ops, V4L2_CID_ROTATE, 0, 270, 90, 0);
	ctx->hflip = v4l2_ctrl_new_std(&ctx->controls, &mscl_ctrl_ops, V4L2_CID_HFLIP, 0, 1, 1, 0);
	ctx->vflip = v4l2_ctrl_new_std(&ctx->controls, &mscl_ctrl_ops, V4L2_CID_VFLIP, 0, 1, 1, 0);
	ctx->csc_eq = v4l2_ctrl_new_custom(&ctx->controls, &mscl_control_eq, NULL);
	ctx->csc_range = v4l2_ctrl_new_custom(&ctx->controls, &mscl_control_range, NULL);
	v4l2_ctrl_new_custom(&ctx->controls, &mscl_control_protection, NULL);
	ret = ctx->controls.error;
	if (ret)
		goto free_ctx;
	ctx->fh.ctrl_handler = &ctx->controls;
	ctx->fh.m2m_ctx = v4l2_m2m_ctx_init(mscl->m2m, ctx, mscl_init_queues);
	if (IS_ERR(ctx->fh.m2m_ctx)) {
		ret = PTR_ERR(ctx->fh.m2m_ctx);
		goto free_ctx;
	}
	v4l2_fh_add(&ctx->fh, file);
	return 0;

free_ctx:
	v4l2_ctrl_handler_free(&ctx->controls);
	v4l2_fh_exit(&ctx->fh);
	kfree(ctx);
	return ret;
}

static int mscl_release(struct file *file)
{
	struct mscl_ctx *ctx = mscl_context(file);

	v4l2_m2m_ctx_release(ctx->fh.m2m_ctx);
	v4l2_fh_del(&ctx->fh, file);
	v4l2_ctrl_handler_free(&ctx->controls);
	v4l2_fh_exit(&ctx->fh);
	kfree(ctx);
	return 0;
}

static const struct v4l2_file_operations mscl_fops = {
	.owner = THIS_MODULE,
	.open = mscl_open,
	.release = mscl_release,
	.poll = v4l2_m2m_fop_poll,
	.mmap = v4l2_m2m_fop_mmap,
	.unlocked_ioctl = video_ioctl2,
};

static const struct v4l2_ioctl_ops mscl_ioctls = {
	.vidioc_querycap = mscl_querycap,
	.vidioc_enum_fmt_vid_cap = mscl_enum_fmt,
	.vidioc_enum_fmt_vid_out = mscl_enum_fmt,
	.vidioc_try_fmt_vid_cap_mplane = mscl_try_fmt,
	.vidioc_try_fmt_vid_out_mplane = mscl_try_fmt,
	.vidioc_g_fmt_vid_cap_mplane = mscl_get_fmt,
	.vidioc_g_fmt_vid_out_mplane = mscl_get_fmt,
	.vidioc_s_fmt_vid_cap_mplane = mscl_set_fmt,
	.vidioc_s_fmt_vid_out_mplane = mscl_set_fmt,
	.vidioc_g_selection = mscl_get_sel,
	.vidioc_s_selection = mscl_set_sel,
	.vidioc_reqbufs = v4l2_m2m_ioctl_reqbufs,
	.vidioc_querybuf = v4l2_m2m_ioctl_querybuf,
	.vidioc_qbuf = mscl_qbuf,
	.vidioc_dqbuf = v4l2_m2m_ioctl_dqbuf,
	.vidioc_streamon = v4l2_m2m_ioctl_streamon,
	.vidioc_streamoff = v4l2_m2m_ioctl_streamoff,
};

static int mscl_runtime_resume(struct device *dev)
{
	struct mscl_dev *mscl = dev_get_drvdata(dev);
	bool trace_probe = initcall_debug && !mscl->m2m;
	int ret;

	if (trace_probe)
		dev_info(dev, "MSCL probe: enabling hardware clocks\n");
	ret = clk_bulk_prepare_enable(mscl->nclocks, mscl->clocks);
	if (trace_probe)
		dev_info(dev, "MSCL probe: clock enable returned %d\n", ret);
	return ret;
}

static int mscl_runtime_suspend(struct device *dev)
{
	struct mscl_dev *mscl = dev_get_drvdata(dev);

	clk_bulk_disable_unprepare(mscl->nclocks, mscl->clocks);
	return 0;
}

static int mscl_suspend(struct device *dev)
{
	struct mscl_dev *mscl = dev_get_drvdata(dev);
	int ret;

	v4l2_m2m_suspend(mscl->m2m);
	ret = pm_runtime_force_suspend(dev);
	if (ret)
		v4l2_m2m_resume(mscl->m2m);
	return ret;
}

static int mscl_resume(struct device *dev)
{
	struct mscl_dev *mscl = dev_get_drvdata(dev);
	int ret = pm_runtime_force_resume(dev);

	if (!ret)
		v4l2_m2m_resume(mscl->m2m);
	return ret;
}

static const struct dev_pm_ops mscl_pm = {
	RUNTIME_PM_OPS(mscl_runtime_suspend, mscl_runtime_resume, NULL)
	SYSTEM_SLEEP_PM_OPS(mscl_suspend, mscl_resume)
};

static void mscl_probe_step(struct device *dev, const char *step)
{
	if (initcall_debug)
		dev_info(dev, "MSCL probe: %s\n", step);
}

static int mscl_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct mscl_dev *mscl;
	struct video_device *video;
	u32 version;
	int ret;

	mscl_probe_step(dev, "driver entered");
	if (!device_iommu_mapped(dev))
		return dev_err_probe(dev, -ENODEV, "MSCL requires an attached SysMMU\n");

	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret)
		return ret;
	mscl = devm_kzalloc(dev, sizeof(*mscl), GFP_KERNEL);
	if (!mscl)
		return -ENOMEM;
	mscl->dev = dev;
	platform_set_drvdata(pdev, mscl);

	mscl_probe_step(dev, "mapping registers and acquiring clocks");
	mscl->regs = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(mscl->regs))
		return PTR_ERR(mscl->regs);
	mscl->nclocks = devm_clk_bulk_get_all(dev, &mscl->clocks);
	if (mscl->nclocks != 6)
		return dev_err_probe(dev, mscl->nclocks < 0 ? mscl->nclocks : -EINVAL,
				     "missing MSCL clocks\n");
	mscl_probe_step(dev, "registering IRQ");
	mscl->irq = platform_get_irq(pdev, 0);
	if (mscl->irq < 0)
		return mscl->irq;
	init_completion(&mscl->irq_complete);
	ret = devm_request_irq(dev, mscl->irq, mscl_irq, IRQF_NO_AUTOEN, dev_name(dev), mscl);
	if (ret)
		return ret;

	mscl_probe_step(dev, "enabling runtime PM");
	ret = devm_pm_runtime_enable(dev);
	if (ret)
		return ret;
	mscl_probe_step(dev, "resuming device");
	ret = pm_runtime_resume_and_get(dev);
	if (ret < 0)
		return ret;
	mscl_probe_step(dev, "setting MSCL_CLOCK_REQUEST at 0x2cc");
	writel(1, mscl->regs + MSCL_CLOCK_REQUEST);
	mscl_probe_step(dev, "reading MSCL_VERSION at 0x260");
	version = readl(mscl->regs + MSCL_VERSION);
	if (initcall_debug)
		dev_info(dev, "MSCL probe: version read returned %#x\n", version);
	mscl_probe_step(dev, "clearing MSCL_CLOCK_REQUEST");
	writel(0, mscl->regs + MSCL_CLOCK_REQUEST);
	mscl_probe_step(dev, "releasing runtime PM reference");
	pm_runtime_put_sync(dev);
	if (version != 0x05000100 && version != 0x05000000)
		return dev_err_probe(dev, -ENODEV, "unexpected MSCL version %#x\n", version);

	mscl_probe_step(dev, "initializing V4L2 and workqueue");
	mutex_init(&mscl->lock);
	INIT_WORK(&mscl->work, mscl_work);
	mscl->queue = alloc_ordered_workqueue("exynos-mscl", 0);
	if (!mscl->queue)
		return -ENOMEM;
	ret = v4l2_device_register(dev, &mscl->v4l2);
	if (ret)
		goto destroy_queue;
	mscl->m2m = v4l2_m2m_init(&mscl_m2m_ops);
	if (IS_ERR(mscl->m2m)) {
		ret = PTR_ERR(mscl->m2m);
		goto unregister_v4l2;
	}

	video = &mscl->video;
	strscpy(video->name, "exynos5-scaler:m2m", sizeof(video->name));
	video->fops = &mscl_fops;
	video->ioctl_ops = &mscl_ioctls;
	video->v4l2_dev = &mscl->v4l2;
	video->lock = &mscl->lock;
	video->vfl_dir = VFL_DIR_M2M;
	video->device_caps = V4L2_CAP_STREAMING | V4L2_CAP_VIDEO_M2M_MPLANE;
	video->release = video_device_release_empty;
	set_bit(V4L2_FL_QUIRK_INVERTED_CROP, &video->flags);
	video_set_drvdata(video, mscl);
	mscl_probe_step(dev, "registering /dev/video50");
	ret = video_register_device(video, VFL_TYPE_VIDEO, 50);
	if (ret)
		goto release_m2m;
	if (video->num != 50) {
		video_unregister_device(video);
		ret = -EBUSY;
		goto release_m2m;
	}
	dev_info(dev, "MSCL v5.2 on /dev/video50\n");
	return 0;

release_m2m:
	v4l2_m2m_release(mscl->m2m);
unregister_v4l2:
	v4l2_device_unregister(&mscl->v4l2);
destroy_queue:
	destroy_workqueue(mscl->queue);
	return ret;
}

static const struct of_device_id mscl_of_match[] = {
	{ .compatible = "samsung,exynos990-mscl" },
	{ }
};

static struct platform_driver mscl_driver = {
	.probe = mscl_probe,
	.driver = {
		.name = "exynos-mscl",
		.of_match_table = mscl_of_match,
		.pm = pm_ptr(&mscl_pm),
		.suppress_bind_attrs = true,
	},
};
builtin_platform_driver(mscl_driver);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Samsung Exynos 990 MSCL V4L2 scaler");
