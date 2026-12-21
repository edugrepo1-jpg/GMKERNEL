# 7.x: of_gpio.h is gone; reuse the DPU compat shim
ccflags-y += -I$(srctree)/drivers/video/fbdev/exynos/compat
ccflags-y += -DGPIOF_DIR_IN=1 -DGPIOF_DIR_OUT=0
# SPDX-License-Identifier: GPL-2.0
# $(src) is already an absolute path in 7.x kbuild; do not prepend $(srctree)
ccflags-y += -include $(src)/sec_input_log.h

obj-$(CONFIG_TOUCHSCREEN_SEC_TS_Y79A) += sec_ts.o sec_ts_fw.o sec_ts_fn.o sec_ts_ioctl.o \
	sec_ts_only_vendor.o sec_cmd.o sec_tclm_v2.o
