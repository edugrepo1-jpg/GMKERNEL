"""Exercise the r8s Sweep table and thermal clamp before compiling the Image."""
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory


GPU = Path('drivers/gpu/arm/exynos')


def function(path, signature):
    code = Path(path).read_text()
    start = code.index(signature + '\n{')
    return code[start:code.index('\n}', start) + 2]


header = '''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <errno.h>

#define IS_ENABLED(option) 1
#define CONFIG_MODEL_R8S 1
#define ARRAY_SIZE(values) (sizeof(values) / sizeof((values)[0]))
#define GPU_LOG(...) ((void)0)
#define READ_ONCE(value) (value)
#define WRITE_ONCE(value, new_value) ((value) = (new_value))
#define pr_warn_ratelimited(...) ((void)0)
#define pr_warn_once(...) ((void)0)
#define pr_info(...) ((void)0)
#define min(a, b) ((a) < (b) ? (a) : (b))
#define roundup(value, step) (((value) + (step) - 1) / (step) * (step))

typedef uint32_t u32;
struct dvfs_rate_volt { unsigned long rate; unsigned int volt; };
struct level { unsigned int clock; };
static struct level clocks[] = {{832000}, {800000}, {702000}, {156000}};
static struct level qos[] = {{832000}, {800000}};
static struct level *clock_table = clocks, *clqos_table = qos;
static struct {
    struct { int row; } gpu_dvfs_table_size, gpu_cl_pmqos_table_size;
    unsigned int g3d_cmu_cal_id;
    int gpu_max_clock;
} dt_info = {{4}, {2}, 10, 800000};
static struct { int max_lock, min_lock, cur_clock, clock_lock; } clk_info;
static bool sweep_gpu_fault, runtime_suspending, sweep_pll_active;
static bool cal_r8s_sweep_g3d_active(void) { return sweep_pll_active; }
static unsigned int cal_max = 897000, cal_volt = 737500, cal_levels = 4;
static bool dvfs_enabled = true, tmu = true;
static bool gpex_dvfs_get_status(void) { return dvfs_enabled; }
static bool gpex_thermal_is_enabled(void) { return tmu; }
static bool gpex_pm_get_power_status(void) { return true; }
static unsigned int cal_dfs_get_max_freq(unsigned int id)
{
    assert(id == dt_info.g3d_cmu_cal_id);
    return cal_max;
}
static unsigned int cal_dfs_get_lv_num(unsigned int id)
{
    assert(id == dt_info.g3d_cmu_cal_id);
    return cal_levels;
}
static int cal_dfs_get_rate_asv_table(unsigned int id, struct dvfs_rate_volt *rates)
{
    assert(id == dt_info.g3d_cmu_cal_id);
    rates[0] = (struct dvfs_rate_volt){cal_max, cal_volt};
    return cal_levels;
}
static int gpex_clock_get_table_idx(int clock)
{
    for (unsigned int i = 0; i < ARRAY_SIZE(clocks); i++)
        if (clocks[i].clock == (unsigned int)clock)
            return i;
    return -1;
}
'''

cases = '''
int main(void)
{
    verify_pll_switch();
    r8s_sweep_gpu_table();
    assert(dt_info.gpu_max_clock == 800000);
    verify_g3d_fvmap();
    cal_max = 832000;
    r8s_sweep_gpu_table();
    assert(dt_info.gpu_max_clock == 800000 && clocks[0].clock == 832000);
    cal_max = 897000;
    cal_levels = 49;
    r8s_sweep_gpu_table();
    assert(dt_info.gpu_max_clock == 800000 && clocks[0].clock == 832000);
    cal_levels = 4;
    cal_volt = 0;
    r8s_sweep_gpu_table();
    assert(dt_info.gpu_max_clock == 800000 && clocks[0].clock == 832000);
    cal_volt = 850000;
    r8s_sweep_gpu_table();
    assert(dt_info.gpu_max_clock == 1196000 && clocks[0].clock == 1196000);
    assert(qos[0].clock == 1196000 && clocks[1].clock == 800000);
    assert(gpu_check_target_clock(1196000) == 1196000);
    clk_info.min_lock = 1196000;
    clk_info.max_lock = 702000;
    assert(gpu_check_target_clock(1196000) == 702000);
    dvfs_enabled = false;
    assert(gpu_check_target_clock(1196000) == 702000);
    clk_info.max_lock = 0;
    tmu = false;
    assert(gpu_check_target_clock(1196000) == 800000);
    assert(gpu_check_target_clock(897000) == -EINVAL);
    assert(r8s_pms_khz((514U << 16) | (4U << 8)) == 3341000U);
    assert(r8s_pms_khz((184U << 16) | (4U << 8)) == 1196000U);
    assert(r8s_pms_khz(0) == 0);
    verify_gpu_timeout();
    verify_runtime_off();
    puts("PASS: r8s Sweep G3D voltage, TMU, PLL, fault recovery and runtime PM");
}
'''

fvmap_fixture = '''
#define __iomem
#define STEP_UV 6250
#define FVMAP_SIZE 8192
#define smp_load_acquire(ptr) (*(ptr))
#define smp_store_release(ptr, value) (*(ptr) = (value))
struct rate_volt { u32 rate, volt; };
struct lut_entry { u32 rate; };
struct vclk { struct lut_entry *lut; unsigned int num_rates; };
struct fvmap_header { unsigned int num_of_lv, num_of_pll, o_ratevolt; };
static struct rate_volt *r8s_sweep_g3d_row;
static u32 r8s_sweep_g3d_planned_uv;
static bool reject_write;
static u32 readl(u32 *addr) { return *addr; }
static void writel(u32 value, u32 *addr)
{
    if (!reject_write)
        *addr = value;
}
'''

fvmap_cases = '''
static void verify_g3d_fvmap(void)
{
    static struct rate_volt rows[] = {{897000, 737500}, {832000, 725000}};
    struct lut_entry lut[] = {{897000}, {832000}};
    struct vclk vclk = {lut, 2};
    struct fvmap_header header = {2, 1, 0};

    assert(r8s_sweep_g3d_voltage(897000, 737500, 832000, 725000) == 850000);
    assert(r8s_sweep_g3d_voltage(897000, 737500, 832000, 737500) == 862500);
    assert(r8s_sweep_g3d_voltage(897000, 1000000, 832000, 600000) == 1100000);
    assert(!r8s_sweep_g3d_voltage(832000, 737500, 800000, 725000));
    assert(!r8s_sweep_g3d_voltage(897000, 737500, 832000, 743750));

    reject_write = true;
    r8s_sweep_g3d_fvmap(rows, &vclk, &header);
    assert(!fvmap_r8s_sweep_g3d_ready() && rows[0].volt == 737500);
    reject_write = false;
    header.o_ratevolt = FVMAP_SIZE;
    r8s_sweep_g3d_fvmap(rows, &vclk, &header);
    assert(!fvmap_r8s_sweep_g3d_ready());
    header.o_ratevolt = 0;
    r8s_sweep_g3d_fvmap(rows, &vclk, &header);
    assert(fvmap_r8s_sweep_g3d_ready());
    assert(rows[0].rate == 897000 && rows[0].volt == 850000);
    assert(rows[1].rate == 832000 && rows[1].volt == 725000);
    rows[0].volt = 737500;
    assert(!fvmap_r8s_sweep_g3d_ready());
    rows[0].volt = 850000;
    assert(fvmap_r8s_sweep_g3d_ready());
}
'''

mmu_fixture = '''
typedef uint64_t ktime_t;
struct kbase_device { int unused; };
#define MMU_AS_REG(as_nr, reg) (as_nr)
#define AS_STATUS_AS_ACTIVE 1
#define R8S_MMU_READY_TIMEOUT_US 10000
#define dev_err_ratelimited(...) ((void)0)
static ktime_t now;
static unsigned int active_reads, reads;
static void cpu_relax(void) {}
static ktime_t ktime_get(void) { return now; }
static ktime_t ktime_add_us(ktime_t start, uint64_t us) { return start + us; }
static bool ktime_before(ktime_t start, ktime_t end) { return start < end; }
static u32 kbase_reg_read(struct kbase_device *kbdev, unsigned int as_nr)
{
    (void)kbdev;
    assert(as_nr == 2);
    now += 1000;
    return reads++ < active_reads;
}
static int clock_requests;
static int gpex_clock_set(int target)
{
    clock_requests++;
    clk_info.cur_clock = gpu_check_target_clock(target);
    sweep_pll_active = clk_info.cur_clock == 1196000;
    return 0;
}
static bool clock_write_fails, clock_readback_wrong;
static bool pm_powered = true;
static void mutex_lock(int *count) { assert((*count)++ == 0); }
static void mutex_unlock(int *count) { assert((*count)-- == 1); }
static void gpex_clock_update_time_in_state(int clock) { assert(clock > 0); }
static int cal_r8s_g3d_rate_khz(void)
{
    assert(pm_powered);
    return clock_readback_wrong ? 800000 : clk_info.cur_clock;
}
static void gpex_pm_lock(void) {}
static void gpex_pm_unlock(void) {}
static bool gpex_pm_get_status(bool lock) { assert(!lock); return pm_powered; }
static int gpex_dvfs_set_clock_callback(void) { return 0; }
static int set_clock_using_calapi(int clock)
{
    if (clock_write_fails) return -EIO;
    clk_info.cur_clock = clock;
    sweep_pll_active = false;
    return 0;
}
'''

mmu_cases = '''
static void verify_gpu_timeout(void)
{
    struct kbase_device kbdev = {0};

    tmu = true;
    dvfs_enabled = true;
    clk_info.max_lock = 0;
    clk_info.cur_clock = 800000;
    active_reads = 1000;
    assert(wait_ready(&kbdev, 2) == -ETIMEDOUT);
    assert(reads == 10 && !sweep_gpu_fault);
    gpex_clock_restore_safe_rate();
    assert(clock_requests == 0);

    reads = 0;
    clk_info.cur_clock = 1196000;
    active_reads = 2;
    assert(!wait_ready(&kbdev, 2) && reads == 3);
    assert(!sweep_gpu_fault && gpu_check_target_clock(1196000) == 1196000);

    active_reads = 1000;
    assert(wait_ready(&kbdev, 2) == -ETIMEDOUT);
    assert(sweep_gpu_fault && gpu_check_target_clock(1196000) == 800000);
    clk_info.max_lock = 702000;
    gpex_clock_restore_safe_rate();
    gpex_clock_restore_safe_rate();
    assert(clock_requests == 1 && clk_info.cur_clock == 702000);
    clk_info.max_lock = 0;
    assert(gpu_check_target_clock(1196000) == 800000);

    sweep_gpu_fault = false;
    sweep_pll_active = true;
    clk_info.cur_clock = 800000;
    assert(gpex_clock_note_gpu_fault());
    gpex_clock_restore_safe_rate();
    assert(sweep_gpu_fault && !sweep_pll_active && clock_requests == 2);

    assert(!gpex_clock_note_gpu_fault());
    sweep_pll_active = true;
    clock_write_fails = true;
    assert(gpex_clock_set_suspend_rate(377000) == -EIO);
    assert(!runtime_suspending && sweep_pll_active);
    clock_write_fails = false;
    clock_readback_wrong = true;
    assert(gpex_clock_set_suspend_rate(377000) == -EIO && !runtime_suspending);
    clock_readback_wrong = false;
    pm_powered = false;
    assert(gpex_clock_set_suspend_rate(377000) == -EIO && !runtime_suspending);
    pm_powered = true;
    clk_info.max_lock = 260000;
    assert(!gpex_clock_set_suspend_rate(377000));
    assert(runtime_suspending && !sweep_pll_active && clk_info.cur_clock == 260000);
    gpex_clock_runtime_resume();
    assert(!runtime_suspending && !clk_info.clock_lock);
}
'''

pm_fixture = '''
#define DEFINE_MUTEX(name) int name
#define spin_lock_irqsave(lock, flags) do { (void)(lock); (flags) = 0; } while (0)
#define spin_unlock_irqrestore(lock, flags) do { (void)(lock); (void)(flags); } while (0)
#define msecs_to_jiffies(value) (value)
#define GPU_LOG_DETAILED(...) ((void)0)
#define dev_warn_ratelimited(dev, ...) ((void)(dev))
static struct {
    bool status, timer_active;
    int dvfs_wq, dvfs_work, spinlock, down_requirement, step, polling_speed;
    struct { int down_staycount; } table[1];
    struct { int delay_count; } interactive;
} dvfs = {.status = true, .dvfs_wq = 1, .polling_speed = 20};
static struct { bool power_status; } pm = {true};
struct device { int unused; };
static int starts, stops, secure_off;
static bool reset_pending;
static struct device *dev_get_drvdata(struct device *dev) { return dev; }
static bool kbase_reset_gpu_is_active(struct device *dev) { return dev && reset_pending; }
static void gpex_ifpo_power_up(void) {}
static void gpex_tsg_reset_count(int count) { assert(!count); }
static int gpex_clock_get_cur_clock(void) { return clk_info.cur_clock; }
static void gpex_qos_set_from_clock(int clock) { assert(clock >= 0); }
static void gpexbe_smc_notify_power_off(void)
{
    assert(pm.power_status && runtime_suspending && !sweep_pll_active);
    secure_off++;
}
static void queue_delayed_work_on(int cpu, int queue, int *work, int delay)
{
    assert(cpu == 0 && queue == 1 && work == &dvfs.dvfs_work && delay == 20);
    assert(dvfs.timer_active);
    starts++;
}
static void cancel_delayed_work_sync(int *work)
{
    assert(work == &dvfs.dvfs_work && !dvfs.timer_active);
    stops++;
}
'''

pm_cases = '''
static void verify_runtime_off(void)
{
    struct device dev = {0};

    clk_info.max_lock = 0;
    sweep_pll_active = true;
    gpex_dvfs_start();
    gpex_dvfs_start();
    assert(starts == 1);
    clock_write_fails = true;
    assert(gpex_pm_runtime_off_prepare(&dev) == -EBUSY);
    assert(stops == 1 && starts == 2 && dvfs.timer_active);
    assert(pm.power_status && !runtime_suspending && !secure_off);

    clock_write_fails = false;
    reset_pending = true;
    assert(gpex_pm_runtime_off_prepare(&dev) == -EBUSY);
    assert(pm.power_status && !runtime_suspending && !secure_off);
    assert(starts == 3 && stops == 2 && dvfs.timer_active);

    reset_pending = false;
    assert(!gpex_pm_runtime_off_prepare(&dev));
    assert(stops == 3 && !dvfs.timer_active && secure_off == 1);
    assert(!pm.power_status && runtime_suspending && clk_info.cur_clock == 377000);
}
'''

pll_fixture = '''
enum { PLL_G3D, MUX_CLKCMU_G3D_SWITCH_USER, MUX_CLK_G3D_BUSD,
       CLK_BLK_G3D_UID_GPU_IPCLKPORT_CLK };
struct cmucal_pll_table { unsigned long rate; unsigned short pdiv, mdiv, sdiv; };
static struct cmucal_pll_table hardware = {897000000, 13, 897, 1};
static bool pll_write_fails, mux_readback_fails;
static int mux, writes;

static unsigned long ra_recalc_rate(unsigned int id)
{
    if (id == MUX_CLKCMU_G3D_SWITCH_USER) return 400000000;
    if (id == CLK_BLK_G3D_UID_GPU_IPCLKPORT_CLK && mux) return 400000000;
    return hardware.rate;
}
static int ra_set_value(unsigned int id, unsigned int value)
{
    assert(id == MUX_CLK_G3D_BUSD);
    mux = value;
    return 0;
}
static unsigned long ra_get_value(unsigned int id)
{
    assert(id == MUX_CLK_G3D_BUSD);
    return mux_readback_fails ? 0 : mux;
}
static int ra_set_integer_pll(unsigned int id, struct cmucal_pll_table *config)
{
    assert(id == PLL_G3D && mux == 1);
    writes++;
    if (pll_write_fails && config->rate == 1196000000) return -EIO;
    hardware = *config;
    return 0;
}
'''

pll_cases = '''
static void verify_pll_switch(void)
{
    struct cmucal_pll_table native = hardware;
    struct cmucal_pll_table sweep = {1196000000, 4, 184, 0};

    pll_write_fails = true;
    assert(r8s_sweep_g3d_switch_pll(&sweep, &native) == -EIO);
    assert(writes == 2 && !mux && hardware.rate == native.rate);
    assert(hardware.pdiv == native.pdiv && hardware.mdiv == native.mdiv);
    pll_write_fails = false;
    mux_readback_fails = true;
    assert(r8s_sweep_g3d_switch_pll(&sweep, &native) == -EIO && writes == 2);
    mux_readback_fails = false;
    assert(!r8s_sweep_g3d_switch_pll(&sweep, &native));
    assert(hardware.rate == sweep.rate && !mux);
    assert(!r8s_sweep_g3d_switch_pll(&native, &native));
    assert(hardware.rate == native.rate && !mux);
    assert(hardware.pdiv == native.pdiv && hardware.mdiv == native.mdiv);
}
'''

with TemporaryDirectory(prefix='r8s-sweep-') as directory:
    test = Path(directory) / 'sweep.c'
    binary = Path(directory) / 'sweep'
    test.write_text('\n'.join([
        Path('include/soc/samsung/exynos9830-r8s-sweep.h').read_text(), header,
        fvmap_fixture,
        function('drivers/soc/samsung/cal-if/fvmap.c', 'bool fvmap_r8s_sweep_g3d_ready(void)'),
        function('drivers/soc/samsung/cal-if/fvmap.c',
                 'static u32 r8s_sweep_g3d_voltage(u32 base_khz, u32 base_uv, u32 next_khz, u32 next_uv)'),
        function('drivers/soc/samsung/cal-if/fvmap.c',
                 'static void r8s_sweep_g3d_fvmap(void __iomem *sram, struct vclk *vclk,\n'
                 '\t\t\t       const struct fvmap_header *h)'),
        fvmap_cases,
        function(GPU / 'backend/gpexbe_devicetree.c', 'static void r8s_sweep_gpu_table(void)'),
        function(GPU / 'frontend/gpex_clock.c', 'int gpex_clock_get_max_lock(void)'),
        function(GPU / 'frontend/gpex_clock.c', 'static int gpu_check_target_clock(int clock)'),
        mmu_fixture,
        function(GPU / 'frontend/gpex_clock.c', 'bool gpex_clock_note_gpu_fault(void)'),
        function(GPU / 'frontend/gpex_clock.c', 'static bool gpex_clock_native_rate_confirmed(int ceiling)'),
        function(GPU / 'frontend/gpex_clock.c', 'void gpex_clock_restore_safe_rate(void)'),
        function(GPU / 'frontend/gpex_clock.c', 'int gpex_clock_set_suspend_rate(int clock)'),
        function(GPU / 'frontend/gpex_clock.c', 'void gpex_clock_runtime_resume(void)'),
        function('drivers/gpu/arm/bv_r38p1/mmu/mali_kbase_mmu_hw_direct.c',
                 'static int wait_ready(struct kbase_device *kbdev,\n\t\tunsigned int as_nr)'),
        mmu_cases,
        pm_fixture, '#define CONFIG_MALI_EXYNOS_CLOCK 1\n#define CONFIG_MALI_DDK_VALHALL_R38P1 1',
        function(GPU / 'frontend/gpex_dvfs.c', 'static void gpu_dvfs_timer_control(bool timer_state)'),
        function(GPU / 'frontend/gpex_dvfs.c', 'void gpex_dvfs_start(void)'),
        function(GPU / 'frontend/gpex_dvfs.c', 'void gpex_dvfs_stop(void)'),
        function(GPU / 'frontend/gpex_pm.c', 'int gpex_pm_runtime_off_prepare(struct device *dev)'),
        pm_cases,
        function('drivers/soc/samsung/cal-if/fvmap.c', 'static unsigned long r8s_pms_khz(u32 pms)'),
        pll_fixture,
        function('drivers/soc/samsung/cal-if/cal-if.c',
                 'static int r8s_sweep_g3d_write_pll(struct cmucal_pll_table *pll)'),
        function('drivers/soc/samsung/cal-if/cal-if.c',
                 'static int r8s_sweep_g3d_switch_pll(struct cmucal_pll_table *target,\n'
                 '\t\t\t\t   struct cmucal_pll_table *fallback)'),
        pll_cases,
        cases,
    ]))
    subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror',
                    '-fsanitize=undefined', str(test), '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
