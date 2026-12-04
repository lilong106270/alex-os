#!/usr/bin/env python3
"""Create a disposable GPT/FAT32 NVMe test disk with a valid LongOS WAL superblock."""
import argparse, struct, uuid, zlib
from pathlib import Path
S=512
PART_START=2048
PART_SECTORS=131072             # 64 MiB FAT32 volume; >65,525 clusters
TOTAL=PART_START+PART_SECTORS+2048
RESERVED=32
FATS=2
SPF=1024
DATA_REL=RESERVED+FATS*SPF
WAL_START=12
WAL_SECTORS=10

def p16(b,o,v): struct.pack_into('<H',b,o,v)
def p32(b,o,v): struct.pack_into('<I',b,o,v)
def p64(b,o,v): struct.pack_into('<Q',b,o,v)
def crc(b): return zlib.crc32(b)&0xffffffff

def gpt_header(current,backup,entries_lba,entry_crc):
    h=bytearray(S);h[:8]=b'EFI PART';p32(h,8,0x10000);p32(h,12,92);p64(h,24,current);p64(h,32,backup);p64(h,40,34);p64(h,48,TOTAL-34)
    h[56:72]=uuid.UUID('41100000-0000-4000-8000-000000000411').bytes_le;p64(h,72,entries_lba);p32(h,80,128);p32(h,84,128);p32(h,88,entry_crc);p32(h,16,crc(h[:92]));return h

def create(out):
    out=Path(out);out.parent.mkdir(parents=True,exist_ok=True)
    mbr=bytearray(S);mbr[446+4]=0xEE;p32(mbr,446+8,1);p32(mbr,446+12,min(TOTAL-1,0xffffffff));mbr[510:512]=b'\x55\xaa'
    entries=bytearray(128*128);e=entries[:128];e[:16]=uuid.UUID('EBD0A0A2-B9E5-4433-87C0-68B6B72699C7').bytes_le;e[16:32]=uuid.UUID('41100000-0000-4000-8000-000000000412').bytes_le;struct.pack_into('<QQQ',e,32,PART_START,PART_START+PART_SECTORS-1,0);name='LongOS NVMe Data'.encode('utf-16le');e[56:56+len(name)]=name;entries[:128]=e
    ec=crc(entries); backup_entries=TOTAL-33
    boot=bytearray(S);boot[:3]=b'\xeb\x58\x90';boot[3:11]=b'LONGOS  ';p16(boot,11,512);boot[13]=1;p16(boot,14,RESERVED);boot[16]=FATS;p16(boot,17,0);p16(boot,19,0);boot[21]=0xf8;p16(boot,22,0);p16(boot,24,63);p16(boot,26,255);p32(boot,28,PART_START);p32(boot,32,PART_SECTORS);p32(boot,36,SPF);p16(boot,40,0);p16(boot,42,0);p32(boot,44,2);p16(boot,48,1);p16(boot,50,6);boot[64]=0x80;boot[66]=0x29;p32(boot,67,0x41100411);boot[71:82]=b'LONGOS DATA';boot[82:90]=b'FAT32   ';boot[510:512]=b'\x55\xaa'
    fsinfo=bytearray(S);p32(fsinfo,0,0x41615252);p32(fsinfo,484,0x61417272);p32(fsinfo,488,PART_SECTORS-DATA_REL-1);p32(fsinfo,492,3);p32(fsinfo,508,0xaa550000)
    wal=bytearray(S);p32(wal,0,0x314c4157);p32(wal,4,1);p64(wal,8,WAL_START);p32(wal,16,WAL_SECTORS);p32(wal,508,crc(wal[:508]))
    # Sparse image: only write metadata sectors; unallocated data reads as zero.
    with out.open('wb') as f:
        f.truncate(TOTAL*S)
        def wr(lba,data): f.seek(lba*S);f.write(data)
        wr(0,mbr);wr(1,gpt_header(1,TOTAL-1,2,ec));wr(2,entries);wr(backup_entries,entries);wr(TOTAL-1,gpt_header(TOTAL-1,1,backup_entries,ec))
        wr(PART_START,boot);wr(PART_START+1,fsinfo);wr(PART_START+6,boot);wr(PART_START+7,fsinfo);wr(PART_START+WAL_START,wal)
        fat=bytearray(SPF*S);p32(fat,0,0x0ffffff8);p32(fat,4,0xffffffff);p32(fat,8,0x0fffffff)
        wr(PART_START+RESERVED,fat);wr(PART_START+RESERVED+SPF,fat)
        root=bytearray(S);root[0]=0;wr(PART_START+DATA_REL,root)
    print(f'NVMe test disk created: {out} ({out.stat().st_size} bytes; GPT/FAT32; WAL sectors {WAL_START}-{WAL_START+WAL_SECTORS-1})')
    verify(out)

def verify(path):
    with Path(path).open('rb') as f:
        def rd(lba,n=1): f.seek(lba*S);return f.read(n*S)
        if rd(0)[510:512]!=b'\x55\xaa': raise SystemExit('VERIFY FAIL: protective MBR')
        gh=bytearray(rd(1));saved=struct.unpack_from('<I',gh,16)[0];gh[16:20]=b'\0'*4
        if gh[:8]!=b'EFI PART' or crc(gh[:92])!=saved: raise SystemExit('VERIFY FAIL: GPT header CRC')
        ents=rd(2,32)
        if crc(ents)!=struct.unpack_from('<I',rd(1),88)[0]: raise SystemExit('VERIFY FAIL: GPT entry CRC')
        b=rd(PART_START)
        if b[510:512]!=b'\x55\xaa' or struct.unpack_from('<H',b,14)[0]!=RESERVED or struct.unpack_from('<I',b,36)[0]!=SPF: raise SystemExit('VERIFY FAIL: FAT32 BPB')
        fs=struct.unpack_from('<H',b,48)[0];bk=struct.unpack_from('<H',b,50)[0]
        if WAL_START<=fs<WAL_START+WAL_SECTORS or WAL_START<=bk<WAL_START+WAL_SECTORS: raise SystemExit('VERIFY FAIL: WAL overlaps FSInfo/backup boot')
        w=rd(PART_START+WAL_START)
        if struct.unpack_from('<III',w,0)!=(0x314c4157,1,WAL_START) or struct.unpack_from('<I',w,16)[0]!=WAL_SECTORS or struct.unpack_from('<I',w,508)[0]!=crc(w[:508]): raise SystemExit('VERIFY FAIL: WAL superblock')
        f0=rd(PART_START+RESERVED,SPF);f1=rd(PART_START+RESERVED+SPF,SPF)
        if f0!=f1: raise SystemExit('VERIFY FAIL: FAT mirrors')
    print('NVMe test disk verification: PASS (GPT CRC, FAT32 BPB, reserved WAL, FAT mirrors)')
if __name__=='__main__':
    ap=argparse.ArgumentParser();ap.add_argument('--out',required=True);a=ap.parse_args();create(a.out)
