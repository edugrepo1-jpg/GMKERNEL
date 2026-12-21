/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef __SERIAL_SAMSUNG_BT_H
#define __SERIAL_SAMSUNG_BT_H

struct device;
struct samsung_uart_bt;

#ifdef CONFIG_SERIAL_SAMSUNG_BT_POWER
struct samsung_uart_bt *samsung_uart_bt_init(struct device *dev);
void samsung_uart_bt_tx(struct samsung_uart_bt *bt);
#else
static inline struct samsung_uart_bt *samsung_uart_bt_init(struct device *dev)
{
	return NULL;
}

static inline void samsung_uart_bt_tx(struct samsung_uart_bt *bt) { }
#endif

#endif
