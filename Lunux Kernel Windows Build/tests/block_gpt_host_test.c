#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include "block.h"

static uint8_t *disk;
static size_t sectors;
void serial_print(const char *s) { (void)s; }
static void wr32(uint8_t *p, uint32_t v) { for (unsigned i=0;i<4;i++) p[i]=(uint8_t)(v>>(i*8)); }
static void wr64(uint8_t *p, uint64_t v) { wr32(p,(uint32_t)v); wr32(p+4,(uint32_t)(v>>32)); }
static uint32_t crc32(const uint8_t *data, size_t n) {
    uint32_t crc=0xFFFFFFFFU;
    for(size_t i=0;i<n;i++) { crc^=data[i]; for(unsigned b=0;b<8;b++) crc=(crc>>1)^(0xEDB88320U & (uint32_t)-(int32_t)(crc&1U)); }
    return crc^0xFFFFFFFFU;
}
static int disk_read(void *ctx,uint64_t lba,uint32_t count,void *buf) {
    (void)ctx; if(!buf || lba>sectors || count>sectors-lba) return -1;
    memcpy(buf,disk+(size_t)lba*512U,(size_t)count*512U); return 0;
}
int main(void) {
    sectors=10000; disk=calloc(sectors,512); if(!disk) return 2;
    uint8_t *mbr=disk; mbr[446+4]=0xEE; wr32(mbr+446+8,1); wr32(mbr+446+12,(uint32_t)sectors-1); mbr[510]=0x55; mbr[511]=0xAA;
    uint8_t *entries=disk+2U*512U;
    static const uint8_t basic_guid[16]={0xA2,0xA0,0xD0,0xEB,0xE5,0xB9,0x33,0x44,0x87,0xC0,0x68,0xB6,0xB7,0x26,0x99,0xC7};
    memcpy(entries,basic_guid,16); entries[16]=1; wr64(entries+32,2048); wr64(entries+40,4095);
    uint8_t *h=disk+512U; memcpy(h,"EFI PART",8); wr32(h+8,0x00010000); wr32(h+12,92); wr64(h+24,1); wr64(h+32,sectors-1); wr64(h+40,34); wr64(h+48,sectors-34); wr64(h+72,2); wr32(h+80,4); wr32(h+84,128); wr32(h+88,crc32(entries,4U*128U)); wr32(h+16,0); wr32(h+16,crc32(h,92));
    block_init(); block_device_t dev={0}; strcpy(dev.name,"sda"); dev.sector_count=sectors; dev.sector_size=512; dev.read=disk_read; dev.present=1;
    int di=block_register_device(&dev); if(di<0) return 3;
    int found=block_scan_partitions((unsigned)di); if(found!=1) { printf("GPT scan found %d partitions\n",found); return 4; }
    block_partition_t *p=block_find_partition("sda1");
    if(!p || p->first_lba!=2048 || p->sector_count!=2048 || p->partition_type!=0x07) { puts("GPT Microsoft Basic Data partition incorrect"); return 5; }
    puts("GPT host test passed: protective MBR, CRCs and Microsoft Basic Data partition.");
    free(disk); return 0;
}
