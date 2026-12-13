#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include "block.h"
#include "fat32.h"

static uint8_t *disk;
static size_t disk_sectors;
void serial_print(const char *s) { (void)s; }

static uint16_t le16(uint8_t *p, uint16_t v) { p[0]=v; p[1]=v>>8; return v; }
static void le32w(uint8_t *p, uint32_t v) { p[0]=v; p[1]=v>>8; p[2]=v>>16; p[3]=v>>24; }
static int read_disk(void *ctx, uint64_t lba, uint32_t count, void *buf) {
    (void)ctx;
    if (lba > disk_sectors || count > disk_sectors-lba) return -1;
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
    uint8_t *root=disk+(size_t)(start+data_first)*512;
    memcpy(root,"HELLO   TXT",11); root[11]=0x20; le16(root+26,3); le32w(root+28,12);
    uint8_t *contents=disk+(size_t)(start+data_first+1)*512;
    memcpy(contents,"Hello LukaUTE",12);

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
    if(!fat32_is_directory("/mnt/usb")) { puts("root dir failed"); return 6; }
    if(fat32_list("/mnt/usb",listed)!=0) { puts("list failed"); return 7; }
    char file[32]={0}; size_t n=0;
    if(fat32_read_file("/mnt/usb/hello.txt",file,sizeof(file),&n)!=0 || n!=12 || memcmp(file,"Hello LukaUTE",12)) { puts("file read failed"); return 8; }
    uint64_t size=0;
    if(fat32_get_file_size("/mnt/usb/HELLO.TXT",&size)!=0 || size!=12) { puts("size failed"); return 9; }
    puts("FAT32 host test passed");
    free(disk);
    return 0;
}
