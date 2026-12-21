// SPDX-License-Identifier: GPL-2.0-only
/* Non-protected Samsung Exynos 990 G2D command-queue interface. */
#include <linux/clk.h>
#include <linux/compat.h>
#include <linux/completion.h>
#include <linux/dma-buf.h>
#include <linux/dma-fence.h>
#include <linux/dma-mapping.h>
#include <linux/dma-resv.h>
#include <linux/file.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/iommu.h>
#include <linux/iopoll.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/slab.h>
#include <linux/sync_file.h>
#include <linux/uaccess.h>

#include "g2d-uapi.h"

#define G2D_RESET		0x000
#define G2D_GLOBAL_RESET	GENMASK(1, 0)
#define G2D_CLEAR_SFR		BIT(2)
#define G2D_INT_ENABLE		0x004
#define G2D_INT_PENDING		0x00c
#define G2D_FIFO_STATUS		0x010
#define G2D_FIFO_IDLE		BIT(0)
#define G2D_INT_ERRORS		GENMASK(18, 16)
#define G2D_JOB_HEADER		0x080
#define G2D_JOB_ADDRESS		0x084
#define G2D_JOB_COUNT		0x088
#define G2D_JOB_PUSH		0x08c
#define G2D_JOB_IRQ		0x09c
#define G2D_JOB_STATE		0x0a0
#define G2D_LAYER_UPDATE	0x108
#define G2D_TARGET		0x120
#define G2D_SPLIT_TILE		0x1a4
#define G2D_SOURCE(i)		(((i) + 2) << 8)
#define G2D_QUEUE_BYTES		4096
#define G2D_JOB_TIMEOUT		msecs_to_jiffies(500)
#define G2D_COORD_LIMIT		8192
#define G2D_SCALE_ONE		BIT(16)

struct g2d_command {
	__le32 offset;
	__le32 value;
};

struct g2d_device {
	struct device *dev;
	struct miscdevice misc;
	struct miscdevice legacy;
	struct clk_bulk_data *clocks;
	int num_clocks;
	void __iomem *regs;
	struct g2d_command *queue;
	dma_addr_t queue_dma;
	struct mutex lock;
	struct completion done;
	u32 errors;
	unsigned int count;
	int irq;
	struct g2d_request *stuck;
};

struct g2d_context {
	struct g2d_device *g2d;
	unsigned int priority;
	bool can_set_priority;
};

struct g2d_mapping {
	struct dma_buf *buf;
	struct dma_buf_attachment *attachment;
	struct sg_table *sgt;
	enum dma_data_direction direction;
	dma_addr_t address;
};

struct g2d_request {
	struct g2d_task_data task;
	struct g2d_layer_data sources[G2D_MAX_IMAGES];
	struct g2d_mapping maps[G2D_MAX_IMAGES + 1];
};

struct g2d_register {
	u16 offset;
	u32 mask;
};

static const struct g2d_register g2d_target_registers[] = {
	{ 0x04, 0x1ffff }, { 0x0c, U32_MAX },
	{ 0x10, 0x1fff }, { 0x14, 0x1fff }, { 0x18, 0x3fff },
	{ 0x1c, 0x3fff }, { 0x40, 0x3fff }, { 0x44, 0x3fff },
	{ 0x58, 0 }, { 0x70, 0 }, { 0x74, 0 }, { 0x78, 0 }, { 0x7c, 0 },
};

static const struct g2d_register g2d_source_registers[] = {
	{ 0x20, 0x1ffff }, { 0x28, U32_MAX },
	{ 0x2c, 0x1fff }, { 0x30, 0x1fff }, { 0x34, 0x3fff },
	{ 0x38, 0x3fff }, { 0x70, 0x3fff }, { 0x74, 0x3fff },
	{ 0x00, 0x03100003 }, { 0x04, 1 }, { 0x08, 0x31 },
	{ 0x0c, 0x1fff }, { 0x10, 0x1fff }, { 0x14, 0x3fff },
	{ 0x18, 0x3fff }, { 0x48, 3 }, { 0x4c, 0x3fffffff },
	{ 0x50, 0x3fffffff }, { 0x54, 0xffff }, { 0x58, 0xffff },
	{ 0x5c, U32_MAX }, { 0x60, U32_MAX }, { 0x3c, 0x0035ffff },
	{ 0x88, 0 }, { 0x90, 0 }, { 0xa0, 0 }, { 0xa4, 0 },
	{ 0xa8, 0 }, { 0xac, 0 },
};

static_assert(ARRAY_SIZE(g2d_target_registers) == G2DSFR_DST_FIELD_COUNT);
static_assert(ARRAY_SIZE(g2d_source_registers) == G2DSFR_SRC_FIELD_COUNT);
static_assert(ALIGN(G2D_MAX_IMAGES * (G2DSFR_SRC_FIELD_COUNT + 1) +
		    G2DSFR_DST_FIELD_COUNT + 5, 8) *
	      sizeof(struct g2d_command) <= G2D_QUEUE_BYTES);
static_assert(sizeof(struct g2d_task_data) == 272);
static_assert(sizeof(struct g2d_performance_data) == 872);

static void g2d_emit(struct g2d_device *g2d, u32 offset, u32 value)
{
	g2d->queue[g2d->count++] = (struct g2d_command) {
		.offset = cpu_to_le32(offset),
		.value = cpu_to_le32(value),
	};
}

static unsigned int g2d_rgb_bytes(u32 mode)
{
	switch (mode) {
	case 0x3210:     /* ARGB8888 */
	case 0x3012:     /* ABGR8888 */
	case 0x5210:     /* XRGB8888 */
	case 0x5012:     /* XBGR8888 */
	case 0xe3012:    /* ABGR2101010 */
		return 4;
	case 0x15210:    /* RGB565 */
	case 0x15012:    /* BGR565 */
		return 2;
	case 0x35210:    /* RGB888 */
		return 3;
	default:
		return 0;
	}
}

static bool g2d_rect_valid(const u32 *coords, u32 width, u32 height)
{
	return coords[0] < coords[2] && coords[1] < coords[3] &&
	       coords[2] <= width && coords[3] <= height;
}

static bool g2d_blend_valid(u32 blend)
{
	for (int i = 0; i < 2; i++, blend >>= 8)
		if ((blend & 0xf) > 7 || ((blend >> 4) & 3) > 2 ||
		    ((blend >> 6) & 3) > 2)
			return false;

	return true;
}

static int g2d_wait_acquire(const struct g2d_layer_data *layer)
{
	struct dma_fence *fence;
	long ret;

	if (!(layer->flags & G2D_LAYERFLAG_ACQUIRE_FENCE))
		return 0;
	fence = sync_file_get_fence(layer->fence);
	if (!fence)
		return -EINVAL;
	ret = dma_fence_wait_timeout(fence, true, G2D_JOB_TIMEOUT);
	if (ret > 0)
		ret = min(dma_fence_get_status(fence), 0);
	else if (!ret)
		ret = -ETIMEDOUT;
	dma_fence_put(fence);
	return ret;
}

static int g2d_map(struct g2d_device *g2d, struct g2d_request *req,
		   const struct g2d_layer_data *layer, unsigned int index,
		   size_t payload)
{
	struct g2d_mapping *map = &req->maps[index];
	const struct g2d_buffer_data *buffer = &layer->buffer[0];
	unsigned int offset = buffer->dmabuf.offset;
	size_t end;
	long ret;

	if (layer->buffer_type != G2D_BUFTYPE_DMABUF || layer->num_buffers != 1)
		return -EOPNOTSUPP;
	if (buffer->length < payload || check_add_overflow((size_t)offset, payload, &end))
		return -EINVAL;
	ret = g2d_wait_acquire(layer);
	if (ret)
		return ret;

	map->buf = dma_buf_get(buffer->dmabuf.fd);
	if (IS_ERR(map->buf))
		return PTR_ERR(map->buf);
	if (map->buf->size < end || (index && map->buf == req->maps[0].buf))
		return -EINVAL;

	ret = dma_resv_wait_timeout(map->buf->resv, dma_resv_usage_rw(!index),
				   true, G2D_JOB_TIMEOUT);
	if (ret <= 0)
		return ret ?: -ETIMEDOUT;

	map->direction = index ? DMA_TO_DEVICE : DMA_FROM_DEVICE;
	map->attachment = dma_buf_attach(map->buf, g2d->dev);
	if (IS_ERR(map->attachment))
		return PTR_ERR(map->attachment);
	map->sgt = dma_buf_map_attachment_unlocked(map->attachment, map->direction);
	if (IS_ERR(map->sgt))
		return PTR_ERR(map->sgt);
	if (!map->sgt->nents || sg_dma_len(map->sgt->sgl) < end)
		return -EINVAL;
	map->address = sg_dma_address(map->sgt->sgl) + offset;
	if (!IS_ALIGNED(map->address, 4) ||
	    (u64)map->address + payload - 1 > U32_MAX)
		return -EINVAL;

	return 0;
}

static void g2d_unmap(struct g2d_request *req)
{
	for (int i = req->task.num_source; i >= 0; i--) {
		struct g2d_mapping *map = &req->maps[i];

		if (!IS_ERR_OR_NULL(map->sgt))
			dma_buf_unmap_attachment_unlocked(map->attachment,
							 map->sgt, map->direction);
		if (!IS_ERR_OR_NULL(map->attachment))
			dma_buf_detach(map->buf, map->attachment);
		if (!IS_ERR_OR_NULL(map->buf))
			dma_buf_put(map->buf);
	}
}

static int g2d_prepare_layer(struct g2d_device *g2d, struct g2d_request *req,
			     unsigned int index, u32 *target)
{
	const struct g2d_register *regs = index ? g2d_source_registers : g2d_target_registers;
	const struct g2d_layer_data *layer = index ? &req->sources[index - 1] : &req->task.target;
	const u32 __user *commands = index ? req->task.commands.source[index - 1] :
					   req->task.commands.target;
	u32 vals[G2DSFR_SRC_FIELD_COUNT];
	unsigned int count = index ? ARRAY_SIZE(g2d_source_registers) :
				     ARRAY_SIZE(g2d_target_registers);
	u32 base = index ? G2D_SOURCE(index - 1) : G2D_TARGET;
	u32 allowed = G2D_LAYERFLAG_ACQUIRE_FENCE | G2D_LAYERFLAG_NO_CACHECLEAN |
		      G2D_LAYERFLAG_NO_CACHEINV;
	u32 width, height, stride, bpp;
	bool fill = index && (layer->flags & G2D_LAYERFLAG_COLORFILL);
	int ret;

	if (fill)
		allowed |= G2D_LAYERFLAG_COLORFILL;
	if (layer->flags & ~allowed)
		return -EOPNOTSUPP;
	if (copy_from_user(vals, commands, count * sizeof(*vals)))
		return -EFAULT;

	for (unsigned int i = 0; i < count; i++)
		if (vals[i] & ~regs[i].mask)
			return -EOPNOTSUPP;

	width = vals[G2DSFR_IMG_WIDTH];
	height = vals[G2DSFR_IMG_HEIGHT];
	stride = vals[G2DSFR_IMG_STRIDE];
	bpp = g2d_rgb_bytes(vals[G2DSFR_IMG_COLORMODE]);
	if (!bpp)
		return -EOPNOTSUPP;
	if (width > G2D_COORD_LIMIT || height > G2D_COORD_LIMIT ||
	    !g2d_rect_valid(&vals[G2DSFR_IMG_LEFT], width, height) ||
	    (!fill && stride < width * bpp))
		return -EINVAL;

	if (index) {
		u32 scale = vals[G2DSFR_SRC_SCALECONTROL];
		u32 in_x = vals[G2DSFR_IMG_RIGHT] - vals[G2DSFR_IMG_LEFT];
		u32 in_y = vals[G2DSFR_IMG_BOTTOM] - vals[G2DSFR_IMG_TOP];
		u32 out_x = vals[G2DSFR_SRC_DSTRIGHT] - vals[G2DSFR_SRC_DSTLEFT];
		u32 out_y = vals[G2DSFR_SRC_DSTBOTTOM] - vals[G2DSFR_SRC_DSTTOP];

		if (!g2d_rect_valid(&vals[G2DSFR_SRC_DSTLEFT], target[0], target[1]) ||
		    !g2d_blend_valid(vals[G2DSFR_SRC_BLEND]) ||
		    vals[G2DSFR_SRC_SELECT] != fill)
			return -EINVAL;
		if (vals[G2DSFR_SRC_ROTATE] & 1)
			swap(out_x, out_y);
		if (!fill && !scale && (in_x != out_x || in_y != out_y))
			return -EINVAL;
		/* Predefined filters only. The command DMA never accepts raw SFRs. */
		if (scale == 3)
			return -EINVAL;
		if (scale) {
			vals[G2DSFR_SRC_XSCALE] = in_x * G2D_SCALE_ONE / out_x;
			vals[G2DSFR_SRC_YSCALE] = in_y * G2D_SCALE_ONE / out_y;
			vals[G2DSFR_SRC_XPHASE] = 0;
			vals[G2DSFR_SRC_YPHASE] = 0;
		}
	} else {
		target[0] = width;
		target[1] = height;
	}

	if (fill) {
		if (layer->buffer_type != G2D_BUFTYPE_EMPTY || layer->num_buffers)
			return -EINVAL;
	} else {
		ret = g2d_map(g2d, req, layer, index, (size_t)stride * height);
		if (ret)
			return ret;
		g2d_emit(g2d, base + (index ? 0x1c : 0), req->maps[index].address);
	}

	for (unsigned int i = 0; i < count; i++)
		g2d_emit(g2d, base + regs[i].offset, vals[i]);
	return 0;
}

static irqreturn_t g2d_irq(int irq, void *data)
{
	struct g2d_device *g2d = data;
	u32 finished = readl_relaxed(g2d->regs + G2D_JOB_IRQ);
	u32 errors = readl_relaxed(g2d->regs + G2D_INT_PENDING) & G2D_INT_ERRORS;

	if (!(finished & BIT(0)) && !errors)
		return IRQ_NONE;
	if (finished)
		writel_relaxed(finished, g2d->regs + G2D_JOB_IRQ);
	if (errors)
		writel_relaxed(errors, g2d->regs + G2D_INT_PENDING);
	g2d->errors = errors;
	complete(&g2d->done);
	return IRQ_HANDLED;
}

static int g2d_run(struct g2d_device *g2d, struct g2d_request *req, u32 priority)
{
	u32 state;
	int ret;

	ret = pm_runtime_resume_and_get(g2d->dev);
	if (ret < 0)
		return ret;
	ret = clk_bulk_prepare_enable(g2d->num_clocks, g2d->clocks);
	if (ret)
		goto put_pm;

	reinit_completion(&g2d->done);
	g2d->errors = 0;
	writel(G2D_INT_ERRORS, g2d->regs + G2D_INT_PENDING);
	writel(BIT(0), g2d->regs + G2D_JOB_IRQ);
	writel(G2D_INT_ERRORS, g2d->regs + G2D_INT_ENABLE);
	enable_irq(g2d->irq);
	dma_wmb();
	writel(priority << 4, g2d->regs + G2D_JOB_HEADER);
	writel(lower_32_bits(g2d->queue_dma), g2d->regs + G2D_JOB_ADDRESS);
	writel(g2d->count, g2d->regs + G2D_JOB_COUNT);
	writel(1, g2d->regs + G2D_JOB_PUSH);

	if (!wait_for_completion_timeout(&g2d->done, G2D_JOB_TIMEOUT))
		ret = -ETIMEDOUT;
	disable_irq(g2d->irq);
	writel(0, g2d->regs + G2D_INT_ENABLE);
	if (g2d->errors)
		ret = -EIO;
	if (!ret)
		ret = readl_poll_timeout(g2d->regs + G2D_JOB_STATE, state,
					 !(state & 3), 10, 5000);
	if (ret) {
		writel(G2D_GLOBAL_RESET, g2d->regs + G2D_RESET);
		if (readl_poll_timeout(g2d->regs + G2D_FIFO_STATUS, state,
				       state & G2D_FIFO_IDLE, 10, 5000) ||
		    (readl(g2d->regs + G2D_JOB_STATE) & 3)) {
			/* Keep the DMA mappings and power pinned if reset cannot stop the engine. */
			WRITE_ONCE(g2d->stuck, req);
			dev_err(g2d->dev, "G2D reset failed; disabling submissions\n");
			return ret;
		}
	}

	clk_bulk_disable_unprepare(g2d->num_clocks, g2d->clocks);
put_pm:
	pm_runtime_put_sync(g2d->dev);
	return ret;
}

static int g2d_release_fences(struct g2d_task_data *task)
{
	struct sync_file *files[G2D_MAX_RELEASE_FENCES] = {};
	int fds[G2D_MAX_RELEASE_FENCES];
	struct dma_fence *fence;
	unsigned int count = 0;
	int ret = 0;

	if (!task->num_release_fences)
		return 0;
	fence = dma_fence_allocate_private_stub(ktime_get());
	if (!fence)
		return -ENOMEM;
	while (count < task->num_release_fences) {
		ret = get_unused_fd_flags(O_CLOEXEC);
		if (ret < 0)
			goto fail;
		fds[count] = ret;
		files[count] = sync_file_create(fence);
		count++;
		if (!files[count - 1]) {
			ret = -ENOMEM;
			goto fail;
		}
	}
	if (copy_to_user(task->release_fences, fds, count * sizeof(*fds))) {
		ret = -EFAULT;
		goto fail;
	}
	for (unsigned int i = 0; i < count; i++)
		fd_install(fds[i], files[i]->file);
	dma_fence_put(fence);
	return 0;

fail:
	while (count) {
		count--;
		if (files[count])
			fput(files[count]->file);
		put_unused_fd(fds[count]);
	}
	dma_fence_put(fence);
	return ret;
}

static int g2d_process(struct g2d_context *ctx, struct g2d_request *req,
		       void __user *arg)
{
	struct g2d_device *g2d = ctx->g2d;
	struct g2d_task_data *task = &req->task;
	/* laptime_in_usec has the same offset in the native and compat ABIs. */
	u32 __user *elapsed = arg + offsetof(struct g2d_task_data, laptime_in_usec);
	u32 target[2], mask;
	ktime_t start;
	int ret;

	/* The legacy ABI uses the ioctl number to identify the task layout. */
	if (!task->num_source ||
	    task->num_source > G2D_MAX_IMAGES || task->priority > G2D_MAX_PRIORITY ||
	    task->num_release_fences > G2D_MAX_RELEASE_FENCES)
		return -EINVAL;
	if (task->commands.num_extra_regs ||
	    task->flags & ~(G2D_FLAG_NONBLOCK | G2D_FLAG_DITHER))
		return -EOPNOTSUPP;

	ret = mutex_lock_interruptible(&g2d->lock);
	if (ret)
		return ret;
	if (g2d->stuck) {
		ret = -EIO;
		goto unlock;
	}
	mask = BIT(task->num_source) - 1;
	g2d->count = 0;
	g2d_emit(g2d, G2D_RESET, G2D_CLEAR_SFR);
	g2d_emit(g2d, G2D_LAYER_UPDATE, mask);

	for (unsigned int i = 0; i <= task->num_source; i++) {
		ret = g2d_prepare_layer(g2d, req, i, target);
		if (ret)
			goto unmap;
	}
	g2d_emit(g2d, G2D_SPLIT_TILE, BIT(16) | (target[0] >> 5));
	while (g2d->count % 8)
		g2d_emit(g2d, G2D_LAYER_UPDATE, mask);

	start = ktime_get();
	ret = g2d_run(g2d, req, READ_ONCE(ctx->priority));
	if (!ret && put_user((u32)ktime_us_delta(ktime_get(), start), elapsed))
		ret = -EFAULT;
unmap:
	if (g2d->stuck != req)
		g2d_unmap(req);
unlock:
	mutex_unlock(&g2d->lock);
	if (!ret)
		ret = g2d_release_fences(task);
	return ret;
}

static int g2d_read_task(struct g2d_request *req, void __user *arg)
{
	struct g2d_task_data *task = &req->task;

	if (copy_from_user(task, arg, sizeof(*task)))
		return -EFAULT;
	if (task->num_source > G2D_MAX_IMAGES)
		return -EINVAL;
	return copy_from_user(req->sources, task->source,
			      task->num_source * sizeof(*req->sources)) ? -EFAULT : 0;
}

#ifdef CONFIG_COMPAT
struct g2d_compat_layer {
	u32 flags;
	s32 fence;
	u32 buffer_type;
	u32 num_buffers;
	struct {
		s32 fd;
		u32 offset;
		u32 length;
	} buffer[G2D_MAX_BUFFERS];
};

struct g2d_compat_task {
	u32 version;
	u32 flags;
	u32 laptime;
	u32 priority;
	u32 num_source;
	u32 num_release_fences;
	compat_uptr_t release_fences;
	struct g2d_compat_layer target;
	compat_uptr_t source;
	compat_uptr_t target_regs;
	compat_uptr_t source_regs[G2D_MAX_IMAGES];
	compat_uptr_t extra_regs;
	u32 num_extra_regs;
};

#define G2D_COMPAT_PROCESS _IOWR('M', 4, struct g2d_compat_task)
static_assert(sizeof(struct g2d_compat_task) == 172);

static void g2d_copy_compat_layer(struct g2d_layer_data *dst,
				  const struct g2d_compat_layer *src)
{
	dst->flags = src->flags;
	dst->fence = src->fence;
	dst->buffer_type = src->buffer_type;
	dst->num_buffers = src->num_buffers;
	for (unsigned int i = 0; i < G2D_MAX_BUFFERS; i++) {
		dst->buffer[i].dmabuf.fd = src->buffer[i].fd;
		dst->buffer[i].dmabuf.offset = src->buffer[i].offset;
		dst->buffer[i].length = src->buffer[i].length;
	}
}

static int g2d_read_compat_task(struct g2d_request *req, void __user *arg)
{
	struct g2d_compat_task compat;
	struct g2d_task_data *task = &req->task;
	const struct g2d_compat_layer __user *sources;

	if (copy_from_user(&compat, arg, sizeof(compat)))
		return -EFAULT;
	if (compat.num_source > G2D_MAX_IMAGES)
		return -EINVAL;
	task->version = compat.version;
	task->flags = compat.flags;
	task->priority = compat.priority;
	task->num_source = compat.num_source;
	task->num_release_fences = compat.num_release_fences;
	task->release_fences = compat_ptr(compat.release_fences);
	task->commands.target = compat_ptr(compat.target_regs);
	task->commands.num_extra_regs = compat.num_extra_regs;
	g2d_copy_compat_layer(&task->target, &compat.target);
	sources = compat_ptr(compat.source);
	for (unsigned int i = 0; i < task->num_source; i++) {
		struct g2d_compat_layer layer;

		if (copy_from_user(&layer, sources + i, sizeof(layer)))
			return -EFAULT;
		g2d_copy_compat_layer(&req->sources[i], &layer);
		task->commands.source[i] = compat_ptr(compat.source_regs[i]);
	}
	return 0;
}
#endif

static int g2d_open(struct inode *inode, struct file *file)
{
	struct miscdevice *misc = file->private_data;
	struct g2d_device *g2d = dev_get_drvdata(misc->parent);
	struct g2d_context *ctx;

	ctx = kzalloc(sizeof(*ctx), GFP_KERNEL);
	if (!ctx)
		return -ENOMEM;
	ctx->g2d = g2d;
	ctx->can_set_priority = misc == &g2d->misc;
	ctx->priority = 1; /* Samsung's medium priority */
	file->private_data = ctx;
	return nonseekable_open(inode, file);
}

static int g2d_release(struct inode *inode, struct file *file)
{
	kfree(file->private_data);
	return 0;
}

static int g2d_set_priority(struct g2d_context *ctx, const s32 __user *arg)
{
	s32 priority;

	if (!ctx->can_set_priority)
		return -EPERM;
	if (get_user(priority, arg))
		return -EFAULT;
	if (priority < 0 || priority > G2D_MAX_PRIORITY)
		return -EINVAL;
	WRITE_ONCE(ctx->priority, priority);
	return 0;
}

static long g2d_ioctl(struct file *file, unsigned int cmd, unsigned long data)
{
	struct g2d_context *ctx = file->private_data;
	void __user *arg = (void __user *)data;
	struct g2d_request *req;
	int ret;

	if (cmd == G2D_IOC_VERSION)
		return put_user(1, (u32 __user *)arg);
	if (cmd == G2D_IOC_PRIORITY)
		return g2d_set_priority(ctx, arg);
	if (cmd == G2D_IOC_PERFORMANCE)
		return -EOPNOTSUPP;

	switch (cmd) {
	case G2D_IOC_PROCESS:
#ifdef CONFIG_COMPAT
	case G2D_COMPAT_PROCESS:
#endif
		break;
	default:
		return -ENOTTY;
	}
	req = kzalloc(sizeof(*req), GFP_KERNEL);
	if (!req)
		return -ENOMEM;
#ifdef CONFIG_COMPAT
	if (cmd == G2D_COMPAT_PROCESS)
		ret = g2d_read_compat_task(req, arg);
	else
#endif
		ret = g2d_read_task(req, arg);
	if (!ret)
		ret = g2d_process(ctx, req, arg);
	if (READ_ONCE(ctx->g2d->stuck) != req)
		kfree(req);
	return ret;
}

static const struct file_operations g2d_fops = {
	.owner = THIS_MODULE,
	.open = g2d_open,
	.release = g2d_release,
	.unlocked_ioctl = g2d_ioctl,
	.compat_ioctl = compat_ptr_ioctl,
};

static int g2d_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct iommu_domain *domain = iommu_get_domain_for_dev(dev);
	struct g2d_device *g2d;
	int ret;

	if (!domain || !iommu_is_dma_domain(domain))
		return dev_err_probe(dev, -ENODEV, "G2D requires both DMA SysMMU ports\n");
	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret)
		return ret;
	g2d = devm_kzalloc(dev, sizeof(*g2d), GFP_KERNEL);
	if (!g2d)
		return -ENOMEM;
	g2d->dev = dev;
	g2d->regs = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(g2d->regs))
		return PTR_ERR(g2d->regs);
	g2d->num_clocks = devm_clk_bulk_get_all(dev, &g2d->clocks);
	if (g2d->num_clocks < 0)
		return g2d->num_clocks;
	if (g2d->num_clocks != 7)
		return dev_err_probe(dev, -EINVAL, "G2D requires seven clocks\n");
	g2d->queue = dmam_alloc_coherent(dev, G2D_QUEUE_BYTES, &g2d->queue_dma, GFP_KERNEL);
	if (!g2d->queue)
		return -ENOMEM;

	init_completion(&g2d->done);
	mutex_init(&g2d->lock);
	g2d->irq = platform_get_irq(pdev, 0);
	if (g2d->irq < 0)
		return g2d->irq;
	ret = devm_request_irq(dev, g2d->irq, g2d_irq, IRQF_NO_AUTOEN,
			       dev_name(dev), g2d);
	if (ret)
		return ret;
	ret = devm_pm_runtime_enable(dev);
	if (ret)
		return ret;

	platform_set_drvdata(pdev, g2d);
	g2d->misc = (struct miscdevice) {
		.minor = MISC_DYNAMIC_MINOR,
		.name = "g2d",
		.fops = &g2d_fops,
		.parent = dev,
	};
	g2d->legacy = g2d->misc;
	g2d->legacy.name = "fimg2d";
	ret = misc_register(&g2d->misc);
	if (ret)
		return ret;
	ret = misc_register(&g2d->legacy);
	if (ret)
		misc_deregister(&g2d->misc);
	return ret;
}

static const struct of_device_id g2d_of_match[] = {
	{ .compatible = "samsung,exynos990-g2d" },
	{}
};

static struct platform_driver g2d_driver = {
	.probe = g2d_probe,
	.driver = {
		.name = "exynos990-g2d",
		.of_match_table = g2d_of_match,
		.suppress_bind_attrs = true,
	},
};
builtin_platform_driver(g2d_driver);
