#ifndef LONGOS_TCPREL_H
#define LONGOS_TCPREL_H
#include "types.h"

/* o206: TCP reliability pure helpers (RTO estimation, SACK scoreboard,
 * out-of-order run management). No kernel dependencies beyond types.h:
 * host-testable (see .scratch-o61/o206/tcprel_test.c). Sequence
 * comparisons are wrapped-u32 (same rule as net.c seq_after: a is
 * strictly after b iff (a-b) is small and nonzero). */

/* RTO: Jacobson SRTT/RTTVAR (RFC 6298). Ticks are 10ms (sched tick).
 * Initial 200 ticks (assessment o206 row); floor 20 ticks (200ms: TCG
 * jitter must not cause spurious retransmits); ceiling 1200 (12s). */
#define TCPREL_RTO_INIT 200u
#define TCPREL_RTO_MIN   20u
#define TCPREL_RTO_MAX 1200u
/* Delayed ACK: 40ms (4 ticks) or the 2nd in-order segment, whichever
 * comes first. Task brief value; the assessment's 50 ticks (500ms)
 * would stall the peer's stop-and-wait sender. */
#define TCPREL_DACK_TICKS 4u
/* In-flight cap for unacked data: one rxbuf (16384 B). tcp_send
 * refuses a data segment that would exceed it; the retention ring
 * is exactly this large, so it can never overflow. */
#define TCPREL_TXWIN 16384u
#define TCPREL_SACK_MAX 3
#define TCPREL_OOO_RUNS 3
#define TCPREL_OOO_CAP 4096u

bool tcprel_after(u32 a, u32 b);
bool tcprel_before(u32 a, u32 b);
/* RTO (ticks) from SRTT/RTTVAR kept in 1/8-tick units. srtt8==0
 * (no sample yet) yields TCPREL_RTO_INIT. */
u32  tcprel_rto_calc(u32 srtt8, u32 rttvar8);
/* Jacobson update for one RTT sample (ticks, >=1). First sample
 * seeds srtt=rtt, rttvar=rtt/2. */
void tcprel_rtt_sample(u32* srtt8, u32* rttvar8, u32 rtt);
/* SACK scoreboard: add [s,e) (merge overlaps/adjacent, keep at most
 * TCPREL_SACK_MAX blocks). Returns the new block count. */
int  tcprel_sack_add(u32 blk[TCPREL_SACK_MAX][2], int n, u32 s, u32 e);
/* Is [s,e) fully covered by the union of the blocks? */
bool tcprel_sack_covers(const u32 blk[TCPREL_SACK_MAX][2], int n, u32 s, u32 e);
/* Is s inside a block? If so, *end_out is that block's end. */
bool tcprel_sack_in(const u32 blk[TCPREL_SACK_MAX][2], int n, u32 s, u32* end_out);

/* Out-of-order run: one contiguous run of received-but-not-yet-
 * deliverable bytes. len==0 means a free slot. The data lives in a
 * caller-owned buffer data[i][0..len) (TCPREL_OOO_CAP each). */
typedef struct { u32 seq; u32 len; } tcprel_ooo_t;
/* Store [seq, seq+len) into the runs (merge with adjacent/overlapping
 * runs, start a new run in a free slot). Returns the active run
 * count, or -1 if the segment could not be stored (no free run, or
 * the merged run would exceed TCPREL_OOO_CAP -- the peer retransmits).
 * A fully duplicate segment returns the count unchanged. */
int  tcprel_ooo_add(tcprel_ooo_t* runs, u8 (*data)[TCPREL_OOO_CAP], u32 seq, const u8* pay, u32 len);
int  tcprel_ooo_count(const tcprel_ooo_t* runs);
#endif
