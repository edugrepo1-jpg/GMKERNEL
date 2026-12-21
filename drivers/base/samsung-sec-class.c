// SPDX-License-Identifier: GPL-2.0-only
#include <linux/device.h>
#include <linux/err.h>
#include <linux/export.h>
#include <linux/mutex.h>
#include <linux/samsung-sec-class.h>

static DEFINE_MUTEX(sec_lock);
static struct class *sec_class;
static unsigned int sec_users;

static void samsung_sec_class_put(void *data)
{
	mutex_lock(&sec_lock);
	if (!--sec_users) {
		class_destroy(sec_class);
		sec_class = NULL;
	}
	mutex_unlock(&sec_lock);
}

struct class *devm_samsung_sec_class_get(struct device *dev)
{
	struct class *class;
	int ret;

	mutex_lock(&sec_lock);
	class = sec_class ?: class_create("sec");
	if (!IS_ERR(class)) {
		sec_class = class;
		sec_users++;
	}
	mutex_unlock(&sec_lock);
	if (IS_ERR(class))
		return class;
	ret = devm_add_action_or_reset(dev, samsung_sec_class_put, class);
	return ret ? ERR_PTR(ret) : class;
}
EXPORT_SYMBOL_GPL(devm_samsung_sec_class_get);
