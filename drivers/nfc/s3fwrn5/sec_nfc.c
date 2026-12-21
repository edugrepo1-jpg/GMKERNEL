// SPDX-License-Identifier: GPL-2.0-only
/* Userspace NCI transport for the Samsung S3NRN4V HAL. */

#include <linux/i2c.h>
#include <linux/interrupt.h>
#include <linux/kref.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/pm_wakeup.h>
#include <linux/poll.h>
#include <linux/slab.h>
#include <linux/uaccess.h>

#include "phy_common.h"
#include "sec_nfc.h"

#define SEC_NFC_SET_MODE		_IOW('S', 1, unsigned int)
#define SEC_NFC_SLEEP		_IOW('S', 2, unsigned int)
#define SEC_NFC_WAKEUP		_IOW('S', 3, unsigned int)
#define SEC_NFC_SET_NPT_MODE	_IOW('S', 4, unsigned int)
#define SEC_NFC_DEBUG		_IO('S', 99)
#define SEC_NFC_NPT_ON		0x7e
#define SEC_NFC_NPT_OFF		0x7f
#define SEC_NFC_MAX_XFER	260

struct sec_nfc {
	struct kref ref;
	struct mutex lock;
	struct miscdevice misc;
	wait_queue_head_t read_wait;
	struct i2c_client *client;
	struct phy_common *phy;
	unsigned int pending_reads;
	bool skip_irq;
	bool irq_wake;
};

static void sec_nfc_free(struct kref *ref)
{
	struct sec_nfc *nfc = container_of(ref, struct sec_nfc, ref);

	kfree(nfc);
}

static void sec_nfc_put(void *data)
{
	struct sec_nfc *nfc = data;

	kref_put(&nfc->ref, sec_nfc_free);
}

static int sec_nfc_set_mode(struct sec_nfc *nfc, enum s3fwrn5_mode mode)
{
	struct device *dev = &nfc->client->dev;
	struct phy_common *phy = nfc->phy;
	int ret;

	lockdep_assert_held(&nfc->lock);
	if (phy->mode == mode)
		return 0;

	nfc->skip_irq = true;
	nfc->pending_reads = 0;
	mutex_lock(&phy->mutex);
	ret = s3fwrn5_phy_power_ctrl(phy, mode);
	mutex_unlock(&phy->mutex);

	if (phy->mode == S3FWRN5_MODE_COLD && nfc->irq_wake) {
		disable_irq_wake(nfc->client->irq);
		nfc->irq_wake = false;
	} else if (phy->mode != S3FWRN5_MODE_COLD && !nfc->irq_wake) {
		nfc->irq_wake = !enable_irq_wake(nfc->client->irq);
		if (!nfc->irq_wake)
			dev_warn_once(dev, "NFC IRQ cannot wake the system\n");
	}
	pm_relax(dev);
	wake_up_interruptible(&nfc->read_wait);
	return ret;
}

static irqreturn_t sec_nfc_irq_thread(int irq, void *data)
{
	struct sec_nfc *nfc = data;

	mutex_lock(&nfc->lock);
	if (nfc->client && !nfc->skip_irq && nfc->phy->mode != S3FWRN5_MODE_COLD) {
		/* The HAL reads a frame in two transfers, header then payload. */
		nfc->pending_reads += 2;
		pm_wakeup_event(&nfc->client->dev, 2000);
		wake_up_interruptible(&nfc->read_wait);
	}
	mutex_unlock(&nfc->lock);
	return IRQ_HANDLED;
}

static int sec_nfc_open(struct inode *inode, struct file *file)
{
	struct sec_nfc *nfc = container_of(file->private_data, struct sec_nfc, misc);
	int ret;

	mutex_lock(&nfc->lock);
	/* The stock HAL can open separate power and transport descriptors. */
	if (nfc->phy->mode != S3FWRN5_MODE_COLD) {
		ret = -EBUSY;
	} else {
		ret = nonseekable_open(inode, file);
		if (!ret) {
			kref_get(&nfc->ref);
			file->private_data = nfc;
		}
	}
	mutex_unlock(&nfc->lock);
	return ret;
}

static int sec_nfc_release(struct inode *inode, struct file *file)
{
	struct sec_nfc *nfc = file->private_data;

	mutex_lock(&nfc->lock);
	if (nfc->client)
		sec_nfc_set_mode(nfc, S3FWRN5_MODE_COLD);
	mutex_unlock(&nfc->lock);
	sec_nfc_put(nfc);
	return 0;
}

static ssize_t sec_nfc_read(struct file *file, char __user *buf, size_t count,
			    loff_t *ppos)
{
	struct sec_nfc *nfc = file->private_data;
	u8 data[SEC_NFC_MAX_XFER];
	int ret = 0;

	if (count > sizeof(data))
		return -EINVAL;

	mutex_lock(&nfc->lock);
	if (!nfc->client || nfc->phy->mode == S3FWRN5_MODE_COLD) {
		ret = -ENODEV;
		goto out;
	}
	if (count && !nfc->pending_reads && (file->f_flags & O_NONBLOCK)) {
		ret = -EAGAIN;
		goto out;
	}
	if (count) {
		ret = i2c_master_recv(nfc->client, data, count);
		if (ret != count) {
			nfc->pending_reads = 0;
			if (ret == -EREMOTEIO)
				ret = -ERESTART;
			else if (ret >= 0)
				ret = -EREMOTEIO;
			goto out;
		}
		if (copy_to_user(buf, data, ret))
			ret = -EFAULT;
	}
	if (nfc->pending_reads)
		nfc->pending_reads--;
	if (nfc->pending_reads >= 2)
		wake_up_interruptible(&nfc->read_wait);
out:
	mutex_unlock(&nfc->lock);
	return ret;
}

static ssize_t sec_nfc_write(struct file *file, const char __user *buf,
			     size_t count, loff_t *ppos)
{
	struct sec_nfc *nfc = file->private_data;
	u8 data[SEC_NFC_MAX_XFER];
	int ret;

	if (count > sizeof(data))
		return -EINVAL;
	if (copy_from_user(data, buf, count))
		return -EFAULT;

	mutex_lock(&nfc->lock);
	if (!nfc->client || nfc->phy->mode == S3FWRN5_MODE_COLD) {
		ret = -ENODEV;
	} else {
		ret = i2c_master_send(nfc->client, data, count);
		nfc->skip_irq = false;
		if (ret == -EREMOTEIO)
			ret = -ERESTART;
		else if (ret >= 0 && ret != count)
			ret = -EREMOTEIO;
	}
	mutex_unlock(&nfc->lock);
	return ret;
}

static __poll_t sec_nfc_poll(struct file *file, poll_table *wait)
{
	struct sec_nfc *nfc = file->private_data;
	__poll_t mask = 0;

	poll_wait(file, &nfc->read_wait, wait);
	mutex_lock(&nfc->lock);
	if (!nfc->client)
		mask = EPOLLERR | EPOLLHUP;
	else if (nfc->phy->mode == S3FWRN5_MODE_COLD)
		mask = EPOLLERR;
	else if (nfc->pending_reads >= 2)
		mask = EPOLLIN | EPOLLRDNORM;
	mutex_unlock(&nfc->lock);
	return mask;
}

static long sec_nfc_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct sec_nfc *nfc = file->private_data;
	int ret = 0;

	mutex_lock(&nfc->lock);
	if (!nfc->client) {
		ret = -ENODEV;
		goto out;
	}

	switch (cmd) {
	case SEC_NFC_SET_MODE:
		/* The HAL passes the mode as a scalar, including from 32-bit. */
		if (arg > S3FWRN5_MODE_FW)
			ret = -EFAULT;
		else
			ret = sec_nfc_set_mode(nfc, arg);
		break;
	case SEC_NFC_SLEEP:
	case SEC_NFC_WAKEUP:
		if (nfc->phy->mode != S3FWRN5_MODE_NCI)
			break;
		s3fwrn5_phy_set_wake(nfc->phy, cmd == SEC_NFC_WAKEUP);
		if (cmd == SEC_NFC_WAKEUP)
			pm_stay_awake(&nfc->client->dev);
		else
			pm_relax(&nfc->client->dev);
		break;
	case SEC_NFC_SET_NPT_MODE:
		if (arg == SEC_NFC_NPT_ON) {
			ret = sec_nfc_set_mode(nfc, S3FWRN5_MODE_NCI);
			if (!ret)
				s3fwrn5_phy_set_wake(nfc->phy, true);
		} else if (arg == SEC_NFC_NPT_OFF) {
			ret = sec_nfc_set_mode(nfc, S3FWRN5_MODE_COLD);
		}
		break;
	case SEC_NFC_DEBUG:
		dev_dbg(&nfc->client->dev, "NFC mode %u\n", nfc->phy->mode);
		break;
	default:
		ret = -ENOTTY;
		break;
	}
out:
	mutex_unlock(&nfc->lock);
	return ret;
}

static const struct file_operations sec_nfc_fops = {
	.owner = THIS_MODULE,
	.open = sec_nfc_open,
	.release = sec_nfc_release,
	.read = sec_nfc_read,
	.write = sec_nfc_write,
	.poll = sec_nfc_poll,
	.unlocked_ioctl = sec_nfc_ioctl,
#ifdef CONFIG_COMPAT
	.compat_ioctl = sec_nfc_ioctl,
#endif
};

static void sec_nfc_disable_wakeup(void *data)
{
	struct device *dev = data;

	device_init_wakeup(dev, false);
}

struct sec_nfc *sec_nfc_register(struct i2c_client *client, struct phy_common *phy)
{
	struct device *dev = &client->dev;
	struct sec_nfc *nfc;
	int ret;

	if (!i2c_check_functionality(client->adapter, I2C_FUNC_I2C))
		return ERR_PTR(-EOPNOTSUPP);

	nfc = kzalloc_obj(*nfc);
	if (!nfc)
		return ERR_PTR(-ENOMEM);

	kref_init(&nfc->ref);
	mutex_init(&nfc->lock);
	init_waitqueue_head(&nfc->read_wait);
	nfc->client = client;
	nfc->phy = phy;
	nfc->skip_irq = true;
	nfc->misc.minor = MISC_DYNAMIC_MINOR;
	nfc->misc.name = "sec-nfc";
	nfc->misc.parent = dev;
	nfc->misc.fops = &sec_nfc_fops;

	ret = devm_add_action_or_reset(dev, sec_nfc_put, nfc);
	if (ret)
		return ERR_PTR(ret);
	ret = device_init_wakeup(dev, true);
	if (ret)
		return ERR_PTR(ret);
	ret = devm_add_action_or_reset(dev, sec_nfc_disable_wakeup, dev);
	if (ret)
		return ERR_PTR(ret);
	ret = devm_request_threaded_irq(dev, client->irq, NULL, sec_nfc_irq_thread,
					IRQF_ONESHOT, "sec-nfc", nfc);
	if (ret)
		return ERR_PTR(ret);
	ret = misc_register(&nfc->misc);
	if (ret)
		return ERR_PTR(ret);

	return nfc;
}

void sec_nfc_unregister(struct sec_nfc *nfc)
{
	misc_deregister(&nfc->misc);
	mutex_lock(&nfc->lock);
	sec_nfc_set_mode(nfc, S3FWRN5_MODE_COLD);
	nfc->client = NULL;
	nfc->phy = NULL;
	wake_up_interruptible(&nfc->read_wait);
	mutex_unlock(&nfc->lock);
}

int sec_nfc_suspend(struct sec_nfc *nfc)
{
	int ret = 0;

	mutex_lock(&nfc->lock);
	if (nfc->phy->mode == S3FWRN5_MODE_FW)
		ret = -EBUSY;
	mutex_unlock(&nfc->lock);
	return ret;
}
