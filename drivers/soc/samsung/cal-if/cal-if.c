#include <linux/module.h>
#include <linux/debug-snapshot.h>
#include <soc/samsung/ect_parser.h>
#include <soc/samsung/cal-if.h>
#ifdef CONFIG_EXYNOS9820_BTS
#include <soc/samsung/bts.h>
#endif
#if defined(CONFIG_EXYNOS_BCM_DBG)
#include <soc/samsung/exynos-bcm_dbg.h>
#endif

#include "pwrcal-env.h"
#include "pwrcal-rae.h"
#include "cmucal.h"
#include "ra.h"
#include "acpm_dvfs.h"
#include "fvmap.h"
#include "asv.h"

#include "pmucal_system.h"
#include "pmucal_local.h"
#include "pmucal_cpu.h"
#include "pmucal_dbg.h"
#include "pmucal_cp.h"
#include "pmucal_rae.h"
#include "pmucal_powermode.h"

#include "../exynos-hiu.h"

#ifdef CONFIG_MODEL_R8S
#include <dt-bindings/clock/exynos9830.h>
#include <soc/samsung/exynos9830-r8s-sweep.h>
#include "exynos9830/cmucal-node.h"

static struct cmucal_pll_table r8s_g3d_native_pll;
static struct cmucal_pll_table r8s_g3d_sweep_pll =
	PLL_RATE_MPS(1196000000, 184, 4, 0);
static bool r8s_g3d_override_active;

bool cal_r8s_sweep_g3d_active(void)
{
	return READ_ONCE(r8s_g3d_override_active);
}

int cal_r8s_g3d_rate_khz(void)
{
	return ra_recalc_rate(CLK_BLK_G3D_UID_GPU_IPCLKPORT_CLK) / 1000UL;
}

static int r8s_sweep_g3d_write_pll(struct cmucal_pll_table *pll)
{
	int ret;

	ret = ra_set_integer_pll(PLL_G3D, pll);
	if (!ret && ra_recalc_rate(PLL_G3D) != pll->rate)
		return -EIO;
	return ret;
}

static int r8s_sweep_g3d_switch_pll(struct cmucal_pll_table *target,
				   struct cmucal_pll_table *fallback)
{
	unsigned long safe_rate = ra_recalc_rate(MUX_CLKCMU_G3D_SWITCH_USER);
	int ret;

	/* Keep the GPU supplied and leave the temporary mux only on a locked PLL. */
	if (!safe_rate || safe_rate > min(target->rate, fallback->rate))
		return -EIO;
	ret = ra_set_value(MUX_CLK_G3D_BUSD, 1);
	if (ret || ra_get_value(MUX_CLK_G3D_BUSD) != 1)
		return ret ? ret : -EIO;

	ret = r8s_sweep_g3d_write_pll(target);
	if (!ret) {
		ret = ra_set_value(MUX_CLK_G3D_BUSD, 0);
		if (!ret &&
		    ra_recalc_rate(CLK_BLK_G3D_UID_GPU_IPCLKPORT_CLK) == target->rate)
			return 0;
		ret = ret ? ret : -EIO;
		if (ra_set_value(MUX_CLK_G3D_BUSD, 1))
			return ret;
	}

	if (!r8s_sweep_g3d_write_pll(fallback))
		ra_set_value(MUX_CLK_G3D_BUSD, 0);
	return ret;
}

static int r8s_sweep_g3d_leave(void)
{
	struct cmucal_pll_table *native = &r8s_g3d_native_pll;
	int ret;

	if (!READ_ONCE(r8s_g3d_override_active))
		return 0;

	ret = r8s_sweep_g3d_switch_pll(native, native);
	if (ret) {
		pr_warn_ratelimited("r8s Sweep: G3D native PLL restore failed (%d)\n", ret);
		return ret;
	}
	WRITE_ONCE(r8s_g3d_override_active, false);
	return 0;
}

static int r8s_sweep_g3d_enter(struct vclk *vclk)
{
	struct cmucal_pll_table *native = &r8s_g3d_native_pll;
	unsigned int id = GET_IDX(ACPM_DVFS_G3D);
	unsigned long previous;
	int ret;

	if (!fvmap_r8s_sweep_g3d_ready() ||
	    !vclk || !vclk->lut || vclk->lut[0].rate != R8S_SWEEP_G3D_BASE_KHZ ||
	    vclk->max_freq != R8S_SWEEP_G3D_BASE_KHZ)
		return -EINVAL;
	if (READ_ONCE(r8s_g3d_override_active)) {
		ret = r8s_sweep_g3d_leave();
		if (ret)
			return ret;
	}
	previous = vclk_recalc_rate(ACPM_DVFS_G3D);
	if (!previous || previous > R8S_SWEEP_G3D_BASE_KHZ)
		return -EIO;
	ret = exynos_acpm_set_rate(id, R8S_SWEEP_G3D_BASE_KHZ);
	if (ret)
		return ret;

	if (!fvmap_r8s_sweep_g3d_ready()) {
		ret = -EIO;
		goto restore_acpm;
	}

	native->rate = R8S_SWEEP_G3D_BASE_KHZ * 1000UL;
	ret = ra_get_integer_pll(PLL_G3D, native);
	if (ret || ra_recalc_rate(CLK_BLK_G3D_UID_GPU_IPCLKPORT_CLK) != native->rate) {
		ret = ret ? ret : -EIO;
		goto restore_acpm;
	}

	WRITE_ONCE(r8s_g3d_override_active, true);
	ret = r8s_sweep_g3d_switch_pll(&r8s_g3d_sweep_pll, native);
	if (ret) {
		pr_warn_ratelimited("r8s Sweep: G3D overclock PLL switch failed (%d)\n", ret);
		if (r8s_sweep_g3d_leave())
			return ret;
		goto restore_acpm;
	}
	vclk->vrate = R8S_SWEEP_G3D_KHZ;
	return 0;

restore_acpm:
	if (!exynos_acpm_set_rate(id, previous))
		vclk->vrate = previous;
	return ret;
}

#endif

static DEFINE_SPINLOCK(pmucal_cpu_lock);

unsigned int cal_clk_is_enabled(unsigned int id)
{
	return 0;
}

unsigned long cal_dfs_get_max_freq(unsigned int id)
{
	return vclk_get_max_freq(id);
}

unsigned long cal_dfs_get_min_freq(unsigned int id)
{
	return vclk_get_min_freq(id);
}

unsigned int cal_dfs_get_lv_num(unsigned int id)
{
	return vclk_get_lv_num(id);
}

int cal_dfs_get_bigturbo_max_freq(unsigned int *table)
{
	return vclk_get_bigturbo_table(table);
}

int cal_dfs_set_rate(unsigned int id, unsigned long rate)
{
	struct vclk *vclk;
	int ret;

	if (IS_ACPM_VCLK(id)) {
#ifdef CONFIG_MODEL_R8S
		if (id == ACPM_DVFS_G3D) {
			if (rate == R8S_SWEEP_G3D_KHZ)
				return r8s_sweep_g3d_enter(cmucal_get_node(id));
			ret = r8s_sweep_g3d_leave();
			if (ret)
				return ret;
		}
#endif
		if (cal_check_hiu_dvfs_id && cal_check_hiu_dvfs_id(id))
			ret = exynos_hiu_set_freq(id, rate);
		else
			ret = exynos_acpm_set_rate(GET_IDX(id), rate);
		if (!ret) {
			vclk = cmucal_get_node(id);
			if (vclk)
				vclk->vrate = (unsigned int)rate;
		}
	} else {
		ret = vclk_set_rate(id, rate);
	}

	return ret;
}

int cal_dfs_set_rate_switch(unsigned int id, unsigned long switch_rate)
{
	int ret = 0;

	ret = vclk_set_rate_switch(id, switch_rate);

	return ret;
}

int cal_dfs_set_rate_restore(unsigned int id, unsigned long switch_rate)
{
	int ret = 0;

	ret = vclk_set_rate_restore(id, switch_rate);

	return ret;
}

unsigned long cal_dfs_cached_get_rate(unsigned int id)
{
	unsigned long ret;

	ret = vclk_get_rate(id);

	return ret;
}

unsigned long cal_dfs_get_rate(unsigned int id)
{
	unsigned long ret;

#ifdef CONFIG_MODEL_R8S
	if (id == ACPM_DVFS_G3D && READ_ONCE(r8s_g3d_override_active) &&
	    ra_recalc_rate(CLK_BLK_G3D_UID_GPU_IPCLKPORT_CLK) == R8S_SWEEP_G3D_KHZ * 1000UL)
		return R8S_SWEEP_G3D_KHZ;
#endif
	if (cal_check_hiu_dvfs_id && cal_check_hiu_dvfs_id(id))
		return exynos_hiu_get_freq(id);

	ret = vclk_recalc_rate(id);

	return ret;
}

int cal_dfs_get_rate_table(unsigned int id, unsigned long *table)
{
	int ret;

	ret = vclk_get_rate_table(id, table);

	return ret;
}

int cal_clk_setrate(unsigned int id, unsigned long rate)
{
	int ret = -EINVAL;

	ret = vclk_set_rate(id, rate);

	return ret;
}

unsigned long cal_clk_getrate(unsigned int id)
{
	unsigned long ret = 0;

	ret = vclk_recalc_rate(id);

	return ret;
}

int cal_clk_enable(unsigned int id)
{
	int ret = 0;

	ret = vclk_set_enable(id);

	return ret;
}

int cal_clk_disable(unsigned int id)
{
	int ret = 0;

	ret = vclk_set_disable(id);

	return ret;
}

int cal_qch_init(unsigned int id, unsigned int use_qch)
{
	int ret = 0;

	ret = ra_set_qch(id, use_qch, 0, 0);

	return ret;
}

unsigned int cal_dfs_get_boot_freq(unsigned int id)
{
	return vclk_get_boot_freq(id);
}

unsigned int cal_dfs_get_resume_freq(unsigned int id)
{
	return vclk_get_resume_freq(id);
}

int cal_pd_control(unsigned int id, int on)
{
	unsigned int index;
	int ret;

	if ((id & 0xFFFF0000) != BLKPWR_MAGIC)
		return -1;

	index = id & 0x0000FFFF;

	if (on) {
		ret = pmucal_local_enable(index);
#ifdef CONFIG_EXYNOS9820_BTS
		if (index == 0x7)
			bts_pd_sync(id, on);
#endif
#if defined(CONFIG_EXYNOS_BCM_DBG)
		if (cal_pd_status(id))
			exynos_bcm_dbg_pd_sync(id, true);
#endif
	} else {
#ifdef CONFIG_EXYNOS9820_BTS
		if (index == 0x7)
			bts_pd_sync(id, on);
#endif
#if defined(CONFIG_EXYNOS_BCM_DBG)
		if (cal_pd_status(id))
			exynos_bcm_dbg_pd_sync(id, false);
#endif
		ret = pmucal_local_disable(index);
	}

	return ret;
}

int cal_pd_status(unsigned int id)
{
	unsigned int index;

	if ((id & 0xFFFF0000) != BLKPWR_MAGIC)
		return -1;

	index = id & 0x0000FFFF;

	return pmucal_local_is_enabled(index);
}

int cal_pd_set_smc_id(unsigned int id, int need_smc)
{
	unsigned int index;

	if (need_smc && ((id & 0xFFFF0000) != BLKPWR_MAGIC))
		return -1;

	index = id & 0x0000FFFF;

	pmucal_local_set_smc_id(index, need_smc);

	return 0;
}

int cal_pm_enter(int mode)
{
	return pmucal_system_enter(mode);
}

int cal_pm_exit(int mode)
{
	return pmucal_system_exit(mode);
}

int cal_pm_earlywakeup(int mode)
{
	return pmucal_system_earlywakeup(mode);
}

int cal_cpu_enable(unsigned int cpu)
{
	int ret;

	spin_lock(&pmucal_cpu_lock);
	ret = pmucal_cpu_enable(cpu);
	spin_unlock(&pmucal_cpu_lock);

	return ret;
}

int cal_cpu_disable(unsigned int cpu)
{
	int ret;

	spin_lock(&pmucal_cpu_lock);
	ret = pmucal_cpu_disable(cpu);
	spin_unlock(&pmucal_cpu_lock);

	return ret;
}

int cal_cpu_status(unsigned int cpu)
{
	int ret;

	spin_lock(&pmucal_cpu_lock);
	ret = pmucal_cpu_is_enabled(cpu);
	spin_unlock(&pmucal_cpu_lock);

	return ret;
}

int cal_cluster_enable(unsigned int cluster)
{
	int ret;

	spin_lock(&pmucal_cpu_lock);
	ret = pmucal_cpu_cluster_enable(cluster);
	spin_unlock(&pmucal_cpu_lock);

	return ret;
}

int cal_cluster_disable(unsigned int cluster)
{
	int ret;

	spin_lock(&pmucal_cpu_lock);
	ret = pmucal_cpu_cluster_disable(cluster);
	spin_unlock(&pmucal_cpu_lock);

	return ret;
}

int cal_cluster_status(unsigned int cluster)
{
	int ret;

	spin_lock(&pmucal_cpu_lock);
	ret = pmucal_cpu_cluster_is_enabled(cluster);
	spin_unlock(&pmucal_cpu_lock);

	return ret;
}

int cal_cluster_req_emulation(unsigned int cluster, bool en)
{
	int ret;

	spin_lock(&pmucal_cpu_lock);
	ret = pmucal_cpu_cluster_req_emulation(cluster, en);
	spin_unlock(&pmucal_cpu_lock);

	return ret;
}

extern int cal_is_lastcore_detecting(unsigned int cpu)
{
	return pmucal_is_lastcore_detecting(cpu);
}

int cal_dfs_get_asv_table(unsigned int id, unsigned int *table)
{
	return fvmap_get_voltage_table(id, table);
}

void cal_dfs_set_volt_margin(unsigned int id, int volt)
{
	if (IS_ACPM_VCLK(id))
		exynos_acpm_set_volt_margin(id, volt);
}

int cal_dfs_get_rate_asv_table(unsigned int id,
					struct dvfs_rate_volt *table)
{
	unsigned long rate[48];
	unsigned int volt[48];
	int num_of_entry;
	int idx;

	num_of_entry = cal_dfs_get_rate_table(id, rate);
	if (num_of_entry == 0)
		return 0;

	if (num_of_entry != cal_dfs_get_asv_table(id, volt))
		return 0;

	for (idx = 0; idx < num_of_entry; idx++) {
		table[idx].rate = rate[idx];
		table[idx].volt = volt[idx];
	}

	return num_of_entry;
}

int cal_asv_get_ids_info(unsigned int id)
{
	return asv_get_ids_info(id);
}

int cal_asv_get_grp(unsigned int id)
{
	return asv_get_grp(id);
}

int cal_asv_get_tablever(void)
{
	return asv_get_table_ver();
}

#ifdef CONFIG_CP_PMUCAL
int cal_cp_init(void)
{
	return pmucal_cp_init();
}

int cal_cp_status(void)
{
	return pmucal_cp_status();
}

int cal_cp_reset_assert(void)
{
	return pmucal_cp_reset_assert();
}

int cal_cp_reset_release(void)
{
	return pmucal_cp_reset_release();
}

void cal_cp_active_clear(void)
{
	pmucal_cp_active_clear();
}

void cal_cp_reset_req_clear(void)
{
	pmucal_cp_reset_req_clear();
}

void cal_cp_enable_dump_pc_no_pg(void)
{
	pmucal_cp_enable_dump_pc_no_pg();
}

void cal_cp_disable_dump_pc_no_pg(void)
{
	pmucal_cp_disable_dump_pc_no_pg();
}
#endif

int __init cal_if_init(void *dev)
{
	static int cal_initialized;
	struct resource res;
	int ret;

	if (cal_initialized == 1)
		return 0;

	ect_parse_binary_header();

	vclk_initialize();

	if (cal_data_init)
		cal_data_init();

	ret = pmucal_rae_init();
	if (ret < 0)
		return ret;

	ret = pmucal_system_init();
	if (ret < 0)
		return ret;

	ret = pmucal_local_init();
	if (ret < 0)
		return ret;

	ret = pmucal_cpu_init();
	if (ret < 0)
		return ret;

	ret = pmucal_cpuinform_init();
	if (ret < 0)
		return ret;

	pmucal_dbg_init();

#ifdef CONFIG_CP_PMUCAL
	ret = pmucal_cp_initialize();
	if (ret < 0)
		return ret;
#endif

	exynos_acpm_set_device(dev);

	if (of_address_to_resource(dev, 0, &res) == 0)
		cmucal_dbg_set_cmu_top_base(res.start);

	if (of_address_to_resource(dev, 1, &res) == 0)
		cmucal_dbg_set_cmu_cpucl0_base(res.start);

	if (of_address_to_resource(dev, 2, &res) == 0)
		cmucal_dbg_set_cmu_g3d_base(res.start);

	if (of_address_to_resource(dev, 3, &res) == 0)
		cmucal_dbg_set_hpm_big_base(res.start);

	if (of_address_to_resource(dev, 4, &res) == 0)
		cmucal_dbg_set_cmu_cpucl2_base(res.start);

	cal_initialized = 1;

	return 0;
}
