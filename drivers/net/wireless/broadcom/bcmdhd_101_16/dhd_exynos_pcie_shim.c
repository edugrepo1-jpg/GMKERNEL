// SPDX-License-Identifier: GPL-2.0
/*
 * HubbleROM/GMKERNEL: Samsung's Exynos PCIe host API that bcmdhd calls, over the mainline
 * dwc root complex.
 *
 * The stock driver powers the Wi-Fi link up and down through Samsung's own PCIe host
 * (exynos_pcie_pm_resume/suspend). Here the GEN2 root complex brings the link up at boot
 * with WLAN_EN as its vpcie-supply, like GMKERNEL does for the S20 FE's Wi-Fi, so the
 * BCM4375 is enumerated before bcmdhd loads and the link stays up: the power calls succeed
 * without touching it. L1 substates are switched through the PCI core.
 */
#include <linux/export.h>
#include <linux/pci.h>
#include <linux/printk.h>
#include <linux/exynos-pci-ctrl.h>
#include <linux/exynos-pci-noti.h>

#define BCM_PCI_VENDOR	0x14e4

static struct exynos_pcie_register_event *dhd_shim_event;

static struct pci_dev *dhd_shim_wifi_dev(void)
{
	return pci_get_device(BCM_PCI_VENDOR, PCI_ANY_ID, NULL);
}

int exynos_pcie_pm_resume(int ch_num)
{
	struct pci_dev *pdev = dhd_shim_wifi_dev();

	if (!pdev) {
		pr_err("bcmdhd-shim: no Broadcom device on PCIe channel %d\n", ch_num);
		return -ENODEV;
	}
	pci_dev_put(pdev);
	return 0;
}
EXPORT_SYMBOL(exynos_pcie_pm_resume);

void exynos_pcie_pm_suspend(int ch_num)
{
	/* The link stays up: WLAN_EN belongs to the root complex. */
}
EXPORT_SYMBOL(exynos_pcie_pm_suspend);

int exynos_pcie_l1ss_ctrl(int enable, int id)
{
	struct pci_dev *pdev;

	if (!(id & PCIE_L1SS_CTRL_WIFI))
		return 0;
	pdev = dhd_shim_wifi_dev();
	if (!pdev)
		return -ENODEV;
	if (enable)
		pci_enable_link_state(pdev, PCIE_LINK_STATE_L1_1 | PCIE_LINK_STATE_L1_2);
	else
		pci_disable_link_state(pdev, PCIE_LINK_STATE_L1_1 | PCIE_LINK_STATE_L1_2);
	pci_dev_put(pdev);
	return 0;
}
EXPORT_SYMBOL(exynos_pcie_l1ss_ctrl);

int exynos_pcie_register_event(struct exynos_pcie_register_event *reg)
{
	/* Kept for a later link-down hook (AER); no event is raised yet. */
	dhd_shim_event = reg;
	return 0;
}
EXPORT_SYMBOL(exynos_pcie_register_event);

int exynos_pcie_deregister_event(struct exynos_pcie_register_event *reg)
{
	if (dhd_shim_event == reg)
		dhd_shim_event = NULL;
	return 0;
}
EXPORT_SYMBOL(exynos_pcie_deregister_event);

void exynos_pcie_register_dump(int ch_num)
{
	pr_info("bcmdhd-shim: no register dump on the dwc host (channel %d)\n", ch_num);
}
EXPORT_SYMBOL(exynos_pcie_register_dump);
