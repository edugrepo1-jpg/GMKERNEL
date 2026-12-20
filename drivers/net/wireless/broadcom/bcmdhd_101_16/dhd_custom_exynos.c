/*
 * Platform Dependent file for Samsung Exynos
 *
 * Copyright (C) 2022, Broadcom.
 *
 *      Unless you and Broadcom execute a separate written software license
 * agreement governing use of this software, this software is licensed to you
 * under the terms of the GNU General Public License version 2 (the "GPL"),
 * available at http://www.broadcom.com/licenses/GPLv2.php, with the
 * following added to such license:
 *
 *      As a special exception, the copyright holders of this software give you
 * permission to link this software with independent modules, and to copy and
 * distribute the resulting executable under terms of your choice, provided that
 * you also meet, for each linked independent module, the terms and conditions of
 * the license of that module.  An independent module is a module which is not
 * derived from this software.  The special exception does not apply to any
 * modifications of the software.
 *
 *
 * <<Broadcom-WL-IPTag/Open:>>
 *
 * $Id$
 */

/*
 * HubbleROM/GMKERNEL rewrite for mainline Linux 7.2 on the Galaxy S20 family:
 * - WLAN_EN is the GEN2 root complex's vpcie-supply (a fixed regulator on gpb0-4), so the
 *   BCM4375 is powered and enumerated at boot and this file never drives it;
 * - the host-wake line (gpa0-7) comes from the "samsung,brcm-wlan" node as
 *   host-wake-gpios and is the out-of-band interrupt;
 * - no Samsung sysfs class (sec_device_create) on this kernel.
 */

#include <linux/delay.h>
#include <linux/err.h>
#include <linux/gpio/consumer.h>
#include <linux/init.h>
#include <linux/interrupt.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/printk.h>
#include <linux/ioport.h>

#include <linux/exynos-pci-ctrl.h>
#include "dhd_linux.h"

#ifdef CONFIG_BROADCOM_WIFI_RESERVED_MEM
extern void dhd_exit_wlan_mem(void);
extern int dhd_init_wlan_mem(void);
extern void *dhd_wlan_mem_prealloc(int section, unsigned long size);
#endif /* CONFIG_BROADCOM_WIFI_RESERVED_MEM */

#ifdef CONFIG_BCMDHD_OOB_HOST_WAKE
static struct gpio_desc *wlan_host_wake;
static int wlan_host_wake_irq;
#endif /* CONFIG_BCMDHD_OOB_HOST_WAKE */

static int
dhd_wlan_power(int onoff)
{
	/* The root complex owns WLAN_EN; the chip stays powered. */
	pr_info("%s: power %s (WLAN_EN stays with the PCIe host)\n",
		__func__, onoff ? "on" : "off");
	return 0;
}

static int
dhd_wlan_reset(int onoff)
{
	return 0;
}

static int
dhd_wlan_set_carddetect(int val)
{
	return 0;
}

#if defined(CONFIG_BCMDHD_OOB_HOST_WAKE) && defined(CONFIG_BCMDHD_GET_OOB_STATE)
int
dhd_get_wlan_oob_gpio(void)
{
	return wlan_host_wake ? gpiod_get_value(wlan_host_wake) : -1;
}
EXPORT_SYMBOL(dhd_get_wlan_oob_gpio);

int
dhd_get_wlan_oob_gpio_number(void)
{
	return wlan_host_wake ? desc_to_gpio(wlan_host_wake) : -1;
}
EXPORT_SYMBOL(dhd_get_wlan_oob_gpio_number);
#endif /* CONFIG_BCMDHD_OOB_HOST_WAKE && CONFIG_BCMDHD_GET_OOB_STATE */

struct resource dhd_wlan_resources = {
	.name	= "bcmdhd_wlan_irq",
	.start	= 0,
	.end	= 0,
	.flags	= IORESOURCE_IRQ | IORESOURCE_IRQ_SHAREABLE |
#if defined(CONFIG_BCMDHD_PCIE) && !defined(IRQ_HIGHLEVEL_TRIGGER)
	IORESOURCE_IRQ_HIGHEDGE,
#else
	IORESOURCE_IRQ_HIGHLEVEL,
#endif /* CONFIG_BCMDHD_PCIE && !IRQ_HIGHLEVEL_TRIGGER */
};
EXPORT_SYMBOL(dhd_wlan_resources);

struct wifi_platform_data dhd_wlan_control = {
	.set_power	= dhd_wlan_power,
	.set_reset	= dhd_wlan_reset,
	.set_carddetect	= dhd_wlan_set_carddetect,
#ifdef CONFIG_BROADCOM_WIFI_RESERVED_MEM
	.mem_prealloc	= dhd_wlan_mem_prealloc,
#endif /* CONFIG_BROADCOM_WIFI_RESERVED_MEM */
};
EXPORT_SYMBOL(dhd_wlan_control);

int
dhd_wlan_init(void)
{
	struct device_node *np;
	int ret = 0;

	pr_info("%s: start\n", __func__);
	np = of_find_compatible_node(NULL, NULL, "samsung,brcm-wlan");
	if (!np) {
		pr_err("%s: no samsung,brcm-wlan node\n", __func__);
		return -ENODEV;
	}

#ifdef CONFIG_BCMDHD_OOB_HOST_WAKE
	wlan_host_wake = fwnode_gpiod_get_index(of_fwnode_handle(np), "host-wake", 0,
						GPIOD_IN, "WLAN_HOST_WAKE");
	if (IS_ERR(wlan_host_wake)) {
		ret = PTR_ERR(wlan_host_wake);
		wlan_host_wake = NULL;
		pr_err("%s: no host-wake-gpios (%d)\n", __func__, ret);
		goto out;
	}
	wlan_host_wake_irq = gpiod_to_irq(wlan_host_wake);
	if (wlan_host_wake_irq < 0) {
		ret = wlan_host_wake_irq;
		pr_err("%s: host wake has no IRQ (%d)\n", __func__, ret);
		goto out;
	}
	dhd_wlan_resources.start = wlan_host_wake_irq;
	dhd_wlan_resources.end = wlan_host_wake_irq;
#endif /* CONFIG_BCMDHD_OOB_HOST_WAKE */

	if (exynos_pcie_pm_resume(0)) {
		pr_err("%s: the BCM4375 is not on the PCIe bus\n", __func__);
		ret = -ENODEV;
		goto out;
	}

#ifdef CONFIG_BROADCOM_WIFI_RESERVED_MEM
	ret = dhd_init_wlan_mem();
	if (ret < 0)
		pr_err("%s: failed to alloc reserved memory (%d)\n", __func__, ret);
#endif /* CONFIG_BROADCOM_WIFI_RESERVED_MEM */
out:
	of_node_put(np);
	return ret;
}

int
dhd_wlan_deinit(void)
{
#ifdef CONFIG_BCMDHD_OOB_HOST_WAKE
	if (wlan_host_wake)
		gpiod_put(wlan_host_wake);
	wlan_host_wake = NULL;
#endif /* CONFIG_BCMDHD_OOB_HOST_WAKE */
#ifdef CONFIG_BROADCOM_WIFI_RESERVED_MEM
	dhd_exit_wlan_mem();
#endif /* CONFIG_BROADCOM_WIFI_RESERVED_MEM */
	return 0;
}

#ifndef BCMDHD_MODULAR
/* After the PCIe root complexes have enumerated, before bcmdhd's late_initcall_sync. */
late_initcall(dhd_wlan_init);
#endif /* !BCMDHD_MODULAR */
