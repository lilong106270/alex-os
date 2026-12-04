#include "ramfs.h"
static struct { char name[RAMFS_NAME_MAX]; char data[RAMFS_FILE_MAX]; u64 size; bool used; } f[RAMFS_MAX_FILES];
static bool eq(const char*a,const char*b){u32 i=0;while(a&&b&&a[i]&&b[i]){char x=a[i],y=b[i];if(x>='a'&&x<='z')x-=32;if(y>='a'&&y<='z')y-=32;if(x!=y)return false;i++;}return a&&b&&a[i]==b[i];}
static void cp(char*d,const char*s,u32 n){u32 i=0;if(!d)return;while(s&&s[i]&&i+1<n){d[i]=s[i];i++;}d[i]=0;}
void ramfs_init(void){for(u32 i=0;i<RAMFS_MAX_FILES;i++){f[i].used=false;f[i].size=0;f[i].data[0]=0;}ramfs_add("README.TXT","Alex OS 4.5\r\nVFS + FD + cache + journal foundation.\r\n");ramfs_add("VERSION.TXT","Alex OS 4.5\r\nPOSIX-style file API active.\r\n");ramfs_add("LICENSE.TXT","Alex OS development build.\r\n");}
u32 ramfs_count(void){u32 n=0;for(u32 i=0;i<RAMFS_MAX_FILES;i++)if(f[i].used)n++;return n;}
static int find(const char*n){for(u32 i=0;i<RAMFS_MAX_FILES;i++)if(f[i].used&&eq(f[i].name,n))return (int)i;return -1;}
const char*ramfs_name(u32 n){u32 k=0;for(u32 i=0;i<RAMFS_MAX_FILES;i++)if(f[i].used&&k++==n)return f[i].name;return 0;}
const char*ramfs_data(u32 n){u32 k=0;for(u32 i=0;i<RAMFS_MAX_FILES;i++)if(f[i].used&&k++==n)return f[i].data;return 0;}
u64 ramfs_size(u32 n){u32 k=0;for(u32 i=0;i<RAMFS_MAX_FILES;i++)if(f[i].used&&k++==n)return f[i].size;return 0;}
bool ramfs_add(const char*n,const char*d){if(!n||!d||find(n)>=0)return false;for(u32 i=0;i<RAMFS_MAX_FILES;i++)if(!f[i].used){f[i].used=true;cp(f[i].name,n,RAMFS_NAME_MAX);cp(f[i].data,d,sizeof(f[i].data));u64 z=0;while(f[i].data[z]&&z<sizeof(f[i].data)-1)z++;f[i].size=z;return true;}return false;}
bool ramfs_write(const char*n,const char*d){int i=find(n);if(i<0)return ramfs_add(n,d);if(!d)return false;cp(f[i].data,d,sizeof(f[i].data));u64 z=0;while(f[i].data[z]&&z<sizeof(f[i].data)-1)z++;f[i].size=z;return true;}
bool ramfs_remove(const char*n){int i=find(n);if(i<0)return false;f[i].used=false;f[i].size=0;f[i].data[0]=0;return true;}
