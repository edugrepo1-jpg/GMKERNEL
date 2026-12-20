/* SPDX-License-Identifier: GPL-2.0 */
/*
 * GMKERNEL: what the stock 4.19 cpif expects from its kernel, on Linux 7.2.
 * Force-included into every cpif file (see Makefile).
 */
#ifndef __CPIF_COMPAT_H__
#define __CPIF_COMPAT_H__

#include <linux/device.h>
#include <linux/err.h>
#include <linux/gpio.h>
#include <linux/gpio/driver.h>
#include <linux/of.h>
#include <linux/string.h>
#include <asm/cacheflush.h>

/* arm64 renamed __inval_dcache_area(addr, size) to dcache_inval_poc(start, end) */
#define __inval_dcache_area(addr, size) \
	dcache_inval_poc((unsigned long)(addr), (unsigned long)(addr) + (size))

/*
 * of_get_named_gpio() is gone. cpif keeps legacy GPIO numbers, and its DT uses Samsung's
 * property names (gpio_ap2cp_cp_pwr_on = <&gpm20 0 0x1>): resolve the phandle's chip and
 * add the pin (the first cell on Exynos pin controllers) to the chip's base.
 */
static inline int of_get_named_gpio(const struct device_node *np, const char *propname,
				    int index)
{
	struct of_phandle_args args;
	struct gpio_device *gdev;
	int base, ret;

	ret = of_parse_phandle_with_args(np, propname, "#gpio-cells", index, &args);
	if (ret)
		return ret;
	gdev = gpio_device_find_by_fwnode(of_fwnode_handle(args.np));
	of_node_put(args.np);
	if (!gdev)
		return -EPROBE_DEFER;
	base = gpio_device_get_base(gdev);
	gpio_device_put(gdev);
	return base + args.args[0];
}

/* Samsung's debug-snapshot is not in this kernel */
#define dbg_snapshot_get_sjtag_status()			0
#define dbg_snapshot_get_dpm_status()			0
#define dbg_snapshot_add_bl_item_info(name, paddr, size)	do { } while (0)

#include <linux/hrtimer.h>
#include <linux/sched/clock.h>
#include <linux/timer.h>
#include <net/gro.h>

/* strncpy() is gone from 7.2; keep its exact semantics (pad, no forced NUL) */
static inline char *cpif_strncpy(char *dst, const char *src, size_t n)
{
	size_t len = strnlen(src, n);

	memcpy(dst, src, len);
	memset(dst + len, 0, n - len);
	return dst;
}
#define strncpy(d, s, n) cpif_strncpy(d, s, n)

/* timer API renames */
#define from_timer(var, cb, field)	timer_container_of(var, cb, field)
#define del_timer(t)			timer_delete(t)
#define del_timer_sync(t)		timer_delete_sync(t)

/* hrtimer_init() is gone; stock code sets ->function right after */
static inline enum hrtimer_restart cpif_hrtimer_unset(struct hrtimer *t)
{
	return HRTIMER_NORESTART;
}
#define hrtimer_init(t, clock, mode)	hrtimer_setup(t, cpif_hrtimer_unset, clock, mode)

/* integer GPIO sysfs export wrappers were removed */
#define gpio_export(gpio, dir)	gpiod_export(gpio_to_desc(gpio), dir)
#define gpio_export_link(dev, name, gpio) \
	gpiod_export_link(dev, name, gpio_to_desc(gpio))

/* Samsung-only helper: report no name, callers fall back to the number */
static inline int gpiod_get_consumer_name(struct gpio_desc *desc, char **name)
{
	return -ENOENT;
}

/* ACPM log is a Samsung firmware service GMKERNEL does not have */
static inline void acpm_stop_log(void) { }

#endif /* __CPIF_COMPAT_H__ */
