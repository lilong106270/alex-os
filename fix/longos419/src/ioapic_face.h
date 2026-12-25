#ifndef LONGOS_IOAPIC_FACE_H
#define LONGOS_IOAPIC_FACE_H
#include "types.h"
/* s172 IOAPIC claim: ID reg0, version reg1
   (version bits0-7, max redirection entry
   bits16-23) via IOREGSEL/IOWIN window.
   ioapic.c routes internally; claim face
   uncovered (s171 covered LAPIC only).
   Index write selects register only;
   never writes IOAPIC data/redirection. */
static inline u32 ioapic_face_max_redir(u32 version){
    return (version >> 16) & 0xFFu;
}
static inline bool ioapic_face_version_ok(u32 version, u32 max_redir){
    return version != 0xFFFFFFFFu &&
           (version & 0xFFu) != 0 &&
           ioapic_face_max_redir(version) >= 7u &&
           ioapic_face_max_redir(version) == max_redir;
}
static inline bool ioapic_face_ok(u32 count, u64 phys, u32 id,
                                  u32 version, u32 max_redir){
    return count > 0 && phys != 0 &&
           id != 0xFFFFFFFFu &&
           ioapic_face_version_ok(version, max_redir);
}
bool ioapic_face_init(void);
#endif
