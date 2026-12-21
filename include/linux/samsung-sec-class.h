/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_SAMSUNG_SEC_CLASS_H
#define _LINUX_SAMSUNG_SEC_CLASS_H

struct class;
struct device;

struct class *devm_samsung_sec_class_get(struct device *dev);

#endif
