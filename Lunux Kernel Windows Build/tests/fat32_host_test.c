#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include "block.h"
#include "fat32.h"

static uint8_t *disk;
static size_t disk_sectors;
static size_t disk_read_calls;
static size_t disk_read_sectors;
void serial_print(const char *s) { (void)s; }

static uint16_t le16(uint8_t *p, uint16_t v) { p[0]=v; p[1]=v>>8; return v; }
static void le32w(uint8_t *p, uint32_t v) { p[0]=v; p[1]=v>>8; p[2]=v>>16; p[3]=v>>24; }
static int read_disk(void *ctx, uint64_t lba, uint32_t count, void *buf) {
    (void)ctx;
    if (lba > disk_sectors || count > disk_sectors-lba) return -1;
    disk_read_calls++;
    disk_read_sectors += count;
    memcpy(buf, disk + lba*512, (size_t)count*512);
    return 0;
}
static void listed(const char *p, int d) { printf("ENTRY %s %s\n", d ? "DIR" : "FILE", p); }
static int saw_sda;
static int saw_sda1;
static void listed_block(const char *p, int partition) {
    if (strcmp(p, "/dev/sda") == 0 && !partition) saw_sda = 1;
    if (strcmp(p, "/dev/sda1") == 0 && partition) saw_sda1 = 1;
}
int main(void) {
    const uint32_t start=2048, total=70000, reserved=32, fatsz=600;
    disk_sectors=(size_t)start+total;
    disk=calloc(disk_sectors,512);
    if(!disk) return 2;
    uint8_t *mbr=disk;
    mbr[446+4]=0x0C; le32w(&mbr[446+8],start); le32w(&mbr[446+12],total);
    mbr[510]=0x55; mbr[511]=0xAA;
    uint8_t *b=disk+(size_t)start*512;
    le16(b+11,512); b[13]=1; le16(b+14,reserved); b[16]=2;
    le16(b+17,0); le16(b+19,0); le16(b+22,0); le32w(b+32,total);
    le32w(b+36,fatsz); le32w(b+44,2); b[510]=0x55; b[511]=0xAA;
    uint32_t data_first=reserved+2*fatsz;
    uint8_t *fat=disk+(size_t)(start+reserved)*512;
    le32w(fat+0,0x0FFFFFF8); le32w(fat+4,0xFFFFFFFF);
    le32w(fat+8,0x0FFFFFFF); le32w(fat+12,0x0FFFFFFF);
    le32w(fat+16,5); le32w(fat+20,0x0FFFFFFF);
    uint8_t *root=disk+(size_t)(start+data_first)*512;
    memcpy(root,"HELLO   TXT",11); root[11]=0x20; le16(root+26,3); le32w(root+28,12);
    memcpy(root+32,"BIG     BIN",11); root[32+11]=0x20;
    le16(root+32+26,4); le32w(root+32+28,1024);
    uint8_t *contents=disk+(size_t)(start+data_first+1)*512;
    memcpy(contents,"Hello LukaUTE",12);
    memset(disk+(size_t)(start+data_first+2)*512, 'A', 512);
    memset(disk+(size_t)(start+data_first+3)*512, 'B', 512);

    block_init();
    block_device_t dev={0}; strcpy(dev.name,"sda"); dev.sector_count=disk_sectors;
    dev.sector_size=512; dev.read=read_disk; dev.present=1;
    int di=block_register_device(&dev);
    if(di<0 || block_scan_partitions((unsigned)di)!=1) { puts("partition scan failed"); return 3; }
    if (block_list_paths(listed_block) != 0 || !saw_sda || !saw_sda1) {
        puts("/dev device listing failed"); return 4;
    }
    block_partition_t *part=block_find_partition("sda1");
    uint8_t raw_sector[512];
    if(!part || block_read_path("/dev/sda1", 0, 1, raw_sector)!=0 ||
       raw_sector[510]!=0x55 || fat32_mount(part,"/mnt/usb")!=0) {
        puts("mount or /dev/sda1 path failed"); return 5;
    }
    /* Exclude MBR/BPB reads: measure filesystem reads only. */
    disk_read_calls = 0;
    disk_read_sectors = 0;
    if(!fat32_is_directory("/mnt/usb")) { puts("root dir failed"); return 6; }
    if(fat32_list("/mnt/usb",listed)!=0) { puts("list failed"); return 7; }
    char file[32]={0}; size_t n=0;
    if(fat32_read_file("/mnt/usb/hello.txt",file,sizeof(file),&n)!=0 || n!=12 || memcmp(file,"Hello LukaUTE",12)) { puts("file read failed"); return 8; }
    uint64_t size=0;
    if(fat32_get_file_size("/mnt/usb/HELLO.TXT",&size)!=0 || size!=12) { puts("size failed"); return 9; }
    char range[32] = {0};
    if (fat32_read_file_range("/mnt/usb/HELLO.TXT", 5, range, 7, &n) != 0 ||
        n != 7 || memcmp(range, " LukaUTE", 7)) {
        puts("small file range read failed"); return 10;
    }
    char cross[30] = {0};
    if (fat32_read_file_range("/mnt/usb/BIG.BIN", 500, cross, sizeof(cross), &n) != 0 ||
        n != sizeof(cross)) {
        puts("multi-cluster range read failed"); return 11;
    }
    for (size_t i = 0; i < 12; i++)
        if (cross[i] != 'A') { puts("first cluster range contents failed"); return 12; }
    for (size_t i = 12; i < sizeof(cross); i++)
        if (cross[i] != 'B') { puts("second cluster range contents failed"); return 13; }
    if (fat32_read_file_range("/mnt/usb/BIG.BIN", 1020, cross, 8, &n) == 0) {
        puts("out-of-range read unexpectedly succeeded"); return 14;
    }
    /* One 8-sector data window and one 8-sector FAT window should serve all
     * directory, FAT-chain and file-data reads in this test. */
    if (disk_read_calls != 2 || disk_read_sectors != 16) {
        printf("FAT32 cache unexpected: %zu reads / %zu sectors\n",
               disk_read_calls, disk_read_sectors);
        return 15;
    }
    printf("FAT32 host test passed: %zu block reads fetched %zu sectors\n",
           disk_read_calls, disk_read_sectors);
    free(disk);
    return 0;
}
