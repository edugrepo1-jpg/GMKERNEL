/* SPDX-License-Identifier: GPL-2.0 */
#ifndef __EXYNOS9830_R8S_SWEEP_H
#define __EXYNOS9830_R8S_SWEEP_H

#define R8S_SWEEP_PRIME_KHZ	3341000U
#define R8S_SWEEP_PRIME_NATIVE_KHZ	3016000U
#define R8S_SWEEP_G3D_KHZ	1196000U
#define R8S_SWEEP_G3D_BASE_KHZ	897000U
#define R8S_SWEEP_G3D_RECOVERY_KHZ	800000
#define R8S_SWEEP_G3D_SUSPEND_KHZ	377000
#define R8S_SWEEP_G3D_TRIM_UV		50000U
#define R8S_SWEEP_G3D_MAX_UV		1100000U

#ifdef CONFIG_MODEL_R8S
#include <linux/types.h>

bool cal_r8s_sweep_g3d_active(void);
int cal_r8s_g3d_rate_khz(void);
bool fvmap_r8s_sweep_g3d_ready(void);
#endif

#endif
