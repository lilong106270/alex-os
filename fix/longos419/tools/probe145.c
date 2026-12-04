/* probe145 - P7/o119 power-cut churn + seed verifier.
 * churn: create /seed.bin once (192KB deterministic pattern),
 * then loop: write /churn.dat (600KB - crosses direct and
 * single-indirect), ftruncate to 100KB (the ordered-truncate
 * path), extend again, every 4th round a 5MB /churn2.dat
 * (crosses into double-indirect), unlink both, print CHURN n.
 * verify: pattern-check /seed.bin, print SEED OK / SEED BAD. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>

static unsigned char pat(unsigned int seed, unsigned long i){
    return (unsigned char)((i * 31u + seed * 101u) & 0xFF);
}

static int write_pat(int fd, unsigned int seed, unsigned long off, unsigned long len){
    static unsigned char buf[65536];
    unsigned long done = 0;
    if(lseek(fd, (off_t)off, SEEK_SET) < 0) return -1;
    while(done < len){
        unsigned long n = len - done;
        if(n > sizeof buf) n = sizeof buf;
        for(unsigned long i = 0; i < n; i++) buf[i] = pat(seed, off + done + i);
        if(write(fd, buf, n) != (ssize_t)n) return -1;
        done += n;
    }
    return 0;
}

static int check_file(const char* path, unsigned int seed, unsigned long len){
    int fd = open(path, O_RDONLY);
    if(fd < 0) return -1;
    static unsigned char buf[65536];
    unsigned long off = 0;
    for(;;){
        ssize_t r = read(fd, buf, sizeof buf);
        if(r < 0){ close(fd); return -1; }
        if(r == 0) break;
        for(ssize_t i = 0; i < r; i++)
            if(buf[i] != pat(seed, off + (unsigned long)i)){ close(fd); return -2; }
        off += (unsigned long)r;
    }
    close(fd);
    return off == len ? 0 : -3;
}

int main(int argc, char** argv){
    if(argc < 2){ printf("usage: p145 churn|verify\n"); return 2; }
    if(!strcmp(argv[1], "verify")){
        int r = check_file("/seed.bin", 7, 192 * 1024);
        printf(r == 0 ? "SEED OK\n" : "SEED BAD r=%d\n", r);
        fflush(stdout);
        printf("VERIFY DONE\n");
        fflush(stdout);
        return r == 0 ? 0 : 1;
    }
    if(!strcmp(argv[1], "churn")){
        if(access("/seed.bin", F_OK) != 0){
            int fd = open("/seed.bin", O_CREAT | O_WRONLY | O_TRUNC, 0644);
            if(fd < 0){ printf("SEED CREATE FAIL\n"); return 1; }
            if(write_pat(fd, 7, 0, 192 * 1024) != 0){ printf("SEED WRITE FAIL\n"); return 1; }
            fsync(fd);
            close(fd);
        }
        printf("SEED READY\n");
        fflush(stdout);
        for(unsigned int n = 0;; n++){
            int fd = open("/churn.dat", O_CREAT | O_WRONLY | O_TRUNC, 0644);
            if(fd < 0){ printf("CHURN OPEN FAIL\n"); return 1; }
            write_pat(fd, n, 0, 600 * 1024);
            fsync(fd);
            ftruncate(fd, 100 * 1024);
            write_pat(fd, n + 50, 100 * 1024, 300 * 1024);
            fsync(fd);
            close(fd);
            if(n % 4 == 3){
                int f2 = open("/churn2.dat", O_CREAT | O_WRONLY | O_TRUNC, 0644);
                if(f2 >= 0){
                    write_pat(f2, n, 0, 5 * 1024 * 1024);
                    fsync(f2);
                    ftruncate(f2, 1024 * 1024);
                    fsync(f2);
                    close(f2);
                }
                unlink("/churn2.dat");
            }
            unlink("/churn.dat");
            printf("CHURN %u\n", n);
            fflush(stdout);
        }
    }
    return 2;
}
