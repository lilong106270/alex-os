#!/usr/bin/env python3
"""Create a deterministic GPT + FAT32 UEFI boot disk (o99 slot layout).
BOOTX64.EFI is the slotboot chooser; the kernel image sits in BOTH
slots \EFI\ALEX\KA.EFI and KB.EFI with STATE cur=A. Mirrors the
guest installer (src/install.c esp_write_files) and src/slotlayout.h
exactly. For QEMU/OVMF testing and the shipped install image.
"""
import argparse, os, struct, uuid, zlib
from pathlib import Path
SECTOR=512
PART_START=2048
PART_SECTORS=262144                 # 128 MiB FAT32 ESP, > 65525 clusters
TOTAL_SECTORS=PART_START+PART_SECTORS+2048
RESERVED=32
FATS=2
SPF=2048
DATA_REL=RESERVED+FATS*SPF
# slot layout (src/slotlayout.h)
SLOTBOOT_FIRST=5
SLOTBOOT_CLUS=512
CL_ALEX=SLOTBOOT_FIRST+SLOTBOOT_CLUS          # 517
CL_KA=CL_ALEX+1                               # 518
SLOT_CLUS=(16*1024*1024)//SECTOR              # 32768 (mirrors SELFIMG_CAP in src/selfimg.h; G2 raised 8->16 MiB)
CL_KB=CL_KA+SLOT_CLUS
CL_STATE=CL_KB+SLOT_CLUS
STATE=b'ALEXOS-SLOT v1\ncur=A\npend=-\ntries=0\nboot=A\n'
STATE=STATE+b' '*(128-len(STATE))


def p16(b,o,v): struct.pack_into('<H',b,o,v)
def p32(b,o,v): struct.pack_into('<I',b,o,v)
def p64(b,o,v): struct.pack_into('<Q',b,o,v)
def fat_entry(fat, cluster, value): p32(fat, cluster*4, value)
def short_entry(name11, attr, cluster, size):
    e=bytearray(32); e[:11]=name11; e[11]=attr
    p16(e,20,(cluster>>16)&0xffff); p16(e,26,cluster&0xffff); p32(e,28,size)
    return e

def create(efi, out, slotboot=None):
    if slotboot is None: slotboot=str(Path(efi).parent/'SLOTBOOT.EFI')
    # P10: ship the image with the CA root bundle embedded + release
    # signed (tools/cabnd.py) so the installer can seed /CA.BND on the
    # target volume (src/install.c cabnd_seed). KA.EFI and KB.EFI get
    # the same producer bytes; the kernel-side runtime does not read
    # the trailer (install/efi_main diagnostics only).
    import cabnd as _cabnd
    efi=_cabnd.load_producer_image(efi)
    if not efi or len(efi)>16*1024*1024: raise SystemExit('EFI payload missing or too large')
    sb=Path(slotboot).read_bytes()
    if not sb or len(sb)>SLOTBOOT_CLUS*SECTOR: raise SystemExit('slotboot missing or too large')
    sbfc=(len(sb)+SECTOR-1)//SECTOR
    disk=bytearray(SECTOR)
    disk[446+4]=0xEE; p32(disk,446+8,1); p32(disk,446+12,min(TOTAL_SECTORS-1,0xffffffff)); disk[510:512]=b'\x55\xaa'
    part_guid=uuid.UUID('C12A7328-F81F-11D2-BA4B-00A0C93EC93B').bytes_le
    unique=uuid.UUID('41000000-0000-4000-8000-000000000410').bytes_le
    entries=bytearray(128*128)
    e=entries[:128]; e[0:16]=part_guid; e[16:32]=unique; struct.pack_into('<QQQ',e,32,PART_START,PART_START+PART_SECTORS-1,0)
    name='LongOS ESP'.encode('utf-16le'); e[56:56+len(name)]=name
    entries[:128]=e
    entry_crc=zlib.crc32(entries)&0xffffffff
    def gpt_header(current, backup, entries_lba):
        h=bytearray(SECTOR); h[:8]=b'EFI PART'; p32(h,8,0x00010000); p32(h,12,92); p64(h,24,current); p64(h,32,backup); p64(h,40,34); p64(h,48,TOTAL_SECTORS-34); h[56:72]=uuid.UUID('41000000-0000-4000-8000-000000000400').bytes_le; p64(h,72,entries_lba); p32(h,80,128); p32(h,84,128); p32(h,88,entry_crc); p32(h,16,zlib.crc32(h[:92])&0xffffffff); return h
    # Sparse output keeps the 130+ MiB disk compact on disk.
    out=Path(out); out.parent.mkdir(parents=True,exist_ok=True)
    with out.open('wb') as f:
        f.truncate(TOTAL_SECTORS*SECTOR)
        def write_lba(lba,data): f.seek(lba*SECTOR); f.write(data)
        write_lba(0,disk); write_lba(1,gpt_header(1,TOTAL_SECTORS-1,2)); write_lba(2,entries)
        backup_entries_lba=TOTAL_SECTORS-33; write_lba(backup_entries_lba,entries); write_lba(TOTAL_SECTORS-1,gpt_header(TOTAL_SECTORS-1,1,backup_entries_lba))
        boot=bytearray(SECTOR); boot[0:3]=b'\xeb\x58\x90'; boot[3:11]=b'LONGOS  '; p16(boot,11,512); boot[13]=1; p16(boot,14,RESERVED); boot[16]=FATS; p16(boot,17,0); p16(boot,19,0); boot[21]=0xf8; p16(boot,22,0); p16(boot,24,63); p16(boot,26,255); p32(boot,28,PART_START); p32(boot,32,PART_SECTORS); p32(boot,36,SPF); p16(boot,40,0); p16(boot,42,0); p32(boot,44,2); p16(boot,48,1); p16(boot,50,6); boot[64]=0x80; boot[66]=0x29; p32(boot,67,0x41000410); boot[71:82]=b'LONGOS ESP '; boot[82:90]=b'FAT32   '; boot[510:512]=b'\x55\xaa'
        total_clusters=PART_SECTORS-DATA_REL
        fsinfo=bytearray(SECTOR); p32(fsinfo,0,0x41615252); p32(fsinfo,484,0x61417272); p32(fsinfo,488,total_clusters-(CL_STATE-1)); p32(fsinfo,492,CL_STATE+1); p32(fsinfo,508,0xaa550000)
        for copy in range(FATS):
            fat=bytearray(SPF*SECTOR); fat_entry(fat,0,0x0ffffff8); fat_entry(fat,1,0xffffffff)
            for c in (2,3,4): fat_entry(fat,c,0x0fffffff)
            for c in range(SLOTBOOT_FIRST,SLOTBOOT_FIRST+sbfc): fat_entry(fat,c,(c+1 if c<SLOTBOOT_FIRST+sbfc-1 else 0x0fffffff))
            fat_entry(fat,CL_ALEX,0x0fffffff)
            for base in (CL_KA,CL_KB):
                for c in range(base,base+SLOT_CLUS): fat_entry(fat,c,(c+1 if c<base+SLOT_CLUS-1 else 0x0fffffff))
            fat_entry(fat,CL_STATE,0x0fffffff)
            write_lba(PART_START+RESERVED+copy*SPF,fat)
        write_lba(PART_START,boot); write_lba(PART_START+1,fsinfo); write_lba(PART_START+6,boot); write_lba(PART_START+7,fsinfo)
        data_lba=PART_START+DATA_REL
        def cl_lba(c): return data_lba+(c-2)
        root=bytearray(SECTOR); root[:32]=short_entry(b'EFI        ',0x10,3,0); write_lba(cl_lba(2),root)
        efi_dir=bytearray(SECTOR); efi_dir[:32]=short_entry(b'.          ',0x10,3,0); efi_dir[32:64]=short_entry(b'..         ',0x10,2,0); efi_dir[64:96]=short_entry(b'BOOT       ',0x10,4,0); efi_dir[96:128]=short_entry(b'ALEX       ',0x10,CL_ALEX,0); write_lba(cl_lba(3),efi_dir)
        boot_dir=bytearray(SECTOR); boot_dir[:32]=short_entry(b'.          ',0x10,4,0); boot_dir[32:64]=short_entry(b'..         ',0x10,3,0); boot_dir[64:96]=short_entry(b'BOOTX64 EFI',0x20,SLOTBOOT_FIRST,len(sb)); write_lba(cl_lba(4),boot_dir)
        alex_dir=bytearray(SECTOR); alex_dir[:32]=short_entry(b'.          ',0x10,CL_ALEX,0); alex_dir[32:64]=short_entry(b'..         ',0x10,3,0); alex_dir[64:96]=short_entry(b'KA      EFI',0x20,CL_KA,len(efi)); alex_dir[96:128]=short_entry(b'KB      EFI',0x20,CL_KB,len(efi)); alex_dir[128:160]=short_entry(b'STATE      ',0x20,CL_STATE,len(STATE)); write_lba(cl_lba(CL_ALEX),alex_dir)
        for n in range(sbfc): write_lba(cl_lba(SLOTBOOT_FIRST+n),sb[n*SECTOR:(n+1)*SECTOR].ljust(SECTOR,b'\0'))
        kclusters=(len(efi)+SECTOR-1)//SECTOR
        for base in (CL_KA,CL_KB):
            for n in range(kclusters): write_lba(cl_lba(base+n),efi[n*SECTOR:(n+1)*SECTOR].ljust(SECTOR,b'\0'))
        write_lba(cl_lba(CL_STATE),STATE.ljust(SECTOR,b'\0'))
    print(f'QEMU/OVMF disk image: {out} ({out.stat().st_size} bytes; sparse GPT/FAT32 ESP slot layout; kernel {len(efi)} bytes, slotboot {len(sb)} bytes)')

if __name__=='__main__':
    ap=argparse.ArgumentParser(); ap.add_argument('--efi',required=True); ap.add_argument('--out',required=True); ap.add_argument('--slotboot'); a=ap.parse_args(); create(a.efi,a.out,a.slotboot)
