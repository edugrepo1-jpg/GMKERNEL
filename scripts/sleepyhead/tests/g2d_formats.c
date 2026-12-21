// SPDX-License-Identifier: GPL-2.0-only
/* Standalone checks of the driver's layout and coefficient helpers. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <sys/ioctl.h>

typedef uint16_t u16;
typedef uint32_t u32;
typedef uint16_t __u16;
typedef uint32_t __u32;
typedef int32_t __s32;

#define __user
#define BIT(n) (1UL << (n))
#define GENMASK(top, bottom) ((BIT((top) + 1) - 1) & ~(BIT(bottom) - 1))
#define ARRAY_SIZE(array) (sizeof(array) / sizeof((array)[0]))
#define ALIGN(value, alignment) (((value) + (alignment) - 1) & ~((alignment) - 1))
#define IS_ALIGNED(value, alignment) (!((value) & ((alignment) - 1)))
#define U32_MAX UINT32_MAX

#include "g2d-uapi.h"
#include "g2d-layout.h"
#include "g2d-hdr.h"

static void set_image(u32 *values, u32 mode, u32 width, u32 height)
{
	memset(values, 0, sizeof(u32) * G2DSFR_SRC_FIELD_COUNT);
	values[G2DSFR_IMG_COLORMODE] = mode;
	values[G2DSFR_IMG_RIGHT] = width;
	values[G2DSFR_IMG_BOTTOM] = height;
	values[G2DSFR_IMG_WIDTH] = width;
	values[G2DSFR_IMG_HEIGHT] = height;
}

static void test_afbc(void)
{
	struct g2d_layout layout;
	u32 values[G2DSFR_SRC_FIELD_COUNT];

	set_image(values, G2D_AFBC | 0x3012, 1088, 2400);
	assert(!g2d_get_layout(values, false, false, 0, &layout));
	assert(layout.alignment == 64);
	assert(layout.header[0] == 163200 && layout.data[0] == 10444800);
	values[G2DSFR_IMG_WIDTH]--;
	values[G2DSFR_IMG_HEIGHT]--;
	assert(!g2d_get_layout(values, true, false, 0, &layout));
	assert(layout.alignment == 16 && layout.width == 1088 && layout.height == 2400);
	assert(layout.header[0] == 163200);
	values[G2DSFR_IMG_STRIDE] = 4352;
	assert(g2d_get_layout(values, true, false, 0, &layout) == -EINVAL);
	values[G2DSFR_IMG_STRIDE] = 0;
	values[G2DSFR_IMG_RIGHT]++;
	assert(g2d_get_layout(values, true, false, 0, &layout) == -EINVAL);

	set_image(values, G2D_AFBC | 0xe3012, 1088, 2404);
	values[G2DSFR_IMG_WIDTH]--;
	values[G2DSFR_IMG_HEIGHT]--;
	assert(!g2d_get_layout(values, true, false, 0, &layout));
	assert(layout.header[0] == 164288 && layout.data[0] == 10514432);
}

static void set_sbwc_strides(u32 *values, unsigned int reg, u32 payload)
{
	values[reg] = 32;
	values[reg + 1] = payload;
	values[reg + 2] = 32;
	values[reg + 3] = payload;
}

static void test_sbwc(void)
{
	struct g2d_layout layout;
	u32 values[G2DSFR_SRC_FIELD_COUNT];
	u32 nv12 = G2D_FORMAT_YUV420 | G2D_FORMAT_YUV_ORDER | G2D_FORMAT_YUV_SWIZZLE;

	set_image(values, G2D_SBWC | nv12, 1920, 1080);
	set_sbwc_strides(values, G2DSFR_DST_Y_HEADER_STRIDE, 7680);
	assert(!g2d_get_layout(values, false, false, 0, &layout));
	assert(layout.data[0] == 2073664 && layout.header[0] == 8896);
	assert(layout.data[1] == 1036864 && layout.header[1] == 4448);
	assert(layout.alignment == 64);
	values[G2DSFR_IMG_RIGHT] -= 32;
	assert(g2d_get_layout(values, false, false, 0, &layout) == -EINVAL);

	set_image(values, G2D_SBWC | G2D_FORMAT_YUV_10 | nv12, 1920, 1084);
	set_sbwc_strides(values, G2DSFR_SRC_Y_HEADER_STRIDE, 9600);
	assert(!g2d_get_layout(values, true, false, 0, &layout));
	assert(layout.data[0] == 2611264 && layout.header[0] == 8960);
	assert(layout.data[1] == 1305664 && layout.header[1] == 4480);
	assert(layout.alignment == 32);
	values[G2DSFR_SRC_C_PAYLOAD_STRIDE]--;
	assert(g2d_get_layout(values, true, false, 0, &layout) == -EINVAL);

	set_image(values, G2D_SBWC | G2D_FORMAT_YUV422 | G2D_FORMAT_YUV_SWIZZLE, 1920, 1080);
	set_sbwc_strides(values, G2DSFR_DST_Y_HEADER_STRIDE, 7680);
	assert(!g2d_get_layout(values, false, false, 0, &layout));
	assert(layout.data[0] == 2073600 && layout.data[0] == layout.data[1]);
	assert(layout.header[0] == 8640 && layout.header[0] == layout.header[1]);
}

static void test_linear_formats(void)
{
	struct g2d_layout layout;
	u32 values[G2DSFR_SRC_FIELD_COUNT];

	set_image(values, G2D_FORMAT_YUV420 | G2D_FORMAT_YUV_ORDER |
		  G2D_FORMAT_YUV_10 | G2D_FORMAT_YUV_SWIZZLE, 1920, 1080);
	assert(!g2d_get_layout(values, true, false, 0, &layout));
	assert(layout.data[0] == 4147200 && layout.data[1] == 2073600);

	set_image(values, 0x3012, 1080, 2400);
	values[G2DSFR_IMG_STRIDE] = 4352;
	assert(!g2d_get_layout(values, false, false, 0, &layout));
	assert(layout.data[0] == 10444800 && !layout.data[1]);
	values[G2DSFR_IMG_STRIDE] = 4000;
	assert(g2d_get_layout(values, false, false, 0, &layout) == -EINVAL);
}

static void test_hdr(void)
{
	assert(g2d_coefficient_valid(0x2000, 0xffffffff));
	assert(g2d_coefficient_valid(0x2120, 0xffffffff));
	assert(g2d_coefficient_valid(0x3004, 1));
	assert(!g2d_coefficient_valid(0x3004, 2));
	for (unsigned int bank = 0; bank < G2D_HDR_SLOTS; bank++) {
		unsigned int addr = bank * G2D_HDR_SLOT_SIZE;

		assert(g2d_coefficient_valid(addr + 0x3008, G2D_HDR_STAGES));
		assert(!g2d_coefficient_valid(addr + 0x3008, BIT(3)));
		assert(g2d_coefficient_valid(addr + 0x3194, 0x03ff03ff));
		assert(!g2d_coefficient_valid(addr + 0x3194, 0x04000400));
		assert(g2d_coefficient_valid(addr + 0x33bc, 0x7ffff));
		assert(!g2d_coefficient_valid(addr + 0x33c0, 0));
		assert(g2d_coefficient_valid(addr + 0x3510, 0xfffff));
		assert(!g2d_coefficient_valid(addr + 0x3512, 0));
	}
	assert(!g2d_coefficient_valid(0x84, 0));
	assert(!g2d_coefficient_valid(0x5008, 1));
	assert(!g2d_coefficient_valid(0x9004, 0));
}

int main(void)
{
	test_afbc();
	test_sbwc();
	test_linear_formats();
	test_hdr();
}
