/*
 * Copyright (c) 2019, The Linux Foundation. All rights reserved.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 and
 * only version 2 as published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 */

#define pr_fmt(fmt)	"mi-dsi-display:[%s] " fmt, __func__

#include <linux/list.h>
#include <linux/of.h>
#include <linux/of_gpio.h>
#include <linux/err.h>
#include <linux/cdev.h>
#include <linux/fs.h>
#include <linux/device.h>
#include <linux/init.h>
#include <linux/uaccess.h>
#include <linux/e404_attributes.h>

#include "msm_drv.h"
#include "sde_connector.h"
#include "msm_mmu.h"
#include "dsi_display.h"
#include "dsi_panel.h"
#include "dsi_panel_mi.h"
#include "dsi_ctrl.h"
#include "dsi_ctrl_hw.h"
#include "dsi_drm.h"
#include "dsi_clk.h"
#include "dsi_pwr.h"
#include "sde_dbg.h"
#include "dsi_parser.h"
#include "dsi_mi_feature.h"
#include "mi_disp_lhbm.h"
#include "../msm_drv.h"

#define to_dsi_bridge(x)     container_of((x), struct dsi_bridge, base)

static atomic64_t g_param = ATOMIC64_INIT(0);
static char oled_wp_info[256] = "";

extern struct disp_lhbm *g_disp_lhbm;

static int __init oled_wp_info_setup(char *str)
{
	if (str) {
		strlcpy(oled_wp_info, str, sizeof(oled_wp_info));
		pr_info("androidboot.oled_wp=%s\n", oled_wp_info);
	}
	return 1;
}
__setup("androidboot.oled_wp=", oled_wp_info_setup);

int dsi_display_get_disp_param(u64 *val)
{
	if (val)
		*val = atomic64_read(&g_param);
	return 0;
}

ssize_t dsi_display_read_wp_info(struct drm_connector *connector, char *buf)
{
	return scnprintf(buf, PAGE_SIZE, "%s\n", oled_wp_info);
}

static struct dsi_display *dsi_display_from_connector(struct drm_connector *connector)
{
	struct dsi_display *display = NULL;
	struct sde_connector *c_conn = NULL;

	if (connector) {
		c_conn = to_sde_connector(connector);
		if (c_conn && c_conn->display)
			display = (struct dsi_display *)c_conn->display;
		if (!display && connector->encoder && connector->encoder->bridge) {
			struct dsi_bridge *c_bridge = to_dsi_bridge(connector->encoder->bridge);
			if (c_bridge)
				display = c_bridge->display;
		}
	}

	if (!display && g_disp_lhbm)
		display = (struct dsi_display *)g_disp_lhbm->d_display[MI_DISP_PRIMARY].display;

	return display;
}

ssize_t dsi_display_read_panel_info(struct drm_connector *connector, char *buf)
{
	struct dsi_display *display = dsi_display_from_connector(connector);
	char *pname = NULL;

	if (display && display->name) {
		pname = strrchr(display->name, ',');
		if (pname && *(pname + 1))
			return scnprintf(buf, PAGE_SIZE, "panel_name=%s\n", pname + 1);
		return scnprintf(buf, PAGE_SIZE, "panel_name=%s\n", display->name);
	}

	return scnprintf(buf, PAGE_SIZE, "panel_name=mdss_dsi_l11r_38_08_0a_dsc_cmd\n");
}

ssize_t dsi_display_read_dynamic_fps(struct drm_connector *connector, char *buf)
{
	struct dsi_display *display = dsi_display_from_connector(connector);
	struct dsi_display_mode *cur_mode = NULL;
	ssize_t ret;

	if (!display || !display->panel)
		return -EINVAL;

	mutex_lock(&display->display_lock);
	cur_mode = display->panel->cur_mode;
	if (cur_mode)
		ret = scnprintf(buf, PAGE_SIZE, "%d\n", cur_mode->timing.refresh_rate);
	else
		ret = scnprintf(buf, PAGE_SIZE, "null\n");
	mutex_unlock(&display->display_lock);

	return ret;
}

int dsi_display_set_doze_brightness(struct drm_connector *connector, int doze_brightness)
{
	struct dsi_display *display = dsi_display_from_connector(connector);

	if (!display || !display->panel)
		return -EINVAL;

	return dsi_panel_set_doze_brightness(display->panel, doze_brightness, true);
}

ssize_t dsi_display_get_doze_brightness(struct drm_connector *connector, char *buf)
{
	struct dsi_display *display = dsi_display_from_connector(connector);

	if (!display || !display->panel)
		return -EINVAL;

	return scnprintf(buf, PAGE_SIZE, "%u\n", display->panel->mi_cfg.doze_brightness_state);
}

int dsi_display_set_thermal_hbm_disabled(struct drm_connector *connector, bool thermal_hbm_disabled)
{
	struct dsi_display *display = dsi_display_from_connector(connector);

	if (!display || !display->panel)
		return -EINVAL;

	mutex_lock(&display->panel->panel_lock);
	display->panel->mi_cfg.thermal_hbm_disabled = thermal_hbm_disabled;
	mutex_unlock(&display->panel->panel_lock);
	return 0;
}

int dsi_display_get_thermal_hbm_disabled(struct drm_connector *connector, bool *thermal_hbm_disabled)
{
	struct dsi_display *display = dsi_display_from_connector(connector);

	if (!display || !display->panel || !thermal_hbm_disabled)
		return -EINVAL;

	*thermal_hbm_disabled = display->panel->mi_cfg.thermal_hbm_disabled;
	return 0;
}

int dsi_display_set_disp_param(struct drm_connector *connector,
			u32 param_type)
{
	struct dsi_display *display = NULL;
	struct sde_connector *c_conn = NULL;
	int ret = 0;

	if (connector) {
		c_conn = to_sde_connector(connector);
		if (c_conn && c_conn->display)
			display = (struct dsi_display *)c_conn->display;
		if (!display && connector->encoder && connector->encoder->bridge) {
			struct dsi_bridge *c_bridge = to_dsi_bridge(connector->encoder->bridge);
			if (c_bridge)
				display = c_bridge->display;
		}
	}

	if (!display && g_disp_lhbm)
		display = (struct dsi_display *)g_disp_lhbm->d_display[MI_DISP_PRIMARY].display;

	if (!display || !display->panel) {
		pr_err("Invalid display/panel ptr\n");
		return -EINVAL;
	}

	atomic64_set(&g_param, param_type);
	if (display->drm_dev && sde_kms_is_suspend_blocked(display->drm_dev) &&
		dsi_panel_is_need_tx_cmd(param_type)) {
		pr_err("sde_kms is suspended, skip to set_disp_param\n");
		return -EBUSY;
	}

	ret = dsi_panel_set_disp_param(display->panel, param_type);

	return ret;
}

int dsi_display_hbm_set_disp_param(struct drm_connector *connector,
				u32 op_code)
{
	int rc = 0;

	pr_debug("%s fod hbm command:0x%x\n", __func__, op_code);

	if (op_code == DISPPARAM_HBM_FOD_ON) {
		rc = dsi_display_set_disp_param(connector, DISPPARAM_HBM_FOD_ON);
	} else if (op_code == DISPPARAM_HBM_FOD_OFF) {
		rc = dsi_display_set_disp_param(connector, DISPPARAM_HBM_FOD_OFF);
	} else if (op_code == DISPPARAM_DIMMING_OFF) {
		rc = dsi_display_set_disp_param(connector, DISPPARAM_DIMMING_OFF);
	} else if (op_code == DISPPARAM_HBM_BACKLIGHT_RESEND) {
		rc = dsi_display_set_disp_param(connector, DISPPARAM_HBM_BACKLIGHT_RESEND);
	}

	return rc;
}

int dsi_display_esd_irq_ctrl(struct dsi_display *display,
		bool enable)
{
	int rc = 0;

	if (!display) {
		DSI_ERR("Invalid params\n");
		return -EINVAL;
	}

	mutex_lock(&display->display_lock);

	rc = dsi_panel_esd_irq_ctrl(display->panel, enable);
	if (rc)
		pr_err("[%s] failed to set esd irq, rc=%d\n",
				display->name, rc);

	mutex_unlock(&display->display_lock);

	return rc;
}

/* mi_display chrdev creation for /dev/mi_display/disp_feature and /dev/mi_display/disp_log */
static dev_t mi_disp_dev;
static struct class *mi_disp_class;
static struct cdev mi_disp_feature_cdev;
static struct cdev mi_disp_log_cdev;

static long mi_disp_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	return 0;
}

static const struct file_operations mi_disp_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = mi_disp_ioctl,
	.compat_ioctl = mi_disp_ioctl,
	.open = simple_open,
};

static int __init mi_disp_dev_init(void)
{
	int ret;
	struct device *dev;

	/* Only expose /dev/mi_display stub on MIUI/HyperOS (rom_oem without ignis_oplus);
	 * OPlus ports and AOSP use standard panel0-backlight + card0-DSI-1.
	 */
	if (early_rom_type != 2 || early_oplus_port)
		return 0;

	ret = alloc_chrdev_region(&mi_disp_dev, 0, 2, "mi_display");
	if (ret < 0) {
		pr_err("alloc_chrdev_region failed\n");
		return ret;
	}

	mi_disp_class = class_create(THIS_MODULE, "mi_display");
	if (IS_ERR(mi_disp_class)) {
		unregister_chrdev_region(mi_disp_dev, 2);
		return PTR_ERR(mi_disp_class);
	}

	cdev_init(&mi_disp_feature_cdev, &mi_disp_fops);
	cdev_add(&mi_disp_feature_cdev, MKDEV(MAJOR(mi_disp_dev), 0), 1);
	dev = device_create(mi_disp_class, NULL, MKDEV(MAJOR(mi_disp_dev), 0), NULL, "mi_display/disp_feature");
	if (IS_ERR(dev))
		device_create(mi_disp_class, NULL, MKDEV(MAJOR(mi_disp_dev), 0), NULL, "disp_feature");

	cdev_init(&mi_disp_log_cdev, &mi_disp_fops);
	cdev_add(&mi_disp_log_cdev, MKDEV(MAJOR(mi_disp_dev), 1), 1);
	dev = device_create(mi_disp_class, NULL, MKDEV(MAJOR(mi_disp_dev), 1), NULL, "mi_display/disp_log");
	if (IS_ERR(dev))
		device_create(mi_disp_class, NULL, MKDEV(MAJOR(mi_disp_dev), 1), NULL, "disp_log");

	pr_info("created /dev/mi_display nodes successfully\n");
	return 0;
}
late_initcall(mi_disp_dev_init);
