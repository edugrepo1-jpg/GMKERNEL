// SPDX-License-Identifier: GPL-2.0
/*
 * Samsung's camera HAL reads the module IDs under /sys/class/camera.
 * Keep the stock board IDs available until the ISP driver provides them.
 */
#include <linux/device.h>
#include <linux/err.h>
#include <linux/init.h>
#include <linux/of.h>

struct exynos990_camera_ids {
	unsigned int rear;
	unsigned int rear2;
	unsigned int rear3;
	unsigned int front;
};

static const struct exynos990_camera_ids x1slte_ids = {
	.rear = 52,	/* S5K2LD */
	.rear2 = 54,	/* S5KGW2 */
	.rear3 = 53,	/* S5K2LA */
	.front = 38,	/* S5K3J1 */
};

/* stock exynos9830-z3s_camera.dtsi; its IMX518 ToF (122) is not exposed */
static const struct exynos990_camera_ids z3s_ids = {
	.rear = 56,	/* S5KHM1 */
	.rear2 = 117,	/* IMX586 */
	.rear3 = 36,	/* S5K2L3 */
	.front = 55,	/* S5KGH1 */
};

static const struct exynos990_camera_ids r8s_ids = {
	.rear = 52,	/* S5K2LD */
	.rear2 = 217,	/* HI847 */
	.rear3 = 59,	/* S5K3L6 */
	.front = 121,	/* IMX616 */
};

static const struct exynos990_camera_ids *camera_ids;

#define SENSORID_ATTR(_name, _slot)					\
static ssize_t _name##_show(struct device *dev,				\
			    struct device_attribute *attr, char *buf)	\
{									\
	return sysfs_emit(buf, "%u\n", camera_ids->_slot);				\
}									\
static DEVICE_ATTR_RO(_name)

SENSORID_ATTR(rear_sensorid, rear);
SENSORID_ATTR(rear2_sensorid, rear2);
SENSORID_ATTR(rear3_sensorid, rear3);
SENSORID_ATTR(front_sensorid, front);

static struct attribute *rear_attrs[] = {
	&dev_attr_rear_sensorid.attr,
	&dev_attr_rear2_sensorid.attr,
	&dev_attr_rear3_sensorid.attr,
	NULL,
};
ATTRIBUTE_GROUPS(rear);

static struct attribute *front_attrs[] = {
	&dev_attr_front_sensorid.attr,
	NULL,
};
ATTRIBUTE_GROUPS(front);

static const struct class camera_class = { .name = "camera" };

static int __init exynos990_camera_ids_init(void)
{
	struct device *rear, *front;
	int ret;

	if (of_machine_is_compatible("samsung,r8s"))
		camera_ids = &r8s_ids;
	/* The y2slte's stock IDs are the x1slte's; its IMX518 ToF (122) is not exposed. */
	else if (of_machine_is_compatible("samsung,x1slte") ||
		 of_machine_is_compatible("samsung,y2slte"))
		camera_ids = &x1slte_ids;
	else if (of_machine_is_compatible("samsung,z3s"))
		camera_ids = &z3s_ids;
	else
		return 0;

	ret = class_register(&camera_class);
	if (ret)
		return ret;

	rear = device_create_with_groups(&camera_class, NULL, 0, NULL, rear_groups, "rear");
	if (IS_ERR(rear)) {
		ret = PTR_ERR(rear);
		goto unregister_class;
	}

	front = device_create_with_groups(&camera_class, NULL, 0, NULL, front_groups, "front");
	if (IS_ERR(front)) {
		ret = PTR_ERR(front);
		device_unregister(rear);
		goto unregister_class;
	}

	return 0;

unregister_class:
	class_unregister(&camera_class);
	return ret;
}
late_initcall(exynos990_camera_ids_init);
