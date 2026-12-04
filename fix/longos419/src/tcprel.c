#include "tcprel.h"

/* o206: TCP reliability pure helpers. No kernel calls, no libc:
 * byte loops only, so the same file compiles on the host for the
 * unit test and in the kernel build. */

bool tcprel_after(u32 a, u32 b){ u32 d = a - b; return d != 0 && d < 0x80000000u; }
bool tcprel_before(u32 a, u32 b){ return tcprel_after(b, a); }

u32 tcprel_rto_calc(u32 srtt8, u32 rttvar8){
    if(srtt8 == 0) return TCPREL_RTO_INIT;
    /* RTO = SRTT + max(G, 4*RTTVAR), G = 1 tick (RFC 6298 2.3).
     * srtt8/rttvar8 are in 1/8-tick units, so 4*RTTVAR = rttvar8/2. */
    u32 rto = srtt8 / 8 + (rttvar8 / 2 > 1 ? rttvar8 / 2 : 1);
    if(rto < TCPREL_RTO_MIN) rto = TCPREL_RTO_MIN;
    if(rto > TCPREL_RTO_MAX) rto = TCPREL_RTO_MAX;
    return rto;
}

void tcprel_rtt_sample(u32* srtt8, u32* rttvar8, u32 rtt){
    if(rtt == 0) rtt = 1;
    if(*srtt8 == 0){ *srtt8 = rtt * 8; *rttvar8 = rtt * 4; return; }
    u32 diff8 = (*srtt8 > rtt * 8) ? (*srtt8 - rtt * 8) : (rtt * 8 - *srtt8);
    *srtt8 = *srtt8 - *srtt8 / 8 + rtt;
    *rttvar8 = *rttvar8 - *rttvar8 / 4 + diff8 / 4;
}

int tcprel_sack_add(u32 blk[TCPREL_SACK_MAX][2], int n, u32 s, u32 e){
    if(s == e) return n;
    u32 ms = s, me = e;
    /* One pass: absorb every block that overlaps or touches the
     * (expanding) merged range, compacting the rest. */
    int w = 0;
    for(int i = 0; i < n; i++){
        u32 bs = blk[i][0], be = blk[i][1];
        if(!tcprel_after(ms, be) && !tcprel_after(bs, me)){
            if(tcprel_before(bs, ms)) ms = bs;
            if(tcprel_after(be, me)) me = be;
        } else {
            blk[w][0] = bs; blk[w][1] = be; w++;
        }
    }
    n = w;
    if(n >= TCPREL_SACK_MAX) return n;   /* table full: drop the new range */
    blk[n][0] = ms; blk[n][1] = me;
    return n + 1;
}

bool tcprel_sack_covers(const u32 blk[TCPREL_SACK_MAX][2], int n, u32 s, u32 e){
    while(tcprel_before(s, e)){
        bool hit = false;
        for(int i = 0; i < n; i++){
            u32 bs = blk[i][0], be = blk[i][1];
            if(!tcprel_after(bs, s) && tcprel_after(be, s)){ s = be; hit = true; break; }
        }
        if(!hit) return false;
    }
    return true;
}

bool tcprel_sack_in(const u32 blk[TCPREL_SACK_MAX][2], int n, u32 s, u32* end_out){
    for(int i = 0; i < n; i++){
        u32 bs = blk[i][0], be = blk[i][1];
        if(!tcprel_after(bs, s) && tcprel_after(be, s)){ *end_out = be; return true; }
    }
    return false;
}

int tcprel_ooo_count(const tcprel_ooo_t* runs){
    int n = 0;
    for(int i = 0; i < TCPREL_OOO_RUNS; i++) if(runs[i].len) n++;
    return n;
}

static void ooo_copy(u8* dst, const u8* src, u32 n){
    for(u32 i = 0; i < n; i++) dst[i] = src[i];
}

/* Merge run j into run i when they touch (i's end == j's start, or
 * j's end == i's start). Frees run j. Returns true if merged. */
static bool ooo_try_merge_one(tcprel_ooo_t* runs, u8 (*data)[TCPREL_OOO_CAP], int i, int j){
    u32 is = runs[i].seq, ie = is + runs[i].len;
    u32 js = runs[j].seq, je = js + runs[j].len;
    if(ie == js){
        if(runs[i].len + runs[j].len > TCPREL_OOO_CAP) return false;
        ooo_copy(data[i] + runs[i].len, data[j], runs[j].len);
        runs[i].len += runs[j].len;
    } else if(je == is){
        if(runs[i].len + runs[j].len > TCPREL_OOO_CAP) return false;
        u32 jl = runs[j].len;
        for(u32 k = runs[i].len; k > 0; k--) data[i][k + jl - 1] = data[i][k - 1];
        ooo_copy(data[i], data[j], jl);
        runs[i].seq = js; runs[i].len += jl;
    } else return false;
    runs[j].seq = 0; runs[j].len = 0;
    return true;
}

static int ooo_try_merge(tcprel_ooo_t* runs, u8 (*data)[TCPREL_OOO_CAP], int i){
    for(;;){
        bool merged = false;
        for(int j = 0; j < TCPREL_OOO_RUNS; j++){
            if(j != i && runs[j].len && ooo_try_merge_one(runs, data, i, j)){ merged = true; break; }
        }
        if(!merged) return tcprel_ooo_count(runs);
    }
}

int tcprel_ooo_add(tcprel_ooo_t* runs, u8 (*data)[TCPREL_OOO_CAP], u32 seq, const u8* pay, u32 len){
    if(len == 0 || len > TCPREL_OOO_CAP) return -1;
    for(int i = 0; i < TCPREL_OOO_RUNS; i++){
        if(!runs[i].len) continue;
        u32 rs = runs[i].seq, re = rs + runs[i].len;
        if(seq == re){
            /* append */
            if(runs[i].len + len > TCPREL_OOO_CAP) return -1;
            ooo_copy(data[i] + runs[i].len, pay, len);
            runs[i].len += len;
            return ooo_try_merge(runs, data, i);
        }
        if(seq + len == rs){
            /* prepend */
            if(runs[i].len + len > TCPREL_OOO_CAP) return -1;
            for(u32 k = runs[i].len; k > 0; k--) data[i][k + len - 1] = data[i][k - 1];
            ooo_copy(data[i], pay, len);
            runs[i].seq = seq; runs[i].len += len;
            return ooo_try_merge(runs, data, i);
        }
        if(!tcprel_after(seq, re) && !tcprel_after(rs, seq + len)){
            /* overlap: merge the union into this run */
            u32 re0 = re;
            u32 us = tcprel_before(seq, rs) ? seq : rs;
            u32 ue = tcprel_after(seq + len, re0) ? seq + len : re0;
            if(ue - us > TCPREL_OOO_CAP) return -1;
            u32 curlen = runs[i].len;
            if(tcprel_before(seq, rs)){
                u32 head = rs - seq;
                for(u32 k = curlen; k > 0; k--) data[i][k + head - 1] = data[i][k - 1];
                ooo_copy(data[i], pay, head);
                runs[i].seq = seq;
                curlen += head;
            }
            if(tcprel_after(seq + len, re0)){
                u32 tail = seq + len - re0;
                ooo_copy(data[i] + curlen, pay + (re0 - seq), tail);
                curlen += tail;
            }
            runs[i].len = ue - us;
            return ooo_try_merge(runs, data, i);
        }
    }
    /* No run matched: start a new one in a free slot. */
    for(int i = 0; i < TCPREL_OOO_RUNS; i++){
        if(runs[i].len) continue;
        ooo_copy(data[i], pay, len);
        runs[i].seq = seq; runs[i].len = len;
        return tcprel_ooo_count(runs);
    }
    return -1;
}
