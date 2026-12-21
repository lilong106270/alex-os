#include "igc.h"
#ifndef IGC_HOST_TEST
#include "pci.h"
#include "net.h"
#include "serial.h"
#include "memory.h"
#endif
/* I225/I226 register map (public datasheet) */
#define R_CTRL 0x0000
#define R_STATUS 0x0008
#define R_ICR 0x00C0
#define R_IMS 0x00D0
#define R_IMC 0x00D8
#define R_RCTL 0x0100
#define R_TCTL 0x0400
#define R_RAL0 0x5400
#define R_RAH0 0x5404
#define R_RDBAL0 0xC000
#define R_RDBAH0 0xC004
#define R_RDLEN0 0xC008
#define R_RDH0 0xC010
#define R_RDT0 0xC018
#define R_RXDCTL0 0xC028
#define R_TDBAL0 0xE000
#define R_TDBAH0 0xE004
#define R_TDLEN0 0xE008
#define R_TDH0 0xE010
#define R_TDT0 0xE018
#define R_TXDCTL0 0xE028

bool igc_id_match(u16 vendor, u16 device) {
    if (vendor != 0x8086) return false;
    switch (device) {
    case 0x15F2: case 0x15F3:              /* I225-V / I225-LM */
    case 0x125B: case 0x125C: case 0x125D: /* I226-V/LM/K */
    case 0x125E: case 0x125F: case 0x1260: /* I226-IT etc */
    case 0x0D9F: case 0x5502: case 0x5503: /* I225/I226 variants */
        return true;
    }
    return false;
}
/* advanced TX descriptor: cmd_type_len = len | DTYP adv(3<<20) |
 * DEXT(1<<29) | EOP(1<<24) | IFCS(1<<25) | RS(1<<27) */
u32 igc_tx_desc_cmd(u32 len, bool eop) {
    return (len & 0xFFFFu) | (3u << 20) | (1u << 29) | (1u << 25) | (1u << 27) | (eop ? (1u << 24) : 0);
}
u32 igc_rx_desc_len(u32 status_len) { return (status_len >> 16) & 0xFFFFu; }
bool igc_rx_desc_done(u32 status_len) { return (status_len & 1u) != 0; } /* DD */

#ifndef IGC_HOST_TEST
#define RING_N 32
#define BUF_SZ 2048
typedef struct { volatile u64 addr; volatile u32 cmd_len; volatile u32 olinfo; } txd_t;
typedef struct { volatile u64 addr; volatile u32 rss; volatile u32 status_len; } rxd_t;
typedef struct {
    volatile u8 *mmio; txd_t *tx; rxd_t *rx;
    u8 *tx_buf[RING_N], *rx_buf[RING_N];
    u32 tx_next, rx_next; u8 mac[6]; bool ready;
} igc_t;
static igc_t cards[IGC_MAX]; static u32 card_n; static u32 igc_magic;
static u32 r32(igc_t*c,u32 o){return *(volatile u32*)(c->mmio+o);}
static void w32(igc_t*c,u32 o,u32 v){*(volatile u32*)(c->mmio+o)=v;}

static bool card_tx(igc_t*c,const u8*f,u32 len){
    if(!c->ready||len<14||len>1518)return false;
    u32 i=c->tx_next;
    for(u32 k=0;k<len;k++)c->tx_buf[i][k]=f[k];
    c->tx[i].addr=(u64)(uptr)c->tx_buf[i];
    c->tx[i].olinfo=(u32)len<<14;         /* PAYLEN */
    __asm__ volatile("mfence":::"memory");
    c->tx[i].cmd_len=igc_tx_desc_cmd(len,true);
    c->tx_next=(i+1)%RING_N;
    w32(c,R_TDT0,c->tx_next);
    return true;
}
static void card_rx(igc_t*c){
    if(!c->ready)return;
    for(u32 n=0;n<RING_N;n++){
        u32 i=c->rx_next;
        if(!igc_rx_desc_done(c->rx[i].status_len))break;
        u32 len=igc_rx_desc_len(c->rx[i].status_len);
        if(len>=14&&len<=BUF_SZ)netdev_rx_deliver(c->rx_buf[i],len>4?len-4:len);
        c->rx[i].status_len=0;
        c->rx_next=(i+1)%RING_N;
        w32(c,R_RDT0,(c->rx_next+RING_N-1)%RING_N);
    }
    (void)r32(c,R_ICR);
}
#define TRAMP(n) static bool tx_##n(const u8*f,u32 l){return card_tx(&cards[n],f,l);} \
                 static void rx_##n(void){card_rx(&cards[n]);}
TRAMP(0) TRAMP(1)
static bool (*const tx_fns[IGC_MAX])(const u8*,u32)={tx_0,tx_1};
static void (*const rx_fns[IGC_MAX])(void)={rx_0,rx_1};

static bool card_init(igc_t*c,const pci_device_t*dv){
    u64 bar=dv->bars[0];
    if(!bar||dv->bar_is_io[0])return false;
    u16 cmd=pci_read16(dv->bus,dv->dev,dv->func,0x04);
    pci_write16(dv->bus,dv->dev,dv->func,0x04,(u16)(cmd|0x6));
    c->mmio=(volatile u8*)(uptr)(bar&~0xFULL);
    w32(c,R_IMC,0xFFFFFFFFu);
    w32(c,R_CTRL,r32(c,R_CTRL)|(1u<<26));        /* RST */
    for(u32 t=0;t<100000&&(r32(c,R_CTRL)&(1u<<26));t++)__asm__ volatile("pause");
    w32(c,R_IMC,0xFFFFFFFFu); (void)r32(c,R_ICR);
    u32 ral=r32(c,R_RAL0), rah=r32(c,R_RAH0);
    c->mac[0]=ral;c->mac[1]=ral>>8;c->mac[2]=ral>>16;c->mac[3]=ral>>24;
    c->mac[4]=rah;c->mac[5]=rah>>8;
    if(!(rah&(1u<<31)))return false;              /* RAH AV */
    u64 txr=pmm_alloc_frames(1),rxr=pmm_alloc_frames(1);
    if(!txr||!rxr)return false;
    c->tx=(txd_t*)(uptr)txr; c->rx=(rxd_t*)(uptr)rxr;
    for(u32 i=0;i<RING_N;i++){
        u64 tb=pmm_alloc_frames(1),rb=pmm_alloc_frames(1);
        if(!tb||!rb)return false;
        c->tx_buf[i]=(u8*)(uptr)tb; c->rx_buf[i]=(u8*)(uptr)rb;
        c->tx[i].cmd_len=0; c->tx[i].olinfo=0;
        c->rx[i].addr=rb; c->rx[i].rss=0; c->rx[i].status_len=0;
    }
    w32(c,R_RDBAL0,(u32)rxr); w32(c,R_RDBAH0,(u32)(rxr>>32));
    w32(c,R_RDLEN0,RING_N*16); w32(c,R_RDH0,0); w32(c,R_RDT0,RING_N-1);
    w32(c,R_RXDCTL0,(1u<<25));                    /* ENABLE */
    w32(c,R_TDBAL0,(u32)txr); w32(c,R_TDBAH0,(u32)(txr>>32));
    w32(c,R_TDLEN0,RING_N*16); w32(c,R_TDH0,0); w32(c,R_TDT0,0);
    w32(c,R_TXDCTL0,(1u<<25));
    w32(c,R_RCTL,(1u<<1)|(1u<<15)|(3u<<16));      /* EN|BAM|BSIZE 2048 */
    w32(c,R_TCTL,(1u<<1)|(1u<<3)|(0x40u<<4));     /* EN|PSP|CT */
    w32(c,R_CTRL,r32(c,R_CTRL)|(1u<<6));          /* SLU link up */
    c->tx_next=0;c->rx_next=0;c->ready=true;
    serial_text("[IGC] init status=");serial_hex32(r32(c,R_STATUS));
    serial_text(" (unverified on real hw)\r\n");
    return true;
}
u32 igc_init_all(void){
    if(igc_magic==0x16250001u)return card_n;
    igc_magic=0x16250001u; card_n=0;
    for(u32 i=0;i<pci_count()&&card_n<IGC_MAX;i++){
        const pci_device_t*dv=pci_device(i);
        if(!dv||!igc_id_match(dv->vendor,dv->device))continue;
        igc_t*c=&cards[card_n];
        for(u32 k=0;k<sizeof(*c);k++)((u8*)c)[k]=0;
        if(!card_init(c,dv)){serial_text("[IGC] init FAIL\r\n");continue;}
        if(netdev_register_external("Intel I225/I226",c->mac,tx_fns[card_n],rx_fns[card_n]))card_n++;
    }
    return card_n;
}
#endif
