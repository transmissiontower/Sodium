echo Sodium: loading kernel from virtio FAT disk
virtio scan
if fatload virtio 0:1 0x40010000 SODIUM.BIN; then
    echo Sodium: starting kernel at 0x40010000
    go 0x40010000
fi
setenv kernel_load_addr 0x40400000
if fatload virtio 0:1 ${kernel_load_addr} SODIUM.BIN; then
    cp.b ${kernel_load_addr} 0x40010000 ${filesize}
    echo Sodium: starting kernel at 0x40010000
    go 0x40010000
fi
echo Sodium: kernel load failed
