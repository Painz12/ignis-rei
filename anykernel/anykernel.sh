### AnyKernel3 Ramdisk Mod Script
## osm0sis @ xda-developers
## Ignis-Rei for POCO F4 / Redmi K40S (munch)

properties() { '
kernel.string=Ignis-Rei Kernel | munch
do.devicecheck=1
do.modules=0
do.systemless=1
do.cleanup=1
do.cleanuponabort=0
device.name1=munch
device.name2=munchin
'; }

BLOCK=/dev/block/bootdevice/by-name/boot;
block=/dev/block/bootdevice/by-name/boot;
for testpath in /dev/block/bootdevice/by-name /dev/block/by-name /dev/block/mapper; do
  if [ -e "$testpath/boot_a" ] || [ -e "$testpath/boot" ]; then
    block="$testpath/boot"
    BLOCK="$testpath/boot"
    break
  fi
done

IS_SLOT_DEVICE=auto;
is_slot_device=auto;
RAMDISK_COMPRESSION=auto;
ramdisk_compression=auto;
PATCH_VBMETA_FLAG=auto;
patch_vbmeta_flag=auto;
NO_BLOCK_DISPLAY=1;
no_block_display=1;

. tools/ak3-core.sh;

AKHOME="${AKHOME:-${home:-$PWD}}";
home="$AKHOME";

ui_print " ";
ui_print "  ===========================================";
ui_print "  |       Ignis-Rei Kernel | munch          |";
ui_print "  |          Android 11 - 17                |";
ui_print "  ===========================================";
ui_print " ";

mv *-Image $home/Image 2>/dev/null || true
[ -f "$home/Image" ] || abort "  ! Kernel Image not found in $home";

IS_MIUI=0;
IS_AOSP=0;
IS_OPLUS=0;
ROM_TYPE="";
ROM_DETAIL="";

# 1. Manual override flags
if [ -f /tmp/aosp ] || [ -f /sdcard/aosp ] || [ -f /data/aosp ]; then
    IS_AOSP=1;
    ROM_TYPE="AOSP (Manual Override)";
elif [ -f /tmp/miui ] || [ -f /sdcard/miui ] || [ -f /data/miui ] || [ -f /tmp/hyperos ] || [ -f /sdcard/hyperos ]; then
    IS_MIUI=1;
    ROM_TYPE="MIUI / HyperOS (Manual Override)";
elif [ -f /tmp/oplus ] || [ -f /sdcard/oplus ] || [ -f /data/oplus ] || \
     [ -f /tmp/oos ] || [ -f /sdcard/oos ] || [ -f /data/oos ] || \
     [ -f /tmp/coloros ] || [ -f /sdcard/coloros ] || [ -f /data/coloros ] || \
     [ -f /tmp/realme ] || [ -f /sdcard/realme ] || [ -f /data/realme ] || \
     [ -f /tmp/realmeui ] || [ -f /sdcard/realmeui ] || [ -f /data/realmeui ]; then
    IS_OPLUS=1;
    ROM_TYPE="ColorOS / OxygenOS / RealmeUI Port (Manual Override)";
fi;

# 2. Live getprop (when flashed from booted Android)
if [ "$IS_AOSP" -eq 0 ] && [ "$IS_MIUI" -eq 0 ] && [ "$IS_OPLUS" -eq 0 ] && [ "$BOOTMODE" = "true" ]; then
    if command -v getprop >/dev/null 2>&1; then
        OPLUS_PROP=$(getprop ro.build.version.oplusrom 2>/dev/null);
        [ -z "$OPLUS_PROP" ] && OPLUS_PROP=$(getprop ro.coloros.version 2>/dev/null);
        [ -z "$OPLUS_PROP" ] && OPLUS_PROP=$(getprop ro.oxygen.version 2>/dev/null);
        [ -z "$OPLUS_PROP" ] && OPLUS_PROP=$(getprop ro.build.version.opporom 2>/dev/null);
        [ -z "$OPLUS_PROP" ] && OPLUS_PROP=$(getprop ro.realme.version 2>/dev/null);
        [ -z "$OPLUS_PROP" ] && OPLUS_PROP=$(getprop ro.oplus.image.my_product.version 2>/dev/null);

        BRAND=$(getprop ro.product.system.brand 2>/dev/null);
        [ -z "$BRAND" ] && BRAND=$(getprop ro.product.brand 2>/dev/null);
        DISP_ID=$(getprop ro.build.display.id 2>/dev/null);

        OS_NAME=$(getprop ro.mi.os.version.name 2>/dev/null);
        [ -z "$OS_NAME" ] && OS_NAME=$(getprop ro.mi.os.version.incremental 2>/dev/null);
        [ -z "$OS_NAME" ] && OS_NAME=$(getprop ro.mi.os.version.code 2>/dev/null);
        MIUI_NAME=$(getprop ro.miui.ui.version.name 2>/dev/null);
        [ -z "$MIUI_NAME" ] && MIUI_NAME=$(getprop ro.miui.ui.version.code 2>/dev/null);
        MIUI_REG=$(getprop ro.miui.build.region 2>/dev/null);
        BUILD_INC=$(getprop ro.build.version.incremental 2>/dev/null);

        if [ -n "$OPLUS_PROP" ] || echo "$BRAND $DISP_ID" | grep -i -q -E "oneplus|oppo|realme|coloros|oxygenos|realmeui"; then
            IS_OPLUS=1;
            ROM_TYPE="OPlus Port (ColorOS / OxygenOS / RealmeUI)";
            ROM_DETAIL="${OPLUS_PROP:-$BRAND}";
        elif [ -n "$OS_NAME" ] || echo "$BUILD_INC $DISP_ID" | grep -i -q -E "(^|[._-])([0-9]+)?OS[0-9]|hyperos"; then
            IS_MIUI=1;
            ROM_TYPE="Xiaomi HyperOS";
            ROM_DETAIL="${OS_NAME:-$BUILD_INC}";
        elif [ -n "$MIUI_NAME" ] || [ -n "$MIUI_REG" ] || echo "$BUILD_INC $DISP_ID" | grep -i -q -E "^V[0-9]|miui"; then
            IS_MIUI=1;
            ROM_TYPE="Xiaomi MIUI / HyperOS";
            ROM_DETAIL="${MIUI_NAME:-${MIUI_REG:-$BUILD_INC}}";
        fi;
    fi;
fi;

# 3. Filesystem inspection (Recovery & Booted fallback for HyperOS/MIUI/OPlus ports)
if [ "$IS_AOSP" -eq 0 ] && [ "$IS_MIUI" -eq 0 ] && [ "$IS_OPLUS" -eq 0 ]; then
    SLOT=$(getprop ro.boot.slot_suffix 2>/dev/null);
    [ -z "$SLOT" ] && SLOT=$(grep -o "androidboot\.slot_suffix=[^ ]*" /proc/cmdline 2>/dev/null | cut -d= -f2);

    SYSTEM_MOUNTED=0;
    PRODUCT_MOUNTED=0;
    SYSEXT_MOUNTED=0;
    MIEXT_MOUNTED=0;

    if [ ! -f /system/build.prop ] && [ ! -f /system/system/build.prop ] && [ ! -f /system_root/system/build.prop ]; then
        mkdir -p /s_chk 2>/dev/null;
        for dev in "/dev/block/mapper/system$SLOT" "/dev/block/mapper/system" \
                   "/dev/block/bootdevice/by-name/system$SLOT" "/dev/block/bootdevice/by-name/system"; do
            if [ -b "$dev" ]; then
                mount -o ro "$dev" /s_chk 2>/dev/null && { SYSTEM_MOUNTED=1; break; };
            fi;
        done;
    fi;

    if [ ! -f /product/etc/build.prop ] && [ ! -f /system/product/etc/build.prop ]; then
        mkdir -p /p_chk 2>/dev/null;
        for dev in "/dev/block/mapper/product$SLOT" "/dev/block/mapper/product" \
                   "/dev/block/bootdevice/by-name/product$SLOT" "/dev/block/bootdevice/by-name/product"; do
            if [ -b "$dev" ]; then
                mount -o ro "$dev" /p_chk 2>/dev/null && { PRODUCT_MOUNTED=1; break; };
            fi;
        done;
    fi;

    if [ ! -f /system_ext/etc/build.prop ] && [ ! -f /system/system_ext/etc/build.prop ]; then
        mkdir -p /se_chk 2>/dev/null;
        for dev in "/dev/block/mapper/system_ext$SLOT" "/dev/block/mapper/system_ext" \
                   "/dev/block/bootdevice/by-name/system_ext$SLOT" "/dev/block/bootdevice/by-name/system_ext"; do
            if [ -b "$dev" ]; then
                mount -o ro "$dev" /se_chk 2>/dev/null && { SYSEXT_MOUNTED=1; break; };
            fi;
        done;
    fi;

    if [ ! -f /mi_ext/etc/build.prop ]; then
        mkdir -p /mi_chk 2>/dev/null;
        for dev in "/dev/block/mapper/mi_ext$SLOT" "/dev/block/mapper/mi_ext" \
                   "/dev/block/bootdevice/by-name/mi_ext$SLOT" "/dev/block/bootdevice/by-name/mi_ext"; do
            if [ -b "$dev" ]; then
                mount -o ro "$dev" /mi_chk 2>/dev/null && { MIEXT_MOUNTED=1; break; };
            fi;
        done;
    fi;

    OPLUS_INDICATORS="/my_product/build.prop /m_chk/build.prop \
                      /s_chk/my_product /s_chk/system/my_product \
                      /s_chk/system/framework/oplus-framework.jar \
                      /system/framework/oplus-framework.jar \
                      /s_chk/system/priv-app/OplusSystemUI \
                      /system/priv-app/OplusSystemUI \
                      /s_chk/system/priv-app/ColorOSSystemUI \
                      /system/priv-app/ColorOSSystemUI \
                      /s_chk/system/etc/oplusVersion /system/etc/oplusVersion";

    for f in $OPLUS_INDICATORS; do
        if [ -e "$f" ]; then
            IS_OPLUS=1;
            ROM_TYPE="OPlus Port (ColorOS / OxygenOS / RealmeUI)";
            ROM_DETAIL="$(basename "$f")";
            break;
        fi;
    done;

    PROP_LIST="/system_root/system/build.prop /system/system/build.prop /system/build.prop /system/etc/build.prop \
               /s_chk/system/build.prop /s_chk/build.prop /s_chk/etc/build.prop \
               /product/etc/build.prop /system/product/etc/build.prop /p_chk/etc/build.prop \
               /system_ext/etc/build.prop /system/system_ext/etc/build.prop /se_chk/etc/build.prop \
               /mi_ext/etc/build.prop /mi_chk/etc/build.prop /vendor/build.prop /vendor/etc/build.prop";

    if [ "$IS_OPLUS" -eq 0 ]; then
        for prop in $PROP_LIST; do
            if [ -f "$prop" ]; then
                OPLUS_FIND=$(grep -E "^(ro\.build\.version\.(oplus|oppo)rom|ro\.(coloros|oxygen|realme)\.version)=" "$prop" 2>/dev/null | head -n 1 | cut -d= -f2);
                if [ -n "$OPLUS_FIND" ]; then
                    IS_OPLUS=1;
                    ROM_TYPE="OPlus Port (ColorOS / OxygenOS / RealmeUI)";
                    ROM_DETAIL="$OPLUS_FIND";
                    break;
                fi;
                if grep -E "^ro\.product\.(system\.)?(brand|manufacturer)=(OnePlus|OPPO|realme)" "$prop" 2>/dev/null | grep -q "="; then
                    IS_OPLUS=1;
                    ROM_TYPE="OPlus Port (ColorOS / OxygenOS / RealmeUI)";
                    break;
                fi;
            fi;
        done;
    fi;

    if [ "$IS_OPLUS" -eq 0 ] && [ "$IS_MIUI" -eq 0 ]; then
        for prop in $PROP_LIST; do
            if [ -f "$prop" ]; then
                HOS_VAL=$(grep -E "^ro\.mi\.os\.version\.(name|incremental|code)=" "$prop" 2>/dev/null | head -n 1 | cut -d= -f2);
                MIUI_VAL=$(grep -E "^ro\.miui\.(ui\.version\.(name|code)|build\.region)=" "$prop" 2>/dev/null | head -n 1 | cut -d= -f2);
                INC_VAL=$(grep -E "^ro\.(system\.|product\.|mi_ext\.)?build\.version\.incremental=" "$prop" 2>/dev/null | head -n 1 | cut -d= -f2);
                if [ -n "$HOS_VAL" ] || echo "$INC_VAL" | grep -q -E "^([0-9]+)?OS[0-9]"; then
                    IS_MIUI=1;
                    ROM_TYPE="Xiaomi HyperOS";
                    ROM_DETAIL="${HOS_VAL:-$INC_VAL}";
                    break;
                elif [ -n "$MIUI_VAL" ] || echo "$INC_VAL" | grep -q -E "^V[0-9]"; then
                    IS_MIUI=1;
                    ROM_TYPE="Xiaomi MIUI / HyperOS";
                    ROM_DETAIL="${MIUI_VAL:-$INC_VAL}";
                    break;
                fi;
            fi;
        done;
    fi;

    if [ "$IS_OPLUS" -eq 0 ] && [ "$IS_MIUI" -eq 0 ]; then
        MIUI_INDICATORS="/mi_ext/etc/build.prop /mi_chk/etc/build.prop \
                         /system/framework/miui-framework.jar /system/system/framework/miui-framework.jar \
                         /system_root/system/framework/miui-framework.jar /s_chk/system/framework/miui-framework.jar \
                         /system_ext/framework/miui-framework.jar /se_chk/framework/miui-framework.jar \
                         /system/framework/miui-services.jar /system_ext/framework/miui-services.jar \
                         /se_chk/framework/miui-services.jar /s_chk/system/framework/miui-services.jar \
                         /system/priv-app/MiuiSystemUI /system_ext/priv-app/MiuiSystemUI \
                         /se_chk/priv-app/MiuiSystemUI /product/priv-app/MiuiSystemUI /p_chk/priv-app/MiuiSystemUI \
                         /s_chk/system/priv-app/MiuiSystemUI /product/priv-app/MiuiHome /p_chk/priv-app/MiuiHome \
                         /system/etc/permissions/miui-framework.xml /s_chk/system/etc/permissions/miui-framework.xml";
        for f in $MIUI_INDICATORS; do
            if [ -e "$f" ]; then
                IS_MIUI=1;
                ROM_TYPE="Xiaomi HyperOS / MIUI Port";
                ROM_DETAIL="$(basename "$f")";
                break;
            fi;
        done;
    fi;

    [ "$MIEXT_MOUNTED" -eq 1 ] && { umount /mi_chk 2>/dev/null; rm -rf /mi_chk 2>/dev/null; };
    [ "$SYSEXT_MOUNTED" -eq 1 ] && { umount /se_chk 2>/dev/null; rm -rf /se_chk 2>/dev/null; };
    [ "$PRODUCT_MOUNTED" -eq 1 ] && { umount /p_chk 2>/dev/null; rm -rf /p_chk 2>/dev/null; };
    [ "$SYSTEM_MOUNTED" -eq 1 ] && { umount /s_chk 2>/dev/null; rm -rf /s_chk 2>/dev/null; };
fi;

ui_print "--------------------------------------";
if [ "$IS_OPLUS" -eq 1 ]; then
    rom_arg="rom_port";
    ui_print "  -> ROM Detected : ${ROM_TYPE:-ColorOS / OxygenOS Port}";
    [ -n "$ROM_DETAIL" ] && ui_print "  -> Details      : $ROM_DETAIL";
    ui_print "  -> Mode         : Universal OPlus Port Mode (rom_port)";
    ui_print "  -> Stub Drivers : OPlus Charging, Batt & Daemons Active";
elif [ "$IS_MIUI" -eq 1 ]; then
    rom_arg="rom_oem";
    ui_print "  -> ROM Detected : ${ROM_TYPE:-Xiaomi MIUI / HyperOS}";
    [ -n "$ROM_DETAIL" ] && ui_print "  -> Details      : $ROM_DETAIL";
    ui_print "  -> Mode         : Stock Mode (rom_oem)";
else
    rom_arg="rom_aosp";
    ui_print "  -> ROM Detected : ${ROM_TYPE:-AOSP / Custom ROM}";
    ui_print "  -> Mode         : AOSP Mode (rom_aosp)";
fi;
ui_print "--------------------------------------";

ui_print "- Flashing kernel...";
# Rename staged kernel image
mv *-Image $home/Image 2>/dev/null || true

# Only flash stock MIUI/HyperOS DTB & DTBO on MIUI/HyperOS (rom_oem).
# On AOSP/crDroid/OPlus ports, preserve the ROM's own DTB and DTBO to prevent GPU/display mismatch!
if [ "$IS_MIUI" -eq 1 ]; then
    ui_print "  -> Applying MIUI/HyperOS hardware DTB & DTBO...";
    mv *-dtb $home/dtb 2>/dev/null || true
    mv *-dtbo.img $home/dtbo.img 2>/dev/null || true
else
    ui_print "  -> Preserving ROM's native DTB & DTBO (boot Image only)...";
    rm -f *-dtb $home/dtb *-dtbo.img $home/dtbo.img 2>/dev/null || true
fi;

# Verify Image exists
[ -f "$home/Image" ] || abort "  ! Kernel Image not found in $home";

# Interactive Volume Key Selector: Stock Clocks vs UV Battery Mode (8s timeout -> Stock)
UV_MODE=0
if command -v getevent >/dev/null 2>&1 && command -v timeout >/dev/null 2>&1; then
    ui_print " "
    ui_print "--------------------------------------"
    ui_print "  Select Clock Profile (8s timeout):"
    ui_print "  [Vol Up]   : Stock Clocks (Performance)"
    ui_print "  [Vol Down] : UV Battery Mode (Downclocked)"
    ui_print "--------------------------------------"
    END_TIME=$(( $(date +%s) + 8 ))
    KEY_CHOICE=""
    while [ "$(date +%s)" -lt "$END_TIME" ]; do
        EV_LINE="$(timeout 1 getevent -lqc 1 2>/dev/null || true)"
        case "$EV_LINE" in
            *KEY_VOLUMEUP*DOWN*)   KEY_CHOICE="UP";   break ;;
            *KEY_VOLUMEDOWN*DOWN*) KEY_CHOICE="DOWN"; break ;;
        esac
    done
    if [ "$KEY_CHOICE" = "DOWN" ]; then
        UV_MODE=1
        ui_print "  -> Selected : UV Battery Mode (ignis_uv=1)"
    elif [ "$KEY_CHOICE" = "UP" ]; then
        UV_MODE=0
        ui_print "  -> Selected : Stock Clocks (ignis_uv=0)"
    else
        UV_MODE=0
        ui_print "  -> Timeout  : Defaulting to Stock Clocks (ignis_uv=0)"
    fi
fi

dump_boot;
patch_cmdline "e404_args" "e404_args=${rom_arg:-rom_aosp},dtbo_oem,dtb_def,batt_def";
patch_cmdline "audit" "";
if [ "$UV_MODE" -eq 1 ]; then
    patch_cmdline "ignis_uv" "ignis_uv=1";
else
    patch_cmdline "ignis_uv" "ignis_uv=0";
fi;
write_boot;

# Post-boot tuning service for KernelSU/Magisk/APatch (runs safely after Android boots)
if [ -d /data/adb/service.d ]; then
    cat << 'EOF_POSTBOOT' > /data/adb/service.d/99-ignis-rei.sh
#!/system/bin/sh
while [ "$(getprop sys.boot_completed)" != "1" ]; do
    sleep 2
done
sleep 3
for p in /sys/devices/system/cpu/cpufreq/policy*/schedutil/down_rate_limit_us; do
    [ -f "$p" ] && echo 5000 > "$p" 2>/dev/null
done
[ -f /dev/stune/top-app/schedtune.prefer_idle ] && echo 1 > /dev/stune/top-app/schedtune.prefer_idle 2>/dev/null
[ -f /dev/cpuctl/top-app/cpu.uclamp.min ] && echo 10 > /dev/cpuctl/top-app/cpu.uclamp.min 2>/dev/null
[ -f /dev/cpuctl/top-app/cpu.uclamp.latency_sensitive ] && echo 1 > /dev/cpuctl/top-app/cpu.uclamp.latency_sensitive 2>/dev/null
sysctl -w vm.page-cluster=0 2>/dev/null || true
sysctl -w vm.swappiness=80 2>/dev/null || true
sysctl -w vm.vfs_cache_pressure=60 2>/dev/null || true
sysctl -w vm.dirty_background_ratio=5 2>/dev/null || true
sysctl -w vm.dirty_ratio=15 2>/dev/null || true
sysctl -w vm.watermark_boost_factor=0 2>/dev/null || true
sysctl -w vm.watermark_scale_factor=50 2>/dev/null || true
sysctl -w vm.min_free_kbytes=32768 2>/dev/null || true
sysctl -w vm.stat_interval=10 2>/dev/null || true
sysctl -w vm.dirty_writeback_centisecs=1500 2>/dev/null || true
[ -f /sys/module/lpm_levels/parameters/sleep_disabled ] && echo N > /sys/module/lpm_levels/parameters/sleep_disabled 2>/dev/null || true
chmod 666 /sys/class/backlight/panel0-backlight/* 2>/dev/null || true
chmod 666 /sys/class/drm/card0-DSI-1/* 2>/dev/null || true
chmod 666 /dev/mi_display/* 2>/dev/null || true
EOF_POSTBOOT
    if [ "$IS_OPLUS" -eq 1 ]; then
        cat << 'EOF_OPLUS' >> /data/adb/service.d/99-ignis-rei.sh
chmod 644 /proc/oplusVersion/* 2>/dev/null || true
chmod 644 /proc/oplus_charger/* 2>/dev/null || true
chmod 666 /proc/theiaPwkReport 2>/dev/null || true
chmod 666 /proc/bootprof 2>/dev/null || true
chmod 666 /proc/storage/buf_log 2>/dev/null || true
chmod 666 /proc/oplus_storage/io_metrics/forever/* 2>/dev/null || true
chmod 666 /proc/oplus_scheduler/sched_assist/* 2>/dev/null || true
chmod 666 /proc/oplus_scheduler/sched_assist/audio/* 2>/dev/null || true
chmod 666 /proc/oplus_frame_boost/* 2>/dev/null || true
chmod 666 /proc/oplus_binder/* 2>/dev/null || true
chmod 666 /proc/sys/fbg/* 2>/dev/null || true
chmod 666 /proc/oplus_afs_config/afs_config 2>/dev/null || true
chmod 666 /proc/oplus_mem/memory_monitor 2>/dev/null || true
chmod 666 /proc/devinfo/lcd* 2>/dev/null || true
chmod 666 /proc/fg_uid/* 2>/dev/null || true
chmod 666 /proc/oplus_uc/* 2>/dev/null || true
chmod 666 /sys/class/oplus_chg/*/* 2>/dev/null || true
pm disable com.oplus.audio.dolbyservice 2>/dev/null || true
settings put global hidden_api_policy 1 2>/dev/null || true
EOF_OPLUS
    fi
    chmod 755 /data/adb/service.d/99-ignis-rei.sh
fi

# Live tuning (ONLY when flashing from booted Android, NEVER in recovery)
if [ "$BOOTMODE" = "true" ]; then
    for p in /sys/devices/system/cpu/cpufreq/policy*/schedutil/down_rate_limit_us; do
        [ -f "$p" ] && echo 5000 > "$p" 2>/dev/null
    done
    [ -f /dev/stune/top-app/schedtune.prefer_idle ] && echo 1 > /dev/stune/top-app/schedtune.prefer_idle 2>/dev/null
    [ -f /dev/cpuctl/top-app/cpu.uclamp.min ] && echo 10 > /dev/cpuctl/top-app/cpu.uclamp.min 2>/dev/null
    [ -f /dev/cpuctl/top-app/cpu.uclamp.latency_sensitive ] && echo 1 > /dev/cpuctl/top-app/cpu.uclamp.latency_sensitive 2>/dev/null
    sysctl -w vm.page-cluster=0 2>/dev/null || true
    sysctl -w vm.swappiness=80 2>/dev/null || true
    sysctl -w vm.vfs_cache_pressure=60 2>/dev/null || true
    sysctl -w vm.dirty_background_ratio=5 2>/dev/null || true
    sysctl -w vm.dirty_ratio=15 2>/dev/null || true
    sysctl -w vm.watermark_boost_factor=0 2>/dev/null || true
    sysctl -w vm.watermark_scale_factor=50 2>/dev/null || true
    sysctl -w vm.min_free_kbytes=32768 2>/dev/null || true
    sysctl -w vm.stat_interval=10 2>/dev/null || true
    sysctl -w vm.dirty_writeback_centisecs=1500 2>/dev/null || true
    [ -f /sys/module/lpm_levels/parameters/sleep_disabled ] && echo N > /sys/module/lpm_levels/parameters/sleep_disabled 2>/dev/null || true
    chmod 666 /sys/class/backlight/panel0-backlight/* 2>/dev/null || true
    chmod 666 /sys/class/drm/card0-DSI-1/* 2>/dev/null || true
    chmod 666 /dev/mi_display/* 2>/dev/null || true
    if [ "$IS_OPLUS" -eq 1 ]; then
        chmod 644 /proc/oplusVersion/* 2>/dev/null || true
        chmod 644 /proc/oplus_charger/* 2>/dev/null || true
        chmod 666 /proc/theiaPwkReport 2>/dev/null || true
        chmod 666 /proc/bootprof 2>/dev/null || true
        chmod 666 /proc/storage/buf_log 2>/dev/null || true
        chmod 666 /proc/oplus_storage/io_metrics/forever/* 2>/dev/null || true
        chmod 666 /proc/oplus_scheduler/sched_assist/* 2>/dev/null || true
        chmod 666 /proc/oplus_scheduler/sched_assist/audio/* 2>/dev/null || true
        chmod 666 /proc/oplus_frame_boost/* 2>/dev/null || true
        chmod 666 /proc/oplus_binder/* 2>/dev/null || true
        chmod 666 /proc/sys/fbg/* 2>/dev/null || true
        chmod 666 /proc/oplus_afs_config/afs_config 2>/dev/null || true
        chmod 666 /proc/oplus_mem/memory_monitor 2>/dev/null || true
        chmod 666 /proc/devinfo/lcd* 2>/dev/null || true
        chmod 666 /proc/fg_uid/* 2>/dev/null || true
        chmod 666 /proc/oplus_uc/* 2>/dev/null || true
        chmod 666 /sys/class/oplus_chg/*/* 2>/dev/null || true
        pm disable com.oplus.audio.dolbyservice 2>/dev/null || true
        settings put global hidden_api_policy 1 2>/dev/null || true
    fi
fi


ui_print " ";
ui_print "  ===========================================";
ui_print "  |       Ignis-Rei flashed successfully!   |";
ui_print "  ===========================================";
ui_print " ";
