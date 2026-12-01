#include <linux/types.h>
#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/io.h>
#include <linux/debugfs.h>
#include <linux/uaccess.h>
#include <linux/kobject.h>
#include <linux/mutex.h>
#include <linux/seq_file.h>
#include <soc/samsung/cal-if.h>
#if defined(CONFIG_MODEL_R8S)
#include <dt-bindings/clock/exynos9830.h>
#include <soc/samsung/ect_parser.h>
#include <soc/samsung/exynos9830-r8s-sweep.h>
#endif

#include "fvmap.h"
#include "cmucal.h"
#include "vclk.h"
#include "ra.h"
#include "acpm_dvfs.h"

#define FVMAP_SIZE		(SZ_8K)
#define STEP_UV			(6250)

void __iomem *fvmap_base;
void __iomem *sram_fvmap_base;

static int init_margin_table[MAX_MARGIN_ID];
static int volt_offset_percent = 0;
static int percent_margin_table[MAX_MARGIN_ID];
static DEFINE_MUTEX(percent_margin_lock);

static int __init get_mif_volt(char *str)
{
	int volt;

	get_option(&str, &volt);
	init_margin_table[MARGIN_MIF] = volt;

	return 0;
}
early_param("mif", get_mif_volt);

static int __init get_int_volt(char *str)
{
	int volt;

	get_option(&str, &volt);
	init_margin_table[MARGIN_INT] = volt;

	return 0;
}
early_param("int", get_int_volt);

static int __init get_big_volt(char *str)
{
	int volt;

	get_option(&str, &volt);
	init_margin_table[MARGIN_BIG] = volt;

	return 0;
}
early_param("big", get_big_volt);

static int __init get_mid_volt(char *str)
{
	int volt;

	get_option(&str, &volt);
	init_margin_table[MARGIN_MID] = volt;

	return 0;
}
early_param("mid", get_mid_volt);

static int __init get_lit_volt(char *str)
{
	int volt;

	get_option(&str, &volt);
	init_margin_table[MARGIN_LIT] = volt;

	return 0;
}
early_param("lit", get_lit_volt);

static int __init get_g3d_volt(char *str)
{
	int volt;

	get_option(&str, &volt);
	init_margin_table[MARGIN_G3D] = volt;

	return 0;
}
early_param("g3d", get_g3d_volt);

static int __init get_intcam_volt(char *str)
{
	int volt;

	get_option(&str, &volt);
	init_margin_table[MARGIN_INTCAM] = volt;

	return 0;
}
early_param("intcam", get_intcam_volt);

static int __init get_cam_volt(char *str)
{
	int volt;

	get_option(&str, &volt);
	init_margin_table[MARGIN_CAM] = volt;

	return 0;
}
early_param("cam", get_cam_volt);

static int __init get_disp_volt(char *str)
{
	int volt;

	get_option(&str, &volt);
	init_margin_table[MARGIN_DISP] = volt;

	return 0;
}
early_param("disp", get_disp_volt);

static int __init get_g3dm_volt(char *str)
{
	int volt;

	get_option(&str, &volt);
	init_margin_table[MARGIN_G3DM] = volt;

	return 0;
}
early_param("g3dm", get_g3dm_volt);

static int __init get_cp_volt(char *str)
{
	int volt;

	get_option(&str, &volt);
	init_margin_table[MARGIN_CP] = volt;

	return 0;
}
early_param("cp", get_cp_volt);

static int __init get_fsys0_volt(char *str)
{
	int volt;

	get_option(&str, &volt);
	init_margin_table[MARGIN_FSYS0] = volt;

	return 0;
}
early_param("fsys0", get_fsys0_volt);

static int __init get_aud_volt(char *str)
{
	int volt;

	get_option(&str, &volt);
	init_margin_table[MARGIN_AUD] = volt;

	return 0;
}
early_param("aud", get_aud_volt);

static int __init get_iva_volt(char *str)
{
	int volt;

	get_option(&str, &volt);
	init_margin_table[MARGIN_IVA] = volt;

	return 0;
}
early_param("iva", get_iva_volt);

static int __init get_score_volt(char *str)
{
	int volt;

	get_option(&str, &volt);
	init_margin_table[MARGIN_SCORE] = volt;

	return 0;
}
early_param("score", get_score_volt);

static int __init get_npu_volt(char *str)
{
	int volt;

	get_option(&str, &volt);
	init_margin_table[MARGIN_NPU] = volt;

	return 0;
}
early_param("npu", get_npu_volt);

static int __init get_mfc_volt(char *str)
{
	int volt;

	get_option(&str, &volt);
	init_margin_table[MARGIN_MFC] = volt;

	return 0;
}
early_param("mfc", get_mfc_volt);

static int __init get_dsp_volt(char *str)
{
	int volt;

	get_option(&str, &volt);
	init_margin_table[MARGIN_DSP] = volt;

	return 0;
}
early_param("dsp", get_dsp_volt);

static int __init get_dnc_volt(char *str)
{
	int volt;

	get_option(&str, &volt);
	init_margin_table[MARGIN_DNC] = volt;

	return 0;
}
early_param("dnc", get_dnc_volt);

static int __init get_tnr_volt(char *str)
{
	int volt;

	get_option(&str, &volt);
	init_margin_table[MARGIN_TNR] = volt;

	return 0;
}
early_param("tnr", get_tnr_volt);

static int __init get_percent_margin_volt(char *str)
{
	int percent;

	get_option(&str, &percent);
	volt_offset_percent = percent;

	return 0;
}
early_param("volt_offset_percent", get_percent_margin_volt);

int fvmap_set_raw_voltage_table(unsigned int id, int uV)
{
	struct fvmap_header *fvmap_header;
	struct rate_volt_header *fv_table;
	int num_of_lv;
	int idx, i;

	idx = GET_IDX(id);

	fvmap_header = sram_fvmap_base;
	fv_table = sram_fvmap_base + fvmap_header[idx].o_ratevolt;
	num_of_lv = fvmap_header[idx].num_of_lv;

	for (i = 0; i < num_of_lv; i++)
		fv_table->table[i].volt += uV;

	return 0;
}

int fvmap_get_voltage_table(unsigned int id, unsigned int *table)
{
	struct fvmap_header *fvmap_header = fvmap_base;
	struct rate_volt_header *fv_table;
	int idx, i;
	int num_of_lv;

	if (!IS_ACPM_VCLK(id))
		return 0;

	idx = GET_IDX(id);

	fvmap_header = fvmap_base;
	fv_table = fvmap_base + fvmap_header[idx].o_ratevolt;
	num_of_lv = fvmap_header[idx].num_of_lv;

	for (i = 0; i < num_of_lv; i++)
		table[i] = fv_table->table[i].volt;

	return num_of_lv;

}

int fvmap_get_raw_voltage_table(unsigned int id)
{
	struct fvmap_header *fvmap_header;
	struct rate_volt_header *fv_table;
	int idx, i;
	int num_of_lv;
	unsigned int table[20];

	idx = GET_IDX(id);

	fvmap_header = sram_fvmap_base;
	fv_table = sram_fvmap_base + fvmap_header[idx].o_ratevolt;
	num_of_lv = fvmap_header[idx].num_of_lv;

	for (i = 0; i < num_of_lv; i++)
		table[i] = fv_table->table[i].volt;

	for (i = 0; i < num_of_lv; i++)
		printk("dvfs id : %d  %d Khz : %d uv\n", ACPM_VCLK_TYPE | id, fv_table->table[i].rate, table[i]);

	return 0;
}

static void check_percent_margin(struct rate_volt_header *head, unsigned int num_of_lv)
{
	int org_volt;
	int percent_volt;
	int i;

	if (!volt_offset_percent)
		return;

	for (i = 0; i < num_of_lv; i++) {
		org_volt = head->table[i].volt;
		percent_volt = org_volt * volt_offset_percent / 100;
		head->table[i].volt = org_volt + rounddown(percent_volt, STEP_UV);
	}
}

static int get_vclk_id_from_margin_id(int margin_id)
{
	int size = cmucal_get_list_size(ACPM_VCLK_TYPE);
	int i;
	struct vclk *vclk;

	for (i = 0; i < size; i++) {
		vclk = cmucal_get_node(ACPM_VCLK_TYPE | i);

		if (vclk->margin_id == margin_id)
			return i;
	}

	return -EINVAL;
}

#define attr_percent(margin_id, type)								\
static ssize_t show_##type##_percent								\
(struct kobject *kobj, struct kobj_attribute *attr, char *buf)					\
{												\
	return snprintf(buf, PAGE_SIZE, "%d\n", READ_ONCE(percent_margin_table[margin_id]));		\
}												\
												\
static ssize_t store_##type##_percent								\
(struct kobject *kobj, struct kobj_attribute *attr, const char *buf, size_t count)		\
{												\
	int input, vclk_id, ret;									\
												\
	if (kstrtoint(buf, 10, &input))								\
		return -EINVAL;									\
												\
	if (input < -100 || input > 100)							\
		return -EINVAL;									\
												\
	vclk_id = get_vclk_id_from_margin_id(margin_id);					\
	if (vclk_id == -EINVAL)									\
		return vclk_id;									\
	ret = mutex_lock_interruptible(&percent_margin_lock);	\
	if (ret)	\
		return ret;	\
	ret = exynos_acpm_set_volt_margin(vclk_id | ACPM_VCLK_TYPE, input);	\
	if (!ret)	\
		WRITE_ONCE(percent_margin_table[margin_id], input);	\
	mutex_unlock(&percent_margin_lock);	\
	if (ret)	\
		return ret < 0 ? ret : -EIO;	\
												\
	return count;										\
}												\
												\
static struct kobj_attribute type##_percent =							\
__ATTR(type##_percent, 0600,									\
	show_##type##_percent, store_##type##_percent)

attr_percent(MARGIN_MIF, mif_margin);
attr_percent(MARGIN_INT, int_margin);
attr_percent(MARGIN_BIG, big_margin);
attr_percent(MARGIN_MID, mid_margin);
attr_percent(MARGIN_LIT, lit_margin);
attr_percent(MARGIN_G3D, g3d_margin);
attr_percent(MARGIN_INTCAM, intcam_margin);
attr_percent(MARGIN_CAM, cam_margin);
attr_percent(MARGIN_DISP, disp_margin);
attr_percent(MARGIN_CP, cp_margin);
attr_percent(MARGIN_FSYS0, fsys0_margin);
attr_percent(MARGIN_AUD, aud_margin);
attr_percent(MARGIN_IVA, iva_margin);
attr_percent(MARGIN_SCORE, score_margin);
attr_percent(MARGIN_NPU, npu_margin);
attr_percent(MARGIN_MFC, mfc_margin);

/* Versioned acknowledgement contract for user-selected Hub margins.
 * This confirms ACPM transport acceptance, not a measured silicon voltage.
 */
static ssize_t gmhub_checked_show(struct kobject *kobj,
                                struct kobj_attribute *attr, char *buf)
{
    return snprintf(buf, PAGE_SIZE, "1\n");
}
static struct kobj_attribute gmhub_checked =
    __ATTR(gmhub_checked, 0444, gmhub_checked_show, NULL);

static struct attribute *percent_margin_attrs[] = {
	&gmhub_checked.attr,
	&mif_margin_percent.attr,
	&int_margin_percent.attr,
	&big_margin_percent.attr,
	&mid_margin_percent.attr,
	&lit_margin_percent.attr,
	&g3d_margin_percent.attr,
	&intcam_margin_percent.attr,
	&cam_margin_percent.attr,
	&disp_margin_percent.attr,
	&cp_margin_percent.attr,
	&fsys0_margin_percent.attr,
	&aud_margin_percent.attr,
	&iva_margin_percent.attr,
	&score_margin_percent.attr,
	&npu_margin_percent.attr,
	&mfc_margin_percent.attr,
	NULL,
};

static const struct attribute_group percent_margin_group = {
	.attrs = percent_margin_attrs,
};

#ifdef CONFIG_SEC_FACTORY
#ifdef CONFIG_SOC_EXYNOS9830
#include <soc/samsung/ect_parser.h>
#include <soc/samsung/cal-if.h>
#include "asv.h"

#define VUP_0 12500
#define VUP_1 25000

enum spec_volt_type {
	ASV_G_FUSED = 0,
	ASV_G_GRP
};

static int asv_g_yield_volt[4];

static int __init get_mvup(char *str)
{
	asv_g_yield_volt[1] = VUP_0;

	return 0;
}
early_param("mvup", get_mvup);

static int __init get_bvup(char *str)
{
	asv_g_yield_volt[2] = VUP_1;

	return 0;
}
early_param("bvup", get_bvup);

static int __init get_gvup(char *str)
{
	asv_g_yield_volt[3] = VUP_1;

	return 0;
}
early_param("gvup", get_gvup);

static ssize_t show_asv_g_spec(int id, enum spec_volt_type type, char *buf)
{
	void *gen_block;
	struct ect_gen_param_table *spec;
	int asv_tbl_ver, asv_grp, tbl_size, j, vtyp_freq, num_lv;
	unsigned int fused_volt, grp_volt = 0, volt;
	struct dvfs_rate_volt rate_volt[48];
	unsigned int (*spec_table)[10];
	char *spec_table_name[4] = { "SPEC_CPUCL0", "SPEC_CPUCL1", "SPEC_CPUCL2", "SPEC_G3D" };
	int cal_id[4] = { ACPM_VCLK_TYPE | 2, ACPM_VCLK_TYPE | 3, ACPM_VCLK_TYPE | 4, ACPM_VCLK_TYPE | 10 };
	ssize_t size = 0;

	asv_tbl_ver = asv_get_table_ver();
	if (asv_tbl_ver < 3) {
		pr_err("%s: Do not support ASV-G under ASV table version 3\n", __func__);
		goto out;
	}

	gen_block = ect_get_block("GEN");
	if (gen_block == NULL) {
		pr_err("%s: Failed to get gen block from ECT\n", __func__);
		goto out;
	}

	asv_grp = asv_get_grp(cal_id[id]);
	if (!asv_grp) {
		pr_err("%s: There has no ASV-G information for %s group 0\n", __func__, spec_table_name[id]);
		goto out;
	}

	spec = ect_gen_param_get_table(gen_block, spec_table_name[id]);
	if (spec == NULL) {
		pr_err("%s: Failed to get spec table from ECT\n", __func__);
		goto out;
	}
	spec_table = (unsigned int (*)[10])spec->parameter;

	for (j = 0; j < spec->num_of_row; j++) {
		if (spec_table[j][0] == asv_tbl_ver) {
			grp_volt = spec_table[j][asv_grp + 1];
			vtyp_freq = spec_table[j][1];
			break;
		}
	}

	if (!grp_volt) {
		pr_err("%s: Failed to get grp volt\n", __func__);
		goto out;
	}

	num_lv = cal_dfs_get_lv_num(cal_id[id]);
	tbl_size = cal_dfs_get_rate_asv_table(cal_id[id], rate_volt);
	if (!tbl_size) {
		pr_err("%s: Failed to get asv table\n", __func__);
		goto out;
	}

	for (j = 0; j < num_lv; j++){
		if (rate_volt[j].rate == vtyp_freq) {
			fused_volt = rate_volt[j].volt;
			break;
		}
	}
	if (j == num_lv) {
		pr_err("%s: There has no frequency %d on %d domain\n", __func__, vtyp_freq, spec_table_name[id]);
		goto out;
	}

	fused_volt -= asv_g_yield_volt[id];

	volt = (type == ASV_G_FUSED) ? fused_volt : grp_volt;

	size += snprintf(buf + size, PAGE_SIZE, "%d\n", volt);
out:

	return size;
}

#define asv_g_spec(domain, id)									\
static ssize_t show_asv_g_spec_##domain##_fused_volt						\
(struct kobject *kobj, struct kobj_attribute *attr, char *buf)					\
{												\
	return show_asv_g_spec(id, ASV_G_FUSED, buf);						\
}												\
static struct kobj_attribute asv_g_spec_##domain##_fused_volt =					\
__ATTR(domain##_fused_volt, 0400, show_asv_g_spec_##domain##_fused_volt, NULL);	\
static ssize_t show_asv_g_spec_##domain##_grp_volt						\
(struct kobject *kobj, struct kobj_attribute *attr, char *buf)					\
{												\
	return show_asv_g_spec(id, ASV_G_GRP, buf);						\
}												\
static struct kobj_attribute asv_g_spec_##domain##_grp_volt =					\
__ATTR(domain##_grp_volt, 0400, show_asv_g_spec_##domain##_grp_volt, NULL)

#define asv_g_spec_attr(domain)									\
	&asv_g_spec_##domain##_fused_volt.attr,							\
	&asv_g_spec_##domain##_grp_volt.attr

asv_g_spec(cpucl0, 0);
asv_g_spec(cpucl1, 1);
asv_g_spec(cpucl2, 2);
asv_g_spec(g3d, 3);

static struct attribute *asv_g_spec_attrs[] = {
	asv_g_spec_attr(cpucl0),
	asv_g_spec_attr(cpucl1),
	asv_g_spec_attr(cpucl2),
	asv_g_spec_attr(g3d),
	NULL,
};

static const struct attribute_group asv_g_spec_grp = {
	.attrs = asv_g_spec_attrs,
};
#endif
#endif /* CONFIG_SEC_FACTORY */

#if defined(CONFIG_MODEL_R8S)
static struct rate_volt __iomem *r8s_sweep_g3d_row;
static u32 r8s_sweep_g3d_planned_uv;

bool fvmap_r8s_sweep_g3d_ready(void)
{
	/* Pair with publication of the planned voltage at FVMAP initialization. */
	struct rate_volt __iomem *row = smp_load_acquire(&r8s_sweep_g3d_row);

	return row && readl(&row->rate) == R8S_SWEEP_G3D_BASE_KHZ &&
	       readl(&row->volt) == r8s_sweep_g3d_planned_uv;
}

static u32 r8s_sweep_g3d_voltage(u32 base_khz, u32 base_uv, u32 next_khz, u32 next_uv)
{
	u32 slope, target_uv;

	if (base_khz != R8S_SWEEP_G3D_BASE_KHZ || !next_khz ||
	    next_khz >= base_khz || base_uv < 600000 ||
	    base_uv >= R8S_SWEEP_G3D_MAX_UV || !next_uv || next_uv > base_uv)
		return 0;

	slope = (base_uv - next_uv) * 1000U / (base_khz - next_khz);
	slope = slope ? min(slope, 5000U) : 250U;
	target_uv = base_uv + R8S_SWEEP_G3D_TRIM_UV +
		    slope * (R8S_SWEEP_G3D_KHZ - base_khz) / 1000U;
	return min(R8S_SWEEP_G3D_MAX_UV, roundup(target_uv, (u32)STEP_UV));
}

static void r8s_sweep_g3d_fvmap(void __iomem *sram, struct vclk *vclk,
			       const struct fvmap_header *h)
{
	struct rate_volt __iomem *rows;
	u32 base_khz, base_uv, next_khz, target_uv;

	if (!vclk->lut || vclk->num_rates < 2 || h->num_of_lv != vclk->num_rates ||
	    h->num_of_pll != 1 || h->o_ratevolt % sizeof(u32) ||
	    h->o_ratevolt > FVMAP_SIZE - h->num_of_lv * sizeof(*rows))
		return;

	rows = sram + h->o_ratevolt;
	base_khz = readl(&rows[0].rate);
	base_uv = readl(&rows[0].volt);
	next_khz = readl(&rows[1].rate);
	if (base_khz != vclk->lut[0].rate || next_khz != vclk->lut[1].rate)
		return;

	target_uv = r8s_sweep_g3d_voltage(base_khz, base_uv, next_khz,
					  readl(&rows[1].volt));
	if (!target_uv)
		return;

	/* Sweep's PLL mode raises the voltage of the existing firmware level. */
	writel(target_uv, &rows[0].volt);
	if (readl(&rows[0].volt) != target_uv || readl(&rows[0].rate) != base_khz) {
		writel(base_uv, &rows[0].volt);
		return;
	}

	r8s_sweep_g3d_planned_uv = target_uv;
	/* Publish the expected voltage before readers can inspect the row. */
	smp_store_release(&r8s_sweep_g3d_row, rows);
	pr_info("r8s Sweep: G3D firmware level %u kHz, voltage %u -> %u uV\n",
		base_khz, base_uv, target_uv);
}

static unsigned long r8s_pms_khz(u32 pms)
{
	u32 p = (pms >> 8) & 0x3f;
	u32 m = (pms >> 16) & 0x3ff;

	return p ? (26000UL * m / p) >> (pms & 7) : 0;
}

static void r8s_sweep_prime_fvmap(void __iomem *sram, struct vclk *vclk,
				 const struct fvmap_header *h)
{
	const u32 target_pms = (514U << 16) | (4U << 8);
	const u32 max_uv = 1100000;
	struct ect_dvfs_domain *ect;
	struct pll_header __iomem *pll;
	struct rate_volt __iomem *rows;
	u32 base_uv, next_uv, next_rate, estimated_uv, slope, pll_off, native_pms;

	if (vclk->id != ACPM_DVFS_CPUCL2 || !vclk->lut || vclk->num_rates < 2 ||
	    vclk->lut[0].rate != R8S_SWEEP_PRIME_NATIVE_KHZ ||
	    vclk->boot_freq == vclk->lut[0].rate || vclk->resume_freq == vclk->lut[0].rate ||
	    h->init_lv == 0 || h->num_of_pll != 1 ||
	    h->num_of_lv != vclk->num_rates || h->num_of_lv > 48 ||
	    h->o_ratevolt % sizeof(u32) ||
	    h->o_ratevolt > FVMAP_SIZE - h->num_of_lv * sizeof(*rows) ||
	    h->o_members % sizeof(u16) || h->o_members > FVMAP_SIZE - sizeof(u16))
		return;

	ect = ect_dvfs_get_domain(ect_get_block(BLOCK_DVFS), vclk->name);
	if (!ect || !ect->list_level || ect->num_of_level != vclk->num_rates ||
	    ect->list_level[0].level != R8S_SWEEP_PRIME_NATIVE_KHZ)
		return;

	pll_off = readw(sram + h->o_members);
	if (pll_off % sizeof(u32) || pll_off > FVMAP_SIZE - sizeof(*pll) - sizeof(u32))
		return;
	pll = sram + pll_off;
	rows = sram + h->o_ratevolt;
	native_pms = readl(&pll->pms[0]);
	if (!readw(&pll->level) || readl(&pll->addr) != 0xad20005c ||
	    readl(&rows[0].rate) != R8S_SWEEP_PRIME_NATIVE_KHZ ||
	    r8s_pms_khz(native_pms) != R8S_SWEEP_PRIME_NATIVE_KHZ)
		return;

	next_rate = readl(&rows[1].rate);
	base_uv = readl(&rows[0].volt);
	next_uv = readl(&rows[1].volt);
	if (next_rate != vclk->lut[1].rate || !next_rate ||
	    next_rate >= R8S_SWEEP_PRIME_NATIVE_KHZ ||
	    !next_uv || next_uv > base_uv || base_uv < 600000 || base_uv > max_uv)
		return;

	/* Sweep extrapolates the top two OPPs, adds 50 mV and applies a 1.1 V ceiling. */
	slope = next_uv < base_uv ? min(5000U, (base_uv - next_uv) * 1000 /
					  (R8S_SWEEP_PRIME_NATIVE_KHZ - next_rate)) : 250U;
	estimated_uv = base_uv + 50000 + slope *
		       (R8S_SWEEP_PRIME_KHZ - R8S_SWEEP_PRIME_NATIVE_KHZ) / 1000;
	estimated_uv = min(max_uv, roundup(estimated_uv, (u32)STEP_UV));

	writel(estimated_uv, &rows[0].volt);
	writel(target_pms, &pll->pms[0]);
	writel(R8S_SWEEP_PRIME_KHZ, &rows[0].rate);
	/* The shared row must be complete before publishing it to cpufreq. */
	wmb();
	if (readl(&rows[0].rate) != R8S_SWEEP_PRIME_KHZ ||
	    readl(&rows[0].volt) != estimated_uv || readl(&pll->pms[0]) != target_pms) {
		writel(R8S_SWEEP_PRIME_NATIVE_KHZ, &rows[0].rate);
		writel(native_pms, &pll->pms[0]);
		writel(base_uv, &rows[0].volt);
		return;
	}
	ect->list_level[0].level = R8S_SWEEP_PRIME_KHZ;
	ect->list_level[0].level_en = 1;
	vclk->lut[0].rate = R8S_SWEEP_PRIME_KHZ;
	vclk->max_freq = R8S_SWEEP_PRIME_KHZ;
	pr_info("r8s Sweep: prime firmware row %u kHz, planned %u uV\n",
		R8S_SWEEP_PRIME_KHZ, estimated_uv);
}
#endif

static void fvmap_copy_from_sram(void __iomem *map_base, void __iomem *sram_base)
{
	volatile struct fvmap_header *fvmap_header, *header;
	struct rate_volt_header *old, *new;
	struct clocks *clks;
	struct pll_header *plls;
	struct vclk *vclk;
	unsigned int member_addr;
	unsigned int blk_idx;
	int size, margin;
	int i, j;

	fvmap_header = map_base;
	header = sram_base;

	size = cmucal_get_list_size(ACPM_VCLK_TYPE);

	for (i = 0; i < size; i++) {
		/* load fvmap info */
		fvmap_header[i].dvfs_type = header[i].dvfs_type;
		fvmap_header[i].num_of_lv = header[i].num_of_lv;
		fvmap_header[i].num_of_members = header[i].num_of_members;
		fvmap_header[i].num_of_pll = header[i].num_of_pll;
		fvmap_header[i].num_of_mux = header[i].num_of_mux;
		fvmap_header[i].num_of_div = header[i].num_of_div;
		fvmap_header[i].gearratio = header[i].gearratio;
		fvmap_header[i].init_lv = header[i].init_lv;
		fvmap_header[i].num_of_gate = header[i].num_of_gate;
		fvmap_header[i].reserved[0] = header[i].reserved[0];
		fvmap_header[i].reserved[1] = header[i].reserved[1];
		fvmap_header[i].block_addr[0] = header[i].block_addr[0];
		fvmap_header[i].block_addr[1] = header[i].block_addr[1];
		fvmap_header[i].block_addr[2] = header[i].block_addr[2];
		fvmap_header[i].o_members = header[i].o_members;
		fvmap_header[i].o_ratevolt = header[i].o_ratevolt;
		fvmap_header[i].o_tables = header[i].o_tables;

		vclk = cmucal_get_node(ACPM_VCLK_TYPE | i);
		if (vclk == NULL)
			continue;
		pr_info("dvfs_type : %s - id : %x\n",
				vclk->name, fvmap_header[i].dvfs_type);
		pr_info("  num_of_lv      : %d\n", fvmap_header[i].num_of_lv);
		pr_info("  num_of_members : %d\n", fvmap_header[i].num_of_members);

		old = sram_base + fvmap_header[i].o_ratevolt;
		new = map_base + fvmap_header[i].o_ratevolt;

		check_percent_margin(old, fvmap_header[i].num_of_lv);

		margin = init_margin_table[vclk->margin_id];
		if (margin)
			cal_dfs_set_volt_margin(i | ACPM_VCLK_TYPE, margin);

		for (j = 0; j < fvmap_header[i].num_of_members; j++) {
			clks = sram_base + fvmap_header[i].o_members;

			if (j < fvmap_header[i].num_of_pll) {
				plls = sram_base + clks->addr[j];
				member_addr = plls->addr - 0x90000000;
			} else {

				member_addr = (clks->addr[j] & ~0x3) & 0xffff;
				blk_idx = clks->addr[j] & 0x3;

				member_addr |= ((fvmap_header[i].block_addr[blk_idx]) << 16) - 0x90000000;
			}


			vclk->list[j] = cmucal_get_id_by_addr(member_addr);

			if (vclk->list[j] == INVALID_CLK_ID)
				pr_info("  Invalid addr :0x%x\n", member_addr);
			else
				pr_info("  DVFS CMU addr:0x%x\n", member_addr);
		}

#if defined(CONFIG_MODEL_R8S)
		if (vclk->id == ACPM_DVFS_CPUCL2) {
			r8s_sweep_prime_fvmap(sram_base, vclk,
					      (const struct fvmap_header *)&fvmap_header[i]);
			if (vclk->max_freq != R8S_SWEEP_PRIME_KHZ)
				pr_warn("r8s Sweep: prime firmware row did not pass validation\n");
		} else if (vclk->id == ACPM_DVFS_G3D) {
			r8s_sweep_g3d_fvmap(sram_base, vclk,
					    (const struct fvmap_header *)&fvmap_header[i]);
			if (!fvmap_r8s_sweep_g3d_ready())
				pr_warn("r8s Sweep: G3D firmware voltage did not pass validation\n");
		}
#endif
		for (j = 0; j < fvmap_header[i].num_of_lv; j++) {
			new->table[j].rate = old->table[j].rate;
			new->table[j].volt = old->table[j].volt;
			pr_info("  lv : [%7d], volt = %d uV (%d %%) \n",
					new->table[j].rate, new->table[j].volt,
					volt_offset_percent);
		}
	}
}

#if defined(CONFIG_MODEL_R8S) && defined(CONFIG_DEBUG_FS)
static int r8s_fvmap_show(struct seq_file *seq, void *unused)
{
	static const unsigned int domains[] = { ACPM_DVFS_CPUCL2, ACPM_DVFS_G3D };
	const struct fvmap_header *map = fvmap_base;
	int domain, level;

	for (domain = 0; domain < ARRAY_SIZE(domains); domain++) {
		unsigned int index = GET_IDX(domains[domain]);
		const struct rate_volt *rows;
		const struct fvmap_header *header;
		struct vclk *vclk;

		if (index >= cmucal_get_list_size(ACPM_VCLK_TYPE))
			return -ENODEV;
		vclk = cmucal_get_node(domains[domain]);
		if (!vclk)
			return -ENODEV;
		header = &map[index];
		if (!header->num_of_lv || header->o_ratevolt >= FVMAP_SIZE ||
		    header->o_ratevolt % __alignof__(*rows) ||
		    header->num_of_lv > (FVMAP_SIZE - header->o_ratevolt) / sizeof(*rows))
			return -EINVAL;

		rows = (const void *)map + header->o_ratevolt;
		seq_printf(seq, "%s kHz uV\n", vclk->name);
		for (level = 0; level < header->num_of_lv; level++)
			seq_printf(seq, "%u %u\n", rows[level].rate, rows[level].volt);
	}

	return 0;
}
DEFINE_SHOW_ATTRIBUTE(r8s_fvmap);
#endif

int fvmap_init(void __iomem *sram_base)
{
	void __iomem *map_base;
	struct kobject *kobj;
#ifdef CONFIG_SEC_FACTORY
	struct kobject *asv_g_kobj;
#endif /* CONFIG_SEC_FACTORY */

	map_base = kzalloc(FVMAP_SIZE, GFP_KERNEL);
	if (!map_base)
		return -ENOMEM;

	fvmap_base = map_base;
	sram_fvmap_base = sram_base;
	pr_info("%s:fvmap initialize %p\n", __func__, sram_base);
	fvmap_copy_from_sram(map_base, sram_base);
#if defined(CONFIG_MODEL_R8S) && defined(CONFIG_DEBUG_FS)
	debugfs_create_file("r8s_fvmap", 0400, NULL, NULL, &r8s_fvmap_fops);
#endif

	/* percent margin for each doamin at runtime */
	kobj = kobject_create_and_add("percent_margin", power_kobj);
	if (!kobj)
		pr_err("Fail to create percent_margin kboject\n");

	if (sysfs_create_group(kobj, &percent_margin_group))
		pr_err("Fail to create percent_margin group\n");

#ifdef CONFIG_SEC_FACTORY
#ifdef CONFIG_SOC_EXYNOS9830
	asv_g_kobj = kobject_create_and_add("asv_g_spec", power_kobj);
	if (sysfs_create_group(asv_g_kobj, &asv_g_spec_grp))
		pr_err("Fail to create asv_g_spec group\n");
#endif
#endif /* CONFIG_SEC_FACTORY */

	return 0;
}
