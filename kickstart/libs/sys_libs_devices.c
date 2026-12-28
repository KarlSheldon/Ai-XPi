/* Clean-room AmigaOS 3.1/3.2 Devices, Resources, System Libraries & ReAction Classes (.extrom)
 * Covers:
 *   - Device I/O: timer, clipboard, console, printer, scsi/trackdisk/ramdrive/pcblk,
 *                 serial, parallel, input, keyboard, gameport, audio, amiganet
 *   - Resources:  battclock, battmem, misc, potgo, ciaa/ciab, disk, filesysres, card
 *   - Libraries:  expansion, lowlevel, nonvolatile, realtime, translator,
 *                 colorwheel NDK ABI wrappers, and 16 OS 3.2 ReAction/BOOPSI classes
 */
#include "k68_kernel.h"
#include "intuition/classusr.h"
#include "libraries/locale.h"
#include "libraries/keymap.h"
#include "devices/ahi_api.h"
#include "devices/narrator_synth.h"
#include "rtg/rtg_api.h"
#include "k68_net.h"

/* ==================== Shared Clipboard Storage (clipboard.device + iffparse) ==================== */
#define CLIP_MAX_UNITS 4
#define CLIP_MAX_SIZE  16384U

static uint8_t *g_clip_buf[CLIP_MAX_UNITS];
static ULONG    g_clip_len[CLIP_MAX_UNITS];
static LONG     g_clip_id[CLIP_MAX_UNITS];
static void   (*g_clip_hook)(int unit, const void *data, ULONG len) = NULL;

void sys_clip_set_hook(void (*fn)(int unit, const void *data, ULONG len)) {
    g_clip_hook = fn;
}

static void clip_ensure(int unit) {
    if (unit < 0 || unit >= CLIP_MAX_UNITS) return;
    if (!g_clip_buf[unit]) {
        g_clip_buf[unit] = (uint8_t *)exec_alloc_mem(CLIP_MAX_SIZE, MEMF_PUBLIC | MEMF_CLEAR);
    }
}

ULONG sys_clip_write(int unit, ULONG offset, const void *data, ULONG len) {
    if (unit < 0 || unit >= CLIP_MAX_UNITS || !data) return 0;
    clip_ensure(unit);
    if (!g_clip_buf[unit] || offset >= CLIP_MAX_SIZE) return 0;
    ULONG n = len;
    if (offset + n > CLIP_MAX_SIZE) n = CLIP_MAX_SIZE - offset;
    k68_memcpy(g_clip_buf[unit] + offset, data, n);
    if (offset + n > g_clip_len[unit]) g_clip_len[unit] = offset + n;
    g_clip_id[unit]++;
    if (g_clip_hook && n > 0) g_clip_hook(unit, data, n);
    return n;
}

ULONG sys_clip_read(int unit, ULONG offset, void *data, ULONG len) {
    if (unit < 0 || unit >= CLIP_MAX_UNITS || !data) return 0;
    clip_ensure(unit);
    if (!g_clip_buf[unit] || offset >= g_clip_len[unit]) return 0;
    ULONG n = len;
    if (offset + n > g_clip_len[unit]) n = g_clip_len[unit] - offset;
    k68_memcpy(data, g_clip_buf[unit] + offset, n);
    return n;
}

/* ==================== timer.device LVOs (-42..-66) ==================== */
void timer_AddTime(struct k68_timeval *dest, const struct k68_timeval *src) {
    if (!dest || !src) return;
    dest->tv_secs += src->tv_secs;
    dest->tv_micro += src->tv_micro;
    if (dest->tv_micro >= 1000000U) {
        dest->tv_secs++;
        dest->tv_micro -= 1000000U;
    }
}

void timer_SubTime(struct k68_timeval *dest, const struct k68_timeval *src) {
    if (!dest || !src) return;
    if (dest->tv_micro < src->tv_micro) {
        dest->tv_secs--;
        dest->tv_micro += 1000000U;
    }
    dest->tv_micro -= src->tv_micro;
    dest->tv_secs  -= src->tv_secs;
}

LONG timer_CmpTime(const struct k68_timeval *dest, const struct k68_timeval *src) {
    if (!dest || !src) return 0;
    if (dest->tv_secs < src->tv_secs) return 1;
    if (dest->tv_secs > src->tv_secs) return -1;
    if (dest->tv_micro < src->tv_micro) return 1;
    if (dest->tv_micro > src->tv_micro) return -1;
    return 0;
}

ULONG timer_ReadEClock(struct EClockVal *dest) {
    ULONG ms = pv_r32(KPV_RTC_BASE + 0x08);
    uint64_t ticks = (uint64_t)ms * 715U;
    if (dest) {
        dest->ev_hi = (ULONG)(ticks >> 32);
        dest->ev_lo = (ULONG)(ticks & 0xFFFFFFFFU);
    }
    return 715909U; /* NTSC Amiga E-clock Hz */
}

static LONG g_timer_sec_offset = 0;

void timer_GetSysTime(struct k68_timeval *dest) {
    if (!dest) return;
    uint32_t unix_s = k68_rtc_now_sec();
    ULONG am = (unix_s > 252460800U) ? (unix_s - 252460800U) : unix_s;
    dest->tv_secs = (ULONG)((LONG)am + g_timer_sec_offset);
    dest->tv_micro = (pv_r32(KPV_RTC_BASE + 0x08) % 1000U) * 1000U;
}

/* ==================== console.device LVO (-48) ==================== */
LONG console_RawKeyConvert(APTR ie_p, STRPTR buf, LONG len, const struct KeyMap *km) {
    if (!ie_p || !buf || len <= 0) return 0;
    uint8_t *ie = (uint8_t *)ie_p;
    UWORD code = (UWORD)(((UWORD)ie[6] << 8) | ie[7]);
    UWORD qual = (UWORD)(((UWORD)ie[8] << 8) | ie[9]);
    return (LONG)MapRawKey(code, qual, buf, len, km);
}

/* ==================== NSD Query Helper (NDK 3.2R4 devices/newstyle.h) ==================== */
static LONG fill_nsd_query(struct IOStdReq *io, UWORD dev_type, UWORD sub_type, const UWORD *cmds) {
    if (!io->io_Data || io->io_Length < 16U) {
        io->io_Error = (BYTE)IOERR_BADLENGTH;
        return IOERR_BADLENGTH;
    }
    uint8_t *q = (uint8_t *)io->io_Data;
    k68_memset(q, 0, 16);
    fs_wr32be(q + 0,  0U);                               /* nsdqr_DevQueryFormat = 0 */
    fs_wr32be(q + 4,  16U);                              /* nsdqr_SizeAvailable = 16 */
    fs_wr16be(q + 8,  dev_type);                         /* nsdqr_DeviceType */
    fs_wr16be(q + 10, sub_type);                         /* nsdqr_DeviceSubType */
    fs_wr32be(q + 12, (uint32_t)(uintptr_t)cmds);        /* nsdqr_SupportedCommands */
    io->io_Actual = 16U;
    return 0;
}

static int is_64bit_blk_cmd(UWORD cmd) {
    return (cmd == TD_READ64 || cmd == TD_WRITE64 || cmd == TD_SEEK64 || cmd == TD_FORMAT64 ||
            cmd == NSCMD_TD_READ64 || cmd == NSCMD_TD_WRITE64 ||
            cmd == NSCMD_TD_SEEK64 || cmd == NSCMD_TD_FORMAT64);
}
static int is_etd_cmd(UWORD cmd) {
    /* TDF_EXTCOM is bit 15 (0x8000), while NSD64 commands are 0xC000..0xC003 (bits 15&14 set). */
    return ((cmd & 0xC000U) == 0x8000U);
}

/* ==================== Central Exec Device I/O Dispatcher ==================== */
static uint8_t g_ramdrive_buf[65536];
static uint8_t g_mfm_buf[65536];
extern ULONG card_CardChangeCount(void);
extern int hmem_rad_unit0_rw(bool is_write, uint64_t byte_off, void *buf, uint32_t len, uint32_t *out_done);
extern uint64_t hmem_rad_unit0_size(void);

typedef struct ser_unit_params {
    ULONG ctlchar;
    ULONG rbuflen;
    ULONG extflags;
    ULONG baud;
    ULONG brktime;
    UBYTE termarray[8];
    UBYTE readlen;
    UBYTE writelen;
    UBYTE stopbits;
    UBYTE serflags;
    int   inited;
} ser_unit_params_t;

typedef struct par_unit_params {
    ULONG pextflags;
    UBYTE parflags;
    UBYTE ptermarray[8];
    int   inited;
} par_unit_params_t;

static ser_unit_params_t g_ser_params[4];
static par_unit_params_t g_par_params[2];

static void ser_ensure_unit(int u) {
    if (g_ser_params[u].inited) return;
    g_ser_params[u].ctlchar  = 0x11130000U;
    g_ser_params[u].rbuflen  = 512U;
    g_ser_params[u].baud     = 9600U;
    g_ser_params[u].brktime  = 250000U;
    g_ser_params[u].readlen  = 8U;
    g_ser_params[u].writelen = 8U;
    g_ser_params[u].stopbits = 1U;
    g_ser_params[u].serflags = 0U;
    g_ser_params[u].inited   = 1;
}

static void write_geometry(uint8_t *g, uint32_t sec_sz, uint32_t tot_sec,
                           uint32_t cyls, uint32_t heads, uint32_t spt,
                           uint8_t dev_type, uint8_t flags) {
    k68_memset(g, 0, 32);
    fs_wr32be(g + 0,  sec_sz);       /* dg_SectorSize */
    fs_wr32be(g + 4,  tot_sec);      /* dg_TotalSectors */
    fs_wr32be(g + 8,  cyls);         /* dg_Cylinders */
    fs_wr32be(g + 12, heads * spt);  /* dg_CylSectors */
    fs_wr32be(g + 16, heads);        /* dg_Heads */
    fs_wr32be(g + 20, spt);          /* dg_TrackSectors */
    fs_wr32be(g + 24, MEMF_PUBLIC);  /* dg_BufMemType */
    g[28] = dev_type;                /* dg_DeviceType (0=DG_DIRECT_ACCESS, 5=DG_CDROM) */
    g[29] = flags;                   /* dg_Flags (1=DGF_REMOVABLE) */
}

LONG sys_dev_dispatch(const char *devName, struct IORequest *ior) {
    if (!devName || !ior) return IOERR_OPENFAIL;
    ior->io_Error = 0;

    if (k68_stricmp(devName, "timer.device") == 0) {
        struct timerequest *tr = (struct timerequest *)ior;
        UWORD cmd = ior->io_Command;
        if (cmd == TR_GETSYSTIME) {
            timer_GetSysTime(&tr->tr_time);
            return 0;
        } else if (cmd == TR_SETSYSTIME) {
            uint32_t unix_s = k68_rtc_now_sec();
            ULONG am = (unix_s > 252460800U) ? (unix_s - 252460800U) : unix_s;
            g_timer_sec_offset = (LONG)(tr->tr_time.tv_secs - am);
            return 0;
        } else if (cmd == TR_ADDREQUEST) {
            uint32_t ms = tr->tr_time.tv_secs * 1000U + tr->tr_time.tv_micro / 1000U;
            if (ms > 2000U) ms = 2000U;
            uint32_t st = pv_r32(KPV_RTC_BASE + 0x08);
            while ((pv_r32(KPV_RTC_BASE + 0x08) - st) < ms) { }
            return 0;
        } else if (cmd == NSCMD_DEVICEQUERY) {
            static const UWORD cmds[] = { TR_ADDREQUEST, TR_GETSYSTIME, TR_SETSYSTIME, NSCMD_DEVICEQUERY, 0 };
            return fill_nsd_query((struct IOStdReq *)ior, (UWORD)NSDEVTYPE_TIMER, 0, cmds);
        } else if (cmd == CMD_RESET || cmd == CMD_CLEAR || cmd == CMD_FLUSH || cmd == CMD_STOP || cmd == CMD_START) {
            return 0;
        }
        ior->io_Error = (BYTE)IOERR_NOCMD;
        return IOERR_NOCMD;
    }

    struct IOStdReq *io = (struct IOStdReq *)ior;
    UWORD raw_cmd = ior->io_Command;
    ULONG hi_off = is_64bit_blk_cmd(raw_cmd) ? io->io_Actual : 0U;
    if (k68_stricmp(devName, "audio.device") != 0) io->io_Actual = 0;

    if (k68_stricmp(devName, "clipboard.device") == 0) {
        static APTR g_clip_hooks[CLIP_MAX_UNITS][8];
        struct IOClipReq *cr = (struct IOClipReq *)ior;
        int unit = (int)(uintptr_t)ior->io_Unit;
        if (unit < 0 || unit >= CLIP_MAX_UNITS) unit = 0;
        switch (raw_cmd) {
            case CMD_WRITE:
                io->io_Actual = sys_clip_write(unit, io->io_Offset, io->io_Data, io->io_Length);
                io->io_Offset += io->io_Actual;
                cr->io_ClipID = g_clip_id[unit];
                return 0;
            case CMD_READ:
                io->io_Actual = sys_clip_read(unit, io->io_Offset, io->io_Data, io->io_Length);
                io->io_Offset += io->io_Actual;
                return 0;
            case CMD_UPDATE:
            case CMD_RESET:
            case CMD_FLUSH:
                return 0;
            case CMD_CLEAR:
                g_clip_len[unit] = 0;
                return 0;
            case CBD_POST:
                g_clip_id[unit]++;
                cr->io_ClipID = g_clip_id[unit];
                return 0;
            case CBD_CURRENTREADID:
            case CBD_CURRENTWRITEID:
                cr->io_ClipID = g_clip_id[unit];
                return 0;
            case CBD_CHANGEHOOK:
                if (io->io_Length == 0U) {
                    for (int i = 0; i < 8; i++) {
                        if (g_clip_hooks[unit][i] == io->io_Data) { g_clip_hooks[unit][i] = NULL; break; }
                    }
                } else if (io->io_Data) {
                    for (int i = 0; i < 8; i++) {
                        if (!g_clip_hooks[unit][i]) { g_clip_hooks[unit][i] = io->io_Data; break; }
                    }
                }
                return 0;
            case NSCMD_DEVICEQUERY: {
                static const UWORD cmds[] = {
                    CMD_RESET, CMD_READ, CMD_WRITE, CMD_UPDATE, CMD_CLEAR, CMD_FLUSH,
                    CBD_POST, CBD_CURRENTREADID, CBD_CURRENTWRITEID, CBD_CHANGEHOOK,
                    NSCMD_DEVICEQUERY, 0
                };
                return fill_nsd_query(io, (UWORD)NSDEVTYPE_CLIPBOARD, 0, cmds);
            }
            default:
                ior->io_Error = (BYTE)IOERR_NOCMD;
                return IOERR_NOCMD;
        }
    }

    if (k68_stricmp(devName, "console.device") == 0) {
        static const struct KeyMap *g_con_km = NULL;
        static const struct KeyMap *g_con_def_km = NULL;
        static UWORD g_con_sb_lines = 0;
        switch (raw_cmd) {
            case CMD_WRITE:
                if (io->io_Data) {
                    const char *s = (const char *)io->io_Data;
                    for (ULONG i = 0; i < io->io_Length; i++) kcon_putc(s[i]);
                    io->io_Actual = io->io_Length;
                }
                return 0;
            case CMD_READ:
                if (io->io_Data) {
                    char *d = (char *)io->io_Data;
                    ULONG n = 0;
                    while (n < io->io_Length) {
                        int c = kcon_try_getc();
                        if (c < 0) break;
                        d[n++] = (char)c;
                    }
                    io->io_Actual = n;
                }
                return 0;
            case CMD_CLEAR:
                kcon_puts("\033[2J\033[H");
                return 0;
            case CMD_RESET:
            case CMD_FLUSH:
                return 0;
            case 9U /* CD_ASKKEYMAP */:
                if (io->io_Data && io->io_Length >= 4U) {
                    fs_wr32be((uint8_t *)io->io_Data, (uint32_t)(uintptr_t)g_con_km);
                    io->io_Actual = 4U;
                }
                return 0;
            case 10U /* CD_SETKEYMAP */:
                g_con_km = (const struct KeyMap *)io->io_Data;
                return 0;
            case 11U /* CD_ASKDEFAULTKEYMAP */:
                if (io->io_Data && io->io_Length >= 4U) {
                    fs_wr32be((uint8_t *)io->io_Data, (uint32_t)(uintptr_t)g_con_def_km);
                    io->io_Actual = 4U;
                }
                return 0;
            case 12U /* CD_SETDEFAULTKEYMAP */:
                g_con_def_km = (const struct KeyMap *)io->io_Data;
                return 0;
            case 13U /* CD_SETUPSCROLLBACK */:
                if (io->io_Data && io->io_Length >= 6U) {
                    g_con_sb_lines = fs_rd16be((const uint8_t *)io->io_Data + 4);
                    io->io_Actual = 6U;
                }
                return 0;
            case 14U /* CD_SETSCROLLBACKPOSITION */:
                (void)g_con_sb_lines;
                return 0;
            case NSCMD_DEVICEQUERY: {
                static const UWORD cmds[] = {
                    CMD_RESET, CMD_READ, CMD_WRITE, CMD_CLEAR, CMD_FLUSH,
                    9U, 10U, 11U, 12U, 13U, 14U, NSCMD_DEVICEQUERY, 0
                };
                return fill_nsd_query(io, (UWORD)NSDEVTYPE_CONSOLE, 0, cmds);
            }
            default:
                ior->io_Error = (BYTE)IOERR_NOCMD;
                return IOERR_NOCMD;
        }
    }

    if (k68_stricmp(devName, "printer.device") == 0) {
        switch (raw_cmd) {
            case CMD_RESET: {
                char st[96];
                return prn_reset(st, sizeof(st));
            }
            case CMD_FLUSH:
            case CMD_STOP:
            case CMD_START:
            case CMD_CLEAR:
                return 0;
            case CMD_WRITE:
            case PRD_RAWWRITE:
                if (io->io_Data) {
                    char msg[160];
                    int rc = prn_write_job(NULL, (const uint8_t *)io->io_Data, io->io_Length, msg, sizeof(msg));
                    io->io_Actual = (rc == 0) ? io->io_Length : 0;
                    return rc;
                }
                return 0;
            case PRD_PRTCOMMAND:
            case PRD_DUMPRPORT:
            case PRD_DUMPRPORTTAGS:
            case PRD_EDITPREFS:
                io->io_Actual = 0;
                return 0;
            case PRD_QUERY:
                if (io->io_Data && io->io_Length >= 2U) {
                    uint8_t *q = (uint8_t *)io->io_Data;
                    q[0] = 0; q[1] = 0; /* parallel printer ready, online */
                    io->io_Actual = 2;
                }
                return 0;
            case PRD_READPREFS:
                if (io->io_Data && io->io_Length >= sizeof(k68_prn_prefs_t)) {
                    prn_get_prefs((k68_prn_prefs_t *)io->io_Data);
                    io->io_Actual = (ULONG)sizeof(k68_prn_prefs_t);
                }
                return 0;
            case PRD_WRITEPREFS:
                if (io->io_Data && io->io_Length >= sizeof(k68_prn_prefs_t)) {
                    prn_set_prefs((const k68_prn_prefs_t *)io->io_Data);
                    io->io_Actual = (ULONG)sizeof(k68_prn_prefs_t);
                }
                return 0;
            case NSCMD_DEVICEQUERY: {
                static const UWORD cmds[] = {
                    CMD_RESET, CMD_WRITE, CMD_CLEAR, CMD_STOP, CMD_START, CMD_FLUSH,
                    PRD_RAWWRITE, PRD_PRTCOMMAND, PRD_DUMPRPORT, PRD_QUERY,
                    PRD_READPREFS, PRD_WRITEPREFS, PRD_EDITPREFS, PRD_DUMPRPORTTAGS,
                    NSCMD_DEVICEQUERY, 0
                };
                return fill_nsd_query(io, (UWORD)NSDEVTYPE_PRINTER, 0, cmds);
            }
            default:
                ior->io_Error = (BYTE)IOERR_NOCMD;
                return IOERR_NOCMD;
        }
    }

    if (k68_stricmp(devName, "ramdrive.device") == 0) {
        static ULONG g_rad_chgnum = 1;
        static ULONG g_rad_motor = 0;
        UWORD cmd = is_etd_cmd(raw_cmd) ? (UWORD)(raw_cmd & ~TDF_EXTCOM) : raw_cmd;
        if (is_etd_cmd(raw_cmd) && ior->io_Message.mn_Length >= 52U) {
            ULONG cnt = fs_rd32be((const uint8_t *)ior + 48);
            if (cnt != g_rad_chgnum) { ior->io_Error = (BYTE)TDERR_DiskChanged; return TDERR_DiskChanged; }
        }
        switch (cmd) {
            case CMD_READ:
            case TD_READ64:
            case NSCMD_TD_READ64:
            case CMD_WRITE:
            case TD_WRITE64:
            case NSCMD_TD_WRITE64:
            case TD_FORMAT:
            case TD_FORMAT64:
            case NSCMD_TD_FORMAT64:
                if (io->io_Data) {
                    bool wr = (cmd == CMD_WRITE || cmd == TD_WRITE64 || cmd == NSCMD_TD_WRITE64 ||
                               cmd == TD_FORMAT || cmd == TD_FORMAT64 || cmd == NSCMD_TD_FORMAT64);
                    uint64_t off64 = ((uint64_t)hi_off << 32) | io->io_Offset;
                    uint32_t done = 0;
                    if (hmem_rad_unit0_rw(wr, off64, io->io_Data, io->io_Length, &done) == 0) {
                        io->io_Actual = done;
                        return 0;
                    }
                    if (off64 < sizeof(g_ramdrive_buf)) {
                        ULONG n = io->io_Length;
                        if (off64 + n > sizeof(g_ramdrive_buf)) n = (ULONG)(sizeof(g_ramdrive_buf) - off64);
                        if (wr) k68_memcpy(g_ramdrive_buf + (size_t)off64, io->io_Data, n);
                        else    k68_memcpy(io->io_Data, g_ramdrive_buf + (size_t)off64, n);
                        io->io_Actual = n;
                    }
                }
                return 0;
            case TD_SEEK:
            case TD_SEEK64:
            case NSCMD_TD_SEEK64:
                return 0;
            case TD_MOTOR:
                io->io_Actual = g_rad_motor;
                g_rad_motor = io->io_Length ? 1U : 0U;
                return 0;
            case TD_CHANGENUM:
                io->io_Actual = g_rad_chgnum;
                return 0;
            case TD_CHANGESTATE:
                io->io_Actual = 0U; /* always present */
                return 0;
            case TD_PROTSTATUS:
                io->io_Actual = 0U; /* writable */
                return 0;
            case TD_GETDRIVETYPE:
                io->io_Actual = 1U; /* DRIVE3_5 */
                return 0;
            case TD_GETNUMTRACKS: {
                uint64_t sz = hmem_rad_unit0_size();
                if (!sz) sz = sizeof(g_ramdrive_buf);
                io->io_Actual = (ULONG)(sz / (512ULL * 11ULL));
                return 0;
            }
            case TD_GETGEOMETRY:
                if (io->io_Data && io->io_Length >= 32U) {
                    uint64_t sz = hmem_rad_unit0_size();
                    if (!sz) sz = sizeof(g_ramdrive_buf);
                    uint32_t tot = (uint32_t)(sz / 512ULL);
                    write_geometry((uint8_t *)io->io_Data, 512U, tot, (tot / 64U) ? (tot / 64U) : 1U, 1U, 64U, 0U, 0U);
                    io->io_Actual = 32U;
                }
                return 0;
            case CMD_UPDATE:
            case CMD_CLEAR:
            case CMD_RESET:
            case CMD_FLUSH:
            case TD_ADDCHANGEINT:
            case TD_REMCHANGEINT:
                return 0;
            case NSCMD_DEVICEQUERY: {
                static const UWORD cmds[] = {
                    CMD_RESET, CMD_READ, CMD_WRITE, CMD_UPDATE, CMD_CLEAR, CMD_FLUSH,
                    TD_MOTOR, TD_SEEK, TD_FORMAT, TD_CHANGENUM, TD_CHANGESTATE, TD_PROTSTATUS,
                    TD_GETDRIVETYPE, TD_GETNUMTRACKS, TD_GETGEOMETRY,
                    TD_READ64, TD_WRITE64, TD_SEEK64, TD_FORMAT64,
                    NSCMD_TD_READ64, NSCMD_TD_WRITE64, NSCMD_TD_SEEK64, NSCMD_TD_FORMAT64,
                    NSCMD_DEVICEQUERY, 0
                };
                return fill_nsd_query(io, (UWORD)NSDEVTYPE_TRACKDISK, 0, cmds);
            }
            default:
                ior->io_Error = (BYTE)IOERR_NOCMD;
                return IOERR_NOCMD;
        }
    }

    if (k68_stricmp(devName, "trackfile.device") == 0) {
        static ULONG g_tf_motor[8];
        int unit = (int)(uintptr_t)ior->io_Unit;
        if (unit < 0 || unit >= 8) unit = 0;
        int has_media = 0, is_ro = 0;
        uint32_t msz = 0, chgnum = 0;
        (void)tf_unit_get_info(unit, &has_media, &is_ro, &msz, &chgnum);
        UWORD cmd = is_etd_cmd(raw_cmd) ? (UWORD)(raw_cmd & ~TDF_EXTCOM) : raw_cmd;
        if (is_etd_cmd(raw_cmd) && ior->io_Message.mn_Length >= 52U) {
            ULONG cnt = fs_rd32be((const uint8_t *)ior + 48);
            if (cnt != chgnum) { ior->io_Error = (BYTE)TDERR_DiskChanged; return TDERR_DiskChanged; }
        }
        switch (cmd) {
            case CMD_READ:
            case TD_READ64:
            case NSCMD_TD_READ64:
            case CMD_WRITE:
            case TD_WRITE64:
            case NSCMD_TD_WRITE64:
            case TD_FORMAT:
            case TD_FORMAT64:
            case NSCMD_TD_FORMAT64:
                if (io->io_Data) {
                    int wr = (cmd == CMD_WRITE || cmd == TD_WRITE64 || cmd == NSCMD_TD_WRITE64 ||
                              cmd == TD_FORMAT || cmd == TD_FORMAT64 || cmd == NSCMD_TD_FORMAT64);
                    uint64_t off64 = ((uint64_t)hi_off << 32) | io->io_Offset;
                    uint32_t done = 0;
                    int rrc = tf_unit_rw(unit, wr, off64, io->io_Data, io->io_Length, &done);
                    if (rrc == 0) {
                        io->io_Actual = done;
                        return 0;
                    }
                    if (rrc == TDERR_WriteProt || rrc == TDERR_DiskChanged) {
                        ior->io_Error = (BYTE)rrc;
                        return rrc;
                    }
                    if (off64 < sizeof(g_ramdrive_buf)) {
                        ULONG n = io->io_Length;
                        if (off64 + n > sizeof(g_ramdrive_buf)) n = (ULONG)(sizeof(g_ramdrive_buf) - off64);
                        if (wr) k68_memcpy(g_ramdrive_buf + (size_t)off64, io->io_Data, n);
                        else    k68_memcpy(io->io_Data, g_ramdrive_buf + (size_t)off64, n);
                        io->io_Actual = n;
                    }
                }
                return 0;
            case TD_SEEK:
            case TD_SEEK64:
            case NSCMD_TD_SEEK64:
                return 0;
            case TD_MOTOR:
                io->io_Actual = g_tf_motor[unit];
                g_tf_motor[unit] = io->io_Length ? 1U : 0U;
                return 0;
            case TD_CHANGENUM:
                io->io_Actual = chgnum;
                return 0;
            case TD_CHANGESTATE:
                io->io_Actual = has_media ? 0U : 1U;
                return 0;
            case TD_PROTSTATUS:
                io->io_Actual = is_ro ? 1U : 0U;
                return 0;
            case TD_GETDRIVETYPE:
                io->io_Actual = 1U; /* DRIVE3_5 */
                return 0;
            case TD_GETNUMTRACKS: {
                uint32_t sz = msz ? msz : 901120U;
                io->io_Actual = (sz >= 1802240U) ? 160U : (sz / (512U * 11U));
                return 0;
            }
            case TD_GETGEOMETRY:
                if (io->io_Data && io->io_Length >= 32U) {
                    uint32_t sz = msz ? msz : 901120U;
                    uint32_t tot = sz / 512U;
                    uint32_t spt = (sz == 1802240U) ? 22U : 11U;
                    uint32_t cyls = (tot / (2U * spt)) ? (tot / (2U * spt)) : 80U;
                    write_geometry((uint8_t *)io->io_Data, 512U, tot, cyls, 2U, spt, 0U, 1U /* DGF_REMOVABLE */);
                    io->io_Actual = 32U;
                }
                return 0;
            case TD_EJECT:
                tf_unit_eject_notify(unit);
                return 0;
            case CMD_UPDATE:
            case CMD_CLEAR:
            case CMD_RESET:
            case CMD_FLUSH:
            case TD_ADDCHANGEINT:
            case TD_REMCHANGEINT:
                return 0;
            case NSCMD_DEVICEQUERY: {
                static const UWORD cmds[] = {
                    CMD_RESET, CMD_READ, CMD_WRITE, CMD_UPDATE, CMD_CLEAR, CMD_FLUSH,
                    TD_MOTOR, TD_SEEK, TD_FORMAT, TD_CHANGENUM, TD_CHANGESTATE, TD_PROTSTATUS,
                    TD_GETDRIVETYPE, TD_GETNUMTRACKS, TD_ADDCHANGEINT, TD_REMCHANGEINT,
                    TD_GETGEOMETRY, TD_EJECT, TD_READ64, TD_WRITE64, TD_SEEK64, TD_FORMAT64,
                    NSCMD_TD_READ64, NSCMD_TD_WRITE64, NSCMD_TD_SEEK64, NSCMD_TD_FORMAT64,
                    NSCMD_DEVICEQUERY, 0
                };
                return fill_nsd_query(io, (UWORD)NSDEVTYPE_TRACKDISK, 0, cmds);
            }
            default:
                ior->io_Error = (BYTE)IOERR_NOCMD;
                return IOERR_NOCMD;
        }
    }

    if (k68_stricmp(devName, "cd.device") == 0) {
        static ULONG g_cd_motor = 0;
        static ULONG g_cd_chgnum = 1;
        static UWORD g_cd_playspeed = 75, g_cd_readspeed = 150, g_cd_xl = 75, g_cd_xlecc = 0, g_cd_ejrst = 0;
        static UBYTE g_cd_paused = 0;
        UWORD cmd = is_etd_cmd(raw_cmd) ? (UWORD)(raw_cmd & ~TDF_EXTCOM) : raw_cmd;
        switch (cmd) {
            case CMD_RESET:
            case CMD_CLEAR:
            case CMD_FLUSH:
            case CMD_STOP:
            case CMD_START:
            case 10U /* CD_SEEK */:
            case 20U /* CD_ADDCHANGEINT */:
            case 21U /* CD_REMCHANGEINT */:
            case 45U /* CD_ADDFRAMEINT */:
            case 46U /* CD_REMFRAMEINT */:
                return 0;
            case CMD_READ:
            case 36U /* CD_READXL */:
                io->io_Actual = 0;
                return 0;
            case 9U /* CD_MOTOR */:
                io->io_Actual = g_cd_motor;
                g_cd_motor = io->io_Length ? 1U : 0U;
                return 0;
            case 13U /* CD_CHANGENUM */:
                io->io_Actual = g_cd_chgnum;
                return 0;
            case 14U /* CD_CHANGESTATE */:
                io->io_Actual = 1U; /* no disc inserted by default */
                return 0;
            case 15U /* CD_PROTSTATUS */:
                io->io_Actual = 1U; /* read-only */
                return 0;
            case 18U /* CD_GETDRIVETYPE */:
                io->io_Actual = 0x10U; /* CD-ROM */
                return 0;
            case 19U /* CD_GETNUMTRACKS */:
                io->io_Actual = 0U;
                return 0;
            case 22U /* CD_GETGEOMETRY */:
                if (io->io_Data && io->io_Length >= 32U) {
                    write_geometry((uint8_t *)io->io_Data, 2048U, 333000U, 1000U, 1U, 333U, 5U /* DG_CDROM */, 1U /* DGF_REMOVABLE */);
                    io->io_Actual = 32U;
                }
                return 0;
            case 23U /* CD_EJECT */:
                g_cd_chgnum++;
                io->io_Actual = 0U;
                return 0;
            case 32U /* CD_INFO */:
                if (io->io_Data && io->io_Length >= 34U) {
                    uint8_t *ci = (uint8_t *)io->io_Data;
                    k68_memset(ci, 0, 34);
                    fs_wr16be(ci + 0,  g_cd_playspeed);
                    fs_wr16be(ci + 2,  g_cd_readspeed);
                    fs_wr16be(ci + 4,  g_cd_xl);
                    fs_wr16be(ci + 6,  2048U);
                    fs_wr16be(ci + 8,  g_cd_xlecc);
                    fs_wr16be(ci + 10, g_cd_ejrst);
                    fs_wr16be(ci + 20, 150U); /* MaxSpeed */
                    fs_wr16be(ci + 22, 0U);   /* AudioPrecision */
                    fs_wr16be(ci + 24, g_cd_paused ? 0x0040U : 0x0001U); /* Status */
                    io->io_Actual = 34U;
                }
                return 0;
            case 33U /* CD_CONFIG */:
                io->io_Actual = 0U;
                return 0;
            case 34U /* CD_TOCMSF */:
            case 35U /* CD_TOCLSN */:
                if (io->io_Data && io->io_Length >= 6U) {
                    k68_memset(io->io_Data, 0, 6);
                    io->io_Actual = 6U;
                }
                return 0;
            case 37U /* CD_PLAYTRACK */:
            case 38U /* CD_PLAYMSF */:
            case 39U /* CD_PLAYLSN */:
            case 41U /* CD_SEARCH */:
                g_cd_paused = 0;
                return 0;
            case 40U /* CD_PAUSE */:
                io->io_Actual = g_cd_paused;
                g_cd_paused = io->io_Length ? 1U : 0U;
                return 0;
            case 42U /* CD_QCODEMSF */:
            case 43U /* CD_QCODELSN */:
                if (io->io_Data && io->io_Length >= 12U) {
                    k68_memset(io->io_Data, 0, 12);
                    io->io_Actual = 12U;
                }
                return 0;
            case 44U /* CD_ATTENUATE */:
                io->io_Actual = io->io_Length;
                return 0;
            case NSCMD_DEVICEQUERY: {
                static const UWORD cmds[] = {
                    CMD_RESET, CMD_READ, CMD_CLEAR, CMD_STOP, CMD_START, CMD_FLUSH,
                    9U, 10U, 13U, 14U, 15U, 18U, 19U, 20U, 21U, 22U, 23U,
                    32U, 33U, 34U, 35U, 36U, 37U, 38U, 39U, 40U, 41U, 42U, 43U, 44U, 45U, 46U,
                    NSCMD_DEVICEQUERY, 0
                };
                return fill_nsd_query(io, (UWORD)NSDEVTYPE_TRACKDISK, 0, cmds);
            }
            default:
                ior->io_Error = (BYTE)IOERR_NOCMD;
                return IOERR_NOCMD;
        }
    }

    if (k68_stricmp(devName, "carddisk.device") == 0) {
        static ULONG g_crd_motor = 0;
        UWORD cmd = is_etd_cmd(raw_cmd) ? (UWORD)(raw_cmd & ~TDF_EXTCOM) : raw_cmd;
        switch (cmd) {
            case CMD_RESET:
            case CMD_CLEAR:
            case CMD_FLUSH:
            case CMD_UPDATE:
            case TD_ADDCHANGEINT:
            case TD_REMCHANGEINT:
                return 0;
            case TD_MOTOR:
                io->io_Actual = g_crd_motor;
                g_crd_motor = io->io_Length ? 1U : 0U;
                return 0;
            case TD_CHANGENUM:
                io->io_Actual = card_CardChangeCount();
                return 0;
            case TD_CHANGESTATE:
                io->io_Actual = 1U; /* no PCMCIA card inserted */
                return 0;
            case TD_PROTSTATUS:
                io->io_Actual = 0U;
                return 0;
            case TD_GETGEOMETRY:
                if (io->io_Data && io->io_Length >= 32U) {
                    write_geometry((uint8_t *)io->io_Data, 512U, 0U, 0U, 1U, 1U, 0U, 1U /* DGF_REMOVABLE */);
                    io->io_Actual = 32U;
                }
                return 0;
            case CMD_READ:
            case CMD_WRITE:
            case TD_FORMAT:
                ior->io_Error = (BYTE)TDERR_DiskChanged;
                return TDERR_DiskChanged;
            case NSCMD_DEVICEQUERY: {
                static const UWORD cmds[] = {
                    CMD_RESET, CMD_READ, CMD_WRITE, CMD_UPDATE, CMD_CLEAR, CMD_FLUSH,
                    TD_MOTOR, TD_FORMAT, TD_CHANGENUM, TD_CHANGESTATE, TD_PROTSTATUS,
                    TD_ADDCHANGEINT, TD_REMCHANGEINT, TD_GETGEOMETRY, NSCMD_DEVICEQUERY, 0
                };
                return fill_nsd_query(io, (UWORD)NSDEVTYPE_TRACKDISK, 0, cmds);
            }
            default:
                ior->io_Error = (BYTE)IOERR_NOCMD;
                return IOERR_NOCMD;
        }
    }

    if (k68_stricmp(devName, "mfm.device") == 0) {
        static ULONG g_mfm_motor[4];
        static ULONG g_mfm_chgnum = 1;
        int unit = (int)(uintptr_t)ior->io_Unit;
        if (unit < 0 || unit >= 4) unit = 0;
        UWORD cmd = is_etd_cmd(raw_cmd) ? (UWORD)(raw_cmd & ~TDF_EXTCOM) : raw_cmd;
        if (is_etd_cmd(raw_cmd) && ior->io_Message.mn_Length >= 52U) {
            ULONG cnt = fs_rd32be((const uint8_t *)ior + 48);
            if (cnt != g_mfm_chgnum) { ior->io_Error = (BYTE)TDERR_DiskChanged; return TDERR_DiskChanged; }
        }
        switch (cmd) {
            case CMD_READ:
            case TD_READ64:
            case NSCMD_TD_READ64:
            case CMD_WRITE:
            case TD_WRITE64:
            case NSCMD_TD_WRITE64:
            case TD_FORMAT:
            case TD_FORMAT64:
            case NSCMD_TD_FORMAT64:
                if (io->io_Data) {
                    int wr = (cmd == CMD_WRITE || cmd == TD_WRITE64 || cmd == NSCMD_TD_WRITE64 ||
                              cmd == TD_FORMAT || cmd == TD_FORMAT64 || cmd == NSCMD_TD_FORMAT64);
                    uint64_t off64 = ((uint64_t)hi_off << 32) | io->io_Offset;
                    if (off64 < sizeof(g_mfm_buf)) {
                        ULONG n = io->io_Length;
                        if (off64 + n > sizeof(g_mfm_buf)) n = (ULONG)(sizeof(g_mfm_buf) - off64);
                        if (wr) k68_memcpy(g_mfm_buf + (size_t)off64, io->io_Data, n);
                        else    k68_memcpy(io->io_Data, g_mfm_buf + (size_t)off64, n);
                        io->io_Actual = n;
                    }
                }
                return 0;
            case TD_MOTOR:
                io->io_Actual = g_mfm_motor[unit];
                g_mfm_motor[unit] = io->io_Length ? 1U : 0U;
                return 0;
            case TD_SEEK:
            case TD_SEEK64:
            case NSCMD_TD_SEEK64:
            case CMD_RESET:
            case CMD_UPDATE:
            case CMD_CLEAR:
            case CMD_FLUSH:
            case TD_REMOVE:
            case TD_ADDCHANGEINT:
            case TD_REMCHANGEINT:
                return 0;
            case TD_CHANGENUM:
                io->io_Actual = g_mfm_chgnum;
                return 0;
            case TD_CHANGESTATE:
                io->io_Actual = 0U;
                return 0;
            case TD_PROTSTATUS:
                io->io_Actual = 0U;
                return 0;
            case TD_GETDRIVETYPE:
                io->io_Actual = 1U; /* DRIVE3_5 */
                return 0;
            case TD_GETNUMTRACKS:
                io->io_Actual = 160U;
                return 0;
            case TD_GETGEOMETRY:
                if (io->io_Data && io->io_Length >= 32U) {
                    /* Standard 720 KiB MS-DOS DD floppy geometry (512 * 1440, 80x2x9) */
                    write_geometry((uint8_t *)io->io_Data, 512U, 1440U, 80U, 2U, 9U, 0U, 1U /* DGF_REMOVABLE */);
                    io->io_Actual = 32U;
                }
                return 0;
            case TD_EJECT:
                g_mfm_chgnum++;
                return 0;
            case NSCMD_DEVICEQUERY: {
                static const UWORD cmds[] = {
                    CMD_RESET, CMD_READ, CMD_WRITE, CMD_UPDATE, CMD_CLEAR, CMD_FLUSH,
                    TD_MOTOR, TD_SEEK, TD_FORMAT, TD_REMOVE, TD_CHANGENUM, TD_CHANGESTATE,
                    TD_PROTSTATUS, TD_GETDRIVETYPE, TD_GETNUMTRACKS, TD_ADDCHANGEINT,
                    TD_REMCHANGEINT, TD_GETGEOMETRY, TD_EJECT,
                    TD_READ64, TD_WRITE64, TD_SEEK64, TD_FORMAT64,
                    NSCMD_TD_READ64, NSCMD_TD_WRITE64, NSCMD_TD_SEEK64, NSCMD_TD_FORMAT64,
                    NSCMD_DEVICEQUERY, 0
                };
                return fill_nsd_query(io, (UWORD)NSDEVTYPE_TRACKDISK, 0, cmds);
            }
            default:
                ior->io_Error = (BYTE)IOERR_NOCMD;
                return IOERR_NOCMD;
        }
    }

    if (k68_stricmp(devName, "scsi.device") == 0 ||
        k68_stricmp(devName, "pcblk.device") == 0 ||
        k68_stricmp(devName, "trackdisk.device") == 0 ||
        k68_stricmp(devName, "ahci.device") == 0 ||
        k68_stricmp(devName, "nvme.device") == 0 ||
        k68_stricmp(devName, "usbscsi.device") == 0) {
        static ULONG g_td_motor[8];
        static ULONG g_td_chgnum[8] = { 1, 1, 1, 1, 1, 1, 1, 1 };
        int unit = (int)(uintptr_t)ior->io_Unit;
        int ui = (unit >= 0 && unit < 8) ? unit : 0;
        k68_disk_t *dk = k68_blk_get(unit);
        if (!dk) dk = k68_blk_get(0);
        UWORD cmd = is_etd_cmd(raw_cmd) ? (UWORD)(raw_cmd & ~TDF_EXTCOM) : raw_cmd;
        if (is_etd_cmd(raw_cmd) && ior->io_Message.mn_Length >= 52U) {
            ULONG cnt = fs_rd32be((const uint8_t *)ior + 48);
            if (cnt != g_td_chgnum[ui]) { ior->io_Error = (BYTE)TDERR_DiskChanged; return TDERR_DiskChanged; }
        }
        switch (cmd) {
            case CMD_RESET:
            case CMD_UPDATE:
            case CMD_CLEAR:
            case CMD_FLUSH:
            case TD_SEEK:
            case TD_SEEK64:
            case NSCMD_TD_SEEK64:
            case TD_REMOVE:
            case TD_ADDCHANGEINT:
            case TD_REMCHANGEINT:
            case TD_RAWREAD:
            case TD_RAWWRITE:
            case TD_EJECT:
                return 0;
            case TD_GETGEOMETRY:
                if (io->io_Data && io->io_Length >= 32U && dk) {
                    uint32_t ss = dk->sector_size ? dk->sector_size : 512U;
                    uint32_t tot = (uint32_t)dk->total_sectors;
                    uint8_t fl = (k68_stricmp(devName, "trackdisk.device") == 0) ? 1U : 0U;
                    write_geometry((uint8_t *)io->io_Data, ss, tot, (tot / 64U) ? (tot / 64U) : 1U, 1U, 64U, 0U, fl);
                    io->io_Actual = 32U;
                }
                return 0;
            case NSCMD_DEVICEQUERY: {
                static const UWORD cmds[] = {
                    CMD_RESET, CMD_READ, CMD_WRITE, CMD_UPDATE, CMD_CLEAR, CMD_FLUSH,
                    TD_MOTOR, TD_SEEK, TD_FORMAT, TD_REMOVE, TD_CHANGENUM, TD_CHANGESTATE,
                    TD_PROTSTATUS, TD_RAWREAD, TD_RAWWRITE, TD_GETDRIVETYPE, TD_GETNUMTRACKS,
                    TD_ADDCHANGEINT, TD_REMCHANGEINT, TD_GETGEOMETRY, TD_EJECT,
                    TD_READ64, TD_WRITE64, TD_SEEK64, TD_FORMAT64, HD_SCSICMD,
                    NSCMD_TD_READ64, NSCMD_TD_WRITE64, NSCMD_TD_SEEK64, NSCMD_TD_FORMAT64,
                    NSCMD_DEVICEQUERY, 0
                };
                return fill_nsd_query(io, (UWORD)NSDEVTYPE_TRACKDISK, 0, cmds);
            }
            case TD_MOTOR:
                io->io_Actual = g_td_motor[ui];
                g_td_motor[ui] = io->io_Length ? 1U : 0U;
                return 0;
            case TD_CHANGENUM:
                io->io_Actual = g_td_chgnum[ui];
                return 0;
            case TD_CHANGESTATE:
                io->io_Actual = dk ? 0U : 1U;
                return 0;
            case TD_PROTSTATUS:
                io->io_Actual = 0U;
                return 0;
            case TD_GETDRIVETYPE:
                io->io_Actual = 1U; /* DRIVE3_5 */
                return 0;
            case TD_GETNUMTRACKS:
                io->io_Actual = dk ? (ULONG)(dk->total_sectors / 64ULL) : 0U;
                return 0;
            case CMD_READ:
            case TD_READ64:
            case NSCMD_TD_READ64:
                if (io->io_Data && dk) {
                    uint64_t lba = (((uint64_t)hi_off << 32) | io->io_Offset) / 512ULL;
                    uint32_t secs = io->io_Length / 512U;
                    if (secs > 0 && dk->bdev.read(&dk->bdev, lba, secs, io->io_Data) == 0) {
                        io->io_Actual = secs * 512U;
                        return 0;
                    }
                }
                ior->io_Error = (BYTE)IOERR_OPENFAIL;
                return IOERR_OPENFAIL;
            case CMD_WRITE:
            case TD_WRITE64:
            case NSCMD_TD_WRITE64:
            case TD_FORMAT:
            case TD_FORMAT64:
            case NSCMD_TD_FORMAT64:
                if (io->io_Data && dk) {
                    uint64_t lba = (((uint64_t)hi_off << 32) | io->io_Offset) / 512ULL;
                    uint32_t secs = io->io_Length / 512U;
                    if (secs > 0 && dk->bdev.write && dk->bdev.write(&dk->bdev, lba, secs, io->io_Data) == 0) {
                        io->io_Actual = secs * 512U;
                        return 0;
                    }
                }
                ior->io_Error = (BYTE)IOERR_OPENFAIL;
                return IOERR_OPENFAIL;
            case HD_SCSICMD:
                if (io->io_Data && dk) {
                    uint8_t *sc = (uint8_t *)io->io_Data;
                    uint8_t *sdata = (uint8_t *)(uintptr_t)fs_rd32be(sc + 0);
                    uint32_t slen = fs_rd32be(sc + 4);
                    const uint8_t *cdb = (const uint8_t *)(uintptr_t)fs_rd32be(sc + 12);
                    uint16_t clen = fs_rd16be(sc + 16);
                    fs_wr32be(sc + 8, 0);
                    fs_wr16be(sc + 18, clen);
                    sc[21] = 0; /* GOOD */
                    if (!cdb || clen == 0) { ior->io_Error = 45; return 45; }
                    uint8_t op = cdb[0];
                    if (op == 0x00U) { /* TEST UNIT READY */
                        io->io_Actual = 28U;
                        return 0;
                    } else if (op == 0x03U && sdata && slen >= 18U) { /* REQUEST SENSE */
                        k68_memset(sdata, 0, 18);
                        sdata[0] = 0x70;
                        sdata[7] = 10;
                        fs_wr32be(sc + 8, 18);
                        io->io_Actual = 18;
                        return 0;
                    } else if (op == 0x12U && sdata && slen >= 36U) { /* INQUIRY */
                        k68_memset(sdata, 0, 36);
                        sdata[0] = 0x00; sdata[2] = 0x02; sdata[3] = 0x02; sdata[4] = 31;
                        k68_memcpy(sdata + 8,  "AMIGA68K", 8);
                        k68_memcpy(sdata + 16, "VIRTUAL SCSI HD ", 16);
                        k68_memcpy(sdata + 32, "4710", 4);
                        fs_wr32be(sc + 8, 36);
                        io->io_Actual = 36;
                        return 0;
                    } else if (op == 0x1AU && sdata && slen >= 4U) { /* MODE SENSE(6) */
                        k68_memset(sdata, 0, slen < 12U ? slen : 12U);
                        sdata[0] = 3;
                        fs_wr32be(sc + 8, 4);
                        io->io_Actual = 4;
                        return 0;
                    } else if (op == 0x25U && sdata && slen >= 8U) { /* READ CAPACITY */
                        uint32_t last_lba = dk->total_sectors ? (uint32_t)(dk->total_sectors - 1ULL) : 0U;
                        uint32_t blk_sz = dk->sector_size ? dk->sector_size : 512U;
                        fs_wr32be(sdata + 0, last_lba);
                        fs_wr32be(sdata + 4, blk_sz);
                        fs_wr32be(sc + 8, 8);
                        io->io_Actual = 8;
                        return 0;
                    } else if (op == 0x28U && sdata && clen >= 10U) { /* READ(10) */
                        uint32_t lba = fs_rd32be(cdb + 2);
                        uint32_t cnt = fs_rd16be(cdb + 7);
                        if (cnt > 0 && slen >= cnt * 512U && dk->bdev.read(&dk->bdev, lba, cnt, sdata) == 0) {
                            fs_wr32be(sc + 8, cnt * 512U);
                            io->io_Actual = cnt * 512U;
                            return 0;
                        }
                        sc[21] = 2; ior->io_Error = -1; return -1;
                    } else if (op == 0x2AU && sdata && clen >= 10U) { /* WRITE(10) */
                        uint32_t lba = fs_rd32be(cdb + 2);
                        uint32_t cnt = fs_rd16be(cdb + 7);
                        if (cnt > 0 && slen >= cnt * 512U && dk->bdev.write && dk->bdev.write(&dk->bdev, lba, cnt, sdata) == 0) {
                            fs_wr32be(sc + 8, cnt * 512U);
                            io->io_Actual = cnt * 512U;
                            return 0;
                        }
                        sc[21] = 2; ior->io_Error = -1; return -1;
                    }
                    sc[21] = 2; /* CHECK CONDITION */
                    ior->io_Error = 45;
                    return 45;
                }
                ior->io_Error = (BYTE)IOERR_BADADDRESS;
                return IOERR_BADADDRESS;
            default:
                ior->io_Error = (BYTE)IOERR_NOCMD;
                return IOERR_NOCMD;
        }
    }

    if (k68_stricmp(devName, "input.device") == 0) {
        static APTR g_inp_handlers[16];
        static ULONG g_inp_thresh = 0, g_inp_period = 0;
        static APTR g_inp_mport = NULL;
        static UBYTE g_inp_mtype = 1;
        static UBYTE g_inp_mtrig[8];
        switch (raw_cmd) {
            case CMD_RESET:
            case CMD_FLUSH:
                return 0;
            case 9U /* IND_ADDHANDLER */:
                if (io->io_Data) {
                    for (int i = 0; i < 16; i++) {
                        if (!g_inp_handlers[i]) { g_inp_handlers[i] = io->io_Data; break; }
                    }
                }
                return 0;
            case 10U /* IND_REMHANDLER */:
                if (io->io_Data) {
                    for (int i = 0; i < 16; i++) {
                        if (g_inp_handlers[i] == io->io_Data) { g_inp_handlers[i] = NULL; break; }
                    }
                }
                return 0;
            case 11U /* IND_WRITEEVENT */:
            case 24U /* IND_ADDEVENT (V47) */:
                return 0;
            case 12U /* IND_SETTHRESH */:
                g_inp_thresh = io->io_Length;
                (void)g_inp_thresh;
                return 0;
            case 13U /* IND_SETPERIOD */:
                g_inp_period = io->io_Length;
                (void)g_inp_period;
                return 0;
            case 14U /* IND_SETMPORT */:
                g_inp_mport = io->io_Data;
                (void)g_inp_mport;
                return 0;
            case 15U /* IND_SETMTYPE */:
                g_inp_mtype = (UBYTE)(io->io_Length & 0xFFU);
                (void)g_inp_mtype;
                return 0;
            case 16U /* IND_SETMTRIG */:
                if (io->io_Data && io->io_Length >= 8U) k68_memcpy(g_inp_mtrig, io->io_Data, 8);
                return 0;
            case NSCMD_DEVICEQUERY: {
                static const UWORD cmds[] = {
                    CMD_RESET, CMD_FLUSH,
                    9U, 10U, 11U, 12U, 13U, 14U, 15U, 16U, 24U,
                    NSCMD_DEVICEQUERY, 0
                };
                return fill_nsd_query(io, (UWORD)NSDEVTYPE_INPUT, 0, cmds);
            }
            default:
                ior->io_Error = (BYTE)IOERR_NOCMD;
                return IOERR_NOCMD;
        }
    }

    if (k68_stricmp(devName, "keyboard.device") == 0) {
        static APTR g_kbd_reset_h[8];
        switch (raw_cmd) {
            case CMD_RESET:
            case CMD_CLEAR:
            case CMD_FLUSH:
                return 0;
            case 9U /* KBD_READEVENT */:
                io->io_Actual = 0;
                return 0;
            case 10U /* KBD_READMATRIX */:
                if (io->io_Data) {
                    ULONG n = io->io_Length < 16U ? io->io_Length : 16U;
                    k68_memset(io->io_Data, 0, n);
                    io->io_Actual = n;
                }
                return 0;
            case 11U /* KBD_ADDRESETHANDLER */:
                if (io->io_Data) {
                    for (int i = 0; i < 8; i++) {
                        if (!g_kbd_reset_h[i]) { g_kbd_reset_h[i] = io->io_Data; break; }
                    }
                }
                return 0;
            case 12U /* KBD_REMRESETHANDLER */:
                if (io->io_Data) {
                    for (int i = 0; i < 8; i++) {
                        if (g_kbd_reset_h[i] == io->io_Data) { g_kbd_reset_h[i] = NULL; break; }
                    }
                }
                return 0;
            case 13U /* KBD_RESETHANDLERDONE */:
                return 0;
            case NSCMD_DEVICEQUERY: {
                static const UWORD cmds[] = {
                    CMD_RESET, CMD_CLEAR, CMD_FLUSH,
                    9U, 10U, 11U, 12U, 13U, NSCMD_DEVICEQUERY, 0
                };
                return fill_nsd_query(io, (UWORD)NSDEVTYPE_KEYBOARD, 0, cmds);
            }
            default:
                ior->io_Error = (BYTE)IOERR_NOCMD;
                return IOERR_NOCMD;
        }
    }

    if (k68_stricmp(devName, "gameport.device") == 0) {
        static uint8_t g_gp_ctype[2] = { 1, 0 }; /* unit 0 = GPCT_MOUSE, unit 1 = GPCT_NOCONTROLLER */
        static uint8_t g_gp_trig[2][8];
        int u = (int)(uintptr_t)ior->io_Unit;
        if (u < 0 || u >= 2) u = 0;
        switch (raw_cmd) {
            case CMD_RESET:
            case CMD_CLEAR:
            case CMD_FLUSH:
                return 0;
            case 9U /* GPD_READEVENT */:
                io->io_Actual = 0;
                return 0;
            case 10U /* GPD_ASKCTYPE */:
                if (io->io_Data && io->io_Length >= 1U) {
                    *(uint8_t *)io->io_Data = g_gp_ctype[u];
                    io->io_Actual = 1U;
                }
                return 0;
            case 11U /* GPD_SETCTYPE */:
                if (io->io_Data && io->io_Length >= 1U) {
                    g_gp_ctype[u] = *(const uint8_t *)io->io_Data;
                    io->io_Actual = 1U;
                }
                return 0;
            case 12U /* GPD_ASKTRIGGER */:
                if (io->io_Data && io->io_Length >= 8U) {
                    k68_memcpy(io->io_Data, g_gp_trig[u], 8);
                    io->io_Actual = 8U;
                }
                return 0;
            case 13U /* GPD_SETTRIGGER */:
                if (io->io_Data && io->io_Length >= 8U) {
                    k68_memcpy(g_gp_trig[u], io->io_Data, 8);
                    io->io_Actual = 8U;
                }
                return 0;
            case NSCMD_DEVICEQUERY: {
                static const UWORD cmds[] = {
                    CMD_RESET, CMD_CLEAR, CMD_FLUSH,
                    9U, 10U, 11U, 12U, 13U, NSCMD_DEVICEQUERY, 0
                };
                return fill_nsd_query(io, (UWORD)NSDEVTYPE_GAMEPORT, 0, cmds);
            }
            default:
                ior->io_Error = (BYTE)IOERR_NOCMD;
                return IOERR_NOCMD;
        }
    }

    if (k68_stricmp(devName, "serial.device") == 0) {
        int u = (int)(uintptr_t)ior->io_Unit;
        if (u < 0 || u >= 4) u = 0;
        ser_ensure_unit(u);
        switch (raw_cmd) {
            case CMD_WRITE:
                if (io->io_Data) {
                    const char *s = (const char *)io->io_Data;
                    for (ULONG i = 0; i < io->io_Length; i++) kcon_serial_putc_raw(s[i]);
                    io->io_Actual = io->io_Length;
                }
                return 0;
            case CMD_READ:
                if (io->io_Data) {
                    char *d = (char *)io->io_Data;
                    ULONG n = 0;
                    while (n < io->io_Length) {
                        int c = kcon_serial_try_getc();
                        if (c < 0) break;
                        d[n++] = (char)c;
                    }
                    io->io_Actual = n;
                }
                return 0;
            case CMD_RESET:
            case CMD_CLEAR:
            case CMD_FLUSH:
            case CMD_STOP:
            case CMD_START:
            case 10U /* SDCMD_BREAK */:
                return 0;
            case 9U /* SDCMD_QUERY */:
                /* Exact NDK 3.2R4 IOExtSer.io_Status offset = 80 (UWORD), sizeof == 82 */
                if (ior->io_Message.mn_Length >= 82U) {
                    uint8_t *raw = (uint8_t *)ior;
                    raw[80] = 0; raw[81] = 0;
                }
                io->io_Actual = 0;
                return 0;
            case 11U /* SDCMD_SETPARAMS */:
                if (ior->io_Message.mn_Length >= 80U) {
                    const uint8_t *raw = (const uint8_t *)ior;
                    ULONG baud = fs_rd32be(raw + 60);
                    if (baud == 0U) {
                        ior->io_Error = 1; /* SerErr_BaudMismatch */
                        return 1;
                    }
                    g_ser_params[u].ctlchar  = fs_rd32be(raw + 48);
                    g_ser_params[u].rbuflen  = fs_rd32be(raw + 52);
                    g_ser_params[u].extflags = fs_rd32be(raw + 56);
                    g_ser_params[u].baud     = baud;
                    g_ser_params[u].brktime  = fs_rd32be(raw + 64);
                    k68_memcpy(g_ser_params[u].termarray, raw + 68, 8);
                    g_ser_params[u].readlen  = raw[76];
                    g_ser_params[u].writelen = raw[77];
                    g_ser_params[u].stopbits = raw[78];
                    g_ser_params[u].serflags = raw[79];
                }
                return 0;
            case NSCMD_DEVICEQUERY: {
                static const UWORD cmds[] = {
                    CMD_RESET, CMD_READ, CMD_WRITE, CMD_CLEAR, CMD_STOP, CMD_START, CMD_FLUSH,
                    9U, 10U, 11U, NSCMD_DEVICEQUERY, 0
                };
                return fill_nsd_query(io, (UWORD)NSDEVTYPE_SERIAL, 0, cmds);
            }
            default:
                ior->io_Error = (BYTE)IOERR_NOCMD;
                return IOERR_NOCMD;
        }
    }

    if (k68_stricmp(devName, "parallel.device") == 0) {
        int u = (int)(uintptr_t)ior->io_Unit;
        if (u < 0 || u >= 2) u = 0;
        switch (raw_cmd) {
            case CMD_WRITE:
                if (io->io_Data) {
                    char msg[160];
                    int rc = prn_write_job(NULL, (const uint8_t *)io->io_Data, io->io_Length, msg, sizeof(msg));
                    io->io_Actual = (rc == 0) ? io->io_Length : 0;
                    return rc;
                }
                return 0;
            case CMD_READ:
            case CMD_RESET:
            case CMD_CLEAR:
            case CMD_FLUSH:
            case CMD_STOP:
            case CMD_START:
                io->io_Actual = 0;
                return 0;
            case 9U /* PDCMD_QUERY */:
                /* Exact NDK 3.2R4 IOExtPar.io_Status offset = 52 (UBYTE), sizeof == 62 */
                if (ior->io_Message.mn_Length >= 53U) {
                    ((uint8_t *)ior)[52] = 0;
                }
                io->io_Actual = 0;
                return 0;
            case 10U /* PDCMD_SETPARAMS */:
                if (ior->io_Message.mn_Length >= 62U) {
                    const uint8_t *raw = (const uint8_t *)ior;
                    g_par_params[u].pextflags = fs_rd32be(raw + 48);
                    g_par_params[u].parflags  = raw[53];
                    k68_memcpy(g_par_params[u].ptermarray, raw + 54, 8);
                    g_par_params[u].inited = 1;
                }
                return 0;
            case NSCMD_DEVICEQUERY: {
                static const UWORD cmds[] = {
                    CMD_RESET, CMD_READ, CMD_WRITE, CMD_CLEAR, CMD_STOP, CMD_START, CMD_FLUSH,
                    9U, 10U, NSCMD_DEVICEQUERY, 0
                };
                return fill_nsd_query(io, (UWORD)NSDEVTYPE_PARALLEL, 0, cmds);
            }
            default:
                ior->io_Error = (BYTE)IOERR_NOCMD;
                return IOERR_NOCMD;
        }
    }

    if (k68_stricmp(devName, "amiganet.device") == 0) {
        static BOOL g_s2_online = TRUE;
        static ULONG g_s2_tx_pkts = 0, g_s2_rx_pkts = 0, g_s2_reconfigs = 0;
        switch (raw_cmd) {
            case CMD_RESET:
            case CMD_FLUSH:
            case 11U /* S2_CONFIGINTERFACE */:
                g_s2_online = TRUE;
                g_s2_reconfigs++;
                return 0;
            case 23U /* S2_ONLINE */:
                g_s2_online = TRUE;
                return 0;
            case 22U /* S2_OFFLINE */:
                g_s2_online = FALSE;
                return 0;
            case 9U /* S2_DEVICEQUERY */:
                if (io->io_Data) {
                    uint8_t *q = (uint8_t *)io->io_Data;
                    uint32_t avail = fs_rd32be(q + 0);
                    if (avail >= 30U) {
                        fs_wr32be(q + 4, 30U);         /* SizeSupplied */
                        fs_wr32be(q + 8, 0U);          /* DevQueryFormat */
                        fs_wr32be(q + 12, 2U);         /* DeviceLevel = SANA-II v2 */
                        fs_wr16be(q + 16, 48U);        /* AddrFieldSize (bits) */
                        fs_wr32be(q + 18, 1500U);      /* MTU */
                        fs_wr32be(q + 22, 100000000U); /* BPS (100 Mbps) */
                        fs_wr32be(q + 26, 1U);         /* S2WireType_Ethernet */
                    }
                }
                return 0;
            case 10U /* S2_GETSTATIONADDRESS */: {
                uint32_t mlo = pv_r32(KPV_NET_BASE + 0x04);
                uint32_t mhi = pv_r32(KPV_NET_BASE + 0x08);
                uint8_t mac[6];
                mac[0] = (uint8_t)(mlo >> 24); mac[1] = (uint8_t)(mlo >> 16);
                mac[2] = (uint8_t)(mlo >> 8);  mac[3] = (uint8_t)mlo;
                mac[4] = (uint8_t)(mhi >> 8);  mac[5] = (uint8_t)mhi;
                if (ior->io_Message.mn_Length >= 74U) {
                    uint8_t *raw = (uint8_t *)ior;
                    k68_memcpy(raw + 52, mac, 6); /* ios2_SrcAddr */
                    k68_memcpy(raw + 68, mac, 6); /* ios2_DstAddr */
                }
                return 0;
            }
            case 12U /* S2_ADDMULTICASTADDRESS */:
            case 13U /* S2_DELMULTICASTADDRESS */:
            case 15U /* S2_TRACKTYPE */:
            case 16U /* S2_UNTRACKTYPE */:
            case 24U /* S2_ONEVENT */:
            case 25U /* S2_READORPHAN */:
            case 0xC004U /* S2_SANA2HOOK */:
                return 0;
            case 17U /* S2_GETTYPESTATS */:
            case 19U /* S2_GETSPECIALSTATS */:
                if (io->io_Data) {
                    k68_memset(io->io_Data, 0, io->io_Length ? io->io_Length : 64U);
                }
                return 0;
            case 18U /* S2_GETGLOBALSTATS */:
            case 0xC005U /* S2_GETEXTENDEDGLOBALSTATS */:
                if (io->io_Data) {
                    uint32_t sz = io->io_Length ? io->io_Length : 64U;
                    uint8_t *st = (uint8_t *)io->io_Data;
                    k68_memset(st, 0, sz);
                    k68_net_info_t ni;
                    net_get_info(&ni);
                    if (sz >= 24U) {
                        fs_wr32be(st + 0,  ni.rx_pkts + g_s2_rx_pkts);
                        fs_wr32be(st + 4,  ni.tx_pkts + g_s2_tx_pkts);
                        fs_wr32be(st + 20, g_s2_reconfigs);
                    }
                }
                return 0;
            case CMD_WRITE:
            case 26U /* S2_BROADCAST */:
            case 27U /* S2_MULTICAST */:
                if (!g_s2_online) { ior->io_Error = 1; return 1; }
                g_s2_tx_pkts++;
                io->io_Actual = io->io_Length;
                return 0;
            case CMD_READ:
                io->io_Actual = 0;
                return 0;
            case NSCMD_DEVICEQUERY: {
                static const UWORD cmds[] = {
                    CMD_RESET, CMD_READ, CMD_WRITE, CMD_FLUSH,
                    9U, 10U, 11U, 12U, 13U, 15U, 16U, 17U, 18U, 19U, 22U, 23U, 24U, 25U, 26U, 27U,
                    0xC004U, 0xC005U, NSCMD_DEVICEQUERY, 0
                };
                return fill_nsd_query(io, (UWORD)NSDEVTYPE_SANA2, 0, cmds);
            }
            default:
                ior->io_Error = (BYTE)IOERR_NOCMD;
                return IOERR_NOCMD;
        }
    }

    if (k68_stricmp(devName, "usbhid.device") == 0) {
        switch (raw_cmd) {
            case CMD_RESET:
            case CMD_CLEAR:
            case CMD_FLUSH:
                return 0;
            case CMD_READ:
                io->io_Actual = 0;
                return 0;
            case NSCMD_DEVICEQUERY: {
                static const UWORD cmds[] = { CMD_RESET, CMD_READ, CMD_CLEAR, CMD_FLUSH, NSCMD_DEVICEQUERY, 0 };
                return fill_nsd_query(io, (UWORD)NSDEVTYPE_INPUT, 0, cmds);
            }
            default:
                ior->io_Error = (BYTE)IOERR_NOCMD;
                return IOERR_NOCMD;
        }
    }

    if (k68_stricmp(devName, "lpr.device") == 0) {
        switch (raw_cmd) {
            case CMD_RESET:
            case CMD_FLUSH:
                return 0;
            case CMD_WRITE:
                if (io->io_Data && io->io_Length > 0) {
                    char msg[96];
                    (void)prn_write_job(NULL, (const uint8_t *)io->io_Data, io->io_Length, msg, sizeof(msg));
                    io->io_Actual = io->io_Length;
                }
                return 0;
            case NSCMD_DEVICEQUERY: {
                static const UWORD cmds[] = { CMD_RESET, CMD_WRITE, CMD_FLUSH, NSCMD_DEVICEQUERY, 0 };
                return fill_nsd_query(io, (UWORD)NSDEVTYPE_PRINTER, 0, cmds);
            }
            default:
                ior->io_Error = (BYTE)IOERR_NOCMD;
                return IOERR_NOCMD;
        }
    }

    if (k68_stricmp(devName, "nullmodem.device") == 0) {
        static uint8_t  g_nm_buf[2][1024];
        static uint32_t g_nm_r[2], g_nm_w[2], g_nm_cnt[2];
        uint32_t u = ((ULONG)(uintptr_t)ior->io_Unit) & 1U;
        uint32_t peer = u ^ 1U;
        switch (raw_cmd) {
            case CMD_RESET:
            case CMD_CLEAR:
            case CMD_FLUSH:
                g_nm_r[u] = g_nm_w[u] = g_nm_cnt[u] = 0U;
                return 0;
            case CMD_WRITE:
                if (io->io_Data && io->io_Length > 0) {
                    const uint8_t *src = (const uint8_t *)io->io_Data;
                    ULONG wr = 0U;
                    while (wr < io->io_Length && g_nm_cnt[peer] < sizeof(g_nm_buf[0])) {
                        g_nm_buf[peer][g_nm_w[peer]] = src[wr++];
                        g_nm_w[peer] = (g_nm_w[peer] + 1U) % sizeof(g_nm_buf[0]);
                        g_nm_cnt[peer]++;
                    }
                    io->io_Actual = wr;
                }
                return 0;
            case CMD_READ:
                if (io->io_Data && io->io_Length > 0) {
                    uint8_t *dst = (uint8_t *)io->io_Data;
                    ULONG rd = 0U;
                    while (rd < io->io_Length && g_nm_cnt[u] > 0U) {
                        dst[rd++] = g_nm_buf[u][g_nm_r[u]];
                        g_nm_r[u] = (g_nm_r[u] + 1U) % sizeof(g_nm_buf[0]);
                        g_nm_cnt[u]--;
                    }
                    io->io_Actual = rd;
                }
                return 0;
            case 9U /* SDCMD_QUERY */:
                io->io_Actual = g_nm_cnt[u];
                if (ior->io_Message.mn_Length >= 82U) {
                    ((uint8_t *)ior)[80] = 0; ((uint8_t *)ior)[81] = 0;
                }
                return 0;
            case 11U /* SDCMD_SETPARAMS */:
                return 0;
            case NSCMD_DEVICEQUERY: {
                static const UWORD cmds[] = { CMD_RESET, CMD_READ, CMD_WRITE, CMD_CLEAR, CMD_FLUSH, 9U, 11U, NSCMD_DEVICEQUERY, 0 };
                return fill_nsd_query(io, (UWORD)NSDEVTYPE_SERIAL, 0, cmds);
            }
            default:
                ior->io_Error = (BYTE)IOERR_NOCMD;
                return IOERR_NOCMD;
        }
    }

    if (k68_stricmp(devName, "telser.device") == 0) {
        static uint8_t  g_ts_buf[512];
        static uint32_t g_ts_r = 0, g_ts_w = 0, g_ts_cnt = 0;
        static int      g_ts_sock = -1;
        switch (raw_cmd) {
            case CMD_RESET:
            case CMD_CLEAR:
            case CMD_FLUSH:
                if (g_ts_sock >= 0) { (void)bsd_close_socket(g_ts_sock); g_ts_sock = -1; }
                g_ts_r = g_ts_w = g_ts_cnt = 0U;
                return 0;
            case CMD_WRITE:
                if (io->io_Data && io->io_Length > 0) {
                    const uint8_t *src = (const uint8_t *)io->io_Data;
                    if (g_ts_sock >= 0) {
                        int s = bsd_send(g_ts_sock, src, io->io_Length, 0);
                        io->io_Actual = (s > 0) ? (ULONG)s : 0U;
                        return (s >= 0) ? 0 : 1;
                    }
                    char cmdbuf[128];
                    ULONG cl = (io->io_Length < sizeof(cmdbuf) - 1U) ? io->io_Length : (sizeof(cmdbuf) - 1U);
                    k68_memcpy(cmdbuf, src, cl);
                    cmdbuf[cl] = '\0';
                    const char *rep = "\r\nOK\r\n";
                    if (k68_strnicmp(cmdbuf, "ATI", 3) == 0) rep = "\r\nAmigaOS68k Telser 47.1\r\nOK\r\n";
                    else if (k68_strnicmp(cmdbuf, "ATDT", 4) == 0) {
                        const char *hp = cmdbuf + 4;
                        while (*hp == ' ' || *hp == '\t') hp++;
                        char host[64]; size_t hi = 0;
                        while (*hp && *hp != ':' && *hp != '\r' && *hp != '\n' && *hp != ' ' && hi + 1 < sizeof(host)) host[hi++] = *hp++;
                        host[hi] = '\0';
                        uint32_t port = 23U;
                        if (*hp == ':') { hp++; port = 0; while (*hp >= '0' && *hp <= '9') port = port * 10U + (uint32_t)(*hp++ - '0'); }
                        uint32_t ip_be = 0U;
                        int ok = 0;
                        if (host[0] && port > 0U && port <= 65535U && net_dns_resolve(host, &ip_be) == 0) {
                            int s = bsd_socket(2, 1, 0);
                            if (s >= 0) {
                                k68_sockaddr_in_t sa; k68_memset(&sa, 0, sizeof(sa));
                                sa.sin_family = 2;
                                sa.sin_port = (uint16_t)(((port & 0xFFU) << 8) | ((port >> 8) & 0xFFU));
                                sa.sin_addr = ip_be;
                                if (bsd_connect(s, &sa, sizeof(sa)) == 0) { g_ts_sock = s; ok = 1; }
                                else bsd_close_socket(s);
                            }
                        }
                        rep = ok ? "\r\nCONNECT 115200\r\n" : "\r\nNO CARRIER\r\n";
                    }
                    for (const char *p = rep; *p && g_ts_cnt < sizeof(g_ts_buf); p++) {
                        g_ts_buf[g_ts_w] = (uint8_t)*p;
                        g_ts_w = (g_ts_w + 1U) % sizeof(g_ts_buf);
                        g_ts_cnt++;
                    }
                    io->io_Actual = io->io_Length;
                }
                return 0;
            case CMD_READ:
                if (io->io_Data && io->io_Length > 0) {
                    uint8_t *dst = (uint8_t *)io->io_Data;
                    if (g_ts_sock >= 0 && g_ts_cnt == 0U) {
                        int r = bsd_recv(g_ts_sock, dst, io->io_Length, 0);
                        io->io_Actual = (r > 0) ? (ULONG)r : 0U;
                        return (r >= 0) ? 0 : 1;
                    }
                    ULONG rd = 0U;
                    while (rd < io->io_Length && g_ts_cnt > 0U) {
                        dst[rd++] = g_ts_buf[g_ts_r];
                        g_ts_r = (g_ts_r + 1U) % sizeof(g_ts_buf);
                        g_ts_cnt--;
                    }
                    io->io_Actual = rd;
                }
                return 0;
            case 9U /* SDCMD_QUERY */:
                io->io_Actual = g_ts_cnt;
                return 0;
            case 11U /* SDCMD_SETPARAMS */:
                return 0;
            case NSCMD_DEVICEQUERY: {
                static const UWORD cmds[] = { CMD_RESET, CMD_READ, CMD_WRITE, CMD_CLEAR, CMD_FLUSH, 9U, 11U, NSCMD_DEVICEQUERY, 0 };
                return fill_nsd_query(io, (UWORD)NSDEVTYPE_SERIAL, 0, cmds);
            }
            default:
                ior->io_Error = (BYTE)IOERR_NOCMD;
                return IOERR_NOCMD;
        }
    }

    if (k68_stricmp(devName, "ahi.device") == 0) {
        return ahi_dev_dispatch(ior);
    }

    if (k68_stricmp(devName, "midi.device") == 0) {
        extern LONG midi_dev_dispatch(struct IORequest *ior);
        return midi_dev_dispatch(ior);
    }
    if (k68_stricmp(devName, "scanner.device") == 0) {
        extern LONG scanner_dev_dispatch(struct IORequest *ior);
        return scanner_dev_dispatch(ior);
    }

    if (k68_stricmp(devName, "audio.device") == 0) {
        static UWORD g_aud_key[4];
        static UWORD g_aud_next_key = 1;
        static BYTE  g_aud_prec[4];
        static UBYTE g_aud_locked = 0;
        static UWORD g_aud_per = 322, g_aud_vol = 64;
        /* Exact NDK 3.2R4 struct IOAudio offsets (sizeof == 68):
         *   ioa_AllocKey@32 (UWORD), ioa_Data@34 (UBYTE*), ioa_Length@38 (ULONG),
         *   ioa_Period@42 (UWORD), ioa_Volume@44 (UWORD), ioa_Cycles@46 (UWORD) */
        const UBYTE *raw = (const UBYTE *)ior;
        UBYTE *raw_rw = (UBYTE *)ior;
        switch (raw_cmd) {
            case 32U /* ADCMD_ALLOCATE */: {
                UBYTE mask = 0;
                if (ior->io_Message.mn_Length >= 42U) {
                    const UBYTE *maps = (const UBYTE *)(uintptr_t)fs_rd32be(raw + 34);
                    ULONG nmaps = fs_rd32be(raw + 38);
                    if (maps && nmaps > 0U) {
                        for (ULONG i = 0; i < nmaps; i++) {
                            UBYTE m = (UBYTE)(maps[i] & 0x0FU);
                            if (m == 0U) continue;
                            int ok = 1;
                            for (int c = 0; c < 4; c++) {
                                if ((m & (1U << c)) && g_aud_key[c] != 0U) { ok = 0; break; }
                            }
                            if (ok) { mask = m; break; }
                        }
                    } else {
                        mask = 0x01U;
                    }
                } else {
                    mask = 0x01U;
                }
                if (mask == 0U) {
                    ior->io_Error = (BYTE)ADIOERR_ALLOCFAILED;
                    return ADIOERR_ALLOCFAILED;
                }
                UWORD key = fs_rd16be(raw + 32);
                if (key == 0U) { key = g_aud_next_key++; if (g_aud_next_key == 0U) g_aud_next_key = 1U; }
                for (int c = 0; c < 4; c++) {
                    if (mask & (1U << c)) {
                        g_aud_key[c] = key;
                        g_aud_prec[c] = ior->io_Message.mn_Node.ln_Pri;
                    }
                }
                ior->io_Unit = (struct Unit *)(uintptr_t)mask;
                if (ior->io_Message.mn_Length >= 34U) fs_wr16be(raw_rw + 32, key);
                return 0;
            }
            case 9U /* ADCMD_FREE */: {
                UBYTE mask = (UBYTE)((uintptr_t)ior->io_Unit & 0x0FU);
                UWORD key = (ior->io_Message.mn_Length >= 34U) ? fs_rd16be(raw + 32) : 0U;
                for (int c = 0; c < 4; c++) {
                    if ((!mask || (mask & (1U << c))) && (!key || g_aud_key[c] == key)) {
                        g_aud_key[c] = 0U;
                        g_aud_locked &= (UBYTE)~(1U << c);
                    }
                }
                return 0;
            }
            case 10U /* ADCMD_SETPREC */: {
                UBYTE mask = (UBYTE)((uintptr_t)ior->io_Unit & 0x0FU);
                for (int c = 0; c < 4; c++) {
                    if (mask & (1U << c)) g_aud_prec[c] = ior->io_Message.mn_Node.ln_Pri;
                }
                return 0;
            }
            case 11U /* ADCMD_FINISH */:
                pv_w32(KPV_AUD_BASE + 0x00, 4);
                return 0;
            case 12U /* ADCMD_PERVOL */:
                if (ior->io_Message.mn_Length >= 46U) {
                    UWORD p = fs_rd16be(raw + 42);
                    UWORD v = fs_rd16be(raw + 44);
                    if (p) g_aud_per = p;
                    g_aud_vol = (v <= 64U) ? v : 64U;
                }
                return 0;
            case 13U /* ADCMD_LOCK */:
                g_aud_locked |= (UBYTE)((uintptr_t)ior->io_Unit & 0x0FU);
                return 0;
            case 14U /* ADCMD_WAITCYCLE */:
                return 0;
            case CMD_READ: {
                UBYTE mask = 0;
                for (int c = 0; c < 4; c++) if (g_aud_key[c]) mask |= (UBYTE)(1U << c);
                io->io_Actual = (ULONG)mask;
                return 0;
            }
            case CMD_WRITE:
                if (ior->io_Message.mn_Length >= 46U) {
                    const signed char *s8 = (const signed char *)(uintptr_t)fs_rd32be(raw + 34);
                    ULONG len = fs_rd32be(raw + 38);
                    UWORD period = fs_rd16be(raw + 42);
                    UWORD vol = fs_rd16be(raw + 44);
                    if (!period) period = g_aud_per;
                    if (vol > 64U) vol = g_aud_vol;
                    if (s8 && len > 0U) {
                        ULONG plen = (len > 65536U) ? 65536U : len;
                        UBYTE *u8 = (UBYTE *)k68_malloc(plen);
                        if (u8) {
                            for (ULONG i = 0; i < plen; i++) {
                                int smp = ((int)s8[i] * (int)vol) / 64;
                                u8[i] = (UBYTE)(smp + 128);
                            }
                            ULONG rate = (period >= 74U && period <= 886U) ? (3546895U / (ULONG)period) : 11025U;
                            if (rate < 4000U) rate = 4000U;
                            if (rate > 48000U) rate = 48000U;
                            pv_w32(KPV_AUD_BASE + 0x04, rate);
                            pv_w32(KPV_AUD_BASE + 0x08, (1U << 8) | 8U);
                            pv_w32(KPV_AUD_BASE + 0x00, 1);
                            pv_w32(KPV_AUD_BASE + 0x0C, k68_pv_buf_to_pa(u8));
                            pv_w32(KPV_AUD_BASE + 0x10, plen);
                            pv_w32(KPV_AUD_BASE + 0x00, 2);
                            pv_w32(KPV_AUD_BASE + 0x00, 3);
                            k68_free(u8);
                        }
                    }
                }
                return 0;
            case CMD_STOP:
            case CMD_FLUSH:
            case CMD_RESET:
            case CMD_START:
                if (raw_cmd != CMD_START) pv_w32(KPV_AUD_BASE + 0x00, 4);
                return 0;
            case NSCMD_DEVICEQUERY: {
                static const UWORD cmds[] = {
                    CMD_RESET, CMD_READ, CMD_WRITE, CMD_STOP, CMD_START, CMD_FLUSH,
                    9U, 10U, 11U, 12U, 13U, 14U, 32U, NSCMD_DEVICEQUERY, 0
                };
                return fill_nsd_query(io, (UWORD)NSDEVTYPE_AUDIOARD, 0, cmds);
            }
            default:
                ior->io_Error = (BYTE)IOERR_NOCMD;
                return IOERR_NOCMD;
        }
    }

    if (k68_stricmp(devName, "narrator.device") == 0) {
        switch (raw_cmd) {
            case CMD_WRITE:
                if (io->io_Data && io->io_Length > 0) {
                    ULONG len = io->io_Length;
                    if (len > 511U) len = 511U;
                    char ph[512];
                    k68_memcpy(ph, io->io_Data, len);
                    ph[len] = '\0';
                    int speed_pct = 100, pitch_pct = 100, mode = NARRATOR_MODE_NATURAL, vol_64 = 64;
                    ULONG play_rate = NARRATOR_SAMPLE_RATE;
                    BOOL female = FALSE;
                    if (ior->io_Message.mn_Length >= 56U) {
                        const UBYTE *raw = (const UBYTE *)ior;
                        UWORD nrate  = fs_rd16be(raw + 48);
                        UWORD npitch = fs_rd16be(raw + 50);
                        UWORD nmode  = fs_rd16be(raw + 52);
                        UWORD nsex   = fs_rd16be(raw + 54);
                        if (nrate >= 40U && nrate <= 400U) speed_pct = (int)(((ULONG)nrate * 100U) / 150U);
                        if (npitch >= 65U && npitch <= 320U) pitch_pct = (int)(((ULONG)npitch * 100U) / 110U);
                        if (nmode <= 2U) mode = (int)nmode;
                        if (nsex == 1U) female = TRUE;
                        if (ior->io_Message.mn_Length >= 64U) {
                            UWORD nvol = fs_rd16be(raw + 62);
                            if (nvol > 0U && nvol <= 64U) vol_64 = (int)nvol;
                        }
                        if (ior->io_Message.mn_Length >= 66U) {
                            UWORD nfreq = fs_rd16be(raw + 64);
                            if (nfreq >= 5000U && nfreq <= 28000U && nfreq != 22200U) {
                                ULONG scaled = ((ULONG)NARRATOR_SAMPLE_RATE * (ULONG)nfreq) / 22200U;
                                if (scaled >= 8000U && scaled <= 32000U) play_rate = scaled;
                            }
                        }
                    }
                    int16_t *pcm = (int16_t *)k68_malloc((size_t)NARRATOR_MAX_SAMPLES * sizeof(int16_t));
                    if (pcm) {
                        ULONG n = narrator_synth_phonemes_ex(ph, pitch_pct, speed_pct, female, mode, vol_64, pcm, NARRATOR_MAX_SAMPLES);
                        if (n > 0U) narrator_play_pcm16(pcm, n, play_rate);
                        k68_free(pcm);
                    }
                    io->io_Actual = io->io_Length;
                }
                return 0;
            case CMD_READ:
                /* Exact NDK 3.2R4 struct mouth_rb: width@88, height@89 */
                if (ior->io_Message.mn_Length >= 90U) {
                    UBYTE *raw = (UBYTE *)ior;
                    raw[88] = 0; /* mouth width */
                    raw[89] = 0; /* mouth height */
                    io->io_Actual = 2U;
                }
                return 0;
            case CMD_STOP:
            case CMD_FLUSH:
            case CMD_RESET:
            case CMD_START:
                if (raw_cmd != CMD_START) pv_w32(KPV_AUD_BASE + 0x00, 4);
                return 0;
            case NSCMD_DEVICEQUERY: {
                static const UWORD cmds[] = {
                    CMD_RESET, CMD_READ, CMD_WRITE, CMD_STOP, CMD_START, CMD_FLUSH,
                    NSCMD_DEVICEQUERY, 0
                };
                return fill_nsd_query(io, (UWORD)NSDEVTYPE_UNKNOWN, 0, cmds);
            }
            default:
                ior->io_Error = (BYTE)IOERR_NOCMD;
                return IOERR_NOCMD;
        }
    }

    ior->io_Error = (BYTE)IOERR_NOCMD;
    return IOERR_NOCMD;
}

/* ==================== Resources ==================== */
static uint8_t g_battmem_store[32];
static uint32_t g_potgo_bits = 0xFFFFU;
static char *g_misc_owners[4] = { NULL, NULL, NULL, NULL };
static ULONG g_battclock_offset = 0;
static struct FileSysResource g_fsr;

void  bc_ResetBattClock(void) { g_battclock_offset = 0; }
ULONG bc_ReadBattClock(void) {
    uint32_t u = k68_rtc_now_sec();
    ULONG am = (u > 252460800U) ? (u - 252460800U) : u;
    return am + g_battclock_offset;
}
void  bc_WriteBattClock(ULONG secs) {
    uint32_t u = k68_rtc_now_sec();
    ULONG am = (u > 252460800U) ? (u - 252460800U) : u;
    g_battclock_offset = secs - am;
}

static UWORD g_inp_qual = 0;
UWORD inp_PeekQualifier(void) { return g_inp_qual; }

void bm_ObtainSemaphore(void)  { }
void bm_ReleaseSemaphore(void) { }
ULONG bm_ReadBattMem(APTR buf, ULONG offset, ULONG len) {
    if (!buf || offset + len > (ULONG)(sizeof(g_battmem_store) * 8U)) return 1;
    uint8_t *d = (uint8_t *)buf;
    ULONG nbytes = (len + 7U) / 8U;
    k68_memset(d, 0, nbytes);
    for (ULONG i = 0; i < len; i++) {
        ULONG sbit = offset + i;
        uint8_t bit = (uint8_t)((g_battmem_store[sbit >> 3] >> (7U - (sbit & 7U))) & 1U);
        if (bit) d[i >> 3] |= (uint8_t)(1U << (7U - (i & 7U)));
    }
    return 0;
}
ULONG bm_WriteBattMem(CONST_APTR buf, ULONG offset, ULONG len) {
    if (!buf || offset + len > (ULONG)(sizeof(g_battmem_store) * 8U)) return 1;
    const uint8_t *s = (const uint8_t *)buf;
    for (ULONG i = 0; i < len; i++) {
        ULONG dbit = offset + i;
        uint8_t bit = (uint8_t)((s[i >> 3] >> (7U - (i & 7U))) & 1U);
        uint8_t mask = (uint8_t)(1U << (7U - (dbit & 7U)));
        if (bit) g_battmem_store[dbit >> 3] |= mask;
        else     g_battmem_store[dbit >> 3] &= (uint8_t)~mask;
    }
    return 0;
}

char *misc_AllocMiscResource(ULONG unitNum, const char *name) {
    if (unitNum >= 4) return (char *)"INVALID";
    if (g_misc_owners[unitNum]) return g_misc_owners[unitNum];
    g_misc_owners[unitNum] = (char *)(name ? name : "owner");
    return NULL;
}
void misc_FreeMiscResource(ULONG unitNum) {
    if (unitNum < 4) g_misc_owners[unitNum] = NULL;
}

UWORD potgo_AllocPotBits(ULONG bits) { return (UWORD)(bits & 0xFFFFU); }
void  potgo_FreePotBits(ULONG bits)  { (void)bits; }
void  potgo_WritePotgo(ULONG word, ULONG mask) { g_potgo_bits = (g_potgo_bits & ~mask) | (word & mask); }

APTR  cia_AddICRVector(LONG icrBit, APTR interrupt) { (void)icrBit; (void)interrupt; return NULL; }
void  cia_RemICRVector(LONG icrBit, APTR interrupt) { (void)icrBit; (void)interrupt; }
WORD  cia_AbleICR(LONG mask) { (void)mask; return 0; }
WORD  cia_SetICR(LONG mask)  { (void)mask; return 0; }

BOOL  disk_AllocUnit(LONG unitNum) { (void)unitNum; return TRUE; }
void  disk_FreeUnit(LONG unitNum)  { (void)unitNum; }
APTR  disk_GetUnit(APTR uptr)      { return uptr; }
void  disk_GiveUnit(void)          { }
LONG  disk_GetUnitID(LONG unitNum) { (void)unitNum; return 0; } /* DRT_AMIGA */
LONG  disk_ReadUnitID(LONG unitNum){ (void)unitNum; return 0; }

struct FileSysResource *sys_get_filesysres(void) {
    if (!g_fsr.fsr_Creator) {
        g_fsr.fsr_Node.ln_Type = NT_RESOURCE;
        g_fsr.fsr_Node.ln_Name = "FileSystem.resource";
        g_fsr.fsr_Creator = "Ai X Rom v.07 (KS 40.68 compat)";
        exec_new_list(&g_fsr.fsr_FileSysEntries, NT_RESOURCE);
    }
    return &g_fsr;
}

ULONG card_OwnCard(APTR handle) { (void)handle; return 1; } /* no card */
void  card_ReleaseCard(APTR handle, ULONG flags) { (void)handle; (void)flags; }
APTR  card_GetCardMap(void) { return NULL; }
ULONG card_IfAmigaXIP(APTR handle) { (void)handle; return 0; }

/* ==================== expansion.library v40.2 ==================== */
#define MAX_CONFIG_DEVS 8
static uint8_t *g_cfgdevs[MAX_CONFIG_DEVS];
static int g_cfgdev_cnt = 0;
static APTR g_cur_binding = NULL;

APTR exp_AllocConfigDev(void) {
    return exec_alloc_mem(68, MEMF_PUBLIC | MEMF_CLEAR);
}
void exp_FreeConfigDev(APTR cd) {
    if (cd) exec_free_mem(cd, 68);
}
void exp_AddConfigDev(APTR cd) {
    if (cd && g_cfgdev_cnt < MAX_CONFIG_DEVS) g_cfgdevs[g_cfgdev_cnt++] = (uint8_t *)cd;
}
APTR exp_FindConfigDev(APTR oldcd, LONG man, LONG prod) {
    int start = 0;
    if (oldcd) {
        for (int i = 0; i < g_cfgdev_cnt; i++) {
            if (g_cfgdevs[i] == (uint8_t *)oldcd) { start = i + 1; break; }
        }
    }
    for (int i = start; i < g_cfgdev_cnt; i++) {
        uint8_t *cd = g_cfgdevs[i];
        LONG cm = (LONG)(((UWORD)cd[18] << 8) | cd[19]);
        LONG cp = (LONG)cd[17];
        if ((man < 0 || cm == man) && (prod < 0 || cp == prod)) return cd;
    }
    return NULL;
}
APTR exp_MakeDosNode(const ULONG *parm) {
    (void)parm;
    return exec_alloc_mem(44, MEMF_PUBLIC | MEMF_CLEAR);
}
BOOL exp_AddDosNode(LONG pri, ULONG flags, APTR node) { (void)pri; (void)flags; (void)node; return TRUE; }
ULONG exp_GetCurrentBinding(APTR cb, ULONG sz) {
    if (cb && g_cur_binding && sz > 0) k68_memcpy(cb, g_cur_binding, sz < 16 ? sz : 16);
    return sz;
}
void exp_SetCurrentBinding(APTR cb, ULONG sz) {
    (void)sz;
    g_cur_binding = cb;
}

/* ==================== lowlevel.library v40.1 ==================== */
static ULONG g_ll_last_ms = 0;
ULONG ll_ReadJoyPort(ULONG port) { (void)port; return 0; } /* JP_TYPE_NOTAVAIL */
UBYTE ll_GetLanguageSelection(void) { return 1; } /* LANG_ENGLISH */
ULONG ll_GetKey(void) { return 0xFFFFFFFFU; }
void  ll_QueryKeys(APTR queryArr, ULONG arrSize) { if (queryArr && arrSize) k68_memset(queryArr, 0, arrSize * 4U); }
ULONG ll_ElapsedTime(struct EClockVal *ctx) {
    ULONG now = pv_r32(KPV_RTC_BASE + 0x08);
    ULONG diff = now - g_ll_last_ms;
    g_ll_last_ms = now;
    if (ctx) { ctx->ev_hi = 0; ctx->ev_lo = diff * 715U; }
    return (ULONG)((diff * 65536ULL) / 1000ULL);
}
ULONG ll_SystemControlA(const struct TagItem *tags) { (void)tags; return 0; }
APTR  ll_AddTimerInt(APTR intRoutine, APTR intData) { (void)intRoutine; (void)intData; return NULL; }
void  ll_RemTimerInt(APTR h) { (void)h; }
void  ll_StartTimerInt(APTR h, ULONG timeInterval, BOOL continuous) { (void)h; (void)timeInterval; (void)continuous; }
void  ll_StopTimerInt(APTR h) { (void)h; }
APTR  ll_AddKBInt(APTR r, APTR d) { (void)r; (void)d; return NULL; }
void  ll_RemKBInt(APTR h) { (void)h; }
APTR  ll_AddVBlankInt(APTR r, APTR d) { (void)r; (void)d; return NULL; }
void  ll_RemVBlankInt(APTR h) { (void)h; }

/* ==================== nonvolatile.library v40.1 (backed by ENVARC:NV/) ==================== */
static void nv_build_path(const char *app, const char *item, char *out, size_t sz) {
    k68_snprintf(out, sz, "ENVARC:NV/%s_%s.nv", app ? app : "app", item ? item : "item");
}
APTR nv_GetCopyNV(const char *app, const char *item, BOOL killReq) {
    (void)killReq;
    char path[160]; nv_build_path(app, item, path, sizeof(path));
    fs_stat_t st;
    if (vfs_stat(path, &st) != 0 || st.size == 0 || st.size > 65536U) return NULL;
    APTR buf = exec_alloc_vec((ULONG)st.size + 1U, MEMF_PUBLIC | MEMF_CLEAR);
    if (!buf) return NULL;
    uint32_t rd = 0;
    if (vfs_read_all(path, buf, (uint32_t)st.size, &rd) != 0) {
        exec_free_vec(buf);
        return NULL;
    }
    return buf;
}
void nv_FreeNVData(APTR data) { if (data) exec_free_vec(data); }
UWORD nv_StoreNV(const char *app, const char *item, CONST_APTR data, ULONG len, BOOL killReq) {
    (void)killReq;
    if (!app || !item || !data) return 1; /* NVERR_BADNAME */
    fs_stat_t st;
    if (vfs_stat("ENVARC:NV", &st) != 0) (void)vfs_mkdir("ENVARC:NV");
    char path[160]; nv_build_path(app, item, path, sizeof(path));
    return (vfs_write_all(path, data, len * 10U) == 0) ? 0 : 3; /* length in 10-byte units per NDK */
}
BOOL nv_DeleteNV(const char *app, const char *item, BOOL killReq) {
    (void)killReq;
    char path[160]; nv_build_path(app, item, path, sizeof(path));
    return vfs_unlink(path) == 0;
}
APTR nv_GetNVInfo(BOOL killReq) {
    (void)killReq;
    ULONG *info = (ULONG *)exec_alloc_vec(8, MEMF_PUBLIC | MEMF_CLEAR);
    if (info) { info[0] = 65536U; info[1] = 32768U; }
    return info;
}
APTR nv_GetNVList(const char *app, BOOL killReq) { (void)app; (void)killReq; return NULL; }
BOOL nv_SetNVProtection(const char *app, const char *item, LONG mask, BOOL killReq) { (void)app; (void)item; (void)mask; (void)killReq; return TRUE; }

/* ==================== realtime.library v40.2 ==================== */
static ULONG g_rt_lock_token = 1;
APTR rt_LockRealTime(ULONG lockType) { (void)lockType; return &g_rt_lock_token; }
void rt_UnlockRealTime(APTR lock)   { (void)lock; }
APTR rt_CreatePlayerA(const struct TagItem *tags) { (void)tags; return exec_alloc_mem(32, MEMF_PUBLIC | MEMF_CLEAR); }
void rt_DeletePlayer(APTR player)   { if (player) exec_free_mem(player, 32); }
BOOL rt_SetPlayerAttrsA(APTR player, const struct TagItem *tags) { (void)player; (void)tags; return TRUE; }
LONG rt_SetConductorState(APTR player, ULONG state, LONG time) { (void)player; (void)state; (void)time; return 0; }
APTR rt_NextConductor(APTR prev)    { (void)prev; return NULL; }
APTR rt_FindConductor(const char *name) { (void)name; return NULL; }
ULONG rt_GetPlayerAttrsA(APTR player, const struct TagItem *tags) { (void)player; (void)tags; return 0; }

/* ==================== translator.library v43.1 ==================== */
LONG trans_Translate(const char *in, LONG inlen, STRPTR out, LONG outlen) {
    return narrator_translate_english(in, inlen, out, outlen);
}

/* ==================== colorwheel.library NDK ABI Adapters ==================== */
void cw_ConvertHSBToRGB_lvo(const struct ColorWheelHSB *hsb, struct ColorWheelRGB *rgb) {
    if (!hsb || !rgb) return;
    ULONG h = (ULONG)(((uint64_t)hsb->cw_Hue * 360ULL) >> 32);
    ULONG s = hsb->cw_Saturation >> 24;
    ULONG b = hsb->cw_Brightness >> 24;
    ULONG packed = ConvertHSBToRGB(h, s, b);
    rgb->cw_Red   = ((packed >> 16) & 0xFFU) * 0x01010101U;
    rgb->cw_Green = ((packed >> 8)  & 0xFFU) * 0x01010101U;
    rgb->cw_Blue  = (packed & 0xFFU) * 0x01010101U;
}

void cw_ConvertRGBToHSB_lvo(const struct ColorWheelRGB *rgb, struct ColorWheelHSB *hsb) {
    if (!rgb || !hsb) return;
    ULONG packed = 0xFF000000U | ((rgb->cw_Red >> 24) << 16) | ((rgb->cw_Green >> 24) << 8) | (rgb->cw_Blue >> 24);
    ULONG h = 0, s = 0, b = 0;
    ConvertRGBToHSB(packed, &h, &s, &b);
    hsb->cw_Hue        = (ULONG)(((uint64_t)(h % 360U) << 32) / 360ULL);
    hsb->cw_Saturation = s * 0x01010101U;
    hsb->cw_Brightness = b * 0x01010101U;
}

/* ==================== OS 3.2 ReAction / BOOPSI Class Libraries (implemented in reaction_classes.c) ==================== */
extern struct IClass *reaction_get_class(int idx);
extern struct IClass *PAGE_GetClass(void);

static const struct {
    const char *name;
    UWORD       neg_sz;
} g_rx_lib_defs[39] = {
    { "window.class",                60 },
    { "requester.class",             60 },
    { "gadgets/layout.gadget",       84 },
    { "gadgets/button.gadget",       60 },
    { "gadgets/string.gadget",       60 },
    { "gadgets/checkbox.gadget",     60 },
    { "gadgets/chooser.gadget",      78 },
    { "gadgets/listbrowser.gadget", 132 },
    { "gadgets/integer.gadget",      60 },
    { "gadgets/clicktab.gadget",     66 },
    { "gadgets/scroller.gadget",     60 },
    { "gadgets/slider.gadget",       60 },
    { "images/bevel.image",          60 },
    { "images/label.image",          60 },
    { "images/bitmap.image",         60 },
    { "images/penmap.image",         60 },
    { "gadgets/fuelgauge.gadget",    60 },
    { "gadgets/radiobutton.gadget",  66 },
    { "gadgets/space.gadget",        60 },
    { "gadgets/speedbar.gadget",     66 },
    { "gadgets/getfile.gadget",      60 },
    { "gadgets/getfont.gadget",      60 },
    { "gadgets/getscreenmode.gadget",60 },
    { "gadgets/texteditor.gadget",   60 },
    { "images/glyph.image",          60 },
    { "arexx.class",                 60 },
    { "gadgets/page.gadget",         48 },
    { "gadgets/datebrowser.gadget",  60 },
    { "gadgets/virtual.gadget",      54 },
    { "images/drawlist.image",       48 },
    { "gadgets/getcolor.gadget",     48 },
    { "gadgets/palette.gadget",      48 },
    { "gadgets/sketchboard.gadget",  48 },
    { "gadgets/colorwheel.gadget",   48 },
    { "gadgets/gradientslider.gadget",48 },
    { "gadgets/tapedeck.gadget",     48 },
    { "gadgets/tabs.gadget",         48 },
    { "gadgets/listview.gadget",     48 },
    { "images/led.image",            48 },
};

void sys_libs_register_all(void) {
    /* Seed default Autoconfig expansion device (AmigaOS68k Virtual PCI Bridge) */
    uint8_t *cd = (uint8_t *)exp_AllocConfigDev();
    if (cd) {
        cd[17] = 1;       /* er_Product */
        cd[18] = 0x07;    /* er_Manufacturer = 2011 (0x07DB) */
        cd[19] = 0xDB;
        exp_AddConfigDev(cd);
    }
    /* Register PicassoIV Zorro III RTG board (Village Tronic: Manuf 2167, Prod 24, 16 MiB VRAM) */
    uint8_t *piv = (uint8_t *)exp_AllocConfigDev();
    if (piv) {
        piv[16] = 0x80;   /* er_Type = ERT_ZORROIII */
        piv[17] = (uint8_t)PICASSOIV_PROD_ID;
        piv[18] = (uint8_t)(PICASSOIV_MANUF_ID >> 8);
        piv[19] = (uint8_t)(PICASSOIV_MANUF_ID & 0xFF);
        fs_wr32be(piv + 32, PICASSOIV_VRAM_BASE);
        fs_wr32be(piv + 36, PICASSOIV_VRAM_SIZE);
        exp_AddConfigDev(piv);
    }
    rtg_seed_picasso_modes();
#ifdef PFS3_FREESTANDING
    {
        extern void intuition_register_base_classes(void);
        intuition_register_base_classes();
    }
#endif
    /* Pre-register all 39 OS 3.2 ReAction/BOOPSI class libraries with exact LVO jump table sizes */
    for (int i = 0; i < 39; i++) {
        exec_register_library(g_rx_lib_defs[i].name, 47, 10, g_rx_lib_defs[i].name, NULL, g_rx_lib_defs[i].neg_sz);
        (void)reaction_get_class(i);
    }
#ifdef PFS3_FREESTANDING
    mui_init();
#endif
}
