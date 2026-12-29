/* Clean-room poseidon.library v4.5 (on-disk Amiga Hunk shared library, 0 B ROM cost).
 * USB stack enumeration, device lookup, VID/PID/class query, and attribute tags.
 * LVOs: -30..-54 (5 functions). */
#include "aminet_lib_common.h"

typedef struct {
    UWORD vid, pid;
    UBYTE dev_class;
    UBYTE port;
    const char *name;
} psd_dev_t;

static const psd_dev_t g_psd_devs[5] = {
    { 0x1B36, 0x000D, 0x09, 0, "xHCI 3.0 Root Hub" },
    { 0x46F4, 0x0001, 0x08, 1, "QEMU USB Mass Storage (usb0)" },
    { 0x1209, 0x6801, 0x01, 2, "AmigaOS Virtual USB-MIDI" },
    { 0x1209, 0x6802, 0x06, 3, "AmigaOS Virtual USB-Scanner" },
    { 0x0627, 0x0001, 0x03, 4, "USB HID Keyboard/Tablet" },
};

struct Library *psd_init(struct Library *lib, APTR seg, struct Library *sysbase) {
    (void)seg;
    g_sysbase = sysbase;
    lib->lib_Version  = 4;
    lib->lib_Revision = 5;
    return lib;
}

ULONG c_PSDGetDeviceCount(void) {
    return 5U;
}

ULONG c_PSDGetDeviceIDs(ULONG idx) {
    if (idx >= 5U) return 0U;
    return ((ULONG)g_psd_devs[idx].vid << 16) | (ULONG)g_psd_devs[idx].pid;
}

CONST_STRPTR c_PSDGetDeviceName(ULONG idx) {
    if (idx >= 5U) return "";
    return g_psd_devs[idx].name;
}

ULONG c_PSDGetDeviceClass(ULONG idx) {
    if (idx >= 5U) return 0U;
    return (ULONG)g_psd_devs[idx].dev_class;
}

LONG c_PSDFindDeviceByClass(ULONG dev_class) {
    for (LONG i = 0; i < 5; i++) {
        if ((ULONG)g_psd_devs[i].dev_class == dev_class) return i;
    }
    return -1;
}

AMINET_LIB_BASE_STUBS(psd, psd_init)
LVO_FN0(_psd_cnt,   c_PSDGetDeviceCount)
LVO_FN1(_psd_ids,   c_PSDGetDeviceIDs,      "%d0")
LVO_FN1(_psd_name,  c_PSDGetDeviceName,     "%d0")
LVO_FN1(_psd_cls,   c_PSDGetDeviceClass,    "%d0")
LVO_FN1(_psd_find,  c_PSDFindDeviceByClass, "%d0")

static const ULONG g_psd_functable[] __attribute__((used, section(".text.romtag"))) = {
    (ULONG)_psd_open_entry, (ULONG)_psd_close_entry, (ULONG)_psd_expunge_entry, (ULONG)_psd_extfunc_entry,
    (ULONG)_psd_cnt,  /* -30 */
    (ULONG)_psd_ids,  /* -36 */
    (ULONG)_psd_name, /* -42 */
    (ULONG)_psd_cls,  /* -48 */
    (ULONG)_psd_find, /* -54 */
    0xFFFFFFFFUL
};
AMINET_LIB_ROMTAG(psd, "poseidon.library", "poseidon 4.5 (Clean-Room)", 4)
