// SPDX-License-Identifier: GPL-2.0-only
/* Power and UART wake handshake for Samsung's userspace Bluetooth HAL. */

#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/gpio/consumer.h>
#include <linux/interrupt.h>
#include <linux/jiffies.h>
#include <linux/kref.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/pm_wakeup.h>
#include <linux/property.h>
#include <linux/regulator/consumer.h>
#include <linux/rfkill.h>
#include <linux/slab.h>
#include <linux/workqueue.h>

#include "samsung_bt.h"

#define BT_CMD_PWR_CTRL		0xbfad
#define BT_CMD_CHIPSET_VERS	0xbfae
#define BT_CMD_GETVAL_VDD_AON	0xbfb1
#define BT_CMD_GETVAL_VDD_DIG	0xbfb2
#define BT_CMD_GETVAL_RESET	0xbfb5

struct samsung_uart_bt {
	struct kref ref;
	struct device *dev;
	struct miscdevice misc;
	struct rfkill *rfkill;
	struct mutex power_lock;
	struct regulator *supply;
	struct gpio_desc *enable;
	struct gpio_desc *wake;
	struct gpio_desc *host_wake;
	struct wakeup_source *tx_ws;
	struct delayed_work idle_work;
	spinlock_t wake_lock;
	unsigned long tx_until;
	int irq;
	bool powered;
	bool supply_on;
	bool removed;
};

static void samsung_bt_idle_work(struct work_struct *work)
{
	struct samsung_uart_bt *bt = container_of(to_delayed_work(work),
						  struct samsung_uart_bt, idle_work);
	unsigned long flags;

	spin_lock_irqsave(&bt->wake_lock, flags);
	if (bt->powered && time_after_eq(jiffies, bt->tx_until)) {
		gpiod_set_value(bt->wake, 0);
		__pm_relax(bt->tx_ws);
	}
	spin_unlock_irqrestore(&bt->wake_lock, flags);
}

void samsung_uart_bt_tx(struct samsung_uart_bt *bt)
{
	unsigned long flags;

	if (!bt)
		return;

	spin_lock_irqsave(&bt->wake_lock, flags);
	if (bt->powered) {
		bt->tx_until = jiffies + HZ;
		__pm_stay_awake(bt->tx_ws);
		gpiod_set_value(bt->wake, 1);
		mod_delayed_work(system_wq, &bt->idle_work, HZ);
	}
	spin_unlock_irqrestore(&bt->wake_lock, flags);
}

static irqreturn_t samsung_bt_host_wake(int irq, void *data)
{
	struct samsung_uart_bt *bt = data;
	unsigned long flags;

	spin_lock_irqsave(&bt->wake_lock, flags);
	if (bt->powered) {
		if (gpiod_get_value(bt->host_wake) > 0)
			pm_stay_awake(bt->dev);
		else
			pm_wakeup_event(bt->dev, 500);
	}
	spin_unlock_irqrestore(&bt->wake_lock, flags);
	return IRQ_HANDLED;
}

static int samsung_bt_set_power(struct samsung_uart_bt *bt, bool on)
{
	unsigned long flags;
	int ret;

	lockdep_assert_held(&bt->power_lock);
	if (on) {
		if (bt->powered)
			return 0;
		if (!bt->supply_on) {
			ret = regulator_enable(bt->supply);
			if (ret)
				return ret;
			bt->supply_on = true;
		}
		/* The SM-G780F ROM loader needs a low pulse before BT_EN rises. */
		msleep(50);
		gpiod_set_value_cansleep(bt->enable, 1);
		msleep(50);
		ret = enable_irq_wake(bt->irq);
		if (ret) {
			gpiod_set_value_cansleep(bt->enable, 0);
			msleep(100);
			if (!regulator_disable(bt->supply))
				bt->supply_on = false;
			return ret;
		}
		spin_lock_irqsave(&bt->wake_lock, flags);
		bt->powered = true;
		spin_unlock_irqrestore(&bt->wake_lock, flags);
		samsung_bt_host_wake(bt->irq, bt);
		return 0;
	}

	if (bt->powered) {
		spin_lock_irqsave(&bt->wake_lock, flags);
		bt->powered = false;
		gpiod_set_value(bt->wake, 0);
		spin_unlock_irqrestore(&bt->wake_lock, flags);
		cancel_delayed_work_sync(&bt->idle_work);
		__pm_relax(bt->tx_ws);
		disable_irq_wake(bt->irq);
		pm_relax(bt->dev);
		gpiod_set_value_cansleep(bt->enable, 0);
		msleep(100);
	}
	if (!bt->supply_on)
		return 0;
	ret = regulator_disable(bt->supply);
	if (!ret)
		bt->supply_on = false;
	return ret;
}

static int samsung_bt_rfkill(void *data, bool blocked)
{
	struct samsung_uart_bt *bt = data;
	int ret;

	mutex_lock(&bt->power_lock);
	ret = bt->removed ? -ENODEV : samsung_bt_set_power(bt, !blocked);
	mutex_unlock(&bt->power_lock);
	return ret;
}

static const struct rfkill_ops samsung_bt_rfkill_ops = { .set_block = samsung_bt_rfkill };

static void samsung_bt_free(struct kref *ref)
{
	struct samsung_uart_bt *bt = container_of(ref, struct samsung_uart_bt, ref);

	kfree(bt);
}

static void samsung_bt_put(void *data)
{
	struct samsung_uart_bt *bt = data;

	kref_put(&bt->ref, samsung_bt_free);
}

static int samsung_bt_open(struct inode *inode, struct file *file)
{
	struct samsung_uart_bt *bt = container_of(file->private_data, struct samsung_uart_bt, misc);
	int ret = nonseekable_open(inode, file);

	if (!ret) {
		file->private_data = bt;
		kref_get(&bt->ref);
	}
	return ret;
}

static int samsung_bt_release(struct inode *inode, struct file *file)
{
	samsung_bt_put(file->private_data);
	return 0;
}

static long samsung_bt_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct samsung_uart_bt *bt = file->private_data;
	int ret = -EINVAL;

	mutex_lock(&bt->power_lock);
	if (bt->removed) {
		ret = -ENODEV;
		goto out;
	}

	switch (cmd) {
	case BT_CMD_PWR_CTRL:
		if (arg <= 1)
			ret = samsung_bt_set_power(bt, arg == 1);
		else if (arg == 2 && bt->powered)
			ret = 0; /* This board keeps the shared supply in retention. */
		break;
	case BT_CMD_CHIPSET_VERS:
		/* QCA6390's board has no separate ASD regulator to unvote. */
		ret = 0;
		break;
	case BT_CMD_GETVAL_RESET:
		ret = gpiod_get_value_cansleep(bt->enable);
		break;
	case BT_CMD_GETVAL_VDD_AON:
	case BT_CMD_GETVAL_VDD_DIG:
		if (bt->supply_on)
			ret = regulator_get_voltage(bt->supply);
		break;
	}
out:
	mutex_unlock(&bt->power_lock);
	return ret;
}

static const struct file_operations samsung_bt_fops = {
	.owner = THIS_MODULE,
	.open = samsung_bt_open,
	.release = samsung_bt_release,
	.unlocked_ioctl = samsung_bt_ioctl,
#ifdef CONFIG_COMPAT
	.compat_ioctl = samsung_bt_ioctl,
#endif
};

static void samsung_bt_unregister_rfkill(void *data)
{
	struct samsung_uart_bt *bt = data;

	rfkill_unregister(bt->rfkill);
	rfkill_destroy(bt->rfkill);
	mutex_lock(&bt->power_lock);
	bt->removed = true;
	samsung_bt_set_power(bt, false);
	mutex_unlock(&bt->power_lock);
}

static void samsung_bt_unregister_misc(void *data)
{
	struct samsung_uart_bt *bt = data;

	misc_deregister(&bt->misc);
}

static void samsung_bt_free_wakeup(void *data)
{
	struct samsung_uart_bt *bt = data;

	wakeup_source_unregister(bt->tx_ws);
	device_init_wakeup(bt->dev, false);
}

static ssize_t extldo_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	/* The r8s uses the PMIC rail shared with WLAN, without an external LDO. */
	return sysfs_emit(buf, "false\n");
}
static DEVICE_ATTR_RO(extldo);

static struct attribute *samsung_bt_attrs[] = {
	&dev_attr_extldo.attr,
	NULL,
};
static const struct attribute_group samsung_bt_group = {
	.attrs = samsung_bt_attrs,
};

static int samsung_bt_register(struct samsung_uart_bt *bt)
{
	struct device *dev = bt->dev;
	int ret;

	bt->enable = devm_gpiod_get(dev, "samsung,bt-enable", GPIOD_OUT_LOW);
	if (IS_ERR(bt->enable))
		return PTR_ERR(bt->enable);
	bt->wake = devm_gpiod_get(dev, "samsung,bt-wake", GPIOD_OUT_LOW);
	if (IS_ERR(bt->wake))
		return PTR_ERR(bt->wake);
	bt->host_wake = devm_gpiod_get(dev, "samsung,bt-host-wake", GPIOD_IN);
	if (IS_ERR(bt->host_wake))
		return PTR_ERR(bt->host_wake);
	if (gpiod_cansleep(bt->wake) || gpiod_cansleep(bt->host_wake))
		return -EINVAL;
	bt->supply = devm_regulator_get(dev, "bt-vdd");
	if (IS_ERR(bt->supply))
		return PTR_ERR(bt->supply);
	bt->irq = gpiod_to_irq(bt->host_wake);
	if (bt->irq < 0)
		return bt->irq;

	ret = device_init_wakeup(dev, true);
	if (ret)
		return ret;
	bt->tx_ws = wakeup_source_register(dev, "samsung-bt-tx");
	if (!bt->tx_ws) {
		device_init_wakeup(dev, false);
		return -ENOMEM;
	}
	ret = devm_add_action_or_reset(dev, samsung_bt_free_wakeup, bt);
	if (ret)
		return ret;
	ret = devm_request_irq(dev, bt->irq, samsung_bt_host_wake,
			       IRQF_TRIGGER_RISING | IRQF_TRIGGER_FALLING, "bt_host_wake", bt);
	if (ret)
		return ret;
	ret = devm_device_add_group(dev, &samsung_bt_group);
	if (ret)
		return ret;

	bt->rfkill = rfkill_alloc("bt_power", dev, RFKILL_TYPE_BLUETOOTH,
				  &samsung_bt_rfkill_ops, bt);
	if (!bt->rfkill)
		return -ENOMEM;
	rfkill_init_sw_state(bt->rfkill, true);
	ret = rfkill_register(bt->rfkill);
	if (ret) {
		rfkill_destroy(bt->rfkill);
		return ret;
	}
	ret = devm_add_action_or_reset(dev, samsung_bt_unregister_rfkill, bt);
	if (ret)
		return ret;

	bt->misc.minor = MISC_DYNAMIC_MINOR;
	bt->misc.name = "btpower";
	bt->misc.parent = dev;
	bt->misc.fops = &samsung_bt_fops;
	ret = misc_register(&bt->misc);
	if (ret)
		return ret;
	return devm_add_action_or_reset(dev, samsung_bt_unregister_misc, bt);
}

struct samsung_uart_bt *samsung_uart_bt_init(struct device *dev)
{
	struct samsung_uart_bt *bt;
	int ret;

	if (!device_property_present(dev, "samsung,bt-enable-gpios"))
		return NULL;

	bt = kzalloc_obj(*bt);
	if (!bt)
		return ERR_PTR(-ENOMEM);
	bt->dev = dev;
	kref_init(&bt->ref);
	mutex_init(&bt->power_lock);
	spin_lock_init(&bt->wake_lock);
	INIT_DELAYED_WORK(&bt->idle_work, samsung_bt_idle_work);
	ret = devm_add_action_or_reset(dev, samsung_bt_put, bt);
	if (ret)
		return ERR_PTR(ret);
	ret = samsung_bt_register(bt);
	if (ret) {
		dev_err_probe(dev, ret, "failed to register Bluetooth power control\n");
		return ERR_PTR(ret);
	}
	return bt;
}
