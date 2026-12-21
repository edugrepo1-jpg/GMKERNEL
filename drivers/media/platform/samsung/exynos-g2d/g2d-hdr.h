/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef __EXYNOS990_G2D_HDR_H__
#define __EXYNOS990_G2D_HDR_H__

#define G2D_HDR_ENABLE		0x3004
#define G2D_HDR_SLOT_CTL	0x3008
#define G2D_HDR_SLOT_SIZE	0x0800
#define G2D_HDR_SLOTS		4
#define G2D_HDR_STAGES		(BIT(0) | BIT(1) | BIT(2) | BIT(5))

struct g2d_coefficients {
	u16 first;
	u16 last;
	u32 mask;
};

/*
 * Slots are 0x800 apart. Table endpoints and field widths are the ones
 * emitted by Samsung libacryl for the Exynos 9830 HDR hardware.
 */
static const struct g2d_coefficients g2d_hdr_coefficients[] = {
	{ 0x300c, 0x304c, 0x0000ffff },
	{ 0x3050, 0x3090, 0x03ff03ff },
	{ 0x3094, 0x3194, 0x03ff03ff },
	{ 0x3198, 0x3398, 0x0000ffff },
	{ 0x339c, 0x33bc, 0x0007ffff },
	{ 0x3434, 0x3434, 0x3fffffff },
	{ 0x3438, 0x3438, U32_MAX },
	{ 0x343c, 0x343c, 0x0003ffff },
	{ 0x344c, 0x348c, U32_MAX },
	{ 0x3490, 0x3510, 0x000fffff },
};

static inline bool g2d_coefficient_valid(u32 offset, u32 value)
{
	if (!IS_ALIGNED(offset, 4))
		return false;
	if ((offset >= 0x2000 && offset <= 0x208c) ||
	    (offset >= 0x2100 && offset <= 0x2120))
		return true;
	if (offset == G2D_HDR_ENABLE)
		return value <= 1;
	if (offset < 0x3000 || offset >= 0x3000 + G2D_HDR_SLOTS * G2D_HDR_SLOT_SIZE)
		return false;

	offset = 0x3000 + (offset - 0x3000) % G2D_HDR_SLOT_SIZE;
	if (offset == G2D_HDR_SLOT_CTL)
		return !(value & ~G2D_HDR_STAGES);
	for (unsigned int i = 0; i < ARRAY_SIZE(g2d_hdr_coefficients); i++) {
		const struct g2d_coefficients *range = &g2d_hdr_coefficients[i];

		if (offset >= range->first && offset <= range->last)
			return !(value & ~range->mask);
	}
	return false;
}
#endif
