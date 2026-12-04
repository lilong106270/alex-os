#!/usr/bin/env python3
"""Create a deterministic GPT + FAT32 UEFI boot disk containing BOOTX64.EFI.
This image is for QEMU/OVMF smoke testing only; it is not a writable test fixture.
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


def p16(b,o,v): struct.pack_into('<H',b,o,v)
def p32(b,o,v): struct.pack_into('<I',b,o,v)
def p64(b,o,v): struct.pack_into('<Q',b,o,v)
def fat_entry(fat, cluster, value): p32(fat, cluster*4, value)
def short_entry(name11, attr, cluster, size):
    e=bytearray(32); e[:11]=name11; e[11]=attr
    p16(e,20,(cluster>>16)&0xffff); p16(e,26,cluster&0xffff); p32(e,28,size)
    return e

def create(efi, out):
    efi=Path(efi).read_bytes()
    if not efi or len(efi)>8*1024*1024: raise SystemExit('EFI payload missing or too large')
    clusters=(len(efi)+SECTOR-1)//SECTOR
    first_file=5; last_file=first_file+clusters-1
    if last_file*4 >= SPF*SECTOR: raise SystemExit('EFI payload does not fit FAT')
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
        fsinfo=bytearray(SECTOR); p32(fsinfo,0,0x41615252); p32(fsinfo,484,0x61417272); p32(fsinfo,488,PART_SECTORS-DATA_REL-3-clusters); p32(fsinfo,492,last_file+1); p32(fsinfo,508,0xaa550000)
        for copy in range(FATS):
            fat=bytearray(SPF*SECTOR); fat_entry(fat,0,0x0ffffff8); fat_entry(fat,1,0xffffffff)
            for c in (2,3,4): fat_entry(fat,c,0x0fffffff)
            for c in range(first_file,last_file+1): fat_entry(fat,c,(c+1 if c<last_file else 0x0fffffff))
            write_lba(PART_START+RESERVED+copy*SPF,fat)
        write_lba(PART_START,boot); write_lba(PART_START+1,fsinfo); write_lba(PART_START+6,boot); write_lba(PART_START+7,fsinfo)
        data_lba=PART_START+DATA_REL
        def cl_lba(c): return data_lba+(c-2)
        root=bytearray(SECTOR); root[:32]=short_entry(b'EFI        ',0x10,3,0); write_lba(cl_lba(2),root)
        efi_dir=bytearray(SECTOR); efi_dir[:32]=short_entry(b'.          ',0x10,3,0); efi_dir[32:64]=short_entry(b'..         ',0x10,2,0); efi_dir[64:96]=short_entry(b'BOOT       ',0x10,4,0); write_lba(cl_lba(3),efi_dir)
        boot_dir=bytearray(SECTOR); boot_dir[:32]=short_entry(b'.          ',0x10,4,0); boot_dir[32:64]=short_entry(b'..         ',0x10,3,0); boot_dir[64:96]=short_entry(b'BOOTX64 EFI',0x20,first_file,len(efi)); write_lba(cl_lba(4),boot_dir)
        for n in range(clusters): write_lba(cl_lba(first_file+n),efi[n*SECTOR:(n+1)*SECTOR].ljust(SECTOR,b'\0'))
    print(f'QEMU/OVMF disk image: {out} ({out.stat().st_size} bytes; sparse GPT/FAT32 ESP; EFI {len(efi)} bytes)')

if __name__=='__main__':
    ap=argparse.ArgumentParser(); ap.add_argument('--efi',required=True); ap.add_argument('--out',required=True); a=ap.parse_args(); create(a.efi,a.out)
