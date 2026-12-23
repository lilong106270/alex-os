#ifndef LONGOS_VIRTIO_IOMMU_H
#define LONGOS_VIRTIO_IOMMU_H
#include "types.h"

/* s139 virtio-iommu (PCI 1af4:1057, modern transport,
   request queue 0, event queue 1). Config: page_size_mask
   u64 @0, input_range start/end u64 @8/@16, domain_range
   start/end u32 @24/@28, probe_size u32 @32, bypass u8
   @36. Requests carry a head {type u8, reserved[3]} and
   a tail {status u8, reserved[3]}; status 0 = S_OK.
   Clean implementation from the virtio-iommu request
   layout. */
#define VIOMMU_F_INPUT_RANGE  0u
#define VIOMMU_F_DOMAIN_RANGE 1u
#define VIOMMU_F_MAP_UNMAP    2u
#define VIOMMU_F_BYPASS       3u
#define VIOMMU_F_PROBE        4u
#define VIOMMU_T_ATTACH 0x01u
#define VIOMMU_T_DETACH 0x02u
#define VIOMMU_T_MAP    0x03u
#define VIOMMU_T_UNMAP  0x04u
#define VIOMMU_T_PROBE  0x05u
#define VIOMMU_S_OK     0x00u
#define VIOMMU_MAP_F_READ  0x1u
#define VIOMMU_MAP_F_WRITE 0x2u
#define VIOMMU_CFG_PAGE_MASK 0u
#define VIOMMU_CFG_INPUT_START 8u
#define VIOMMU_CFG_INPUT_END   16u
#define VIOMMU_CFG_DOMAIN_START 24u
#define VIOMMU_CFG_DOMAIN_END   28u
#define VIOMMU_CFG_PROBE_SIZE   32u
/* Request body lengths excluding the 4-byte tail. */
#define VIOMMU_ATTACH_LEN 20u /* head+domain+endpoint+flags+rsv4 */
#define VIOMMU_DETACH_LEN 20u /* head+domain+endpoint+rsv8 */
#define VIOMMU_MAP_LEN    36u /* head+domain+virt2+phys+flags */
#define VIOMMU_UNMAP_LEN  28u /* head+domain+virt2+rsv4 */
#define VIOMMU_PROBE_HEAD_LEN 72u /* head+endpoint+rsv64 */
static inline bool viommu_id_match(u16 vendor, u16 device){
    return vendor == 0x1af4 && device == 0x1057;
}
static inline bool viommu_status_ok(u8 s){ return s == VIOMMU_S_OK; }
static inline void viommu_put32(u8 *p, u32 v){
    p[0] = (u8)v; p[1] = (u8)(v >> 8);
    p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24);
}
static inline void viommu_put64(u8 *p, u64 v){
    viommu_put32(p, (u32)v);
    viommu_put32(p + 4, (u32)(v >> 32));
}
static inline u32 viommu_get32(const u8 *p){
    return (u32)p[0] | ((u32)p[1] << 8) |
           ((u32)p[2] << 16) | ((u32)p[3] << 24);
}
/* ATTACH: head, domain, endpoint, flags, reserved[4]. */
static inline void viommu_attach_req(u8 *p, u32 domain,
                                     u32 endpoint, u32 flags){
    for(u32 i = 0; i < VIOMMU_ATTACH_LEN; i++) p[i] = 0;
    p[0] = VIOMMU_T_ATTACH;
    viommu_put32(p + 4, domain);
    viommu_put32(p + 8, endpoint);
    viommu_put32(p + 12, flags);
}
/* DETACH: head, domain, endpoint, reserved[8]. */
static inline void viommu_detach_req(u8 *p, u32 domain,
                                     u32 endpoint){
    for(u32 i = 0; i < VIOMMU_DETACH_LEN; i++) p[i] = 0;
    p[0] = VIOMMU_T_DETACH;
    viommu_put32(p + 4, domain);
    viommu_put32(p + 8, endpoint);
}
/* MAP: head, domain, virt_start, virt_end, phys_start, flags. */
static inline void viommu_map_req(u8 *p, u32 domain, u64 virt_start,
                                  u64 virt_end, u64 phys_start,
                                  u32 flags){
    for(u32 i = 0; i < VIOMMU_MAP_LEN; i++) p[i] = 0;
    p[0] = VIOMMU_T_MAP;
    viommu_put32(p + 4, domain);
    viommu_put64(p + 8, virt_start);
    viommu_put64(p + 16, virt_end);
    viommu_put64(p + 24, phys_start);
    viommu_put32(p + 32, flags);
}
/* UNMAP: head, domain, virt_start, virt_end, reserved[4]. */
static inline void viommu_unmap_req(u8 *p, u32 domain,
                                    u64 virt_start, u64 virt_end){
    for(u32 i = 0; i < VIOMMU_UNMAP_LEN; i++) p[i] = 0;
    p[0] = VIOMMU_T_UNMAP;
    viommu_put32(p + 4, domain);
    viommu_put64(p + 8, virt_start);
    viommu_put64(p + 16, virt_end);
}
/* PROBE head: head, endpoint, reserved[64]; properties
   area and tail follow as separate descriptors. */
static inline void viommu_probe_req(u8 *p, u32 endpoint){
    for(u32 i = 0; i < VIOMMU_PROBE_HEAD_LEN; i++) p[i] = 0;
    p[0] = VIOMMU_T_PROBE;
    viommu_put32(p + 4, endpoint);
}
bool virtio_iommu_init(void);
#endif
