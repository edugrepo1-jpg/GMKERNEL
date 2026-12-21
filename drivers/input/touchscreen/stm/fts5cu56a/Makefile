# 7.x: of_gpio.h is gone; reuse the DPU compat shim
ccflags-y += -I$(srctree)/drivers/video/fbdev/exynos/compat
ccflags-y += -DGPIOF_DIR_IN=1 -DGPIOF_DIR_OUT=0
# SPDX-License-Identifier: GPL-2.0
ccflags-y += -Wformat
ccflags-y += -include $(srctree)/$(src)/sec_input_log.h

obj-$(CONFIG_TOUCHSCREEN_STM_FTS5CU56A) += fts_ts.o fts_fwu.o sec_cmd.o sec_tclm_v2.o
