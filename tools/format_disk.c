#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64

#include "../src/abi/partition.h"
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

enum {
    SECTOR_SIZE = 512,
    SECTORS_PER_MIB = 2048,
    GPT_ENTRY_SIZE = 128,
    GPT_ENTRY_COUNT = 128,
    GPT_ENTRY_BYTES = GPT_ENTRY_SIZE * GPT_ENTRY_COUNT,
    GPT_ENTRY_SECTORS = GPT_ENTRY_BYTES / SECTOR_SIZE,
    GPT_HEADER_SIZE = 92,
    GPT_FIRST_USABLE = 2 + GPT_ENTRY_SECTORS
};

static void fail(const char *message) {
    fprintf(stderr, "format_disk: %s\n", message);
    exit(EXIT_FAILURE);
}

static void require(int success, const char *operation) {
    if (!success) {
        perror(operation);
        exit(EXIT_FAILURE);
    }
}

static uint32_t number(const char *text) {
    char *end;
    errno = 0;
    unsigned long long value = strtoull(text, &end, 10);
    if (*text < '0' || *text > '9' || *end || errno || value > UINT32_MAX)
        fail("expected an unsigned decimal integer");
    return (uint32_t)value;
}

static void put_le(uint8_t *bytes, uint64_t value, size_t width) {
    for (size_t i = 0; i < width; ++i) {
        bytes[i] = (uint8_t)value;
        value >>= 8;
    }
}

static uint32_t get_le(const uint8_t *bytes, size_t width) {
    uint32_t value = 0;
    while (width)
        value = (value << 8) | bytes[--width];
    return value;
}

static uint32_t crc32(const uint8_t *bytes, size_t length) {
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < length; ++i) {
        crc ^= bytes[i];
        for (int bit = 0; bit < 8; ++bit) {
            uint32_t carry = crc & 1u;
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - carry));
        }
    }
    return ~crc;
}

static void write_at(FILE *image, uint32_t lba, unsigned offset, const void *data, size_t size) {
    require(fseeko(image, (off_t)lba * SECTOR_SIZE + offset, SEEK_SET) == 0, "seek image");
    require(fwrite(data, 1, size, image) == size, "write image");
}

static void random_guid(FILE *random, uint8_t guid[16]) {
    if (fread(guid, 1, 16, random) != 16)
        fail("could not read GUID bytes from /dev/urandom");
    guid[7] = (guid[7] & 0x0Fu) | 0x40u;
    guid[8] = (guid[8] & 0x3Fu) | 0x80u;
}

static void partition(FILE *random, uint8_t *entry, const uint8_t type[16],
                      uint32_t start, uint32_t count, const char *name) {
    memcpy(entry, type, 16);
    random_guid(random, entry + 16);
    put_le(entry + 32, start, 8);
    put_le(entry + 40, start + count - 1, 8);
    for (size_t i = 0; name[i] && i < 36; ++i)
        entry[56 + i * 2] = (uint8_t)name[i];
}

static void write_gpt(FILE *image, uint32_t sectors, uint32_t start, uint32_t volume,
                      uint32_t root_start, uint32_t root_size) {
    static const uint8_t basic_data_guid[16] = {
        0xA2, 0xA0, 0xD0, 0xEB, 0xE5, 0xB9, 0x33, 0x44,
        0x87, 0xC0, 0x68, 0xB6, 0xB7, 0x26, 0x99, 0xC7
    };
    uint8_t mbr[SECTOR_SIZE] = {0};
    mbr[448] = 2;
    mbr[450] = 0xEE;
    memset(mbr + 451, 0xFF, 3);
    put_le(mbr + 454, 1, 4);
    put_le(mbr + 458, sectors - 1, 4);
    mbr[510] = 0x55;
    mbr[511] = 0xAA;
    write_at(image, 0, 0, mbr, sizeof(mbr));

    uint8_t entries[GPT_ENTRY_BYTES] = {0};
    uint8_t header[SECTOR_SIZE] = "EFI PART";
    FILE *random = fopen("/dev/urandom", "rb");
    require(random != NULL, "open /dev/urandom");
    partition(random, entries, basic_data_guid, start, volume, root_size ? "Sodium Boot" : "Sodium");
    if (root_size)
        partition(random, entries + GPT_ENTRY_SIZE, gpt_arm64_root, root_start, root_size, "Sodium Root");
    random_guid(random, header + 56);
    require(fclose(random) == 0, "close /dev/urandom");

    uint32_t last = sectors - 1;
    put_le(header + 8, 0x10000, 4);
    put_le(header + 12, GPT_HEADER_SIZE, 4);
    put_le(header + 40, GPT_FIRST_USABLE, 8);
    put_le(header + 48, last - GPT_ENTRY_SECTORS - 1, 8);
    put_le(header + 80, GPT_ENTRY_COUNT, 4);
    put_le(header + 84, GPT_ENTRY_SIZE, 4);
    put_le(header + 88, crc32(entries, sizeof(entries)), 4);

    for (int backup = 0; backup < 2; ++backup) {
        uint32_t current_header = backup ? last : 1;
        uint32_t entry_lba = backup ? last - GPT_ENTRY_SECTORS : 2;
        put_le(header + 16, 0, 4);
        put_le(header + 24, current_header, 8);
        put_le(header + 32, backup ? 1 : last, 8);
        put_le(header + 72, entry_lba, 8);
        put_le(header + 16, crc32(header, GPT_HEADER_SIZE), 4);
        write_at(image, entry_lba, 0, entries, sizeof(entries));
        write_at(image, current_header, 0, header, sizeof(header));
    }
}

static uint32_t clear_boot_code(FILE *image, uint32_t start, uint32_t fat_bits, uint32_t limit) {
    uint8_t sector[SECTOR_SIZE];
    require(fseeko(image, (off_t)start * SECTOR_SIZE, SEEK_SET) == 0, "seek FAT boot sector");
    if (fread(sector, 1, sizeof(sector), image) != sizeof(sector) ||
        sector[510] != 0x55 || sector[511] != 0xAA)
        fail("mkfs.fat did not write a valid boot sector");

    uint32_t volume = get_le(sector + 19, 2);
    if (!volume)
        volume = get_le(sector + 32, 4);
    if (!volume || volume > limit)
        fail("FAT volume exceeds its reserved space");

    uint8_t zeros[SECTOR_SIZE] = {0};
    unsigned code_start = fat_bits == 32 ? 90 : 62;
    if (fat_bits == 32) {
        uint32_t backup = get_le(sector + 50, 2);
        uint32_t reserved = get_le(sector + 14, 2);
        if (backup && backup != 0xFFFF) {
            if (backup >= reserved || backup >= volume)
                fail("FAT backup boot sector exceeds its reserved space");
            write_at(image, start + backup, code_start, zeros, 510 - code_start);
        }
    }
    write_at(image, start, code_start, zeros, 510 - code_start);
    return volume;
}

static void run_mkfs(const char *mkfs, const char *path, uint32_t fat_bits, uint32_t start) {
    char offset[32];
    snprintf(offset, sizeof(offset), "--offset=%lu", (unsigned long)start);
    pid_t child = fork();
    require(child >= 0, "fork mkfs.fat");
    if (child == 0) {
        execlp(mkfs, mkfs, "-F", fat_bits == 32 ? "32" : "16", "--mbr=n", offset, path,
               (char *)NULL);
        perror("exec mkfs.fat");
        _exit(EXIT_FAILURE);
    }
    int status;
    pid_t waited;
    do {
        waited = waitpid(child, &status, 0);
    } while (waited < 0 && errno == EINTR);
    require(waited == child, "wait for mkfs.fat");
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
        fail("mkfs.fat failed");
}

int main(int argc, char **argv) {
    if ((argc != 5 && argc != 7 && argc != 9) ||
        (argc >= 7 && strcmp(argv[5], "--partition-start")) ||
        (argc == 9 && strcmp(argv[7], "--root-image")))
        fail("usage: format_disk MKFS IMAGE FAT_BITS SIZE_MIB [--partition-start LBA [--root-image FILE]]");

    const char *path = argv[2];
    uint32_t fat_bits = number(argv[3]);
    uint32_t size_mib = number(argv[4]);
    uint32_t start = argc >= 7 ? number(argv[6]) : 0;
    if ((fat_bits != 16 && fat_bits != 32) || !size_mib || size_mib > UINT32_MAX / SECTORS_PER_MIB)
        fail("invalid FAT type or image size");
    uint32_t sectors = size_mib * SECTORS_PER_MIB;
    uint32_t end = sectors - 1;
    if (start) {
        end -= 1 + GPT_ENTRY_SECTORS;
        if (start < GPT_FIRST_USABLE || start >= end)
            fail("partition start is outside the GPT usable area");
    }

    FILE *root = NULL;
    uint32_t root_start = 0, root_size = 0;
    if (argc == 9) {
        root = fopen(argv[8], "rb");
        require(root != NULL, "open root image");
        require(fseeko(root, 0, SEEK_END) == 0, "seek root image");
        off_t bytes = ftello(root);
        if (!start || bytes <= 0 || bytes % SECTOR_SIZE || bytes / SECTOR_SIZE >= end - start)
            fail("invalid root image size");
        root_size = (uint32_t)(bytes / SECTOR_SIZE);
        root_start = (end + 1 - root_size) / SECTORS_PER_MIB * SECTORS_PER_MIB;
        if (root_start <= start)
            fail("no room for the boot partition");
        end = root_start - 1;
        require(fseeko(root, 0, SEEK_SET) == 0, "rewind root image");
    }

    uint32_t volume = (end - start + 1) & ~1u;
    // A split image is always assembled at a fresh staging path. Exclusive
    // creation also rejects aliases of the input before anything is truncated.
    FILE *image = fopen(path, root ? "wbx" : "wb");
    require(image != NULL, "create image");
    require(ftruncate(fileno(image), (off_t)(start + volume) * SECTOR_SIZE) == 0, "size FAT image");
    require(fclose(image) == 0, "close image");

    run_mkfs(argv[1], path, fat_bits, start);

    image = fopen(path, "r+b");
    require(image != NULL, "open image");
    volume = clear_boot_code(image, start, fat_bits, volume);
    if (start) {
        require(fflush(image) == 0, "flush FAT sector");
        require(ftruncate(fileno(image), (off_t)sectors * SECTOR_SIZE) == 0, "size GPT image");
        if (root) {
            uint8_t buf[64 * 1024];
            for (uint32_t copied = 0; copied < root_size;) {
                uint32_t count = root_size - copied;
                if (count > sizeof(buf) / SECTOR_SIZE)
                    count = sizeof(buf) / SECTOR_SIZE;
                if (fread(buf, SECTOR_SIZE, count, root) != count)
                    fail("short read from root image");
                write_at(image, root_start + copied, 0, buf, count * SECTOR_SIZE);
                copied += count;
            }
            require(fclose(root) == 0, "close root image");
        }
        write_gpt(image, sectors, start, volume, root_start, root_size);
    }
    require(fclose(image) == 0, "close image");
    return 0;
}
