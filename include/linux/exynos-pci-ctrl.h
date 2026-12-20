/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Samsung's Exynos PCIe control API (stock 4.19 include/linux/exynos-pci-ctrl.h and the
 * functions its vendor drivers declare), implemented by the Exynos 990 host glue. Channel 1
 * is the GEN4 root complex (S5123 modem).
 */
#ifndef __EXYNOS_PCIE_CTRL_H
#define __EXYNOS_PCIE_CTRL_H

#include <linux/types.h>

#define PCIE_L1SS_CTRL_ARGOS		(0x1 << 0)
#define PCIE_L1SS_CTRL_BOOT		(0x1 << 1)
#define PCIE_L1SS_CTRL_CAMERA		(0x1 << 2)
#define PCIE_L1SS_CTRL_MODEM_IF		(0x1 << 3)
#define PCIE_L1SS_CTRL_WIFI		(0x1 << 4)
#define PCIE_L1SS_CTRL_MST		(0x1 << 5)
#define PCIE_L1SS_CTRL_TEST		(0x1 << 31)

int exynos_pcie_host_v1_poweron(int ch_num);
int exynos_pcie_host_v1_poweroff(int ch_num);
int exynos_pcie_rc_chk_link_status(int ch_num);
int exynos_pcie_rc_l1ss_ctrl(int enable, int id);
int exynos_pcie_host_v1_l1ss_ctrl(int enable, int id);
bool exynos_pcie_rc_get_cpl_timeout_state(int ch_num);
void exynos_pcie_rc_set_cpl_timeout_state(int ch_num, bool recovery);
void exynos_pcie_set_ready_cto_recovery(int ch_num);
void exynos_pcie_set_perst_gpio(int ch_num, bool on);
int exynos_pcie_rc_set_outbound_atu(int ch_num, u32 target_addr, u32 offset, u32 size);
int exynos_pcie_rc_set_affinity(int ch_num, int affinity);
int exynos_pcie_rc_lanechange(int ch_num, int lane);
void exynos_pcie_rc_register_dump(int ch_num);

#endif
