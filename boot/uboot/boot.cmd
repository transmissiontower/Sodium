echo Sodium: loading kernel from ${devtype} ${devnum}:${distro_bootpart}
if fatload ${devtype} ${devnum}:${distro_bootpart} 0x40400000 SODIUM.BIN; then
    booti 0x40400000 - ${fdtcontroladdr}
fi
echo Sodium: kernel boot failed
