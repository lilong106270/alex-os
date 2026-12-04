/* aml_walker.h -- AML namespace minimal walker (touchpad P0,
 * merged into the kernel tree 2026-11-27, touchpad-impl batch).
 *
 * Standalone: depends only on <stdint.h>/<stddef.h>. Finds a touchpad
 * Device (ATMLxxxx, fallback ELANxxxx / PNP0C50) in one AML table,
 * determines its parent I2C controller Device from AML topology, and
 * statically parses both _CRS resource templates (I2CSerialBus slave
 * address/speed, GpioInt pin, controller Memory32 MMIO).
 *
 * Design: see design.md in this directory. The walker never evaluates
 * methods and never guesses object lengths: an unrecognized term-level
 * opcode aborts the walk with an error code + byte offset.
 */
#ifndef AML_WALKER_H
#define AML_WALKER_H

#include "types.h"

#define AML_PATH_MAX   128
#define AML_HID_MAX    16

enum {
    AML_OK = 0,
    AML_ERR_ARG = 1,     /* null pointer / table shorter than SDT header */
    AML_ERR_PKGLEN = 2,  /* package length out of bounds or zero */
    AML_ERR_NAME = 3,    /* malformed NameString */
    AML_ERR_OPCODE = 4,  /* unrecognized term-level opcode (see err_off/err_op) */
    AML_ERR_DATAOBJ = 5, /* Name value / TermArg not skippable */
    AML_ERR_CRS = 6,     /* resource descriptor length out of bounds */
    AML_ERR_DEPTH = 7    /* nesting deeper than AML_MAX_DEPTH */
};

enum { AML_MATCH_NONE = 0, AML_MATCH_HID = 1, AML_MATCH_CID = 2 };
enum { AML_KIND_NONE = 0, AML_KIND_ATML = 1, AML_KIND_ELAN = 2, AML_KIND_PNP0C50 = 3 };

typedef struct {
    int      found;              /* touchpad located (valid only when err==AML_OK) */
    char     hid[AML_HID_MAX];   /* matched _HID/_CID text */
    int      matched_by;         /* AML_MATCH_HID / AML_MATCH_CID */
    int      match_kind;         /* AML_KIND_* */
    char     dev_path[AML_PATH_MAX];
    char     parent_path[AML_PATH_MAX];
    char     parent_hid[AML_HID_MAX]; /* "" if parent record not captured */
    int      parent_is_scope;    /* parent was a Scope, not a Device */
    /* touchpad _CRS */
    int      has_i2c;
    u16 i2c_addr;
    u32 i2c_speed;
    int      i2c_10bit;
    int      has_gpio;
    u16 gpio_pin;           /* first GpioInt pin */
    u16 gpio_flags;         /* GpioInt interrupt/IO flags word, raw */
    int      crs_is_method;      /* _CRS is a Method: not statically parsed */
    /* parent controller _CRS */
    int      has_mmio;
    u32 mmio_base;
    u32 mmio_len;
    /* diagnostics */
    u32 devices_seen;
    u32 names_seen;
    u32 pkgs_skipped;
    u32 crs_desc_other;     /* resource descriptors skipped by type */
    int      err;                /* AML_OK or AML_ERR_* */
    u32 err_off;            /* byte offset of the offending object */
    u8  err_op, err_op2;    /* opcode bytes at err_off (op2: ext opcode) */
} aml_tp_result_t;

/* Walk one AML table (full bytes including the 36-byte SDT header).
 * Returns out->err (AML_OK on success). On error, other fields are
 * diagnostic only and must not be trusted. */
int aml_find_touchpad(const u8 *aml, u32 len, aml_tp_result_t *out);

#endif /* AML_WALKER_H */
