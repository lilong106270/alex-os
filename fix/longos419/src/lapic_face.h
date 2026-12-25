#ifndef LONGOS_LAPIC_FACE_H
#define LONGOS_LAPIC_FACE_H
#include "types.h"
/* s171 local-APIC claim: ID register
   base+0x20, version base+0x30 (version
   bits0-7, max LVT bits16-23), base from
   IA32_APIC_BASE MSR. apic.c drives it
   internally; claim face uncovered.
   Read-only MMIO, never writes LAPIC.
   s171 mechanism swap: acpi-altgp face
   read FF/FF in QEMU ich9 PMIO (model
   does not implement ALT_GP), rig-diag1
   archived, criterion structure kept. */
static inline u64 lapic_face_base(u64 apic_base_msr){
    return apic_base_msr & 0xFFFFF000ull;
}
static inline bool lapic_face_enabled(u64 apic_base_msr){
    return (apic_base_msr & (1ull << 11)) != 0 &&
           lapic_face_base(apic_base_msr) != 0;
}
static inline bool lapic_face_version_ok(u32 version){
    return version != 0xFFFFFFFFu &&
           (version & 0xFFu) != 0 &&
           ((version >> 16) & 0xFFu) >= 5u;
}
static inline bool lapic_face_ok(u64 apic_base_msr, u32 id, u32 version){
    return lapic_face_enabled(apic_base_msr) &&
           id != 0xFFFFFFFFu &&
           lapic_face_version_ok(version);
}
bool lapic_face_init(void);
#endif
