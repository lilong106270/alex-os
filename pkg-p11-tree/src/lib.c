#include "types.h"
void*memcpy(void*d,const void*s,u64 n){u8*D=d;const u8*S=s;for(u64 i=0;i<n;i++)D[i]=S[i];return d;}
void*memset(void*d,int c,u64 n){u8*D=d;for(u64 i=0;i<n;i++)D[i]=(u8)c;return d;}
int memcmp(const void*a,const void*b,u64 n){const u8*A=a,*B=b;for(u64 i=0;i<n;i++)if(A[i]!=B[i])return A[i]-B[i];return 0;}
