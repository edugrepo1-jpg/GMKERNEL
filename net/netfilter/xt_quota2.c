// SPDX-License-Identifier: GPL-2.0-only
/*
 * Xtables quota2 revision 3 compatibility for Android.
 * Based on the Xtables quota2 match by Sam Johnston and Jan Engelhardt.
 */
#include <linux/kstrtox.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/proc_fs.h>
#include <linux/refcount.h>
#include <linux/skbuff.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>
#include <net/net_namespace.h>
#include <net/netns/generic.h>

#include <linux/netfilter/x_tables.h>

#define QUOTA2_INVERT		BIT(0)
#define QUOTA2_GROW		BIT(1)
#define QUOTA2_PACKETS		BIT(2)
#define QUOTA2_NO_CHANGE	BIT(3)
#define QUOTA2_FLAGS		GENMASK(3, 0)
#define QUOTA2_NAME_LEN		15

struct quota2_counter {
	struct list_head entry;
	struct proc_dir_entry *proc;
	refcount_t refs;
	spinlock_t lock;
	u64 quota;
	char name[QUOTA2_NAME_LEN];
};

struct quota2_info {
	char name[QUOTA2_NAME_LEN];
	u8 flags;
	__aligned_u64 quota;
	struct quota2_counter *counter __aligned(8);
};

static_assert(offsetof(struct quota2_info, counter) == 24);
static_assert(sizeof(struct quota2_info) == 32);

struct quota2_net {
	struct proc_dir_entry *proc;
	struct list_head counters;
	struct mutex lock;
};

static unsigned int quota2_net_id;

static ssize_t quota2_read(struct file *file, char __user *buf,
			    size_t size, loff_t *pos)
{
	struct quota2_counter *counter = pde_data(file_inode(file));
	char text[24];
	int len;

	spin_lock_bh(&counter->lock);
	len = scnprintf(text, sizeof(text), "%llu\n", counter->quota);
	spin_unlock_bh(&counter->lock);

	return simple_read_from_buffer(buf, size, pos, text, len);
}

static ssize_t quota2_write(struct file *file, const char __user *buf,
			     size_t size, loff_t *pos)
{
	struct quota2_counter *counter = pde_data(file_inode(file));
	u64 value;
	int ret;

	if (!size || size > sizeof("18446744073709551615\n") - 1)
		return -EINVAL;
	ret = kstrtou64_from_user(buf, size, 0, &value);
	if (ret)
		return ret;

	spin_lock_bh(&counter->lock);
	counter->quota = value;
	spin_unlock_bh(&counter->lock);
	return size;
}

static const struct proc_ops quota2_proc_ops = {
	.proc_read = quota2_read,
	.proc_write = quota2_write,
	.proc_lseek = default_llseek,
};

static int quota2_check(const struct xt_mtchk_param *par)
{
	struct quota2_info *info = par->matchinfo;
	struct quota2_net *qn = net_generic(par->net, quota2_net_id);
	struct quota2_counter *counter;

	if (info->flags & ~QUOTA2_FLAGS ||
	    !memchr(info->name, '\0', sizeof(info->name)) ||
	    info->name[0] == '.' || strchr(info->name, '/'))
		return -EINVAL;

	guard(mutex)(&qn->lock);
	if (!qn->proc)
		return -ENODEV;
	if (info->name[0]) {
		list_for_each_entry(counter, &qn->counters, entry) {
			if (strcmp(counter->name, info->name))
				continue;
			refcount_inc(&counter->refs);
			info->counter = counter;
			return 0;
		}
	}

	counter = kzalloc(sizeof(*counter), GFP_KERNEL);
	if (!counter)
		return -ENOMEM;
	spin_lock_init(&counter->lock);
	refcount_set(&counter->refs, 1);
	counter->quota = info->quota;
	if (info->name[0]) {
		strscpy(counter->name, info->name, sizeof(counter->name));
		counter->proc = proc_create_data(counter->name, 0644, qn->proc,
						 &quota2_proc_ops, counter);
		if (!counter->proc) {
			kfree(counter);
			return -ENOMEM;
		}
		list_add_tail(&counter->entry, &qn->counters);
	}
	info->counter = counter;
	return 0;
}

static void quota2_destroy(const struct xt_mtdtor_param *par)
{
	const struct quota2_info *info = par->matchinfo;
	struct quota2_net *qn = net_generic(par->net, quota2_net_id);
	struct quota2_counter *counter = info->counter;

	guard(mutex)(&qn->lock);
	if (!refcount_dec_and_test(&counter->refs))
		return;
	if (counter->proc)
		proc_remove(counter->proc);
	if (counter->name[0])
		list_del(&counter->entry);
	kfree(counter);
}

static bool quota2_match(const struct sk_buff *skb, struct xt_action_param *par)
{
	const struct quota2_info *info = par->matchinfo;
	struct quota2_counter *counter = info->counter;
	u64 charge = info->flags & QUOTA2_PACKETS ? 1 : skb->len;
	bool change = !(info->flags & QUOTA2_NO_CHANGE);
	bool result = info->flags & QUOTA2_INVERT;

	spin_lock_bh(&counter->lock);
	if (info->flags & QUOTA2_GROW) {
		if (change)
			counter->quota += min(charge, U64_MAX - counter->quota);
		result = true;
	} else if (counter->quota > charge) {
		if (change)
			counter->quota -= charge;
		result = !result;
	} else {
		counter->quota = 0;
	}
	spin_unlock_bh(&counter->lock);

	return result;
}

static struct xt_match quota2_reg __read_mostly = {
	.name = "quota2",
	.revision = 3,
	.family = NFPROTO_UNSPEC,
	.checkentry = quota2_check,
	.match = quota2_match,
	.destroy = quota2_destroy,
	.matchsize = sizeof(struct quota2_info),
	.usersize = offsetof(struct quota2_info, counter),
	.me = THIS_MODULE,
};

static int __net_init quota2_net_init(struct net *net)
{
	struct quota2_net *qn = net_generic(net, quota2_net_id);

	mutex_init(&qn->lock);
	INIT_LIST_HEAD(&qn->counters);
	qn->proc = proc_net_mkdir(net, "xt_quota", net->proc_net);
	return qn->proc ? 0 : -ENOMEM;
}

static void __net_exit quota2_net_exit(struct net *net)
{
	struct quota2_net *qn = net_generic(net, quota2_net_id);
	struct quota2_counter *counter;

	guard(mutex)(&qn->lock);
	proc_remove(qn->proc);
	qn->proc = NULL;
	list_for_each_entry(counter, &qn->counters, entry)
		counter->proc = NULL;
}

static struct pernet_operations quota2_net_ops = {
	.init = quota2_net_init,
	.exit = quota2_net_exit,
	.id = &quota2_net_id,
	.size = sizeof(struct quota2_net),
};

static int __init quota2_init(void)
{
	int ret = register_pernet_subsys(&quota2_net_ops);

	if (ret)
		return ret;
	ret = xt_register_match(&quota2_reg);
	if (ret)
		unregister_pernet_subsys(&quota2_net_ops);
	return ret;
}

static void __exit quota2_exit(void)
{
	xt_unregister_match(&quota2_reg);
	unregister_pernet_subsys(&quota2_net_ops);
}
module_init(quota2_init);
module_exit(quota2_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Xtables quota2 named packet and byte counters");
MODULE_ALIAS("ipt_quota2");
MODULE_ALIAS("ip6t_quota2");
