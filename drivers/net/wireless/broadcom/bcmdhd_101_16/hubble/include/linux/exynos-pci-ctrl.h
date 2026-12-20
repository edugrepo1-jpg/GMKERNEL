/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Samsung's Exynos PCIe control API (stock 4.19 include/linux/exynos-pci-ctrl.h), kept for
 * bcmdhd. Implemented over the mainline dwc host by dhd_exynos_pcie_shim.c.
 */
#ifndef __EXYNOS_PCIE_CTRL_H
#define __EXYNOS_PCIE_CTRL_H

#define PCIE_L1SS_CTRL_ARGOS		(0x1 << 0)
#define PCIE_L1SS_CTRL_BOOT		(0x1 << 1)
#define PCIE_L1SS_CTRL_CAMERA		(0x1 << 2)
#define PCIE_L1SS_CTRL_MODEM_IF		(0x1 << 3)
#define PCIE_L1SS_CTRL_WIFI		(0x1 << 4)
#define PCIE_L1SS_CTRL_MST		(0x1 << 5)
#define PCIE_L1SS_CTRL_TEST		(0x1 << 31)

int exynos_pcie_l1ss_ctrl(int enable, int id);
int exynos_pcie_pm_resume(int ch_num);
void exynos_pcie_pm_suspend(int ch_num);
void exynos_pcie_register_dump(int ch_num);

#endif
