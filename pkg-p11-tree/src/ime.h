#ifndef IME_H
#define IME_H
#include "types.h"
/* Resolve the longest syllable that prefixes comp (pinyin letters,
   'v' stands for ü). Fills up to max candidate codepoints starting at
   index `start` of that syllable's candidate list. Returns the count
   filled; *total receives the full candidate count for the syllable
   and *syl_len the letters it spans (both 0 when nothing matches). */
int ime_resolve(const char *comp, int start, u32 *cps, int max, int *total, int *syl_len);

/* O34: unified candidate — a whole phrase (2..4 codepoints) or a
   single char. `consume` = composition letters the pick eats (0 for
   association candidates, which hang off an empty composition). */
typedef struct { u32 cp[4]; u8 len; u8 consume; } ime_cand_t;

/* Candidate list for a live composition: PHRASE candidates first
   (phrase pinyin is a prefix of comp, longest first; phrases are
   2+ chars from phrases.h), then the syllable's single chars
   (consume = syllable length). Same windowing contract as
   ime_resolve. */
int ime_candidates(const char *comp, int start, ime_cand_t *out, int max, int *total, int *syl_len);

/* Association: phrases (2+ chars) whose FIRST codepoint is cp —
   offered right after a commit left the composition empty.
   consume is 0 in every returned candidate. */
int ime_associate(u32 cp, int start, ime_cand_t *out, int max, int *total);
#endif
