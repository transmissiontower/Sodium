#ifndef FAT_H
#define FAT_H
#include "stdint.h"
typedef struct {
    uint8_t padding_before_bpb[11];
    uint16_t bytes_per_sector;
    uint8_t sectors_per_cluster;
    uint16_t reserved_sectors;
    uint8_t fat_count;
    uint16_t dir_entry_count;
    uint16_t total_sectors_small;
    uint8_t media_type;
    uint16_t sectors_per_fat;
    uint8_t unused_geometry[8];
    uint32_t total_sectors_large;
} __attribute__((packed)) fat_boot_sector_t;

typedef struct {
    char filename[8];
    char ext[3];
    uint8_t attributes;
    uint8_t reserved;
    uint8_t create_time_tenth;
    uint16_t create_time;
    uint16_t create_date;
    uint16_t last_access_date;
    uint16_t first_cluster_high;
    uint16_t write_time;
    uint16_t write_date;
    uint16_t first_cluster_low;
    uint32_t file_size;
} __attribute__((packed)) fat_dir_entry_t;

typedef struct {
    uint8_t sequence;
    uint8_t name1[10];
    uint8_t attributes;
    uint8_t type;
    uint8_t checksum;
    uint8_t name2[12];
    uint16_t first_cluster;
    uint8_t name3[4];
} __attribute__((packed)) fat_lfn_entry_t;

#endif
