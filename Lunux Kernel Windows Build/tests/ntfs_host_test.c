#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include "block.h"
#include "ntfs.h"

static uint8_t *disk;
static size_t disk_sectors;
void serial_print(const char *s) { (void)s; }

static void wr16(uint8_t *p, uint16_t v) { p[0]=(uint8_t)v; p[1]=(uint8_t)(v>>8); }
static void wr32(uint8_t *p, uint32_t v) { for (unsigned i=0;i<4;i++) p[i]=(uint8_t)(v>>(i*8)); }
static void wr64(uint8_t *p, uint64_t v) { wr32(p,(uint32_t)v); wr32(p+4,(uint32_t)(v>>32)); }

static int disk_read(void *ctx, uint64_t lba, uint32_t count, void *buffer)
{
    (void)ctx;
    if (!buffer || lba > disk_sectors || count > disk_sectors - lba) return -1;
    memcpy(buffer, disk + (size_t)lba * 512U, (size_t)count * 512U);
    return 0;
}

static void finish_record(uint8_t *r, uint16_t flags, uint32_t used)
{
    wr32(r, 0x454C4946U); /* FILE */
    wr16(r+4, 0x30); wr16(r+6, 3);
    wr16(r+0x30, 0xA55A);
    wr16(r+0x32, 0x1111); wr16(r+0x34, 0x2222);
    wr16(r+20, 0x38); wr16(r+22, flags); wr32(r+24, used); wr32(r+28, 1024);
    wr16(r+0x1C, 0);
    wr16(r+510, 0xA55A); wr16(r+1022, 0xA55A);
}

static uint32_t make_attr_name(uint8_t *a, const char *name)
{
    size_t n = strlen(name);
    a[9] = (uint8_t)n; wr16(a+10, 24);
    for (size_t i=0;i<n;i++) wr16(a+24+i*2,(uint8_t)name[i]);
    return (uint32_t)(24+n*2);
}

static void build_mft_record0(uint8_t *r)
{
    memset(r,0,1024);
    uint8_t *a=r+0x38;
    wr32(a,0x80); wr32(a+4,72); a[8]=1; wr16(a+12,0);
    wr64(a+16,0); wr64(a+24,19); wr16(a+32,64);
    wr64(a+40,20U*512U); wr64(a+48,20U*512U); wr64(a+56,20U*512U);
    a[64]=0x11; a[65]=20; a[66]=4; a[67]=0;
    wr32(a+72,0xFFFFFFFFU);
    finish_record(r,1,0x38+72+4);
}

static uint32_t append_index_entry(uint8_t *e, const char *filename,
                                   uint64_t record_number, uint64_t file_size)
{
    uint32_t chars=(uint32_t)strlen(filename);
    uint32_t key_len=66U+chars*2U;
    uint32_t entry_len=16U+key_len;
    wr64(e,record_number); wr16(e+8,(uint16_t)entry_len);
    wr16(e+10,(uint16_t)key_len); wr16(e+12,0);
    uint8_t *k=e+16;
    wr64(k,5); wr64(k+40,file_size); wr64(k+48,file_size);
    wr32(k+56,0x80); k[64]=(uint8_t)chars; k[65]=1;
    for(uint32_t i=0;i<chars;i++) wr16(k+66+i*2,(uint8_t)filename[i]);
    return entry_len;
}

static void build_root_record(uint8_t *r)
{
    memset(r,0,1024);
    uint8_t *a=r+0x38;
    wr32(a,0x90);
    uint32_t name_end=make_attr_name(a,"$I30");
    uint32_t value_off=(name_end+7U)&~7U;
    uint32_t entry_bytes=(16U+66U+9U*2U) + (16U+66U+7U*2U);
    uint32_t value_len=16U+16U+entry_bytes+16U;
    uint32_t attr_len=(value_off+value_len+7U)&~7U;
    wr32(a+4,attr_len); a[8]=0;
    wr32(a+16,value_len); wr16(a+20,(uint16_t)value_off);
    uint8_t *v=a+value_off;
    wr32(v,0x30); wr32(v+4,1); wr32(v+8,4096); v[12]=8;
    wr32(v+16,16); wr32(v+20,entry_bytes+16); wr32(v+24,entry_bytes+16); wr32(v+28,0);
    uint8_t *e=v+32;
    e += append_index_entry(e,"HELLO.TXT",6,12);
    e += append_index_entry(e,"BIG.BIN",7,1024);
    wr16(e+8,16); wr16(e+10,0); wr16(e+12,2);
    wr32(a+attr_len,0xFFFFFFFFU);
    finish_record(r,3,0x38+attr_len+4);
}

static void build_file_record(uint8_t *r)
{
    memset(r,0,1024);
    uint8_t *a=r+0x38;
    const char *text="Hello NTFS!\n";
    size_t len=strlen(text);
    wr32(a,0x80); wr32(a+4,24U+(uint32_t)len); a[8]=0;
    wr32(a+16,(uint32_t)len); wr16(a+20,24);
    memcpy(a+24,text,len);
    wr32(a+24+len,0xFFFFFFFFU);
    finish_record(r,1,0x38+24+(uint32_t)len+4);
}


static void build_large_file_record(uint8_t *r)
{
    memset(r,0,1024);
    uint8_t *a=r+0x38;
    wr32(a,0x80); wr32(a+4,72); a[8]=1;
    wr64(a+16,0); wr64(a+24,1); wr16(a+32,64);
    wr64(a+40,1024); wr64(a+48,1024); wr64(a+56,1024);
    a[64]=0x11; a[65]=2; a[66]=40; a[67]=0;
    wr32(a+72,0xFFFFFFFFU);
    finish_record(r,1,0x38+72+4);
}

static void build_volume_info_record(uint8_t *r, int dirty)
{
    memset(r,0,1024);
    uint8_t *a=r+0x38;
    wr32(a,0x70); wr32(a+4,40); a[8]=0;
    wr32(a+16,12); wr16(a+20,24);
    a[24]=3; a[25]=1; wr16(a+34,dirty ? 1U : 0U); /* NTFS 3.1 volume flags */
    wr32(a+40,0xFFFFFFFFU);
    finish_record(r,1,0x38+40+4);
}

static int listed_hello;
static int listed_big;
static void list_cb(const char *path, int is_dir)
{
    if (!is_dir && strcmp(path,"/mnt/usb/HELLO.TXT")==0) listed_hello=1;
    if (!is_dir && strcmp(path,"/mnt/usb/BIG.BIN")==0) listed_big=1;
}

int main(int argc, char **argv)
{
    const size_t mbr_part_start=1;
    disk_sectors=1U+200U;
    disk=calloc(disk_sectors,512U);
    if(!disk) return 2;
    uint8_t *mbr=disk;
    mbr[446+4]=0x07; wr32(mbr+446+8,(uint32_t)mbr_part_start); wr32(mbr+446+12,200);
    mbr[510]=0x55; mbr[511]=0xAA;

    uint8_t *boot=disk+mbr_part_start*512U;
    memcpy(boot+3,"NTFS    ",8); wr16(boot+11,512); boot[13]=1;
    wr64(boot+40,200); wr64(boot+48,4); wr64(boot+56,8);
    boot[64]=(uint8_t)-10; boot[68]=(uint8_t)-12;
    boot[510]=0x55; boot[511]=0xAA;

    /* $MFT starts at volume LCN 4, with 20 contiguous clusters. */
    uint8_t *mft0=disk+(mbr_part_start+4U)*512U;
    build_mft_record0(mft0);
    uint8_t *root=disk+(mbr_part_start+14U)*512U; /* record 5: 5 * 1024 */
    build_root_record(root);
    uint8_t *file=disk+(mbr_part_start+16U)*512U; /* record 6 */
    build_file_record(file);
    uint8_t *large=disk+(mbr_part_start+18U)*512U; /* MFT record 7 */
    build_large_file_record(large);
    uint8_t *volume_info=disk+(mbr_part_start+10U)*512U; /* MFT record 3 */
    build_volume_info_record(volume_info, argc > 1 && strcmp(argv[1], "dirty") == 0);
    memset(disk+(mbr_part_start+40U)*512U,'A',512U);
    memset(disk+(mbr_part_start+41U)*512U,'B',512U);

    block_init();
    block_device_t dev={0}; strcpy(dev.name,"sda"); dev.sector_count=disk_sectors;
    dev.sector_size=512; dev.read=disk_read; dev.present=1;
    int di=block_register_device(&dev);
    if(di<0 || block_scan_partitions((unsigned)di)!=1) { puts("partition scan failed"); return 3; }
    block_partition_t *part=block_find_partition("sda1");
    if (!part) { puts("NTFS partition missing"); return 4; }
    if (argc > 1 && strcmp(argv[1], "dirty") == 0) {
        if (ntfs_mount(part,"/mnt/usb") == 0) { puts("dirty NTFS volume was mounted"); return 14; }
        puts("NTFS dirty-volume safety test passed.");
        free(disk);
        return 0;
    }
    if(ntfs_mount(part,"/mnt/usb")!=0) { puts("NTFS mount failed"); return 4; }
    if(!ntfs_is_mounted() || !ntfs_is_directory("/mnt/usb")) { puts("NTFS root failed"); return 5; }
    listed_hello=0; listed_big=0;
    if(ntfs_list("/mnt/usb",list_cb)!=0 || !listed_hello || !listed_big) { puts("NTFS directory index failed"); return 6; }
    char content[32]={0}; size_t got=0;
    if(ntfs_read_file("/mnt/usb/hello.txt",content,sizeof(content),&got)!=0 ||
       got!=12 || memcmp(content,"Hello NTFS!\n",12)!=0) {
        puts("NTFS resident file read failed"); return 7;
    }
    uint64_t size=0;
    if(ntfs_get_file_size("/mnt/usb/HELLO.TXT",&size)!=0 || size!=12) {
        puts("NTFS file size failed"); return 8;
    }
    char range[8]={0};
    if(ntfs_read_file_range("/mnt/usb/HELLO.TXT",6,range,5,&got)!=0 ||
       got!=5 || memcmp(range,"NTFS!",5)!=0) {
        puts("NTFS range read failed"); return 9;
    }
    if(ntfs_read_file_range("/mnt/usb/HELLO.TXT",10,range,8,&got)==0) {
        puts("NTFS out-of-range read unexpectedly succeeded"); return 10;
    }
    char large_range[32]={0};
    if(ntfs_read_file_range("/mnt/usb/BIG.BIN",500,large_range,30,&got)!=0 || got!=30) {
        puts("NTFS nonresident runlist range read failed"); return 11;
    }
    for(size_t i=0;i<12;i++) if(large_range[i]!='A') { puts("NTFS first run contents failed"); return 12; }
    for(size_t i=12;i<30;i++) if(large_range[i]!='B') { puts("NTFS second run contents failed"); return 13; }
    puts("NTFS host test passed: boot sector, $MFT, fixups, $I30, resident and nonresident data.");
    free(disk);
    return 0;
}
