#include <linux/module.h>
#include <linux/init.h>
#include <linux/proc_fs.h>
#include <linux/uaccess.h>
#include <linux/sysfs.h>
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/delay.h>
#include <linux/uidgid.h>
#include <linux/user_namespace.h>
#include <linux/power_supply.h>
#include <linux/seq_file.h>
#include <linux/version.h>
#include <linux/notifier.h>
#include <linux/e404_attributes.h>
#include <linux/sysctl.h>
#include <linux/thermal.h>
#include <linux/mm.h>

static char ufs_read_mb[32] = "0\n";
static char ufs_write_mb[32] = "0\n";
static char lcd_info[64] = "unknown\n";

static bool smart_chg_enable = true;
static bool input_suspended = false;
static int cool_down_level = 0;
static int bcc_current_ma = 0;
static int chg_up_limit_value = 0;
static int otg_switch = 0;

static struct class *oplus_chg_class;
static struct device *oplus_chg_battery_dev;
static struct device *oplus_chg_usb_dev;
static struct device *oplus_chg_common_dev;
static struct device *oplus_chg_ac_dev;
static struct device *oplus_chg_wireless_dev;
static struct device *oplus_chg_gauge_dev;
static struct kobject *oplus_display_kobj;

static struct notifier_block psy_nb;
static bool usb_attr_added = false;
static bool batt_attr_added = false;
static int normal_cool_down_level = 0;
static int slow_chg_enable = 0;
static int ship_mode_val = 0;
static int gsm_call_val = 0;
static int bms_heat_temp_comp = 0;
static int oplus_boot_completed = 1;
static int oplus_time_zone = 0;
static int super_endurance_status = 0;
static int super_endurance_count = 0;
static int deep_dischg_cali = 0;

#define QUICK_CHARGE_NORMAL	0
#define QUICK_CHARGE_FAST	1
#define QUICK_CHARGE_FLASH	2
#define QUICK_CHARGE_TURBO	3
#define QUICK_CHARGE_SUPER	4

#define PROTOCOL_NORMAL		0
#define PROTOCOL_PD		4
#define PROTOCOL_PD_PPS		5

static void set_proc_owner(struct proc_dir_entry *entry) {
    if (entry) proc_set_user(entry, make_kuid(&init_user_ns, 0), make_kgid(&init_user_ns, 1000));
}

static int read_sysfs_int(const char *path, int *out_value) {
	struct file *fp;
	char buf[32];
	int ret;
	loff_t pos = 0;

	fp = filp_open(path, O_RDONLY, 0);
	if (IS_ERR(fp)) return PTR_ERR(fp);

	ret = kernel_read(fp, buf, sizeof(buf) - 1, &pos);
	filp_close(fp, NULL);

	if (ret <= 0) return -EIO;

	buf[ret] = '\0';
	if (kstrtoint(buf, 10, out_value)) return -EINVAL;
	return 0;
}

static bool is_charger_online(void) {
	struct power_supply *psy;
	union power_supply_propval val = { 0 };
	bool online = false;

	psy = power_supply_get_by_name("usb");
	if (psy) {
		if (!power_supply_get_property(psy, POWER_SUPPLY_PROP_ONLINE, &val) && val.intval > 0)
			online = true;
		else if (!power_supply_get_property(psy, POWER_SUPPLY_PROP_PRESENT, &val) && val.intval > 0)
			online = true;
		power_supply_put(psy);
	}
	if (!online) {
		psy = power_supply_get_by_name("battery");
		if (psy) {
			if (!power_supply_get_property(psy, POWER_SUPPLY_PROP_STATUS, &val) &&
			    val.intval == POWER_SUPPLY_STATUS_CHARGING)
				online = true;
			power_supply_put(psy);
		}
	}
	return online;
}

static int get_usb_type(void) {
	struct power_supply *psy;
	union power_supply_propval val = { 0 };
	int usb_type = POWER_SUPPLY_USB_TYPE_UNKNOWN;

	if (!is_charger_online())
		return POWER_SUPPLY_USB_TYPE_UNKNOWN;

	psy = power_supply_get_by_name("usb");
	if (psy) {
		if (!power_supply_get_property(psy, POWER_SUPPLY_PROP_USB_TYPE, &val) &&
		    val.intval != POWER_SUPPLY_USB_TYPE_UNKNOWN) {
			usb_type = val.intval;
		} else if (!power_supply_get_property(psy, POWER_SUPPLY_PROP_PD_ACTIVE, &val) &&
			   val.intval > 0) {
			if (val.intval == POWER_SUPPLY_PD_PPS_ACTIVE)
				usb_type = POWER_SUPPLY_USB_TYPE_PD_PPS;
			else
				usb_type = POWER_SUPPLY_USB_TYPE_PD;
		} else if (!power_supply_get_property(psy, POWER_SUPPLY_PROP_REAL_TYPE, &val)) {
			switch (val.intval) {
			case POWER_SUPPLY_TYPE_USB_PD:
				usb_type = POWER_SUPPLY_USB_TYPE_PD;
				break;
			case POWER_SUPPLY_TYPE_USB_HVDCP_3P5:
				usb_type = POWER_SUPPLY_USB_TYPE_PD_PPS;
				break;
			case POWER_SUPPLY_TYPE_USB_HVDCP:
			case POWER_SUPPLY_TYPE_USB_HVDCP_3:
			case POWER_SUPPLY_TYPE_USB_DCP:
				usb_type = POWER_SUPPLY_USB_TYPE_DCP;
				break;
			case POWER_SUPPLY_TYPE_USB_CDP:
				usb_type = POWER_SUPPLY_USB_TYPE_CDP;
				break;
			case POWER_SUPPLY_TYPE_USB:
				usb_type = POWER_SUPPLY_USB_TYPE_SDP;
				break;
			default:
				break;
			}
		}
		power_supply_put(psy);
	}
	return usb_type;
}

static int get_adapter_power_w(void) {
	struct power_supply *psy;
	union power_supply_propval val = { 0 };
	int power_w = 0;

	if (!is_charger_online())
		return 0;

	psy = power_supply_get_by_name("usb");
	if (psy) {
		if (!power_supply_get_property(psy, POWER_SUPPLY_PROP_POWER_MAX, &val) && val.intval > 0)
			power_w = val.intval;
		else if (!power_supply_get_property(psy, POWER_SUPPLY_PROP_APDO_MAX, &val) && val.intval > 0)
			power_w = val.intval;

		/* Convert if driver reported mW instead of W */
		if (power_w > 1000)
			power_w /= 1000;

		/* Fallback detection via SMB5 fastcharge_mode / quick_charge_type / PD caps */
		if (power_w <= 0) {
			union power_supply_propval v_uv = { 0 }, i_ua = { 0 };

			if (!power_supply_get_property(psy, POWER_SUPPLY_PROP_FASTCHARGE_MODE, &val) &&
			    val.intval > 0) {
				power_w = 67;
			} else if (!power_supply_get_property(psy, POWER_SUPPLY_PROP_PD_VOLTAGE_MAX, &v_uv) &&
				   !power_supply_get_property(psy, POWER_SUPPLY_PROP_PD_CURRENT_MAX, &i_ua) &&
				   v_uv.intval > 0 && i_ua.intval > 0) {
				u64 uw = (u64)v_uv.intval * (u64)i_ua.intval;
				power_w = (int)(uw / 1000000000000ULL);
			}

			if (power_w <= 0 &&
			    !power_supply_get_property(psy, POWER_SUPPLY_PROP_QUICK_CHARGE_TYPE, &val)) {
				switch (val.intval) {
				case 3: /* QUICK_CHARGE_TURBE (Xiaomi 67W) */
				case 4: /* QUICK_CHARGE_SUPER */
					power_w = 67;
					break;
				case 2: /* QUICK_CHARGE_FLASH (27W / 33W) */
					power_w = 33;
					break;
				case 1: /* QUICK_CHARGE_FAST (18W QC/PD) */
					power_w = 18;
					break;
				default:
					break;
				}
			}

			if (power_w <= 0 &&
			    !power_supply_get_property(psy, POWER_SUPPLY_PROP_REAL_TYPE, &val)) {
				if (val.intval == POWER_SUPPLY_TYPE_USB_DCP ||
				    val.intval == POWER_SUPPLY_TYPE_USB_HVDCP ||
				    val.intval == POWER_SUPPLY_TYPE_USB_HVDCP_3)
					power_w = 10;
				else if (val.intval != POWER_SUPPLY_TYPE_UNKNOWN)
					power_w = 5;
			}
		}
		power_supply_put(psy);
	}

	if (power_w == 66)
		power_w = 67;
	else if (power_w == 90)
		power_w = 100;

	return power_w > 0 ? power_w : 0;
}

static int get_adapter_power_mw(void) {
	return get_adapter_power_w() * 1000;
}

static u8 get_quick_charge_type(void) {
	int power_mw = get_adapter_power_mw();
	int usb_type = get_usb_type();

	if (power_mw >= 50000) return QUICK_CHARGE_SUPER;
	if (power_mw >= 30000) return QUICK_CHARGE_TURBO;
	if (power_mw >= 20000) return QUICK_CHARGE_FLASH;
	if (power_mw >= 15000 || usb_type == POWER_SUPPLY_USB_TYPE_PD_PPS) return QUICK_CHARGE_FAST;

	return QUICK_CHARGE_NORMAL;
}

static int get_oplus_charge_tech(void) {
	int power_mw = get_adapter_power_mw();

	if (power_mw >= 30000)
		return 2; /* CHARGER_TECH_SVOOC (maps to SuperVOOC in sys_charger_config) */
	if (power_mw >= 15000)
		return 1; /* CHARGER_TECH_VOOC */
	return 0;
}

static int get_protocol_code(void) {
	switch (get_usb_type()) {
	case POWER_SUPPLY_USB_TYPE_PD_PPS: return PROTOCOL_PD_PPS;
	case POWER_SUPPLY_USB_TYPE_PD:
	case POWER_SUPPLY_USB_TYPE_PD_DRP: return PROTOCOL_PD;
	default:                           return PROTOCOL_NORMAL;
	}
}

static int get_soh(void) {
	struct power_supply *psy;
	union power_supply_propval val = { 0 };
	int full = 0, design = 0;

	psy = power_supply_get_by_name("battery");
	if (!psy) return -1;
	if (!power_supply_get_property(psy, POWER_SUPPLY_PROP_CHARGE_FULL, &val)) full = val.intval;
	if (!power_supply_get_property(psy, POWER_SUPPLY_PROP_CHARGE_FULL_DESIGN, &val)) design = val.intval;
	power_supply_put(psy);
	return (full > 0 && design > 0) ? (full * 100) / design : -1;
}

static const char *health_str(int h) {
	switch (h) {
	case POWER_SUPPLY_HEALTH_GOOD:        return "Good";
	case POWER_SUPPLY_HEALTH_OVERHEAT:    return "Overheat";
	case POWER_SUPPLY_HEALTH_DEAD:        return "Dead";
	case POWER_SUPPLY_HEALTH_OVERVOLTAGE: return "Overvoltage";
	case POWER_SUPPLY_HEALTH_COLD:        return "Cold";
	case POWER_SUPPLY_HEALTH_WARM:        return "Warm";
	case POWER_SUPPLY_HEALTH_COOL:        return "Cool";
	default:                              return "Unknown";
	}
}

static ssize_t ufs_read_mb_read(struct file *file, char __user *buf, size_t count, loff_t *ppos) {
    return simple_read_from_buffer(buf, count, ppos, ufs_read_mb, strlen(ufs_read_mb));
}
static ssize_t ufs_read_mb_write(struct file *file, const char __user *buf, size_t count, loff_t *ppos) {
    if (count >= sizeof(ufs_read_mb)) return -EINVAL;
    if (copy_from_user(ufs_read_mb, buf, count)) return -EFAULT;
    ufs_read_mb[count] = '\0';
    return count;
}
static const struct file_operations ufs_read_mb_fops = { .read = ufs_read_mb_read, .write = ufs_read_mb_write };

static ssize_t ufs_write_mb_read(struct file *file, char __user *buf, size_t count, loff_t *ppos) {
    return simple_read_from_buffer(buf, count, ppos, ufs_write_mb, strlen(ufs_write_mb));
}
static ssize_t ufs_write_mb_write(struct file *file, const char __user *buf, size_t count, loff_t *ppos) {
    if (count >= sizeof(ufs_write_mb)) return -EINVAL;
    if (copy_from_user(ufs_write_mb, buf, count)) return -EFAULT;
    ufs_write_mb[count] = '\0';
    return count;
}
static const struct file_operations ufs_write_mb_fops = { .read = ufs_write_mb_read, .write = ufs_write_mb_write };

static long dummy_sink_ioctl(struct file *file, unsigned int cmd, unsigned long arg) { return 0; }
static ssize_t dummy_sink_write(struct file *file, const char __user *buf, size_t count, loff_t *ppos) { return count; }
static ssize_t dummy_zero_read(struct file *file, char __user *buf, size_t count, loff_t *ppos) {
    return simple_read_from_buffer(buf, count, ppos, "0\n", 2);
}
static const struct file_operations dummy_sink_fops = {
    .read = dummy_zero_read,
    .write = dummy_sink_write,
    .unlocked_ioctl = dummy_sink_ioctl,
    .compat_ioctl = dummy_sink_ioctl,
    .llseek = generic_file_llseek,
};

static ssize_t dummy_stat_read(struct file *file, char __user *buf, size_t count, loff_t *ppos) {
    static const char stat_str[] = "hans status: active\nfreezer: ok\n";
    return simple_read_from_buffer(buf, count, ppos, stat_str, strlen(stat_str));
}
static const struct file_operations dummy_stat_fops = {
    .read = dummy_stat_read,
    .write = dummy_sink_write,
    .unlocked_ioctl = dummy_sink_ioctl,
    .compat_ioctl = dummy_sink_ioctl,
    .llseek = generic_file_llseek,
};

static ssize_t devinfo_lcd_read(struct file *file, char __user *buf, size_t count, loff_t *ppos) {
    return simple_read_from_buffer(buf, count, ppos, lcd_info, strlen(lcd_info));
}
static ssize_t devinfo_lcd_write(struct file *file, const char __user *buf, size_t count, loff_t *ppos) {
    if (count >= sizeof(lcd_info)) return -EINVAL;
    if (copy_from_user(lcd_info, buf, count)) return -EFAULT;
    lcd_info[count] = '\0';
    return count;
}
static const struct file_operations devinfo_lcd_fops = { .read = devinfo_lcd_read, .write = devinfo_lcd_write };

static ssize_t devinfo_lcd_s_read(struct file *file, char __user *buf, size_t count, loff_t *ppos) {
    return simple_read_from_buffer(buf, count, ppos, "none\n", 5);
}
static const struct file_operations devinfo_lcd_s_fops = { .read = devinfo_lcd_s_read, .write = dummy_sink_write };

static ssize_t devinfo_aboard_read(struct file *file, char __user *buf, size_t count, loff_t *ppos) {
    return simple_read_from_buffer(buf, count, ppos, "0\n", 2);
}
static const struct file_operations devinfo_aboard_fops = { .read = devinfo_aboard_read, .write = dummy_sink_write };

static ssize_t devinfo_ddr_info_read(struct file *file, char __user *buf, size_t count, loff_t *ppos) {
    return simple_read_from_buffer(buf, count, ppos, "LPDDR5\n", 7);
}
static const struct file_operations devinfo_ddr_info_fops = { .read = devinfo_ddr_info_read, .write = dummy_sink_write };

static ssize_t devinfo_ddr_size_read(struct file *file, char __user *buf, size_t count, loff_t *ppos) {
    char str[16];
    unsigned long gb = ((totalram_pages + (1UL << (30 - PAGE_SHIFT)) - 1) << PAGE_SHIFT) >> 30;
    int len = scnprintf(str, sizeof(str), "%luGB\n", gb > 0 ? gb : 6);
    return simple_read_from_buffer(buf, count, ppos, str, len);
}
static const struct file_operations devinfo_ddr_size_fops = { .read = devinfo_ddr_size_read, .write = dummy_sink_write };

static ssize_t devinfo_tp_read(struct file *file, char __user *buf, size_t count, loff_t *ppos) {
    return simple_read_from_buffer(buf, count, ppos, "goodix\n", 7);
}
static const struct file_operations devinfo_tp_fops = { .read = devinfo_tp_read, .write = dummy_sink_write };

static int horae_mode_val;
static int horae_shell_temp_override_mc[3]; /* front, frame, back */
static bool horae_shell_override_active;
static struct thermal_zone_device *shell_tz_front;
static struct thermal_zone_device *shell_tz_frame;
static struct thermal_zone_device *shell_tz_back;

static int read_tz_temp_mc(const char *name, int *out_mc) {
    struct thermal_zone_device *tz = thermal_zone_get_zone_by_name(name);
    int temp_mc = 0;

    if (IS_ERR_OR_NULL(tz))
        return -ENODEV;
    if (thermal_zone_get_temp(tz, &temp_mc))
        return -EIO;
    if (temp_mc < -20000 || temp_mc > 125000)
        return -ERANGE;
    *out_mc = temp_mc;
    return 0;
}

static int get_munch_shell_temp_mc(int idx) {
    int skin_mc = 0, quiet_mc = 0, cpu_mc = 0, batt_mc = 32000;
    struct power_supply *psy;
    union power_supply_propval val = { 0 };

    if (horae_shell_override_active && idx >= 0 && idx < 3 &&
        horae_shell_temp_override_mc[idx] > 0)
        return horae_shell_temp_override_mc[idx];

    /* Prefer dedicated skin thermistor if exposed */
    if (!read_tz_temp_mc("skin_therm", &skin_mc) ||
        !read_tz_temp_mc("skin_msm_therm", &skin_mc))
        return skin_mc;

    psy = power_supply_get_by_name("battery");
    if (psy) {
        if (!power_supply_get_property(psy, POWER_SUPPLY_PROP_TEMP, &val))
            batt_mc = val.intval * 100;
        power_supply_put(psy);
    }

    /* Blend munch's real quiet_therm (chassis) + cpu_therm + battery */
    if (!read_tz_temp_mc("quiet_therm", &quiet_mc)) {
        if (!read_tz_temp_mc("cpu_therm", &cpu_mc)) {
            if (idx == 0) /* shell_front */
                return (quiet_mc * 6 + cpu_mc * 2 + batt_mc * 2) / 10;
            if (idx == 1) /* shell_frame */
                return (quiet_mc * 5 + cpu_mc * 3 + batt_mc * 2) / 10;
            /* shell_back */
            return (quiet_mc * 5 + batt_mc * 5) / 10;
        }
        return (quiet_mc * 7 + batt_mc * 3) / 10;
    }

    return batt_mc;
}

static int shell_tz_get_temp(struct thermal_zone_device *tz, int *temp) {
    int idx = (int)(uintptr_t)tz->devdata;
    *temp = get_munch_shell_temp_mc(idx);
    return 0;
}

static struct thermal_zone_device_ops shell_tz_ops = {
    .get_temp = shell_tz_get_temp,
};

static ssize_t shell_temp_read(struct file *file, char __user *buf, size_t count, loff_t *ppos) {
    int temp_dc = get_munch_shell_temp_mc(0) / 100;
    char str[16];
    int len = scnprintf(str, sizeof(str), "%d\n", temp_dc);
    return simple_read_from_buffer(buf, count, ppos, str, len);
}
static ssize_t shell_temp_write(struct file *file, const char __user *buf, size_t count, loff_t *ppos) {
    char kbuf[48];
    int idx = 0, val = 0, n;

    if (count == 0)
        return 0;
    if (count >= sizeof(kbuf))
        count = sizeof(kbuf) - 1;
    if (copy_from_user(kbuf, buf, count))
        return -EFAULT;
    kbuf[count] = '\0';

    n = sscanf(kbuf, "%d %d", &idx, &val);
    if (n == 2 && idx >= 0 && idx < 3) {
        int mc = (val > 1000) ? val : val * 100;
        if (mc >= 0 && mc <= 100000) {
            horae_shell_temp_override_mc[idx] = mc;
            horae_shell_override_active = (mc > 0);
        }
    } else if (n == 1 && idx > 0) {
        int mc = (idx > 1000) ? idx : idx * 100;
        if (mc <= 100000) {
            horae_shell_temp_override_mc[0] = mc;
            horae_shell_temp_override_mc[1] = mc;
            horae_shell_temp_override_mc[2] = mc;
            horae_shell_override_active = true;
        }
    } else if (n == 1 && idx == 0) {
        horae_shell_override_active = false;
    }
    return count;
}
static const struct file_operations shell_temp_fops = {
    .read = shell_temp_read,
    .write = shell_temp_write,
    .unlocked_ioctl = dummy_sink_ioctl,
    .compat_ioctl = dummy_sink_ioctl,
    .llseek = generic_file_llseek,
};

static ssize_t horae_mode_read(struct file *file, char __user *buf, size_t count, loff_t *ppos) {
    char str[16];
    int len = scnprintf(str, sizeof(str), "%d\n", READ_ONCE(horae_mode_val));
    return simple_read_from_buffer(buf, count, ppos, str, len);
}
static ssize_t horae_mode_write(struct file *file, const char __user *buf, size_t count, loff_t *ppos) {
    char kbuf[24];
    int val;

    if (count == 0)
        return 0;
    if (count >= sizeof(kbuf))
        count = sizeof(kbuf) - 1;
    if (copy_from_user(kbuf, buf, count))
        return -EFAULT;
    kbuf[count] = '\0';
    if (kstrtoint(strim(kbuf), 10, &val) == 0)
        WRITE_ONCE(horae_mode_val, val);
    return count;
}
static const struct file_operations horae_mode_fops = {
    .read = horae_mode_read,
    .write = horae_mode_write,
    .unlocked_ioctl = dummy_sink_ioctl,
    .compat_ioctl = dummy_sink_ioctl,
    .llseek = generic_file_llseek,
};

static ssize_t opbootfrom_read(struct file *file, char __user *buf, size_t count, loff_t *ppos) {
    return simple_read_from_buffer(buf, count, ppos, "normal\n", 7);
}
static const struct file_operations opbootfrom_fops = {
    .read = opbootfrom_read,
    .write = dummy_sink_write,
    .llseek = generic_file_llseek,
};

static int batt_health_show(struct seq_file *m, void *v) {
	struct power_supply *psy;
	union power_supply_propval val = { 0 };
	int soc = -1, health = -1, cycles = -1;
	int charge_full = -1, charge_full_design = -1, soh;

	psy = power_supply_get_by_name("battery");
	if (!psy) {
		seq_puts(m, "battery PSY not available\n");
		return 0;
	}

	if (!power_supply_get_property(psy, POWER_SUPPLY_PROP_CAPACITY, &val)) soc = val.intval;
	if (!power_supply_get_property(psy, POWER_SUPPLY_PROP_HEALTH, &val)) health = val.intval;
	if (!power_supply_get_property(psy, POWER_SUPPLY_PROP_CYCLE_COUNT, &val)) cycles = val.intval;
	if (!power_supply_get_property(psy, POWER_SUPPLY_PROP_CHARGE_FULL, &val)) charge_full = val.intval;
	if (!power_supply_get_property(psy, POWER_SUPPLY_PROP_CHARGE_FULL_DESIGN, &val)) charge_full_design = val.intval;
	power_supply_put(psy);

	seq_printf(m, "soc:                %d%%\n", soc);
	seq_printf(m, "health:             %s\n", health >= 0 ? health_str(health) : "N/A");
	seq_printf(m, "cycle_count:        %d\n", cycles);

	if (charge_full > 0 && charge_full_design > 0) {
		soh = (charge_full * 100) / charge_full_design;
		seq_printf(m, "charge_full:        %d mAh\n", charge_full / 1000);
		seq_printf(m, "charge_full_design: %d mAh\n", charge_full_design / 1000);
		seq_printf(m, "soh:                %d%%\n", soh);
	} else {
		seq_puts(m, "charge_full:        N/A\n");
		seq_puts(m, "soh:                N/A\n");
	}

	seq_printf(m, "smart_charge:       %s\n", smart_chg_enable ? "enabled" : "disabled");
	seq_printf(m, "charge_limit:       100%%\n");
	seq_printf(m, "input_suspended:    %s\n", input_suspended ? "yes" : "no");
	return 0;
}

static int batt_health_open(struct inode *inode, struct file *file) {
    return single_open(file, batt_health_show, NULL); 
}

static const struct file_operations batt_health_ops = { .open = batt_health_open, .read = seq_read, .llseek = seq_lseek, .release = single_release };

static int batt_temp_show(struct seq_file *m, void *v) {
	struct power_supply *psy;
	union power_supply_propval val = { 0 };
	int temp = 250;

	psy = power_supply_get_by_name("battery");
	if (psy) {
		if (!power_supply_get_property(psy, POWER_SUPPLY_PROP_TEMP, &val))
			temp = val.intval;
		power_supply_put(psy);
	}
	seq_printf(m, "%d\n", temp);
	return 0;
}
static int batt_temp_open(struct inode *inode, struct file *file) {
	return single_open(file, batt_temp_show, NULL);
}
static const struct file_operations batt_temp_fops = {
	.open = batt_temp_open,
	.read = seq_read,
	.llseek = seq_lseek,
	.release = single_release,
};

static int proc_ui_soc_show(struct seq_file *m, void *v) {
	struct power_supply *psy;
	union power_supply_propval val = { 0 };
	int soc = 100;

	psy = power_supply_get_by_name("battery");
	if (psy) {
		if (!power_supply_get_property(psy, POWER_SUPPLY_PROP_CAPACITY, &val))
			soc = val.intval;
		power_supply_put(psy);
	}
	seq_printf(m, "%d\n", soc);
	return 0;
}
static int proc_ui_soc_open(struct inode *inode, struct file *file) {
	return single_open(file, proc_ui_soc_show, NULL);
}
static const struct file_operations proc_ui_soc_fops = {
	.open = proc_ui_soc_open,
	.read = seq_read,
	.llseek = seq_lseek,
	.release = single_release,
};

static int charge_tech_show(struct seq_file *m, void *v) {
	seq_puts(m, "SUPERVOOC\n");
	return 0;
}
static int charge_tech_open(struct inode *inode, struct file *file) {
	return single_open(file, charge_tech_show, NULL);
}
static const struct file_operations charge_tech_fops = {
	.open = charge_tech_open,
	.read = seq_read,
	.llseek = seq_lseek,
	.release = single_release,
};

static int gauge_fw_show(struct seq_file *m, void *v) {
	seq_puts(m, "0x0001\n");
	return 0;
}
static int gauge_fw_open(struct inode *inode, struct file *file) {
	return single_open(file, gauge_fw_show, NULL);
}
static const struct file_operations gauge_fw_fops = {
	.open = gauge_fw_open,
	.read = seq_read,
	.llseek = seq_lseek,
	.release = single_release,
};

static ssize_t fast_charge_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "%d\n", get_quick_charge_type() >= QUICK_CHARGE_FAST ? 1 : 0);
}
static DEVICE_ATTR_RO(fast_charge);

static ssize_t fast_chg_type_show(struct device *dev, struct device_attribute *attr, char *buf) {
	int power_mw = get_adapter_power_mw();
	int usb_type = get_usb_type();
	int type = 0;

	if (power_mw >= 33000) {
		type = 2; /* CHARGER_SUBTYPE_FASTCHG_SVOOC (33W / 65W / 67W) */
	} else if (power_mw >= 15000 || usb_type == POWER_SUPPLY_USB_TYPE_PD_PPS) {
		type = 1; /* CHARGER_SUBTYPE_FASTCHG_VOOC */
	} else if (usb_type == POWER_SUPPLY_USB_TYPE_PD || usb_type == POWER_SUPPLY_USB_TYPE_PD_DRP) {
		type = 3; /* CHARGER_SUBTYPE_PD */
	}

	return scnprintf(buf, PAGE_SIZE, "%d\n", type);
}
static DEVICE_ATTR_RO(fast_chg_type);

static ssize_t ppschg_ing_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "%d\n", get_usb_type() == POWER_SUPPLY_USB_TYPE_PD_PPS ? 1 : 0);
}
static DEVICE_ATTR_RO(ppschg_ing);

static ssize_t ppschg_power_show(struct device *dev, struct device_attribute *attr, char *buf) {
	if (get_usb_type() != POWER_SUPPLY_USB_TYPE_PD_PPS)
		return scnprintf(buf, PAGE_SIZE, "0\n");
	return scnprintf(buf, PAGE_SIZE, "%d\n", get_adapter_power_w());
}
static DEVICE_ATTR_RO(ppschg_power);

static ssize_t battery_fcc_show(struct device *dev, struct device_attribute *attr, char *buf) {
	struct power_supply *psy;
	union power_supply_propval val = { 0 };
	int fcc = 0;
	psy = power_supply_get_by_name("battery");
	if (psy) {
		if (!power_supply_get_property(psy, POWER_SUPPLY_PROP_CHARGE_FULL, &val)) fcc = val.intval / 1000;
		power_supply_put(psy);
	}
	return scnprintf(buf, PAGE_SIZE, "%d\n", fcc);
}
static DEVICE_ATTR_RO(battery_fcc);

static ssize_t battery_rm_show(struct device *dev, struct device_attribute *attr, char *buf) {
	struct power_supply *psy;
	union power_supply_propval fcc = { 0 }, soc = { 0 };
	int rm = 0;
	psy = power_supply_get_by_name("battery");
	if (psy) {
		if (!power_supply_get_property(psy, POWER_SUPPLY_PROP_CHARGE_FULL, &fcc) &&
		    !power_supply_get_property(psy, POWER_SUPPLY_PROP_CAPACITY, &soc))
			rm = (fcc.intval / 1000) * soc.intval / 100;
		power_supply_put(psy);
	}
	return scnprintf(buf, PAGE_SIZE, "%d\n", rm);
}
static DEVICE_ATTR_RO(battery_rm);

static ssize_t soh_show(struct device *dev, struct device_attribute *attr, char *buf) {
	int soh = get_soh();
	return scnprintf(buf, PAGE_SIZE, "%d\n", soh > 0 ? soh : 100);
}
static DEVICE_ATTR_RO(soh);

static ssize_t battery_soh_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return soh_show(dev, attr, buf);
}
static DEVICE_ATTR_RO(battery_soh);

static ssize_t gauge_car_c_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return soh_show(dev, attr, buf);
}
static DEVICE_ATTR_RO(gauge_car_c);

static ssize_t battery_notify_code_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "0\n");
}
static DEVICE_ATTR_RO(battery_notify_code);

static ssize_t smart_charging_enable_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "%d\n", smart_chg_enable ? 1 : 0);
}
static ssize_t smart_charging_enable_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count) {
	int val;
	if (kstrtoint(buf, 10, &val)) return -EINVAL;
	smart_chg_enable = !!val;
	return count;
}
static DEVICE_ATTR(smart_charging_enable, 0664, smart_charging_enable_show, smart_charging_enable_store);

static ssize_t charging_protect_level_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "100\n");
}
static ssize_t charging_protect_level_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count) {
	return count;
}
static DEVICE_ATTR(charging_protect_level, 0664, charging_protect_level_show, charging_protect_level_store);

static ssize_t mmi_charging_enable_show(struct device *dev, struct device_attribute *attr, char *buf) {
	int val = 0;
	if (read_sysfs_int("/sys/class/power_supply/battery/input_suspend", &val) < 0) val = 0;
	return scnprintf(buf, PAGE_SIZE, "%d\n", !val);
}
static ssize_t mmi_charging_enable_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count) {
	struct file *fp;
	loff_t pos = 0;
	int val;
	char val_str[8];
	int len;

	if (kstrtoint(buf, 10, &val)) return -EINVAL;

	fp = filp_open("/sys/class/power_supply/battery/input_suspend", O_WRONLY, 0);
	if (IS_ERR(fp)) return PTR_ERR(fp);

	len = snprintf(val_str, sizeof(val_str), "%d", !val);
	kernel_write(fp, val_str, len, &pos);
	filp_close(fp, NULL);

	input_suspended = !val;
	return count;
}
static DEVICE_ATTR(mmi_charging_enable, 0664, mmi_charging_enable_show, mmi_charging_enable_store);

static ssize_t input_suspend_show(struct device *dev, struct device_attribute *attr, char *buf) {
	int val = 0;
	if (read_sysfs_int("/sys/class/power_supply/battery/input_suspend", &val) < 0) val = 0;
	return scnprintf(buf, PAGE_SIZE, "%d\n", val);
}
static ssize_t input_suspend_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count) {
	struct file *fp;
	loff_t pos = 0;
	int val;
	char val_str[8];
	int len;

	if (kstrtoint(buf, 10, &val)) return -EINVAL;

	fp = filp_open("/sys/class/power_supply/battery/input_suspend", O_WRONLY, 0);
	if (IS_ERR(fp)) return PTR_ERR(fp);

	len = snprintf(val_str, sizeof(val_str), "%d", !!val);
	kernel_write(fp, val_str, len, &pos);
	filp_close(fp, NULL);

	input_suspended = !!val;
	return count;
}
static DEVICE_ATTR(input_suspend, 0664, input_suspend_show, input_suspend_store);

static ssize_t cool_down_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "%d\n", cool_down_level);
}
static ssize_t cool_down_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count) {
	int val;
	if (kstrtoint(buf, 10, &val)) return -EINVAL;
	if (val < 0) return -EINVAL;
	cool_down_level = val;
	return count;
}
static DEVICE_ATTR(cool_down, 0664, cool_down_show, cool_down_store);

static ssize_t bcc_current_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "%d\n", bcc_current_ma);
}
static ssize_t bcc_current_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count) {
	int val;
	if (kstrtoint(buf, 10, &val)) return -EINVAL;
	if (val < 0) return -EINVAL;
	bcc_current_ma = min(val, 9000);
	return count;
}
static DEVICE_ATTR(bcc_current, 0664, bcc_current_show, bcc_current_store);

static ssize_t design_capacity_show(struct device *dev, struct device_attribute *attr, char *buf) {
	struct power_supply *psy;
	union power_supply_propval val = { 0 };
	int capacity = 0;
	psy = power_supply_get_by_name("battery");
	if (psy) {
		if (!power_supply_get_property(psy, POWER_SUPPLY_PROP_CHARGE_FULL_DESIGN, &val))
			capacity = val.intval / 1000;
		power_supply_put(psy);
	}
	return scnprintf(buf, PAGE_SIZE, "%d\n", capacity);
}
static DEVICE_ATTR_RO(design_capacity);

static ssize_t battery_type_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "N/A\n");
}
static DEVICE_ATTR_RO(battery_type);

static ssize_t chip_soc_show(struct device *dev, struct device_attribute *attr, char *buf) {
	struct power_supply *psy;
	union power_supply_propval val = { 0 };
	int soc = -1;
	psy = power_supply_get_by_name("battery");
	if (psy) {
		if (!power_supply_get_property(psy, POWER_SUPPLY_PROP_CAPACITY, &val))
			soc = val.intval;
		power_supply_put(psy);
	}
	return scnprintf(buf, PAGE_SIZE, "%d\n", soc >= 0 ? soc : 0);
}
static DEVICE_ATTR_RO(chip_soc);

static ssize_t ui_soc_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return chip_soc_show(dev, attr, buf);
}
static DEVICE_ATTR_RO(ui_soc);

static ssize_t smooth_soc_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return chip_soc_show(dev, attr, buf);
}
static DEVICE_ATTR_RO(smooth_soc);

static ssize_t smartchg_soh_support_show(struct device *dev, struct device_attribute *attr, char *buf) {
	struct power_supply *psy;
	union power_supply_propval val = { 0 };
	int soh = -1;
	psy = power_supply_get_by_name("battery");
	if (psy) {
		if (!power_supply_get_property(psy, POWER_SUPPLY_PROP_CHARGE_FULL, &val)) {
			int design = 0;
			val.intval = 0;
			power_supply_get_property(psy, POWER_SUPPLY_PROP_CHARGE_FULL_DESIGN, &val);
			design = val.intval;
			val.intval = 0;
			power_supply_get_property(psy, POWER_SUPPLY_PROP_CHARGE_FULL, &val);
			if (design > 0) soh = (val.intval * 100) / design;
		}
		power_supply_put(psy);
	}
	return scnprintf(buf, PAGE_SIZE, "%d\n", soh >= 0 ? soh : 0);
}
static DEVICE_ATTR_RO(smartchg_soh_support);

static ssize_t battery_log_head_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "0\n");
}
static DEVICE_ATTR_RO(battery_log_head);

static ssize_t battery_log_content_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "0\n");
}
static DEVICE_ATTR_RO(battery_log_content);



static ssize_t charge_technology_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "%d\n", get_oplus_charge_tech());
}
static DEVICE_ATTR_RO(charge_technology);

static ssize_t charger_wattage_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "%d\n", get_adapter_power_w());
}
static DEVICE_ATTR_RO(charger_wattage);

static ssize_t voocchg_ing_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "%d\n", get_adapter_power_mw() >= 18000 ? 1 : 0);
}
static DEVICE_ATTR_RO(voocchg_ing);

static ssize_t svoocchg_ing_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "%d\n", get_adapter_power_mw() >= 30000 ? 1 : 0);
}
static DEVICE_ATTR_RO(svoocchg_ing);

static ssize_t authenticate_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "1\n");
}
static DEVICE_ATTR_RO(authenticate);

static ssize_t chargerid_volt_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "0\n");
}
static DEVICE_ATTR_RO(chargerid_volt);

static ssize_t short_c_hw_status_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "1\n");
}
static DEVICE_ATTR_RO(short_c_hw_status);

static ssize_t short_c_hw_feature_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "1\n");
}
static DEVICE_ATTR_RO(short_c_hw_feature);

static ssize_t short_ic_otp_status_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "1\n");
}
static DEVICE_ATTR_RO(short_ic_otp_status);

static ssize_t notify_code_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "0\n");
}
static DEVICE_ATTR_RO(notify_code);

static ssize_t battery_request_poweroff_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "0\n");
}
static DEVICE_ATTR_RO(battery_request_poweroff);

static ssize_t batt_jump_soc_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "0\n");
}
static DEVICE_ATTR_RO(batt_jump_soc);

static ssize_t batt_cb_status_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "0\n");
}
static DEVICE_ATTR_RO(batt_cb_status);

static ssize_t batt_fcc_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return battery_fcc_show(dev, attr, buf);
}
static DEVICE_ATTR_RO(batt_fcc);

static ssize_t batt_rm_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return battery_rm_show(dev, attr, buf);
}
static DEVICE_ATTR_RO(batt_rm);

static ssize_t battery_cc_show(struct device *dev, struct device_attribute *attr, char *buf) {
	struct power_supply *psy = power_supply_get_by_name("battery");
	union power_supply_propval val = { 0 };
	int cc = 0;

	if (psy) {
		if (!power_supply_get_property(psy, POWER_SUPPLY_PROP_CYCLE_COUNT, &val))
			cc = val.intval;
		power_supply_put(psy);
	}
	return scnprintf(buf, PAGE_SIZE, "%d\n", cc >= 0 ? cc : 0);
}
static DEVICE_ATTR_RO(battery_cc);

static ssize_t batt_voltage_now_show(struct device *dev, struct device_attribute *attr, char *buf) {
	struct power_supply *psy = power_supply_get_by_name("battery");
	union power_supply_propval val = { 0 };
	int mv = 4000;

	if (psy) {
		if (!power_supply_get_property(psy, POWER_SUPPLY_PROP_VOLTAGE_NOW, &val) && val.intval > 0)
			mv = val.intval > 100000 ? val.intval / 1000 : val.intval;
		power_supply_put(psy);
	}
	return scnprintf(buf, PAGE_SIZE, "%d\n", mv);
}
static struct device_attribute dev_attr_batt_voltage_now = __ATTR(voltage_now, 0444, batt_voltage_now_show, NULL);

static ssize_t charge_now_show(struct device *dev, struct device_attribute *attr, char *buf) {
	struct power_supply *psy = power_supply_get_by_name("usb");
	union power_supply_propval val = { 0 };
	int mv = 0;

	if (psy) {
		if (!power_supply_get_property(psy, POWER_SUPPLY_PROP_VOLTAGE_NOW, &val) && val.intval > 0)
			mv = val.intval > 100000 ? val.intval / 1000 : val.intval;
		power_supply_put(psy);
	}
	return scnprintf(buf, PAGE_SIZE, "%d\n", mv);
}
static DEVICE_ATTR_RO(charge_now);

static ssize_t batt_current_now_show(struct device *dev, struct device_attribute *attr, char *buf) {
	struct power_supply *psy = power_supply_get_by_name("battery");
	union power_supply_propval val = { 0 };
	int ma = 0;

	if (psy) {
		if (!power_supply_get_property(psy, POWER_SUPPLY_PROP_CURRENT_NOW, &val))
			ma = val.intval / 1000;
		power_supply_put(psy);
	}
	return scnprintf(buf, PAGE_SIZE, "%d\n", ma);
}
static struct device_attribute dev_attr_batt_current_now = __ATTR(current_now, 0444, batt_current_now_show, NULL);

static ssize_t normal_current_now_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return batt_current_now_show(dev, attr, buf);
}
static DEVICE_ATTR_RO(normal_current_now);

static ssize_t sub_current_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "0\n");
}
static DEVICE_ATTR_RO(sub_current);

static ssize_t voltage_min_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "3400\n");
}
static DEVICE_ATTR_RO(voltage_min);

static ssize_t normal_cool_down_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "%d\n", normal_cool_down_level);
}
static ssize_t normal_cool_down_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count) {
	int val;
	if (kstrtoint(buf, 10, &val) || val < 0) return -EINVAL;
	normal_cool_down_level = val;
	return count;
}
static DEVICE_ATTR(normal_cool_down, 0664, normal_cool_down_show, normal_cool_down_store);

static ssize_t slow_chg_en_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "%d\n", slow_chg_enable);
}
static ssize_t slow_chg_en_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count) {
	int val;
	if (!kstrtoint(buf, 10, &val))
		slow_chg_enable = !!val;
	return count;
}
static DEVICE_ATTR(slow_chg_en, 0664, slow_chg_en_show, slow_chg_en_store);

static ssize_t ship_mode_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "%d\n", ship_mode_val);
}
static ssize_t ship_mode_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count) {
	int val;
	if (!kstrtoint(buf, 10, &val))
		ship_mode_val = val;
	return count;
}
static DEVICE_ATTR(ship_mode, 0664, ship_mode_show, ship_mode_store);

static ssize_t em_mode_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "0\n");
}
static ssize_t em_mode_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count) {
	return count;
}
static DEVICE_ATTR(em_mode, 0664, em_mode_show, em_mode_store);

static ssize_t soc_ajust_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "0\n");
}
static DEVICE_ATTR_RO(soc_ajust);

static ssize_t pkg_name_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "none\n");
}
static ssize_t pkg_name_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count) {
	return count;
}
static DEVICE_ATTR(pkg_name, 0664, pkg_name_show, pkg_name_store);

static ssize_t gsm_call_ongoing_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "%d\n", gsm_call_val);
}
static ssize_t gsm_call_ongoing_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count) {
	int val;
	if (!kstrtoint(buf, 10, &val))
		gsm_call_val = !!val;
	return count;
}
static DEVICE_ATTR(gsm_call_ongoing, 0664, gsm_call_ongoing_show, gsm_call_ongoing_store);

static ssize_t bms_heat_temp_compensation_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "%d\n", bms_heat_temp_comp);
}
static ssize_t bms_heat_temp_compensation_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count) {
	int val;
	if (!kstrtoint(buf, 10, &val))
		bms_heat_temp_comp = val;
	return count;
}
static DEVICE_ATTR(bms_heat_temp_compensation, 0664, bms_heat_temp_compensation_show, bms_heat_temp_compensation_store);

static struct attribute *oplus_chg_battery_attrs[] = {
	&dev_attr_fast_charge.attr,
	&dev_attr_fast_chg_type.attr,
	&dev_attr_charge_technology.attr,
	&dev_attr_charger_wattage.attr,
	&dev_attr_voocchg_ing.attr,
	&dev_attr_svoocchg_ing.attr,
	&dev_attr_ppschg_ing.attr,
	&dev_attr_ppschg_power.attr,
	&dev_attr_battery_fcc.attr,
	&dev_attr_batt_fcc.attr,
	&dev_attr_battery_rm.attr,
	&dev_attr_batt_rm.attr,
	&dev_attr_battery_cc.attr,
	&dev_attr_soh.attr,
	&dev_attr_battery_soh.attr,
	&dev_attr_gauge_car_c.attr,
	&dev_attr_battery_notify_code.attr,
	&dev_attr_notify_code.attr,
	&dev_attr_authenticate.attr,
	&dev_attr_chargerid_volt.attr,
	&dev_attr_short_c_hw_status.attr,
	&dev_attr_short_c_hw_feature.attr,
	&dev_attr_short_ic_otp_status.attr,
	&dev_attr_battery_request_poweroff.attr,
	&dev_attr_batt_jump_soc.attr,
	&dev_attr_batt_cb_status.attr,
	&dev_attr_batt_voltage_now.attr,
	&dev_attr_charge_now.attr,
	&dev_attr_batt_current_now.attr,
	&dev_attr_normal_current_now.attr,
	&dev_attr_sub_current.attr,
	&dev_attr_voltage_min.attr,
	&dev_attr_smart_charging_enable.attr,
	&dev_attr_charging_protect_level.attr,
	&dev_attr_mmi_charging_enable.attr,
	&dev_attr_input_suspend.attr,
	&dev_attr_cool_down.attr,
	&dev_attr_normal_cool_down.attr,
	&dev_attr_slow_chg_en.attr,
	&dev_attr_ship_mode.attr,
	&dev_attr_em_mode.attr,
	&dev_attr_soc_ajust.attr,
	&dev_attr_pkg_name.attr,
	&dev_attr_gsm_call_ongoing.attr,
	&dev_attr_bms_heat_temp_compensation.attr,
	&dev_attr_bcc_current.attr,
	&dev_attr_design_capacity.attr,
	&dev_attr_battery_type.attr,
	&dev_attr_chip_soc.attr,
	&dev_attr_ui_soc.attr,
	&dev_attr_smooth_soc.attr,
	&dev_attr_smartchg_soh_support.attr,
	&dev_attr_battery_log_head.attr,
	&dev_attr_battery_log_content.attr,
	NULL,
};
static const struct attribute_group oplus_chg_battery_group = {
	.attrs = oplus_chg_battery_attrs,
};

static ssize_t usb_status_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "0\n");
}
static DEVICE_ATTR_RO(usb_status);

static ssize_t usb_online_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "%d\n", is_charger_online() ? 1 : 0);
}
static struct device_attribute dev_attr_usb_online = __ATTR(online, 0444, usb_online_show, NULL);

static ssize_t primal_type_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "%d\n", get_usb_type());
}
static DEVICE_ATTR_RO(primal_type);

static ssize_t usb_input_current_now_show(struct device *dev, struct device_attribute *attr, char *buf) {
	struct power_supply *psy = power_supply_get_by_name("usb");
	union power_supply_propval val = { 0 };
	int ma = 0;

	if (psy) {
		if (!power_supply_get_property(psy, POWER_SUPPLY_PROP_INPUT_CURRENT_NOW, &val) && val.intval > 0)
			ma = val.intval / 1000;
		power_supply_put(psy);
	}
	return scnprintf(buf, PAGE_SIZE, "%d\n", ma);
}
static DEVICE_ATTR(input_current_now, 0444, usb_input_current_now_show, NULL);

static ssize_t typec_cc_orientation_show(struct device *dev, struct device_attribute *attr, char *buf) {
	struct power_supply *psy = power_supply_get_by_name("usb");
	union power_supply_propval val = { 0 };
	int cc = 0;

	if (psy) {
		if (!power_supply_get_property(psy, POWER_SUPPLY_PROP_TYPEC_CC_ORIENTATION, &val))
			cc = val.intval;
		power_supply_put(psy);
	}
	return scnprintf(buf, PAGE_SIZE, "%d\n", cc);
}
static DEVICE_ATTR_RO(typec_cc_orientation);

static ssize_t otg_online_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "0\n");
}
static DEVICE_ATTR_RO(otg_online);

static ssize_t otg_switch_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "%d\n", otg_switch);
}
static ssize_t otg_switch_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count) {
	int val;
	if (kstrtoint(buf, 10, &val)) return -EINVAL;
	otg_switch = !!val;
	return count;
}
static DEVICE_ATTR(otg_switch, 0664, otg_switch_show, otg_switch_store);

static struct attribute *oplus_chg_usb_attrs[] = {
	&dev_attr_fast_chg_type.attr,
	&dev_attr_usb_online.attr,
	&dev_attr_primal_type.attr,
	&dev_attr_input_current_now.attr,
	&dev_attr_typec_cc_orientation.attr,
	&dev_attr_usb_status.attr,
	&dev_attr_otg_online.attr,
	&dev_attr_otg_switch.attr,
	NULL,
};
static const struct attribute_group oplus_chg_usb_group = {
	.attrs = oplus_chg_usb_attrs,
};

static ssize_t protocol_type_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "%d\n", get_protocol_code());
}
static DEVICE_ATTR_RO(protocol_type);

static ssize_t ui_power_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "%d\n", get_adapter_power_mw());
}
static DEVICE_ATTR_RO(ui_power);

static ssize_t cpa_power_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return ui_power_show(dev, attr, buf);
}
static DEVICE_ATTR_RO(cpa_power);

static ssize_t device_power_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "67000\n");
}
static DEVICE_ATTR_RO(device_power);

static ssize_t vbat_pwr_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return ui_power_show(dev, attr, buf);
}
static DEVICE_ATTR_RO(vbat_pwr);

static ssize_t plc_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "0\n");
}
static DEVICE_ATTR_RO(plc);

static ssize_t adapter_power_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return ui_power_show(dev, attr, buf);
}
static DEVICE_ATTR_RO(adapter_power);

static ssize_t chg_up_limit_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "%d\n", chg_up_limit_value);
}
static ssize_t chg_up_limit_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count) {
	int val;
	if (kstrtoint(buf, 10, &val)) return -EINVAL;
	chg_up_limit_value = val;
	return count;
}
static DEVICE_ATTR(chg_up_limit, 0664, chg_up_limit_show, chg_up_limit_store);

static DECLARE_WAIT_QUEUE_HEAD(mutual_cmd_wq);
static int mutual_cmd_val = 0;
static ssize_t mutual_cmd_show(struct device *dev, struct device_attribute *attr, char *buf) {
    wait_event_interruptible_timeout(mutual_cmd_wq, false, msecs_to_jiffies(30000));
    return sprintf(buf, "%d\n", mutual_cmd_val);
}
static ssize_t mutual_cmd_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count) {
    if (sscanf(buf, "%d", &mutual_cmd_val) == 1) wake_up_interruptible(&mutual_cmd_wq);
    return count;
}
static DEVICE_ATTR_RW(mutual_cmd);

static ssize_t svooc_100w_icon_show(struct device *dev, struct device_attribute *attr, char *buf) {
    return scnprintf(buf, PAGE_SIZE, "0\n");
}
static DEVICE_ATTR_RO(svooc_100w_icon);

static ssize_t adapter_fw_update_show(struct device *dev, struct device_attribute *attr, char *buf) {
    return scnprintf(buf, PAGE_SIZE, "0\n");
}
static DEVICE_ATTR_RO(adapter_fw_update);

static ssize_t bob_status_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "0\n");
}
static DEVICE_ATTR_RO(bob_status);

static ssize_t bob_status_reg_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "0\n");
}
static DEVICE_ATTR_RO(bob_status_reg);

static ssize_t boot_completed_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "%d\n", oplus_boot_completed);
}
static ssize_t boot_completed_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count) {
	int val;
	if (!kstrtoint(buf, 10, &val))
		oplus_boot_completed = !!val;
	return count;
}
static DEVICE_ATTR(boot_completed, 0664, boot_completed_show, boot_completed_store);

static ssize_t time_zone_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "%d\n", oplus_time_zone);
}
static ssize_t time_zone_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count) {
	int val;
	if (!kstrtoint(buf, 10, &val))
		oplus_time_zone = val;
	return count;
}
static DEVICE_ATTR(time_zone, 0664, time_zone_show, time_zone_store);

static ssize_t common_sink_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "0\n");
}
static ssize_t common_sink_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count) {
	return count;
}
static struct device_attribute dev_attr_chg_olc_config = __ATTR(chg_olc_config, 0664, common_sink_show, common_sink_store);
static struct device_attribute dev_attr_battlog_push_config = __ATTR(battlog_push_config, 0664, common_sink_show, common_sink_store);
static struct device_attribute dev_attr_track_hidl = __ATTR(track_hidl, 0664, common_sink_show, common_sink_store);

static ssize_t super_endurance_mode_status_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "%d\n", super_endurance_status);
}
static ssize_t super_endurance_mode_status_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count) {
	int val;
	if (!kstrtoint(buf, 10, &val))
		super_endurance_status = val;
	return count;
}
static DEVICE_ATTR(super_endurance_mode_status, 0664, super_endurance_mode_status_show, super_endurance_mode_status_store);

static ssize_t super_endurance_mode_count_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "%d\n", super_endurance_count);
}
static ssize_t super_endurance_mode_count_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count) {
	int val;
	if (!kstrtoint(buf, 10, &val))
		super_endurance_count = val;
	return count;
}
static DEVICE_ATTR(super_endurance_mode_count, 0664, super_endurance_mode_count_show, super_endurance_mode_count_store);

static ssize_t deep_dischg_count_cali_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "%d\n", deep_dischg_cali);
}
static ssize_t deep_dischg_count_cali_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t count) {
	int val;
	if (!kstrtoint(buf, 10, &val))
		deep_dischg_cali = val;
	return count;
}
static DEVICE_ATTR(deep_dischg_count_cali, 0664, deep_dischg_count_cali_show, deep_dischg_count_cali_store);

static struct attribute *oplus_chg_common_attrs[] = {
	&dev_attr_protocol_type.attr,
	&dev_attr_ui_power.attr,
	&dev_attr_cpa_power.attr,
	&dev_attr_device_power.attr,
	&dev_attr_vbat_pwr.attr,
	&dev_attr_plc.attr,
	&dev_attr_adapter_power.attr,
	&dev_attr_chg_up_limit.attr,
	&dev_attr_mutual_cmd.attr,
	&dev_attr_charger_wattage.attr,
	&dev_attr_voocchg_ing.attr,
	&dev_attr_svoocchg_ing.attr,
	&dev_attr_svooc_100w_icon.attr,
	&dev_attr_adapter_fw_update.attr,
	&dev_attr_fast_chg_type.attr,
	&dev_attr_bob_status.attr,
	&dev_attr_bob_status_reg.attr,
	&dev_attr_boot_completed.attr,
	&dev_attr_time_zone.attr,
	&dev_attr_chg_olc_config.attr,
	&dev_attr_battlog_push_config.attr,
	&dev_attr_track_hidl.attr,
	&dev_attr_super_endurance_mode_status.attr,
	&dev_attr_super_endurance_mode_count.attr,
	&dev_attr_deep_dischg_count_cali.attr,
	NULL,
};
static const struct attribute_group oplus_chg_common_group = {
	.attrs = oplus_chg_common_attrs,
};

static ssize_t ac_online_show(struct device *dev, struct device_attribute *attr, char *buf) {
	int usb_type = get_usb_type();
	int ac = (is_charger_online() && usb_type != POWER_SUPPLY_USB_TYPE_SDP &&
		  usb_type != POWER_SUPPLY_USB_TYPE_CDP) ? 1 : 0;
	return scnprintf(buf, PAGE_SIZE, "%d\n", ac);
}
static struct device_attribute dev_attr_ac_online_node = __ATTR(online, 0444, ac_online_show, NULL);

static ssize_t ac_type_show(struct device *dev, struct device_attribute *attr, char *buf) {
	int usb_type = get_usb_type();
	if (usb_type == POWER_SUPPLY_USB_TYPE_PD || usb_type == POWER_SUPPLY_USB_TYPE_PD_PPS)
		return scnprintf(buf, PAGE_SIZE, "USB_PD\n");
	return scnprintf(buf, PAGE_SIZE, "USB_DCP\n");
}
static struct device_attribute dev_attr_ac_type = __ATTR(type, 0444, ac_type_show, NULL);

static ssize_t fast2normal_chg_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "0\n");
}
static DEVICE_ATTR_RO(fast2normal_chg);

static struct attribute *oplus_chg_ac_attrs[] = {
	&dev_attr_ac_online_node.attr,
	&dev_attr_ac_type.attr,
	&dev_attr_fast2normal_chg.attr,
	NULL,
};
static const struct attribute_group oplus_chg_ac_group = {
	.attrs = oplus_chg_ac_attrs,
};

static ssize_t wireless_online_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "0\n");
}
static DEVICE_ATTR_RO(wireless_online);

static ssize_t wireless_power_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "0\n");
}
static DEVICE_ATTR_RO(wireless_power);

static struct attribute *oplus_chg_wireless_attrs[] = {
	&dev_attr_wireless_online.attr,
	&dev_attr_wireless_power.attr,
	NULL,
};
static const struct attribute_group oplus_chg_wireless_group = {
	.attrs = oplus_chg_wireless_attrs,
};

static ssize_t gauge_chip_ok_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "1\n");
}
static DEVICE_ATTR_RO(gauge_chip_ok);

static ssize_t gauge_soh_show(struct device *dev, struct device_attribute *attr, char *buf) {
	int soh = get_soh();
	return scnprintf(buf, PAGE_SIZE, "%d\n", soh > 0 ? soh : 100);
}
static DEVICE_ATTR_RO(gauge_soh);

static struct attribute *oplus_chg_gauge_attrs[] = {
	&dev_attr_gauge_chip_ok.attr,
	&dev_attr_gauge_soh.attr,
	NULL,
};
static const struct attribute_group oplus_chg_gauge_group = {
	.attrs = oplus_chg_gauge_attrs,
};

static ssize_t oplus_display_zero_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "0\n");
}
static ssize_t oplus_display_one_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "1\n");
}
static ssize_t oplus_display_serial_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "0000000000\n");
}
static ssize_t oplus_display_max_brightness_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "2047\n");
}
static ssize_t oplus_display_dummy_store(struct kobject *kobj, struct kobj_attribute *attr, const char *buf, size_t count) {
	return count;
}

static struct kobj_attribute oplus_display_adfr_attr = __ATTR(adfr, 0664, oplus_display_zero_show, oplus_display_dummy_store);
static struct kobj_attribute oplus_display_dimlayer_bl_attr = __ATTR(dimlayer_bl_en, 0664, oplus_display_zero_show, oplus_display_dummy_store);
static struct kobj_attribute oplus_display_dimlayer_hbm_attr = __ATTR(dimlayer_hbm, 0664, oplus_display_zero_show, oplus_display_dummy_store);
static struct kobj_attribute oplus_display_hbm_attr = __ATTR(hbm, 0664, oplus_display_zero_show, oplus_display_dummy_store);
static struct kobj_attribute oplus_display_seed_attr = __ATTR(seed, 0664, oplus_display_zero_show, oplus_display_dummy_store);
static struct kobj_attribute oplus_display_sau_closebl_attr = __ATTR(sau_closebl_node, 0664, oplus_display_zero_show, oplus_display_dummy_store);
static struct kobj_attribute oplus_display_fppress_attr = __ATTR(oplus_notify_fppress, 0664, oplus_display_zero_show, oplus_display_dummy_store);
static struct kobj_attribute oplus_display_power_status_attr = __ATTR(power_status, 0664, oplus_display_one_show, oplus_display_dummy_store);
static struct kobj_attribute oplus_display_serial_attr = __ATTR(panel_serial_number, 0444, oplus_display_serial_show, NULL);
static struct kobj_attribute oplus_display_cabc_attr = __ATTR(cabc, 0664, oplus_display_zero_show, oplus_display_dummy_store);
static struct kobj_attribute oplus_display_esd_attr = __ATTR(esd, 0664, oplus_display_zero_show, oplus_display_dummy_store);
static struct kobj_attribute oplus_display_ffl_attr = __ATTR(ffl, 0664, oplus_display_zero_show, oplus_display_dummy_store);
static struct kobj_attribute oplus_display_dynamic_osc_attr = __ATTR(dynamic_osc_clock, 0664, oplus_display_zero_show, oplus_display_dummy_store);
static struct kobj_attribute oplus_display_aod_light_attr = __ATTR(aod_light_mode_set, 0664, oplus_display_zero_show, oplus_display_dummy_store);
static struct kobj_attribute oplus_display_panel_pwr_attr = __ATTR(panel_pwr, 0664, oplus_display_one_show, oplus_display_dummy_store);
static struct kobj_attribute oplus_display_dsi_cmd_attr = __ATTR(dsi_cmd, 0664, oplus_display_zero_show, oplus_display_dummy_store);
static struct kobj_attribute oplus_display_max_bright_attr = __ATTR(max_brightness, 0444, oplus_display_max_brightness_show, NULL);

static struct attribute *oplus_display_attrs[] = {
	&oplus_display_adfr_attr.attr,
	&oplus_display_dimlayer_bl_attr.attr,
	&oplus_display_dimlayer_hbm_attr.attr,
	&oplus_display_hbm_attr.attr,
	&oplus_display_seed_attr.attr,
	&oplus_display_sau_closebl_attr.attr,
	&oplus_display_fppress_attr.attr,
	&oplus_display_power_status_attr.attr,
	&oplus_display_serial_attr.attr,
	&oplus_display_cabc_attr.attr,
	&oplus_display_esd_attr.attr,
	&oplus_display_ffl_attr.attr,
	&oplus_display_dynamic_osc_attr.attr,
	&oplus_display_aod_light_attr.attr,
	&oplus_display_panel_pwr_attr.attr,
	&oplus_display_dsi_cmd_attr.attr,
	&oplus_display_max_bright_attr.attr,
	NULL,
};

static const struct attribute_group oplus_display_group = {
	.attrs = oplus_display_attrs,
};

static ssize_t usb_quick_charge_type_show(struct device *dev, struct device_attribute *attr, char *buf) {
	return scnprintf(buf, PAGE_SIZE, "%u", get_quick_charge_type());
}
static DEVICE_ATTR(quick_charge_type, 0444, usb_quick_charge_type_show, NULL);

static void safe_create_psy_attr(struct power_supply *psy, const struct device_attribute *attr) {
	struct kernfs_node *kn;

	if (!psy || !attr) return;
	if (psy->dev.kobj.sd) {
		kn = sysfs_get_dirent(psy->dev.kobj.sd, attr->attr.name);
		if (kn) {
			sysfs_put(kn);
			return;
		}
	}
	if (device_create_file(&psy->dev, attr))
		pr_debug("oplus_chg: failed to create %s on %s\n", attr->attr.name, psy->desc->name);
}

static void try_add_usb_attr(void) {
	struct power_supply *usb_psy;

	if (usb_attr_added) return;
	usb_psy = power_supply_get_by_name("usb");
	if (!usb_psy) return;
	usb_attr_added = true;

	safe_create_psy_attr(usb_psy, &dev_attr_quick_charge_type);
	safe_create_psy_attr(usb_psy, &dev_attr_fast_chg_type);
	safe_create_psy_attr(usb_psy, &dev_attr_primal_type);
	safe_create_psy_attr(usb_psy, &dev_attr_otg_online);
	safe_create_psy_attr(usb_psy, &dev_attr_otg_switch);
	safe_create_psy_attr(usb_psy, &dev_attr_usb_status);
	power_supply_put(usb_psy);
}

static void try_add_batt_attr(void) {
	struct power_supply *batt_psy;

	if (batt_attr_added) return;
	batt_psy = power_supply_get_by_name("battery");
	if (!batt_psy) return;
	batt_attr_added = true;

	safe_create_psy_attr(batt_psy, &dev_attr_charge_technology);
	safe_create_psy_attr(batt_psy, &dev_attr_voocchg_ing);
	safe_create_psy_attr(batt_psy, &dev_attr_fast_charge);
	safe_create_psy_attr(batt_psy, &dev_attr_authenticate);
	safe_create_psy_attr(batt_psy, &dev_attr_notify_code);
	safe_create_psy_attr(batt_psy, &dev_attr_chargerid_volt);
	safe_create_psy_attr(batt_psy, &dev_attr_short_c_hw_status);
	safe_create_psy_attr(batt_psy, &dev_attr_short_c_hw_feature);
	safe_create_psy_attr(batt_psy, &dev_attr_short_ic_otp_status);
	safe_create_psy_attr(batt_psy, &dev_attr_battery_request_poweroff);
	safe_create_psy_attr(batt_psy, &dev_attr_batt_jump_soc);
	safe_create_psy_attr(batt_psy, &dev_attr_batt_cb_status);
	safe_create_psy_attr(batt_psy, &dev_attr_batt_fcc);
	safe_create_psy_attr(batt_psy, &dev_attr_batt_rm);
	power_supply_put(batt_psy);
}

static int psy_notifier_call(struct notifier_block *nb, unsigned long event, void *data) {
	struct power_supply *psy = data;
	if (!psy || !psy->desc || !psy->desc->name) return NOTIFY_OK;
	if (!strcmp(psy->desc->name, "usb"))
		try_add_usb_attr();
	else if (!strcmp(psy->desc->name, "battery"))
		try_add_batt_attr();
	return NOTIFY_OK;
}

static struct device *oplus_chg_create_dev(const char *name, int minor, const struct attribute_group *grp) {
	struct device *dev;
	int rc;

	dev = device_create(oplus_chg_class, NULL, MKDEV(0, minor), NULL, name);
	if (IS_ERR(dev)) return dev;
	rc = sysfs_create_group(&dev->kobj, grp);
	if (rc) {
		device_destroy(oplus_chg_class, MKDEV(0, minor));
		return ERR_PTR(rc);
	}
	return dev;
}

static int __init oplus_stub_nodes_init(void) {
    struct proc_dir_entry *oplus_storage, *io_metrics, *forever;
    struct proc_dir_entry *oplus_afs, *devinfo, *proc_storage;
    struct proc_dir_entry *charger_dir, *oplus_hans, *proc_theia;
    int rc;

    if (early_rom_type != 3)
        return 0;

    set_proc_owner(proc_create("bootprof", 0666, NULL, &dummy_sink_fops));
    set_proc_owner(proc_create("opbootfrom", 0444, NULL, &opbootfrom_fops));
    set_proc_owner(proc_create("shell-temp", 0666, NULL, &shell_temp_fops));
    set_proc_owner(proc_create("horae_mode", 0666, NULL, &horae_mode_fops));
    set_proc_owner(proc_create("theiaPwkReport", 0666, NULL, &dummy_sink_fops));
    set_proc_owner(proc_create("shutdown_detect", 0666, NULL, &dummy_sink_fops));
    set_proc_owner(proc_create("pwkMonitorParam", 0666, NULL, &dummy_sink_fops));

    /* Register real horae shell thermal zones backed by munch thermistors */
    shell_tz_front = thermal_zone_device_register("shell_front", 0, 0,
                                                  (void *)(uintptr_t)0,
                                                  &shell_tz_ops, NULL, 0, 0);
    shell_tz_frame = thermal_zone_device_register("shell_frame", 0, 0,
                                                  (void *)(uintptr_t)1,
                                                  &shell_tz_ops, NULL, 0, 0);
    shell_tz_back  = thermal_zone_device_register("shell_back",  0, 0,
                                                  (void *)(uintptr_t)2,
                                                  &shell_tz_ops, NULL, 0, 0);

    /* Theia application hang detection event reporting */
    proc_theia = proc_mkdir("theia", NULL);
    if (proc_theia) {
        set_proc_owner(proc_theia);
        set_proc_owner(proc_create("theia_send_event", 0666, proc_theia, &dummy_sink_fops));
    }

    /* Oplus Hans background freezer daemon (ColorOS 16/17) */
    oplus_hans = proc_mkdir("oplus_hans", NULL);
    if (oplus_hans) {
        set_proc_owner(oplus_hans);
        set_proc_owner(proc_create("hans_ctrl", 0666, oplus_hans, &dummy_sink_fops));
        set_proc_owner(proc_create("hans_type", 0666, oplus_hans, &dummy_sink_fops));
        set_proc_owner(proc_create("hans_stat", 0444, oplus_hans, &dummy_stat_fops));
        set_proc_owner(proc_create("pkg_list", 0666, oplus_hans, &dummy_sink_fops));
    }

    proc_storage = proc_mkdir("storage", NULL);
    if (proc_storage) {
        set_proc_owner(proc_storage);
        set_proc_owner(proc_create("buf_log", 0666, proc_storage, &dummy_sink_fops));
    }

    oplus_storage = proc_mkdir("oplus_storage", NULL);
    if (oplus_storage) {
        set_proc_owner(oplus_storage);
        io_metrics = proc_mkdir("io_metrics", oplus_storage);
        if (io_metrics) {
            set_proc_owner(io_metrics);
            forever = proc_mkdir("forever", io_metrics);
            if (forever) {
                set_proc_owner(forever);
                set_proc_owner(proc_create("ufs_total_read_size_mb", 0666, forever, &ufs_read_mb_fops));
                set_proc_owner(proc_create("ufs_total_write_size_mb", 0666, forever, &ufs_write_mb_fops));
            }
        }
    }

    oplus_afs = proc_mkdir("oplus_afs_config", NULL);
    if (oplus_afs) {
        set_proc_owner(oplus_afs);
        set_proc_owner(proc_create("afs_config", 0666, oplus_afs, &dummy_sink_fops));
    }

    devinfo = proc_mkdir("devinfo", NULL);
    if (devinfo) {
        set_proc_owner(devinfo);
        set_proc_owner(proc_create("lcd", 0666, devinfo, &devinfo_lcd_fops));
        set_proc_owner(proc_create("lcd_s", 0666, devinfo, &devinfo_lcd_s_fops));
        set_proc_owner(proc_create("aboard", 0444, devinfo, &devinfo_aboard_fops));
        set_proc_owner(proc_create("ddr_info", 0444, devinfo, &devinfo_ddr_info_fops));
        set_proc_owner(proc_create("ddr_size", 0444, devinfo, &devinfo_ddr_size_fops));
        set_proc_owner(proc_create("tp", 0666, devinfo, &devinfo_tp_fops));
    }

    {
        struct proc_dir_entry *proc_iolimit = proc_mkdir("iolimit", NULL);
        if (proc_iolimit) {
            set_proc_owner(proc_iolimit);
            set_proc_owner(proc_create("write_bytes_limit", 0666, proc_iolimit, &dummy_sink_fops));
        }
    }

    charger_dir = proc_mkdir("oplus_charger", NULL);
    if (charger_dir) {
        set_proc_owner(charger_dir);
        set_proc_owner(proc_create("batt_health", 0444, charger_dir, &batt_health_ops));
        set_proc_owner(proc_create("battery_temp", 0444, charger_dir, &batt_temp_fops));
        set_proc_owner(proc_create("ui_soc", 0444, charger_dir, &proc_ui_soc_fops));
        set_proc_owner(proc_create("charge_technology", 0444, charger_dir, &charge_tech_fops));
        set_proc_owner(proc_create("charger_technology", 0444, charger_dir, &charge_tech_fops));
        set_proc_owner(proc_create("gauge_fw_ver", 0444, charger_dir, &gauge_fw_fops));
    }

    oplus_chg_class = class_create(THIS_MODULE, "oplus_chg");
    if (!IS_ERR(oplus_chg_class) && oplus_chg_class) {
		oplus_chg_battery_dev = oplus_chg_create_dev("battery", 0, &oplus_chg_battery_group);
		oplus_chg_usb_dev = oplus_chg_create_dev("usb", 1, &oplus_chg_usb_group);
		oplus_chg_common_dev = oplus_chg_create_dev("common", 2, &oplus_chg_common_group);
		oplus_chg_ac_dev = oplus_chg_create_dev("ac", 3, &oplus_chg_ac_group);
		oplus_chg_wireless_dev = oplus_chg_create_dev("wireless", 4, &oplus_chg_wireless_group);
		oplus_chg_gauge_dev = oplus_chg_create_dev("gauge", 5, &oplus_chg_gauge_group);
    }

    /* Oplus Display private sysfs API (ColorOS 16/17 Luminous Rendering / SurfaceFlinger) */
    oplus_display_kobj = kobject_create_and_add("oplus_display", kernel_kobj);
    if (oplus_display_kobj) {
        rc = sysfs_create_group(oplus_display_kobj, &oplus_display_group);
        if (rc)
            pr_warn("oplus_stub: failed to create oplus_display sysfs group: %d\n", rc);
        else {
            rc = sysfs_create_link(kernel_kobj, oplus_display_kobj, "oppo_display");
            if (rc)
                pr_debug("oplus_stub: oppo_display alias link failed: %d\n", rc);
        }
    }

	psy_nb.notifier_call = psy_notifier_call;
	rc = power_supply_reg_notifier(&psy_nb);
	if (rc) pr_warn("oplus_charger: psy notifier failed: %d\n", rc);

	try_add_usb_attr();
	try_add_batt_attr();

    return 0;
}

static void __exit oplus_stub_nodes_exit(void) {
	power_supply_unreg_notifier(&psy_nb);

	if (usb_attr_added) {
		struct power_supply *usb_psy = power_supply_get_by_name("usb");
		if (usb_psy) {
			device_remove_file(&usb_psy->dev, &dev_attr_quick_charge_type);
			device_remove_file(&usb_psy->dev, &dev_attr_fast_chg_type);
			device_remove_file(&usb_psy->dev, &dev_attr_primal_type);
			device_remove_file(&usb_psy->dev, &dev_attr_otg_online);
			device_remove_file(&usb_psy->dev, &dev_attr_otg_switch);
			device_remove_file(&usb_psy->dev, &dev_attr_usb_status);
			power_supply_put(usb_psy);
		}
	}
	if (batt_attr_added) {
		struct power_supply *batt_psy = power_supply_get_by_name("battery");
		if (batt_psy) {
			device_remove_file(&batt_psy->dev, &dev_attr_charge_technology);
			device_remove_file(&batt_psy->dev, &dev_attr_voocchg_ing);
			device_remove_file(&batt_psy->dev, &dev_attr_fast_charge);
			device_remove_file(&batt_psy->dev, &dev_attr_authenticate);
			device_remove_file(&batt_psy->dev, &dev_attr_notify_code);
			device_remove_file(&batt_psy->dev, &dev_attr_chargerid_volt);
			device_remove_file(&batt_psy->dev, &dev_attr_short_c_hw_status);
			device_remove_file(&batt_psy->dev, &dev_attr_short_c_hw_feature);
			device_remove_file(&batt_psy->dev, &dev_attr_short_ic_otp_status);
			device_remove_file(&batt_psy->dev, &dev_attr_battery_request_poweroff);
			device_remove_file(&batt_psy->dev, &dev_attr_batt_jump_soc);
			device_remove_file(&batt_psy->dev, &dev_attr_batt_cb_status);
			device_remove_file(&batt_psy->dev, &dev_attr_batt_fcc);
			device_remove_file(&batt_psy->dev, &dev_attr_batt_rm);
			power_supply_put(batt_psy);
		}
	}

	sysfs_remove_link(kernel_kobj, "oppo_display");
	if (oplus_display_kobj) {
		sysfs_remove_group(oplus_display_kobj, &oplus_display_group);
		kobject_put(oplus_display_kobj);
	}

	if (oplus_chg_class && oplus_chg_gauge_dev) {
		sysfs_remove_group(&oplus_chg_gauge_dev->kobj, &oplus_chg_gauge_group);
		device_destroy(oplus_chg_class, MKDEV(0, 5));
	}
	if (oplus_chg_class && oplus_chg_wireless_dev) {
		sysfs_remove_group(&oplus_chg_wireless_dev->kobj, &oplus_chg_wireless_group);
		device_destroy(oplus_chg_class, MKDEV(0, 4));
	}
	if (oplus_chg_class && oplus_chg_ac_dev) {
		sysfs_remove_group(&oplus_chg_ac_dev->kobj, &oplus_chg_ac_group);
		device_destroy(oplus_chg_class, MKDEV(0, 3));
	}
	if (oplus_chg_class && oplus_chg_common_dev) {
		sysfs_remove_group(&oplus_chg_common_dev->kobj, &oplus_chg_common_group);
		device_destroy(oplus_chg_class, MKDEV(0, 2));
	}
	if (oplus_chg_class && oplus_chg_usb_dev) {
		sysfs_remove_group(&oplus_chg_usb_dev->kobj, &oplus_chg_usb_group);
		device_destroy(oplus_chg_class, MKDEV(0, 1));
	}
	if (oplus_chg_class && oplus_chg_battery_dev) {
		sysfs_remove_group(&oplus_chg_battery_dev->kobj, &oplus_chg_battery_group);
		device_destroy(oplus_chg_class, MKDEV(0, 0));
	}
	if (oplus_chg_class) class_destroy(oplus_chg_class);
	if (!IS_ERR_OR_NULL(shell_tz_back)) thermal_zone_device_unregister(shell_tz_back);
	if (!IS_ERR_OR_NULL(shell_tz_frame)) thermal_zone_device_unregister(shell_tz_frame);
	if (!IS_ERR_OR_NULL(shell_tz_front)) thermal_zone_device_unregister(shell_tz_front);
}

module_init(oplus_stub_nodes_init);
module_exit(oplus_stub_nodes_exit);
MODULE_LICENSE("GPL");
MODULE_AUTHOR("Danda");