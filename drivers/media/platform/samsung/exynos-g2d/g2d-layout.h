/* SPDX-License-Identifier: GPL-2.0-only */
/* Exynos 9830 layouts from the Samsung 4.19 G2D driver. */
#ifndef __EXYNOS990_G2D_LAYOUT_H__
#define __EXYNOS990_G2D_LAYOUT_H__

#define G2D_AFBC			BIT(20)
#define G2D_SBWC			BIT(22)
#define G2D_COORD_LIMIT			8192

#define G2D_FORMAT_YUV420		(8 << 16)
#define G2D_FORMAT_YUV422		(11 << 16)
#define G2D_FORMAT_YUV_ORDER		BIT(24)
#define G2D_FORMAT_YUV_10		BIT(28)
#define G2D_FORMAT_YUV_SWIZZLE		0x3210

struct g2d_layout {
	/* Data and optional header per plane, indexed by Y/RGB and CbCr. */
	size_t data[2];
	size_t header[2];
	unsigned int width;
	unsigned int height;
	unsigned int alignment;
};

static inline unsigned int g2d_rgb_bytes(u32 mode)
{
	switch (mode) {
	case 0x3210:	/* ARGB8888 */
	case 0x3012:	/* ABGR8888 */
	case 0x5210:	/* XRGB8888 */
	case 0x5012:	/* XBGR8888 */
	case 0xe3012:	/* ABGR2101010 */
	case 0xe5012:	/* XBGR2101010 */
		return 4;
	case 0x15210:	/* RGB565 */
	case 0x15012:	/* BGR565 */
	case 0x23210:	/* ARGB4444 */
	case 0x43210:	/* ARGB1555 */
		return 2;
	case 0x35210:	/* RGB888 */
		return 3;
	default:
		return 0;
	}
}

static inline bool g2d_rect_valid(const u32 *rect, u32 width, u32 height)
{
	return rect[0] < rect[2] && rect[1] < rect[3] &&
	       rect[2] <= width && rect[3] <= height;
}

static inline int g2d_rgb_layout(const u32 *vals, bool source, bool fill,
				  struct g2d_layout *layout)
{
	u32 mode = vals[G2DSFR_IMG_COLORMODE];
	u32 stride = vals[G2DSFR_IMG_STRIDE];
	u32 width = layout->width;
	u32 height = layout->height;
	const u32 *crop = &vals[G2DSFR_IMG_LEFT];
	unsigned int bpp = g2d_rgb_bytes(mode & ~G2D_AFBC);

	if (!bpp)
		return -EOPNOTSUPP;
	if (!(mode & G2D_AFBC)) {
		if (!fill && (stride < width * bpp || stride > G2D_COORD_LIMIT * bpp))
			return -EINVAL;
		layout->alignment = 4;
		layout->data[0] = (size_t)stride * height;
		return 0;
	}

	if (fill || stride || !IS_ALIGNED(width, 16) || !IS_ALIGNED(height, 4))
		return -EINVAL;
	if (!source && !IS_ALIGNED(crop[0] | crop[1] | crop[2] | crop[3], 16))
		return -EINVAL;

	/* Source reads both AFBC bases from the header; the target needs both. */
	layout->alignment = source ? 16 : 64;
	layout->header[0] = ALIGN((size_t)width * ALIGN(height, 16) / 16,
				  layout->alignment);
	layout->data[0] = (size_t)width * ALIGN(height, 16) * bpp;
	return 0;
}

static inline int g2d_sbwc_layout(const u32 *vals, bool source,
				   bool yuv420, bool ten_bit,
				   struct g2d_layout *layout)
{
	const u32 *crop = &vals[G2DSFR_IMG_LEFT];
	unsigned int reg = source ? G2DSFR_SRC_Y_HEADER_STRIDE :
				    G2DSFR_DST_Y_HEADER_STRIDE;
	unsigned int blocks = layout->width / 32;
	unsigned int hstride = ALIGN(blocks / 2, 16);
	unsigned int pstride = blocks * (ten_bit ? 160 : 128);
	unsigned int hrows = ALIGN(layout->height, yuv420 ? 8 : 4) / 4;
	unsigned int crows = yuv420 ? hrows / 2 : hrows;

	if (!hstride || !IS_ALIGNED(layout->width, 32) || !IS_ALIGNED(layout->height, 4))
		return -EINVAL;
	if (!source && (crop[0] || crop[1] || crop[2] != layout->width ||
		       crop[3] != layout->height || !IS_ALIGNED(crop[3], yuv420 ? 8 : 4)))
		return -EINVAL;
	if (vals[reg] != hstride || vals[reg + 1] != pstride ||
	    vals[reg + 2] != hstride || vals[reg + 3] != pstride)
		return -EINVAL;

	layout->alignment = source ? 32 : 64;
	layout->data[0] = (size_t)pstride * hrows;
	layout->data[1] = (size_t)pstride * crows;
	layout->header[0] = (size_t)hstride * hrows;
	layout->header[1] = (size_t)hstride * crows;
	if (yuv420) {
		/* The 4.19 layout uses the MFC padding for every SBWC 4:2:0 job. */
		layout->data[0] += 64;
		layout->data[1] += 64;
		layout->header[0] += 256;
		layout->header[1] += 128;
	}
	return 0;
}

static inline int g2d_yuv_layout(const u32 *vals, bool source, bool fill,
				  u32 flags, struct g2d_layout *layout)
{
	u32 mode = vals[G2DSFR_IMG_COLORMODE];
	u32 base = mode & ~(G2D_SBWC | G2D_FORMAT_YUV_ORDER | G2D_FORMAT_YUV_10);
	const u32 *crop = &vals[G2DSFR_IMG_LEFT];
	unsigned int width = layout->width;
	unsigned int height = layout->height;
	bool yuv420 = base == (G2D_FORMAT_YUV420 | G2D_FORMAT_YUV_SWIZZLE);
	bool ten_bit = mode & G2D_FORMAT_YUV_10;

	if (!yuv420 && base != (G2D_FORMAT_YUV422 | G2D_FORMAT_YUV_SWIZZLE))
		return -EOPNOTSUPP;
	if (fill || vals[G2DSFR_IMG_STRIDE] || !IS_ALIGNED(width, 2) ||
	    (yuv420 && !IS_ALIGNED(height, 2)))
		return -EINVAL;
	if (!source && (!IS_ALIGNED(crop[0] | crop[2], 2) ||
		       (yuv420 && !IS_ALIGNED(crop[1] | crop[3], 2))))
		return -EINVAL;

	if (mode & G2D_SBWC)
		return g2d_sbwc_layout(vals, source, yuv420, ten_bit, layout);

	layout->alignment = 4;
	layout->data[0] = (size_t)width * height * (ten_bit ? 2 : 1);
	layout->data[1] = layout->data[0] / (yuv420 ? 2 : 1);
	if (flags & G2D_LAYERFLAG_MFC_STRIDE) {
		if (!yuv420 || ten_bit)
			return -EOPNOTSUPP;
		layout->data[0] = (size_t)ALIGN(width, 16) * ALIGN(height, 16) + 256;
		layout->data[1] = (size_t)ALIGN(width, 16) * height / 2;
	}
	return 0;
}

static inline int g2d_get_layout(const u32 *vals, bool source, bool fill,
				  u32 flags, struct g2d_layout *layout)
{
	u32 mode = vals[G2DSFR_IMG_COLORMODE];
	u32 format = mode & GENMASK(19, 16);
	unsigned int sbwc_reg = source ? G2DSFR_SRC_Y_HEADER_STRIDE :
					 G2DSFR_DST_Y_HEADER_STRIDE;

	*layout = (struct g2d_layout) {
		.width = vals[G2DSFR_IMG_WIDTH],
		.height = vals[G2DSFR_IMG_HEIGHT],
	};
	/* AFBC source registers encode size minus one. */
	if (source && (mode & G2D_AFBC)) {
		layout->width++;
		layout->height++;
	}
	if (layout->width > G2D_COORD_LIMIT || layout->height > G2D_COORD_LIMIT ||
	    !g2d_rect_valid(&vals[G2DSFR_IMG_LEFT], layout->width, layout->height))
		return -EINVAL;

	if (!(mode & G2D_SBWC) && (vals[sbwc_reg] | vals[sbwc_reg + 1] |
				  vals[sbwc_reg + 2] | vals[sbwc_reg + 3]))
		return -EINVAL;
	if (format == G2D_FORMAT_YUV420 || format == G2D_FORMAT_YUV422)
		return g2d_yuv_layout(vals, source, fill, flags, layout);
	return g2d_rgb_layout(vals, source, fill, layout);
}
#endif
