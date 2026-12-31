// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Linux kernel module controlling QNAP specific hardware via IT8528 EC.
 *
 * Some QNAP services such as the TS-x73A series use a IT8528 EC with custom
 * firmware to control some hardware options and capabilities. This module
 * exposes the non standard EC interface as standard Linux interfaces
 *  to the userland.
 *
 * This driver supports the following QNAP IT8528 EC functions:
 *	- Read QNAP Vital Product Data
 *	- Set/Clear AC power recovery mode
 *	- Set/Clear Energy-using Products (EuP) mode
 *	- Expose EC FW version
 *	- Expose CPLD version
 *	- Read fan speeds in RPM
 *	- Read/write fan PWM
 *	- Switch fan control between host and EC
 *	- Read various temperature sensors
 *	- Read hardware buttons
 *	- Expose various LEDs
 *
 * Version history:
 *	v1.0-RC1: Initial RC, project renamed and rewritten.
 *	v1.0: Updated LED logic
 *	v1.1: Added config  TS464, TS-464C, TS-464C2, TS-464T4 and TS-464U
 *	v1.2: Extended delay and retry for EC read/write operations
 *	      Fixed erroneous check for slot activity support when setting ERROR off
 *  v1.3: Changed VPD entries to return an error if BP does not exist
 *		  Changed configuration search logic to support devices with MB code only
 *		  Added configuration for TS-464eU
 *  v1.9: Added TS-1277XU, TS-877XU, TS-1677XU, TS-2477XU, TS-977XU
 *  v1.10: Added more configs for TBS-464, TS-262, TS-262C, TS-264,
 *		   TS-264C, TS-364, TS-462, TS-462C, TS-464, TS-564, TS-664
 *  v1.11: Added more configs for TS-253A, TS-453A, TBS-453A, TS-853A,
 *         TS-453MINI II, TS-653A, TS-553AS
 *  v1.12: Added TVS-473e, TVS-673e, TVS-873e support
 *  v1.13: Changed mappings of HDD leds for added devices in v1.12
 *  v1.14: Fixed label at end of compound statement for GCC 10
 *  v1.15: Added TS-473, TS-673, TS-873 configs
 *  v1.15: Added TS-877
 *  v1.17: Added TS-466C
 *  v1.18: Added TES-1885U, TS-1886XU, TS-1886XU R2, TES-3085U
 *  v1.19: Added strip_dashes_n helper.
 *		   Changed MB/BP code returned for config search to not include dashes.
 *		   Added default return value for blink_bicolor_store.
 *		   Fixed qnap8528_hwmon_read to check return value of qnap8528_ec_read before using data.
 *		   Removed dead code at qnap8528_power_recovery_attr_store.
 *		   added break in qnap8528_hwmon_is_visible before default case for future proofing.
 *		   Added BA-400, BA-600, BA-800 configs
 *  v1.20: Fixed MB date VPD location
 *  v1.21: Added EC processing delay before mutex unlock
 *  v1.22: Added TS-453B, TS-653B
 *  v1.23: Added Qu605 (by yuanl)
 *  v1.25: Fix vpd_bp_table and VPD logic to support table > 1
 *  v1.26: Added TS-551 config
 *  v1.27: Changed strncpy to strscpy for kernels > 7.2
 *  v1.28: Fixed hwmon channel config arrays missing zero terminator (by mafredri)
 *         Changed pwm channels to expose one per fan bank based on EC fan index (by mafredri)
 *         Added pwmX_enable to switch between host and EC fan control (by mafredri)
 *  v1.29: Added Qu805 / TS-865C (by LiboGuo)
 *         Added TS-1253DU-RP (by katajakasa)
 *  v1.30: Added TS-251B (by rgilijamse)
 *         Added redundant PSU status psu1_status/psu2_status (by katajakasa),
 *           enabled on all models with EC PSU monitoring
 *         Added hwmon fanX_fault (by MaXGitteR)
 *         Added input_poll_ms module parameter, module parameters are now readable
 *         Replaced EC busy-wait delays with sleeps
 *         Fixed VPD read timing to match the HAL, sequencial VPD read EC actions are locked
 *         Fixed VPD strings losing their last character, VPD numbers on
 *           kernels < 6.2 and VPD dates on kernels < 5.14
 *         Fixed enclosure_serial on models with the serial in the mainboard table
 *         Fixed panel brightness setting the wrong bits in EC register 0x245
 *         Fixed LEDs turning off on unload when a trigger is attached
 *         Fixed red slot blink falling back to green without a locate LED
 *         Fixed eup_mode read when it errors
 *         PWM writes outside 0-255 are rejected
 *         Return EOPNOTSUPP instead of ENOTSUPP, ENODEV for unknown models
 *         Fixed NULL dereference on input allocation failure, check LED
 *           registration errors, claim the EC I/O ports
 *         Log the chip ID when the IT8528 check fails
 *         Config fixes: identify LED, enclosure serial and VPD table flags,
 *           removed unreachable duplicate entries
*  v1.31: Added QuCPE-3010, QuCPE-3020-ARS, QuCPE-3030, QuCPE-3032, QuCPE-3034,
 *           QuCPE-5010, QuCPE-5010A, QuCPE-7010/7012, QuCPE-7030, QuCPE-7030A,
 *           QuCPE-9010, QGD-1600, QGD-1600P/ADRA-1010, QGD-1602,
 *           QGD-1602P/ADRA-3010P, ADRA-3100, NDR-3010-18R, NDR-3020-18R,
 *           TES-2285U, TES-30A85U, TS-451DeU
 *         Added model_name sysfs attribute
 *         Added support for fans 9 and 10
 *         Added support for status LEDs that are only red
 *         Changed EC status waits to read_poll_timeout, EC access is faster (by leojrfs)
 *         Changed model names to match the letter case QNAP uses
 *         Writing 1 to a slot LED without a green LED no longer lights the red LED
 */

#include <linux/delay.h>
#include <linux/hwmon.h>
#include <linux/input.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/ioport.h>
#include <linux/leds.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>
#include <linux/time.h>
#include "qnap8528.h"

static bool qnap8528_skip_hw_check;
module_param_named(skip_hw_check, qnap8528_skip_hw_check, bool, 0444);
MODULE_PARM_DESC(skip_hw_check, "Skip HW check for IT8528 device");

static bool qnap8528_blink_sw_only;
module_param_named(blink_sw_only, qnap8528_blink_sw_only, bool, 0444);
MODULE_PARM_DESC(blink_sw_only, "Disable hardware blinking and only use software blinking (less quirky but ties up EC for fast blinking)");

static bool qnap8528_preserve_leds = true;
module_param_named(preserve_leds, qnap8528_preserve_leds, bool, 0444);
MODULE_PARM_DESC(preserve_leds, "Preserve LED states on module unload (default on)");

static unsigned int qnap8528_input_poll_ms = QNAP8528_INPUT_POLL_TIME;
module_param_named(input_poll_ms, qnap8528_input_poll_ms, uint, 0444);
MODULE_PARM_DESC(input_poll_ms, "Button poll interval in ms, valid values " __stringify(QNAP8528_INPUT_POLL_MIN) "-" __stringify(QNAP8528_INPUT_POLL_MAX) " (default " __stringify(QNAP8528_INPUT_POLL_TIME) ")");

static DEFINE_MUTEX(qnap8528_ec_lock);
static DEFINE_MUTEX(qnap8528_vpd_lock);

static struct resource qnap8528_resources[] = {
	DEFINE_RES_IO_NAMED(QNAP8528_EC_CMD_PORT, 1, DRVNAME),
	DEFINE_RES_IO_NAMED(QNAP8528_EC_DAT_PORT, 1, DRVNAME),
};

static struct platform_device *qnap8528_pdevice;

static DEVICE_ATTR(model_name, 0444, qnap8528_model_name_attr_show, NULL);

static struct attribute *qnap8528_device_attrs[] = {
	&dev_attr_model_name.attr,
	NULL
};

static const struct attribute_group qnap8528_device_attr_group = {
	.attrs = qnap8528_device_attrs
};


static DEVICE_ATTR(fw_version, 0444, qnap8528_fw_version_attr_show, NULL);
static DEVICE_ATTR(cpld_version, 0444, qnap8528_cpld_version_attr_show, NULL);
static DEVICE_ATTR(power_recovery, 0644, qnap8528_power_recovery_attr_show, qnap8528_power_recovery_attr_store);
static DEVICE_ATTR(eup_mode, 0644, qnap8528_eup_mode_attr_show, qnap8528_eup_mode_attr_store);
static DEVICE_ATTR(psu1_status, 0444, qnap8528_psu1_status_attr_show, NULL);
static DEVICE_ATTR(psu2_status, 0444, qnap8528_psu2_status_attr_show, NULL);

static struct attribute *qnap8528_ec_attrs[] = {
	&dev_attr_fw_version.attr,
	&dev_attr_cpld_version.attr,
	&dev_attr_power_recovery.attr,
	&dev_attr_eup_mode.attr,
	&dev_attr_psu1_status.attr,
	&dev_attr_psu2_status.attr,
	NULL
};

static const struct attribute_group qnap8528_ec_attr_group = {
	.name = "ec",
	.is_visible = qnap8528_ec_attr_check_visible,
	.attrs = qnap8528_ec_attrs
};

static QNAP8528_DEVICE_ATTR(enclosure_serial, 0444, qnap8528_vpd_attr_show, NULL, QNAP8528_VPD_ENC_SERIAL);
static QNAP8528_DEVICE_ATTR(enclosure_nickname, 0444, qnap8528_vpd_attr_show, NULL, QNAP8528_VPD_ENC_NICKNAME);
static QNAP8528_DEVICE_ATTR(mainboard_manufacturer, 0444, qnap8528_vpd_attr_show, NULL, QNAP8528_VPD_MB_MANUF);
static QNAP8528_DEVICE_ATTR(mainboard_vendor, 0444, qnap8528_vpd_attr_show, NULL, QNAP8528_VPD_MB_VENDOR);
static QNAP8528_DEVICE_ATTR(mainboard_name, 0444, qnap8528_vpd_attr_show, NULL, QNAP8528_VPD_MB_NAME);
static QNAP8528_DEVICE_ATTR(mainboard_model, 0444, qnap8528_vpd_attr_show, NULL, QNAP8528_VPD_MB_MODEL);
static QNAP8528_DEVICE_ATTR(mainboard_serial, 0444, qnap8528_vpd_attr_show, NULL, QNAP8528_VPD_MB_SERIAL);
static QNAP8528_DEVICE_ATTR(mainboard_date, 0444, qnap8528_vpd_attr_show, NULL, QNAP8528_VPD_MB_DATE);
static QNAP8528_DEVICE_ATTR(backplane_manufacturer, 0444, qnap8528_vpd_attr_show, NULL, QNAP8528_VPD_BP_MANUF);
static QNAP8528_DEVICE_ATTR(backplane_vendor, 0444, qnap8528_vpd_attr_show, NULL, QNAP8528_VPD_BP_VENDOR);
static QNAP8528_DEVICE_ATTR(backplane_name, 0444, qnap8528_vpd_attr_show, NULL, QNAP8528_VPD_BP_NAME);
static QNAP8528_DEVICE_ATTR(backplane_model, 0444, qnap8528_vpd_attr_show, NULL, QNAP8528_VPD_BP_MODEL);
static QNAP8528_DEVICE_ATTR(backplane_serial, 0444, qnap8528_vpd_attr_show, NULL, QNAP8528_VPD_BP_SERIAL);
static QNAP8528_DEVICE_ATTR(backplane_date, 0444, qnap8528_vpd_attr_show, NULL, QNAP8528_VPD_BP_DATE);

static struct attribute *qnap8528_vpd_attrs[] = {
	&dev_attr_enclosure_serial.attr,
	&dev_attr_enclosure_nickname.attr,
	&dev_attr_mainboard_manufacturer.attr,
	&dev_attr_mainboard_vendor.attr,
	&dev_attr_mainboard_name.attr,
	&dev_attr_mainboard_model.attr,
	&dev_attr_mainboard_serial.attr,
	&dev_attr_mainboard_date.attr,
	&dev_attr_backplane_manufacturer.attr,
	&dev_attr_backplane_vendor.attr,
	&dev_attr_backplane_name.attr,
	&dev_attr_backplane_model.attr,
	&dev_attr_backplane_serial.attr,
	&dev_attr_backplane_date.attr,
	NULL
};

static const struct attribute_group qnap8528_vpd_attr_group = {
	.name = "vpd",
	.attrs = qnap8528_vpd_attrs
};

static const struct attribute_group *qnap8528_pdriver_attr_groups[] = {
	&qnap8528_device_attr_group,
	&qnap8528_ec_attr_group,
	&qnap8528_vpd_attr_group,
	NULL
};

static struct platform_driver qnap8528_pdriver = {
	.driver = {
		.name = DRVNAME,
		.dev_groups = qnap8528_pdriver_attr_groups
	},
	.probe = qnap8528_probe
};

/*
 * Channels 0 to QNAP8528_HWMON_MAX_CHANNELS, followed by the zero entry that
 * ends each list for the hwmon core.
 */
static u32 qnap8528_hwmon_temp_config[QNAP8528_HWMON_MAX_CHANNELS + 2] = {0};
static struct hwmon_channel_info qnap8528_hwmon_temp_chan_info = {
	.type = hwmon_temp,
	.config = qnap8528_hwmon_temp_config
};

static u32 qnap8528_hwmon_fan_config[QNAP8528_HWMON_MAX_CHANNELS + 2] = {0};
static struct hwmon_channel_info qnap8528_hwmon_fan_chan_info = {
	.type = hwmon_fan,
	.config = qnap8528_hwmon_fan_config
};

static u32 qnap8528_hwmon_pwm_config[QNAP8528_HWMON_MAX_CHANNELS + 2] = {0};
static struct hwmon_channel_info qnap8528_hwmon_pwm_chan_info = {
	.type = hwmon_pwm,
	.config = qnap8528_hwmon_pwm_config
};

static const struct hwmon_channel_info *qnap8528_hwmon_chan_info[] = {
	&qnap8528_hwmon_temp_chan_info,
	&qnap8528_hwmon_fan_chan_info,
	&qnap8528_hwmon_pwm_chan_info,
	NULL
};

static const struct hwmon_ops qnap8528_hwmon_ops = {
	.is_visible = qnap8528_hwmon_is_visible,
	.read = qnap8528_hwmon_read,
	.write = qnap8528_hwmon_write
};

static struct hwmon_chip_info qnap8528_hwmon_chip_info = {
	.ops = &qnap8528_hwmon_ops,
	.info = qnap8528_hwmon_chan_info
};

static DEVICE_ATTR_WO(blink_bicolor);

static struct attribute *qnap8528_led_status_attrs[] = {
	&dev_attr_blink_bicolor.attr,
	NULL
};
ATTRIBUTE_GROUPS(qnap8528_led_status);

static bool qnap8528_unloading;

static int qnap8528_ec_hw_check(void)
{
	int ret = 0;
	u16 ec_id;

	if (!request_muxed_region(0x2e, 2, DRVNAME))
		return -EBUSY;

	outb(0x20, 0x2e);
	ec_id = inb(0x2f) << 8;
	outb(0x21, 0x2e);
	ec_id |= inb(0x2f);

	if (ec_id != QNAP8528_EC_CHIP_ID)
		ret = -ENODEV;

	release_region(0x2e, 2);

	if (ret)
		pr_err("Could not locate IT8528 EC device (chip ID 0x%04x, expected 0x%04x)", ec_id, QNAP8528_EC_CHIP_ID);
	else
		pr_info("IT8528 EC device found successfully");

	return ret;
}

static int qnap8528_ec_wait_ibf_clear(void)
{
	u8 status;

	return read_poll_timeout(inb, status, !(status & BIT(1)), QNAP8528_EC_POLL_US,
				 QNAP8528_EC_TIMEOUT_US, false, QNAP8528_EC_CMD_PORT) ? -EBUSY : 0;
}

/* Read the status, draining one stale data byte if OBF is set. */
static u8 qnap8528_ec_status_drain(void)
{
	u8 status = inb(QNAP8528_EC_CMD_PORT);

	if (status & BIT(0))
		inb(QNAP8528_EC_DAT_PORT);
	return status;
}

static int qnap8528_ec_clear_obf(void)
{
	u8 status;

	return read_poll_timeout(qnap8528_ec_status_drain, status, !(status & BIT(0)),
				 QNAP8528_EC_POLL_US, QNAP8528_EC_TIMEOUT_US, false) ? -EBUSY : 0;
}

static int qnap8528_ec_wait_obf_set(void)
{
	u8 status;

	return read_poll_timeout(inb, status, status & BIT(0), QNAP8528_EC_POLL_US,
				 QNAP8528_EC_TIMEOUT_US, false, QNAP8528_EC_CMD_PORT) ? -EBUSY : 0;
}

static int qnap8528_ec_send_command(u16 command)
{
	int ret;

	ret = qnap8528_ec_wait_ibf_clear();
	if (ret)
		goto ec_send_cmd_out;
	outb(0x88, QNAP8528_EC_CMD_PORT);

	ret = qnap8528_ec_wait_ibf_clear();
	if (ret)
		goto ec_send_cmd_out;
	outb((command >> 8) & 0xff, QNAP8528_EC_DAT_PORT);

	ret = qnap8528_ec_wait_ibf_clear();
	if (ret)
		goto ec_send_cmd_out;
	outb(command & 0xff, QNAP8528_EC_DAT_PORT);

ec_send_cmd_out:
	return ret;
}

static int qnap8528_ec_read(u16 command, u8 *data)
{
	int ret;

	mutex_lock(&qnap8528_ec_lock);
	ret = qnap8528_ec_clear_obf();
	if (ret)
		goto ec_read_out;

	ret = qnap8528_ec_send_command(command);
	if (ret)
		goto ec_read_out;

	ret = qnap8528_ec_wait_obf_set();
	if (ret)
		goto ec_read_out;

	*data = inb(QNAP8528_EC_DAT_PORT);


ec_read_out:
	usleep_range(50, 100);
	mutex_unlock(&qnap8528_ec_lock);
	return ret;
}

static int qnap8528_ec_write(u16 command, u8 data)
{
	int ret;

	mutex_lock(&qnap8528_ec_lock);
	ret = qnap8528_ec_send_command(command | 0x8000);
	if (ret)
		goto qnap8528_ec_read_out;

	ret = qnap8528_ec_wait_ibf_clear();
	if (ret)
		goto qnap8528_ec_read_out;

	outb(data, QNAP8528_EC_DAT_PORT);
qnap8528_ec_read_out:
	usleep_range(50, 100);
	mutex_unlock(&qnap8528_ec_lock);
	return ret;
}

static umode_t qnap8528_ec_attr_check_visible(struct kobject *kobj, struct attribute *attr, int n)
{
	struct qnap8528_dev_data *data = dev_get_drvdata(container_of(kobj, struct device, kobj));

	if ((!data->config->features.eup_mode) && (strcmp(attr->name, "eup_mode") == 0))
		return 0;

	if ((!data->config->features.pwr_recovery) && (strcmp(attr->name, "power_recovery") == 0))
		return 0;

	if ((!data->config->features.psu_status) && (strcmp(attr->name, "psu1_status") == 0))
		return 0;

	if ((!data->config->features.psu_status) && (strcmp(attr->name, "psu2_status") == 0))
		return 0;

	return attr->mode;
}

static ssize_t qnap8528_model_name_attr_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct qnap8528_dev_data *data = dev_get_drvdata(dev);

	return scnprintf(buf, PAGE_SIZE, "%s", data->config->name);
}

static ssize_t qnap8528_fw_version_attr_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	u8 value;
	int i;
	ssize_t ret;
	int read = 0;

	for (i = 0; i <  QNAP8528_EC_FW_VER_LEN; i++) {
		ret = qnap8528_ec_read(QNAP8528_EC_FW_VER_REG + i, &value);
		if (ret)
			return ret;
		read += scnprintf(buf + i, PAGE_SIZE - i, "%c", value);
	}

	return read;
}

static ssize_t qnap8528_cpld_version_attr_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	u8 value;
	int ret;

	ret = qnap8528_ec_read(QNAP8528_CPLD_VER_REG, &value);
	if (ret)
		return ret;
	return scnprintf(buf, PAGE_SIZE, "0x%x", value);
}

static ssize_t qnap8528_power_recovery_attr_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	ssize_t ret;
	u8 val;

	ret = qnap8528_ec_read(QNAP8528_PWR_RECOVERY_REG, &val);
	if (ret)
		return ret;
	return scnprintf(buf, PAGE_SIZE, "%d", val);
}

static ssize_t qnap8528_psu_status_show(int psu, char *buf)
{
	ssize_t ret;
	u8 val;

	ret = qnap8528_ec_read(QNAP8528_PSU_STATUS_REG, &val);
	if (ret)
		return ret;
	return scnprintf(buf, PAGE_SIZE, "%d", (val >> psu) & 1);
}

static ssize_t qnap8528_psu1_status_attr_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	return qnap8528_psu_status_show(1, buf);
}

static ssize_t qnap8528_psu2_status_attr_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	return qnap8528_psu_status_show(2, buf);
}

static ssize_t qnap8528_power_recovery_attr_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count)
{
	u8 val;
	ssize_t ret;

	ret = kstrtou8(buf, 10, &val);
	if (ret)
		return ret;

	/* Values are: 0 - Off, 1 - On, 2 - Last State */
	if (val > 2)
		return -ERANGE;

	ret = qnap8528_ec_write(QNAP8528_PWR_RECOVERY_REG, val);
	if (ret)
		return ret;

	return count;
}

static ssize_t qnap8528_eup_mode_attr_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	int ret;
	u8 val;

	ret = qnap8528_ec_read(QNAP8528_EUP_SUPPORT_REG, &val);
	if (ret)
		return ret;

	if (!(val & 0x08))
		return -EOPNOTSUPP;

	ret = qnap8528_ec_read(QNAP8528_EUP_MODE_REG, &val);
	if (ret)
		return ret;

	return scnprintf(buf, PAGE_SIZE, "%d", (val & 0x08) ? 1 : 0);
}

static ssize_t qnap8528_eup_mode_attr_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count)
{
	u8 val, tmp;
	int ret;

	ret = qnap8528_ec_read(QNAP8528_EUP_SUPPORT_REG, &val);
	if (ret)
		return ret;

	if (!(val & 0x08))
		return -EOPNOTSUPP;

	ret = kstrtou8(buf, 10, &val);
	if (ret)
		return ret;

	ret = qnap8528_ec_read(QNAP8528_EUP_MODE_REG, &tmp);
	if (ret)
		return ret;

	tmp &= 0xf7;
	tmp |= val ? 0x08 : 0x00;

	/* Values are: 0 - Off, 1 - On*/
	ret = qnap8528_ec_write(QNAP8528_EUP_MODE_REG, tmp);
	if (ret)
		return ret;

	return count;
}

static ssize_t qnap8528_vpd_attr_show(struct device *dev, struct qnap8528_device_attribute *attr, char *buf)
{
	u16 i, reg_a, reg_b, reg_c, offs;
	u8 raw[QNAP8528_VPD_ENTRY_MAX + 1] = {0};
	u32 entry = attr->vpd_entry;
	struct qnap8528_dev_data *data = NULL;

	if (dev)
		data = dev_get_drvdata(dev);

	if (data && (entry == 0xdeadbeef)) {
		if (data->config->features.enc_serial_mb)
			entry = QNAP8528_VPD_ENC_SER_MB;
		else
			entry = QNAP8528_VPD_ENC_SER_BP;
	}

	if (data && (((entry >> 0x1a) & 3) != 0))
		if (!data->config->features.vpd_bp_table)
			return -EOPNOTSUPP;

	switch ((entry >> 0x1a) & 3) {
	case 0:
		reg_a = 0x56;
		reg_b = 0x57;
		reg_c = 0x58;
		break;
	case 1:
		reg_a = 0x59;
		reg_b = 0x5a;
		reg_c = 0x5b;
		break;
	case 2:
		reg_a = 0x5c;
		reg_b = 0x5d;
		reg_c = 0x5e;
		break;
	case 3:
		reg_a = 0x60;
		reg_b = 0x61;
		reg_c = 0x62;
		break;
	default:
		return -EINVAL;
	}

	mutex_lock(&qnap8528_vpd_lock);
	for (i = 0; i < ((entry >> 0x10) & 0xff); i++) {
		offs = (entry & 0xffff) + i;
		if (qnap8528_ec_write(reg_a, (offs >> 8) & 0xff) || qnap8528_ec_write(reg_b, offs & 0xff))
			goto vpd_busy;
		usleep_range(1000, 1500);

		if (qnap8528_ec_read(reg_c, &raw[i]))
			goto vpd_busy;
		usleep_range(5000, 6000);
	}
	mutex_unlock(&qnap8528_vpd_lock);

	return qnap8528_vpd_parse((entry >> 0x18) & 3, (entry >> 0x10) & 0xff, raw, buf);

vpd_busy:
	mutex_unlock(&qnap8528_vpd_lock);
	return -EBUSY;
}

static ssize_t qnap8528_vpd_parse(int type, int size, u8 *raw, char *buf)
{
	int ret = 0;
	u16 i, offs;
	time64_t ts, time_bytes = 0;
	struct tm tm;

	switch (type) {
	case 0: /* String */
		ret = strscpy(buf, (const char *)raw, size + 1);
		if (ret < 0)
			ret = size;
		break;
	case 1: /* Number */
		ret += scnprintf(buf, PAGE_SIZE, "0x");
		for (i = 0; i < size; i++) {
			offs = (i + 1) * 2;
			ret += scnprintf(buf + offs, PAGE_SIZE - offs, "%02x", raw[size - i - 1]);
		}
		break;
	case 2: /* Date, minutes since 2013-01-01 */
		memcpy(&time_bytes, raw, min_t(int, size, sizeof(time_bytes)));
		ts = mktime64(2013, 1, 1, 0, 0, 0) + (time_bytes * 0x3c);
		time64_to_tm(ts, 0, &tm);
		ret += scnprintf(buf, PAGE_SIZE, "%04ld-%02d-%02d %02d:%02d:%02d",
				 tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
				 tm.tm_hour, tm.tm_min, tm.tm_sec);
		break;
	default:
		ret = -EINVAL;
	}

	return ret;
}


static bool qnap8528_led_keep_state(struct led_classdev *cdev)
{
	return READ_ONCE(qnap8528_unloading) || (cdev->flags & LED_UNREGISTERING);
}

static ssize_t blink_bicolor_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count)
{
	int ret = -EINVAL;

	if (count > 0)
		ret = qnap8528_ec_write(QNAP8528_LED_STATUS_REG, 5);
	return ret ? ret : count;
}

static int qnap8528_led_status_set(struct led_classdev *cdev, enum led_brightness brightness)
{
	struct qnap8528_system_led *sled = container_of(cdev, struct qnap8528_system_led, cdev);
	struct qnap8528_dev_data *data = container_of(cdev, struct qnap8528_dev_data, led_status.cdev);

	if (qnap8528_preserve_leds && qnap8528_led_keep_state(cdev))
		return 0;

	/* No green LED to turn on, only turn red OFF, same as slots without a present LED */
	if (brightness == 1 && data->config->features.led_status_red_only) {
		qnap8528_ec_write(QNAP8528_LED_STATUS_REG, 0);
		return 0;
	}

	if (brightness) {
		if(sled->is_hw_blink)
			qnap8528_ec_write(QNAP8528_LED_STATUS_REG, brightness  == 1 ? 3 : 4);
		else
			qnap8528_ec_write(QNAP8528_LED_STATUS_REG, brightness);
	} else {
		sled->is_hw_blink = false;
		qnap8528_ec_write(QNAP8528_LED_STATUS_REG, 0);
	}

	return 0;
}

static int qnap8528_led_status_blink(struct led_classdev *cdev, unsigned long *delay_on, unsigned long *delay_off)
{
	struct qnap8528_system_led *sled = container_of(cdev, struct qnap8528_system_led, cdev);
	struct qnap8528_dev_data *data = container_of(cdev, struct qnap8528_dev_data, led_status.cdev);

	/* HW blink acceptable range: measured blink rate for green and red is ~628ms on/off, tolerance of ~25% */
	if (!(*delay_on == 0 && *delay_off == 0) && (*delay_on < 470 || *delay_on > 790 || *delay_off < 470 || *delay_off > 790))
		return -EINVAL;

	sled->is_hw_blink = true;

	if (cdev->brightness == 2)
		qnap8528_ec_write(QNAP8528_LED_STATUS_REG, 4);
	else if (data->config->features.led_status_red_only)
		qnap8528_ec_write(QNAP8528_LED_STATUS_REG, cdev->brightness ? 0 : 4);
	else
		qnap8528_ec_write(QNAP8528_LED_STATUS_REG, 3);

	return 0;
}

static int qnap8528_led_usb_set(struct led_classdev *cdev, enum led_brightness brightness)
{
	if (qnap8528_preserve_leds && qnap8528_led_keep_state(cdev))
		return 0;
	return qnap8528_ec_write(QNAP8528_LED_USB_REG, brightness ? 2 : 0);
}

static int qnap8528_led_usb_blink(struct led_classdev *cdev, unsigned long *delay_on, unsigned long *delay_off)
{
	/* HW blink acceptable range: measured blink rate is ~376ms on/off, tolerance of ~25% */
	if (!(*delay_on == 0 && *delay_off == 0) && (*delay_on < 280 || *delay_on > 470 || *delay_off < 280 || *delay_off > 470))
		return -EINVAL;

	return qnap8528_ec_write(QNAP8528_LED_USB_REG, 1);
}

static int qnap8528_led_ident_set(struct led_classdev *cdev, enum led_brightness brightness)
{
	if (qnap8528_preserve_leds && qnap8528_led_keep_state(cdev))
		return 0;

	return qnap8528_ec_write(QNAP8528_LED_IDENT_REG, brightness ? 1 : 2);
}

static int qnap8528_led_jbod_set(struct led_classdev *cdev, enum led_brightness brightness)
{
	if (qnap8528_preserve_leds && qnap8528_led_keep_state(cdev))
		return 0;
	return qnap8528_ec_write(QNAP8528_LED_JBOD_REG, !!brightness);
}

static int qnap8528_led_10g_set(struct led_classdev *cdev, enum led_brightness brightness)
{
	if (qnap8528_preserve_leds && qnap8528_led_keep_state(cdev))
		return 0;
	return qnap8528_ec_write(QNAP8528_LED_10G_REG, !!brightness);
}

static int qnap8528_led_slot_set(struct led_classdev *cdev,	enum led_brightness brightness)
{
	struct qnap8528_slot_led *sled = container_of(cdev, struct qnap8528_slot_led, led_cdev);

	if (qnap8528_preserve_leds && qnap8528_led_keep_state(cdev))
		return 0;

	/*
	 * Here comes a lot of logic, this might be unnecessary and writing to non-existent
	 * LED EC register is OK, but we dont know that, so let's start branching like crazy.
	 */

	/* Start with a clean state, disable all LED states */
	if (sled->is_hw_blink) {
		if (sled->slot_cfg->has_active)
			qnap8528_ec_write(EC_LED_DISK_ACTIVE_OFF_REG, sled->slot_cfg->ec_index);
		if (sled->slot_cfg->has_locate)
			qnap8528_ec_write(EC_LED_DISK_LOCATE_OFF_REG, sled->slot_cfg->ec_index);
	}

	if (sled->slot_cfg->has_present)
		qnap8528_ec_write(EC_LED_DISK_PRESENT_OFF_REG, sled->slot_cfg->ec_index);
	if (sled->slot_cfg->has_error)
		qnap8528_ec_write(EC_LED_DISK_ERROR_OFF_REG, sled->slot_cfg->ec_index);

	/* What state do we want to achieve? */
	switch((int)brightness) {
	case 0:
		/* LEDs are already OFF, just set the HW blink flag */
		sled->is_hw_blink = false;
		break;
	case 1:
		/* Do we have a present LED? Good, otherwise the red LED was
		 * already turned OFF above, so there is nothing else to do. We also dont
		 * care about activity since it needs present to be ON
		 */
		if (sled->slot_cfg->has_present) {
			qnap8528_ec_write(EC_LED_DISK_PRESENT_ON_REG, sled->slot_cfg->ec_index);

			if (sled->is_hw_blink && sled->slot_cfg->has_active)
				qnap8528_ec_write(EC_LED_DISK_ACTIVE_ON_REG, sled->slot_cfg->ec_index);

		}
		break;
	case 2:
		/* Turn on error LED and blink if state was blinking */
		if (sled->slot_cfg->has_error)
			qnap8528_ec_write(EC_LED_DISK_ERROR_ON_REG, sled->slot_cfg->ec_index);

		if (sled->is_hw_blink && sled->slot_cfg->has_locate)
			qnap8528_ec_write(EC_LED_DISK_LOCATE_ON_REG, sled->slot_cfg->ec_index);
		break;
	}

	return 0;
}

static int qnap8528_led_slot_blink(struct led_classdev *cdev, unsigned long *delay_on, unsigned long *delay_off)
{
	struct qnap8528_slot_led *sled = container_of(cdev, struct qnap8528_slot_led, led_cdev);

	/* HW blink acceptable range: measured at ~121ms and ~108ms for green/(red/amber), assuming a rate of 110 with a tolerance of ~25% */
	if (!(*delay_on == 0 && *delay_off == 0) && (*delay_on < 80 || *delay_on > 140 || *delay_off < 80 || *delay_off > 140))
		return -EINVAL;

	if (sled->led_cdev.brightness == 2 && !sled->slot_cfg->has_locate)
		return -EINVAL;

	sled->is_hw_blink = true;

	if ((sled->led_cdev.brightness == 2) && sled->slot_cfg->has_locate) {
		qnap8528_ec_write(EC_LED_DISK_ACTIVE_OFF_REG, sled->slot_cfg->ec_index);
		qnap8528_ec_write(EC_LED_DISK_LOCATE_ON_REG, sled->slot_cfg->ec_index);
		return 0;
	} else if (sled->slot_cfg->has_active) {
		qnap8528_ec_write(EC_LED_DISK_LOCATE_OFF_REG, sled->slot_cfg->ec_index);
		qnap8528_ec_write(EC_LED_DISK_PRESENT_ON_REG, sled->slot_cfg->ec_index);
		qnap8528_ec_write(EC_LED_DISK_ACTIVE_ON_REG, sled->slot_cfg->ec_index);
		return 0;
	}

	sled->is_hw_blink = false;
	return -EINVAL;
}

static int qnap8528_led_panel_brightness_set(struct led_classdev *cdev, enum led_brightness brightness)
{
	int ret = -EINVAL;
	u8 tmp;

	/* Always preserve the panel brightness, no matter the param */
	if (qnap8528_led_keep_state(cdev))
		return 0;

	ret = qnap8528_ec_write(0x243, brightness);
	if (ret)
		return ret;

	ret = qnap8528_ec_read(0x245, &tmp);
	if (ret)
		return ret;
	tmp |= 0x10;

	ret = qnap8528_ec_write(0x245, tmp);
	if (ret)
		return ret;

	ret = qnap8528_ec_write(0x246, brightness);
	if (ret)
		return ret;

	ret = qnap8528_ec_read(0x245, &tmp);
	if (ret)
		return ret;
	tmp &= 0xef;

	ret = qnap8528_ec_write(0x245, tmp);
	if (ret)
		return ret;

	return ret;
}

static int qnap8528_register_leds(struct device *dev)
{
	int i, ret;
	struct qnap8528_slot_config *slots;
	struct qnap8528_slot_led *sled;
	struct qnap8528_dev_data *data = dev_get_drvdata(dev);

	/* Just allocate them all synamically?  */
	if (data->config->features.led_status) {
		data->led_status.cdev.name = DRVNAME "::status";
		data->led_status.cdev.max_brightness = 2;
		data->led_status.cdev.brightness_set_blocking = qnap8528_led_status_set;
		data->led_status.cdev.blink_set = qnap8528_blink_sw_only ? NULL : qnap8528_led_status_blink;
		/* The bicolor blink needs both colors, now that we support red only */
		if (!qnap8528_blink_sw_only && !data->config->features.led_status_red_only)
			data->led_status.cdev.groups = qnap8528_led_status_groups;
		ret = devm_led_classdev_register(dev, &data->led_status.cdev);
		if (ret)
			return ret;
	}

	if (data->config->features.led_usb) {
		data->led_usb.cdev.name = DRVNAME "::usb";
		data->led_usb.cdev.max_brightness = 1;
		data->led_usb.cdev.brightness_set_blocking = qnap8528_led_usb_set;
		data->led_usb.cdev.blink_set = qnap8528_blink_sw_only ? NULL : qnap8528_led_usb_blink;
		ret = devm_led_classdev_register(dev, &data->led_usb.cdev);
		if (ret)
			return ret;
	}

	if (data->config->features.led_ident) {
		data->led_ident.cdev.name = DRVNAME "::ident";
		data->led_ident.cdev.max_brightness = 1;
		data->led_ident.cdev.brightness_set_blocking = qnap8528_led_ident_set;
		ret = devm_led_classdev_register(dev, &data->led_ident.cdev);
		if (ret)
			return ret;
	}

	if (data->config->features.led_jbod) {
		data->led_jbod.cdev.name = DRVNAME "::jbod";
		data->led_jbod.cdev.max_brightness = 1;
		data->led_jbod.cdev.brightness_set_blocking = qnap8528_led_jbod_set;
		ret = devm_led_classdev_register(dev, &data->led_jbod.cdev);
		if (ret)
			return ret;
	}

	if (data->config->features.led_10g) {
		data->led_10g.cdev.name = DRVNAME "::10GbE";
		data->led_10g.cdev.max_brightness = 1;
		data->led_10g.cdev.brightness_set_blocking = qnap8528_led_10g_set;
		ret = devm_led_classdev_register(dev, &data->led_10g.cdev);
		if (ret)
			return ret;
	}

	if (data->config->features.led_brightness) {
		data->led_brightness.cdev.name = DRVNAME "::panel_brightness";
		data->led_brightness.cdev.max_brightness = 100;
		data->led_brightness.cdev.brightness_set_blocking = qnap8528_led_panel_brightness_set;
		ret = devm_led_classdev_register(dev, &data->led_brightness.cdev);
		if (ret)
			return ret;
	}

	if (data->config->slots) {
		slots = data->config->slots;
		for (i = 0; slots[i].name; i++) {
			/* If there is not least 1 static LED, why bother? */
			if (!(slots[i].has_present | slots[i].has_error))
				continue;

			sled = devm_kzalloc(dev, sizeof(*sled), GFP_KERNEL);
			if (!sled)
				return -ENOMEM;
			sled->slot_cfg = &slots[i];
			sled->led_cdev.name = devm_kasprintf(dev, GFP_KERNEL, DRVNAME "::%s", slots[i].name);
			if (!sled->led_cdev.name)
				return -ENOMEM;
			sled->led_cdev.max_brightness = 2;
			sled->led_cdev.brightness_set_blocking = qnap8528_led_slot_set;
			sled->led_cdev.blink_set = ((slots[i].has_active || slots[i].has_locate) && !qnap8528_blink_sw_only) ? qnap8528_led_slot_blink : NULL;
			sled->pdev = dev;
			ret = devm_led_classdev_register(dev, &sled->led_cdev);
			if (ret)
				return ret;
		}
	}
	pr_info("LED devices registered");
	return 0;
}

static int qnap8528_fan_fault_get(unsigned int fan)
{
	int ret;
	unsigned int bit;
	u16 reg;
	u8 value;

	if (fan <= 5) {
		reg = 0x242;
		bit = fan;
	} else if (fan <= 9) {
		reg = 0x244;
		bit = fan - 6;
	} else if (fan >= 0x14 && fan <= 0x19) {
		reg = 0x259;
		bit = fan - 0x14;
	} else if (fan >= 0x1e && fan <= 0x23) {
		reg = 0x25a;
		bit = fan - 0x1e;
	} else {
		return -EINVAL;
	}

	ret = qnap8528_ec_read(reg, &value);
	if (ret)
		return ret;

	return !(value & BIT(bit));
}

static int qnap8528_fan_rpm_get(unsigned int fan)
{
	u8 tmp;
	u16 value, reg_a, reg_b;
	int ret;

	if (fan <= 5) {
		reg_a = (fan + 0x312) * 2;
		reg_b = (fan * 2) + 0x625;
	} else if (fan == 6 || fan == 7) {
		reg_a = (fan + 0x30a) * 2;
		reg_b = ((fan - 6) * 2) + 0x621;
	} else if (fan == 8 || fan == 9) {
		reg_a = (fan + 0x31d) * 2;
		reg_b = ((fan - 8) * 2) + 0x64b;
	} else if (fan == 0x0a) {
		reg_a = 0x65b;
		reg_b = 0x65a;
	} else if (fan == 0x0b) {
		reg_a = 0x65e;
		reg_b = 0x65d;
	} else if (fan >= 0x14 && fan <= 0x19) {
		reg_a = (fan + 0x30e) * 2;
		reg_b = ((fan - 0x14) * 2) + 0x645;
	} else if (fan >= 0x1e && fan <= 0x23) {
		reg_a = (fan + 0x2f8) * 2;
		reg_b = ((fan - 0x1e) * 2) + 0x62d;
	} else {
		return -EINVAL;
	}

	ret = qnap8528_ec_read(reg_a, &tmp);
	if (ret)
		return ret;
	value = tmp << 8;

	ret = qnap8528_ec_read(reg_b, &tmp);
	if (ret)
		return ret;
	return value | tmp;
}

static int qnap8528_fan_pwm_get(unsigned int fan)
{
	u16 reg;
	u8 value;
	int ret;

	if (fan <= 5)
		reg = 0x22e;
	else if (fan >= 6 && fan <= 9)
		reg = 0x24b;
	else if (fan >= 0x14 && fan <= 0x19)
		reg = 0x22f;
	else if (fan >= 0x1e && fan <= 0x23)
		reg = 0x23b;
	else
		return -EINVAL;

	ret = qnap8528_ec_read(reg, &value);
	if (ret)
		return ret;

	if (value > 100)
		value = 100;
	return (value * 0x100 - value) / 100;
}

static int qnap8528_fan_pwm_set(unsigned int fan, u8 value)
{
	u16 reg_a, reg_b;
	int ret;

	if (value > 255)
		value = 255;

	value = (value * 100) / 0xff;

	if (fan <= 5) {
		reg_a = 0x220;
		reg_b = 0x22e;
	} else if (fan >= 6 && fan <= 9) {
		reg_a = 0x223;
		reg_b = 0x24b;
	} else if (fan >= 0x14 && fan <= 0x19) {
		reg_a = 0x221;
		reg_b = 0x22f;
	} else if (fan >= 0x1e && fan <= 0x23) {
		reg_a = 0x222;
		reg_b = 0x23b;
	} else {
		return -EINVAL;
	}

	ret = qnap8528_ec_write(reg_a, 0x10);
	if (ret)
		return ret;

	ret = qnap8528_ec_write(reg_b, value);
	if (ret)
		return ret;

	return 0;
}

static int qnap8528_temperature_get(unsigned int sensor)
{
	u8 value;
	int ret;
	u16 reg = 0;

	if (sensor == 0 || sensor == 1)				/* CPU temp only if CPU_TEMP_UNIT == "EC" else ??? */
		reg = 0x600 + sensor;
	else if (sensor >= 5 && sensor <= 7)		/* System temp unit */
		reg = 0x5fd + sensor;
	else if (sensor == 0x0a)					/* Only if redundant power */
		reg = 0x659;
	else if (sensor == 0x0b)					/* Only if redundant power */
		reg = 0x65c;
	else if (sensor >= 0xf && sensor <= 0x26)	/* Env temp unit */
		reg = 0x5f7 + sensor;


	if (!reg)
	return -EINVAL;

	ret = qnap8528_ec_read(reg, &value);
	if (ret)
		return ret;

	return (value < 128) && (value > 0) ? value : -ENODEV;
}

static void qnap8528_input_poll(struct input_dev *input)
{
	u8 val = 0;

	if (qnap8528_ec_read(QNAP8528_BUTTON_INPUT_REG, &val))
		return;

	input_event(input, EV_KEY, BTN_0, !!(val & QNAP8528_INPUT_BTN_CHASSIS));
	input_event(input, EV_KEY, BTN_1, !!(val & QNAP8528_INPUT_BTN_RESET));
	input_event(input, EV_KEY, BTN_2, !!(val & QNAP8528_INPUT_BTN_COPY));
	input_sync(input);
}

static int qnap8528_register_inputs(struct device *dev)
{
	int ret;
	struct qnap8528_dev_data *data = dev_get_drvdata(dev);

	data->input_dev = devm_input_allocate_device(dev);
	if (!data->input_dev)
		return -ENOMEM;

	data->input_dev->name = DRVNAME;
	data->input_dev->dev.parent = dev;
	data->input_dev->phys = DRVNAME "/input0";
	data->input_dev->id.bustype = BUS_HOST;

	input_set_capability(data->input_dev, EV_KEY,  BTN_0);
	input_set_capability(data->input_dev, EV_KEY,  BTN_1);
	input_set_capability(data->input_dev, EV_KEY,  BTN_2);

	ret = input_setup_polling(data->input_dev, qnap8528_input_poll);
	if (ret)
		return ret;

	if (qnap8528_input_poll_ms < QNAP8528_INPUT_POLL_MIN || qnap8528_input_poll_ms > QNAP8528_INPUT_POLL_MAX) {
		pr_warn("input_poll_ms=%u is out of range, using %u", qnap8528_input_poll_ms, QNAP8528_INPUT_POLL_TIME);
		qnap8528_input_poll_ms = QNAP8528_INPUT_POLL_TIME;
	}

	input_set_poll_interval(data->input_dev, qnap8528_input_poll_ms);
	ret = input_register_device(data->input_dev);
	if (ret)
		return ret;

	pr_info("Buttons input device registered");
	return 0;
}

/* PWM bank of EC fan index @fan, matching the register groups in qnap8528_fan_pwm_set() */
static int qnap8528_fan_pwm_bank(int fan)
{
	if (fan >= 0 && fan <= 5)
		return 0;
	if (fan >= 6 && fan <= 9)
		return 1;
	if (fan >= 0x14 && fan <= 0x19)
		return 2;
	if (fan >= 0x1e && fan <= 0x23)
		return 3;
	return -1;
}

/*
 * Mode register of each PWM bank. libuLinux_hal writes 0x10 to it before every
 * duty write, as qnap8528_fan_pwm_set() does, and 0x80 for the EC's automatic
 * mode; all of its EC-driven modes set bit 7, so pwmX_enable reads that bit.
 */
static const u16 qnap8528_fan_pwm_mode_regs[] = { 0x220, 0x223, 0x221, 0x222 };

#define QNAP8528_FAN_PWM_MODE_HOST	0x10
#define QNAP8528_FAN_PWM_MODE_EC_AUTO	0x80

static int qnap8528_fan_pwm_enable_get(int fan)
{
	int bank = qnap8528_fan_pwm_bank(fan);
	u8 value;
	int ret;

	if (bank < 0)
		return -EINVAL;

	ret = qnap8528_ec_read(qnap8528_fan_pwm_mode_regs[bank], &value);
	if (ret)
		return ret;
	return (value & QNAP8528_FAN_PWM_MODE_EC_AUTO) ? 2 : 1;
}

static int qnap8528_fan_pwm_enable_set(int fan, long val)
{
	int bank = qnap8528_fan_pwm_bank(fan);

	if (bank < 0)
		return -EINVAL;

	switch (val) {
	case 1:
		return qnap8528_ec_write(qnap8528_fan_pwm_mode_regs[bank], QNAP8528_FAN_PWM_MODE_HOST);
	case 2:
		return qnap8528_ec_write(qnap8528_fan_pwm_mode_regs[bank], QNAP8528_FAN_PWM_MODE_EC_AUTO);
	default:
		return -EINVAL;
	}
}

static umode_t qnap8528_hwmon_is_visible(const void *data, enum hwmon_sensor_types type, u32 attr, int channel)
{
	int i, bank, fan, lowest;
	int val;
	umode_t mode = 0;
	struct qnap8528_dev_data *dev_data = (struct qnap8528_dev_data *)data;

	switch (type) {
	case hwmon_temp:
		val = qnap8528_temperature_get(channel);
		mode = ((val > 0) && (val < 128)) ? 0444 : 0;
		break;
	case hwmon_fan:
		if (attr == hwmon_fan_fault && qnap8528_fan_pwm_bank(channel) < 0)
			break;
		channel += 1;
		if (!dev_data->config->fans)
			break;

		for (i = 0; dev_data->config->fans[i]; i++) {
			if (dev_data->config->fans[i] == channel)
				mode = 0444;
		}
		break;
	case hwmon_pwm:
		if (!dev_data->config->fans)
			break;

		/*
		 * The channel is the EC fan index and config entries are that index
		 * plus one. Each bank gets one pwm attribute, on the channel of its
		 * lowest configured fan. This is decided without state because the
		 * hwmon core calls this once per attribute.
		 */
		bank = qnap8528_fan_pwm_bank(channel);
		if (bank < 0)
			break;

		lowest = -1;
		for (i = 0; dev_data->config->fans[i]; i++) {
			fan = dev_data->config->fans[i] - 1;
			if (qnap8528_fan_pwm_bank(fan) == bank && (lowest < 0 || fan < lowest))
				lowest = fan;
		}
		if (lowest == channel)
			mode = 0644;
		break;
	default:
		;
	}
	return mode;
}

static int qnap8528_hwmon_read(struct device *dev, enum hwmon_sensor_types type, u32 attr, int channel, long *val)
{
	int ret;

	switch (type) {
	case hwmon_temp:
		ret = qnap8528_temperature_get(channel);
		if (ret < 0)
			return ret;
		*val = ret * 1000;
		return 0;
	case hwmon_fan:
		if (attr == hwmon_fan_fault)
			ret = qnap8528_fan_fault_get(channel);
		else if (attr == hwmon_fan_input)
			ret = qnap8528_fan_rpm_get(channel);
		else
			return -EOPNOTSUPP;
		if (ret < 0)
			return ret;
		*val = ret;
		return 0;
	case hwmon_pwm:
		if (attr == hwmon_pwm_enable)
			ret = qnap8528_fan_pwm_enable_get(channel);
		else
			ret = qnap8528_fan_pwm_get(channel);
		if (ret < 0)
			return ret;
		*val = ret;
		return 0;
	default:
		;
	}
	return -EOPNOTSUPP;
}

/*
 * A pwmX write is two EC writes (host mode, then duty); without this lock a
 * pwmX_enable write could select EC control between them.
 */
static DEFINE_MUTEX(qnap8528_fan_pwm_lock);

static int qnap8528_hwmon_write(struct device *dev, enum hwmon_sensor_types type, u32 attr, int channel, long val)
{
	int ret;

	if (type != hwmon_pwm)
		return -EOPNOTSUPP;

	mutex_lock(&qnap8528_fan_pwm_lock);
	switch (attr) {
	case hwmon_pwm_input:
		if (val < 0 || val > 255) {
			ret = -EINVAL;
			break;
		}
		ret = qnap8528_fan_pwm_set(channel, val);
		break;
	case hwmon_pwm_enable:
		ret = qnap8528_fan_pwm_enable_set(channel, val);
		break;
	default:
		ret = -EOPNOTSUPP;
	}
	mutex_unlock(&qnap8528_fan_pwm_lock);
	return ret;
}

static int qnap8528_register_hwmon(struct device *dev)
{
	int i;
	struct qnap8528_dev_data *data = dev_get_drvdata(dev);

	for (i = 0; i < QNAP8528_HWMON_MAX_CHANNELS + 1; i++) {
		qnap8528_hwmon_temp_config[i] = HWMON_T_INPUT;
		qnap8528_hwmon_fan_config[i] = HWMON_F_INPUT | HWMON_F_FAULT;
		qnap8528_hwmon_pwm_config[i] = HWMON_PWM_INPUT | HWMON_PWM_ENABLE;
	}

	data->hwmon_dev = devm_hwmon_device_register_with_info(dev, DRVNAME, data, &qnap8528_hwmon_chip_info, NULL);
	if (IS_ERR(data->hwmon_dev))
		return PTR_ERR(data->hwmon_dev);

	pr_info("Hwmon device registered");
	return 0;
}

static void strip_dashes_n(char *s, size_t maxlen)
{
	size_t r = 0;
	size_t w = 0;

	if (!s || !maxlen)
		return;

	while (r < maxlen && s[r]) {
		if (s[r] != '-')
			s[w++] = s[r];
		r++;
	}

	if (w < maxlen)
		s[w] = '\0';
	else
		s[maxlen - 1] = '\0';
}


static struct qnap8528_config *qnap8528_find_config(void)
{
	int i;
	size_t bp_s_size;
	char mb_model[QNAP8528_VPD_ENTRY_MAX + 1] = {0};
	char bp_model[QNAP8528_VPD_ENTRY_MAX + 1] = {0};

	qnap8528_vpd_attr_show(NULL, &(struct qnap8528_device_attribute){.vpd_entry = QNAP8528_VPD_MB_MODEL}, mb_model);
	// CR: Should we really be doing this if there is no backplane table?
	qnap8528_vpd_attr_show(NULL, &(struct qnap8528_device_attribute){.vpd_entry = QNAP8528_VPD_BP_MODEL}, bp_model);

	// Strip dashes from codes, some models have an extra 0 at the end that is seperated by a dash
	strip_dashes_n(mb_model, sizeof(mb_model));
	strip_dashes_n(bp_model, sizeof(bp_model));

	if (!strnlen(mb_model, 32))
		return 0;
	bp_s_size = strnlen(bp_model, 32);

	pr_info("Searching configs for a match with MB=%s", mb_model);

	//  && qnap8528_configs[i].bp_model
	for (i = 0; qnap8528_configs[i].mb_model; i++) {
		//  ||
		if (!strnlen(qnap8528_configs[i].mb_model, 32))
			continue;

		// &&
		if (strstr(mb_model, qnap8528_configs[i].mb_model)) {
			pr_info("Model MB code match found");
			if (strnlen(qnap8528_configs[i].bp_model, 32)) {
				pr_info("Model config requires BP match too");
				if (bp_s_size && strstr(bp_model, qnap8528_configs[i].bp_model)) {
					pr_info("Model BP code match found, device model is %s", qnap8528_configs[i].name);
					return &qnap8528_configs[i];
				}
			} else {
				pr_info("Device model is %s", qnap8528_configs[i].name);
				return &qnap8528_configs[i];
			}
		}
	}
	pr_err("Could not find configuration for device, please report this issue");
	return 0;
}

static void qnap8528_mark_unloading(void *unused)
{
	WRITE_ONCE(qnap8528_unloading, true);
}

static int qnap8528_probe(struct platform_device *pdev)
{
	int ret = 0;
	struct qnap8528_dev_data *data;

	/*
	 * Skip HW check for the EC
	 * Not really usefull, but left in as a feature from debugging
	 */
	if (!qnap8528_skip_hw_check)
		ret = qnap8528_ec_hw_check();
	else
		pr_warn("Skipping HW check for IT8528");

	if (ret)
		return ret;

	if (!devm_request_region(&pdev->dev, QNAP8528_EC_CMD_PORT, 1, DRVNAME) ||
	    !devm_request_region(&pdev->dev, QNAP8528_EC_DAT_PORT, 1, DRVNAME))
		pr_warn("EC I/O ports 0x%x/0x%x are already in use, continuing", QNAP8528_EC_DAT_PORT, QNAP8528_EC_CMD_PORT);

	data = devm_kzalloc(&pdev->dev, sizeof(*data), GFP_KERNEL);
	if (!data)
		return -ENOMEM;

	dev_set_drvdata(&pdev->dev, data);

	data->config = qnap8528_find_config();
	if (!data->config)
		return -ENODEV;

	ret = qnap8528_register_inputs(&pdev->dev);
	if (ret)
		return ret;

	WRITE_ONCE(qnap8528_unloading, false);
	ret = qnap8528_register_leds(&pdev->dev);
	if (ret)
		return ret;

	ret = devm_add_action(&pdev->dev, qnap8528_mark_unloading, NULL);
	if (ret)
		return ret;

	ret = qnap8528_register_hwmon(&pdev->dev);
	if (ret)
		return ret;

	return 0;
}

static void __exit qnap8528_exit(void)
{
	if (qnap8528_pdevice)
		platform_device_unregister(qnap8528_pdevice);
	platform_driver_unregister(&qnap8528_pdriver);
	pr_info("Module unloaded");
}

static int __init qnap8528_init(void)
{
	int ret = 0;

	/* Create a platform driver and a (pseudo) platform device to probe the driver */
	ret = platform_driver_register(&qnap8528_pdriver);
	if (ret)
		goto qnap8528_init_ret;

	qnap8528_pdevice = platform_device_register_simple(DRVNAME, PLATFORM_DEVID_NONE, qnap8528_resources, ARRAY_SIZE(qnap8528_resources));
	if (IS_ERR(qnap8528_pdevice)) {
		ret = PTR_ERR(qnap8528_pdevice);
		goto qnap8528_init_driver_unregister;
	}

	/* If the driver failed to probe, no point of having the module loaded */
	if (!qnap8528_pdevice->dev.driver) {
		pr_err("qnap8528 device driver failed to probe, unloading");
		ret = -ENODEV;
		goto qnap8528_init_device_unregister;
	}

	goto qnap8528_init_ret;

qnap8528_init_device_unregister:
	platform_device_unregister(qnap8528_pdevice);
qnap8528_init_driver_unregister:
	platform_driver_unregister(&qnap8528_pdriver);
qnap8528_init_ret:
	return ret;
}

MODULE_AUTHOR("0xGiddi <qnap8528@giddi.net>");
MODULE_DESCRIPTION("QNAP IT8528 EC driver");
/* x-release-please-start-version */
MODULE_VERSION("1.31.0");
/* x-release-please-end */
MODULE_LICENSE("GPL");

module_init(qnap8528_init);
module_exit(qnap8528_exit);
