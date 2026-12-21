/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef __S3FWRN5_SEC_NFC_H
#define __S3FWRN5_SEC_NFC_H

struct i2c_client;
struct phy_common;
struct sec_nfc;

struct sec_nfc *sec_nfc_register(struct i2c_client *client, struct phy_common *phy);
void sec_nfc_unregister(struct sec_nfc *nfc);
int sec_nfc_suspend(struct sec_nfc *nfc);

#endif
