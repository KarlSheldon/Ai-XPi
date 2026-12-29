/* Clean-room xadmaster.library v13.1 (on-disk Amiga Hunk shared library).
 * Exact public xadmaster_lib.fd ABI (25 LVOs: -30..-174).
 * Built-in clean-room ZIP (Store/Deflate), TAR (ustar), GZIP, and LHA (-lh0-) clients.
 * 0 B ROM cost — staged into SYS:Libs/xadmaster.library.
 */
#include "zlib_core.h"

#define XAD_INSIZE        (TAG_USER + 1U)
#define XAD_INFILENAME    (TAG_USER + 2U)
#define XAD_INFILEHANDLE  (TAG_USER + 3U)
#define XAD_INMEMORY      (TAG_USER + 4U)
#define XAD_OUTSIZE       (TAG_USER + 10U)
#define XAD_OUTFILENAME   (TAG_USER + 11U)
#define XAD_OUTFILEHANDLE (TAG_USER + 12U)
#define XAD_OUTMEMORY     (TAG_USER + 13U)
#define XAD_OBJNAMESIZE   (TAG_USER + 20U)
#define XAD_ENTRYNUMBER   (TAG_USER + 52U)

#define XADOBJ_ARCHIVEINFO 1UL
#define XADOBJ_FILEINFO    2UL
#define XADOBJ_DISKINFO    3UL
#define XADOBJ_HOOKPARAM   4UL
#define XADOBJ_MEMBLOCK    0x0100UL

#define XADERR_OK           0L
#define XADERR_UNKNOWN      1L
#define XADERR_BADPARAMS    4L
#define XADERR_NOMEMORY     5L
#define XADERR_ILLEGALDATA  6L
#define XADERR_NOTSUPPORTED 7L
#define XADERR_FILETYPE     10L
#define XADERR_OPENFILE     11L

#define XAD_CLIENT_ZIP  1UL
#define XAD_CLIENT_TAR  2UL
#define XAD_CLIENT_GZIP 3UL
#define XAD_CLIENT_LHA  4UL

struct xadDate {
    ULONG xd_Micros;
    LONG  xd_Year;
    UBYTE xd_Month;
    UBYTE xd_WeekDay;
    UBYTE xd_Day;
    UBYTE xd_Hour;
    UBYTE xd_Minute;
    UBYTE xd_Second;
};

struct xadFileInfo {
    struct xadFileInfo *xfi_Next;
    ULONG  xfi_EntryNumber;
    STRPTR xfi_EntryInfo;
    APTR   xfi_PrivateInfo;
    ULONG  xfi_Flags;
    STRPTR xfi_FileName;
    STRPTR xfi_Comment;
    ULONG  xfi_Protection;
    ULONG  xfi_OwnerUID;
    ULONG  xfi_OwnerGID;
    STRPTR xfi_UserName;
    STRPTR xfi_GroupName;
    ULONG  xfi_Size;
    ULONG  xfi_GroupCrSize;
    ULONG  xfi_CrunchSize;
    STRPTR xfi_LinkName;
    struct xadDate xfi_Date;
    UWORD  xfi_Generation;
    ULONG  xfi_DataPos;
    APTR   xfi_MacFork;
    UWORD  xfi_UnixProtect;
    UBYTE  xfi_DosProtect;
    UBYTE  xfi_FileType;
    APTR   xfi_Special;
};

struct xadClient {
    struct xadClient *xc_Next;
    UWORD  xc_Version;
    UWORD  xc_MasterVersion;
    UWORD  xc_ClientVersion;
    UWORD  xc_ClientRevision;
    ULONG  xc_RecogSize;
    ULONG  xc_Flags;
    ULONG  xc_Identifier;
    STRPTR xc_ArchiverName;
    APTR   xc_RecogData;
    APTR   xc_GetInfo;
    APTR   xc_UnArchive;
    APTR   xc_Free;
};

struct xadArchiveInfo {
    struct xadClient *xai_Client;
    APTR   xai_PrivateClient;
    STRPTR xai_Password;
    ULONG  xai_Flags;
    ULONG  xai_LowCyl;
    ULONG  xai_HighCyl;
    ULONG  xai_InPos;
    ULONG  xai_InSize;
    ULONG  xai_OutPos;
    ULONG  xai_OutSize;
    struct xadFileInfo *xai_FileInfo;
    APTR   xai_DiskInfo;
    struct xadFileInfo *xai_CurFile;
    APTR   xai_CurDisk;
    LONG   xai_LastError;
    ULONG *xai_MultiVolume;
    APTR   xai_SkipInfo;
    APTR   xai_ImageInfo;
    STRPTR xai_InName;
};

typedef struct {
    const UBYTE *mem;
    ULONG len;
    int   owns;
} xad_priv_t;

static struct Library *g_dos = NULL;
static struct xadClient g_clients[4];

static ULONG rd16le(const UBYTE *p) { return (ULONG)p[0] | ((ULONG)p[1] << 8); }
static ULONG rd32le(const UBYTE *p) { return (ULONG)p[0] | ((ULONG)p[1] << 8) | ((ULONG)p[2] << 16) | ((ULONG)p[3] << 24); }

struct Library *xad_init(struct Library *lib, APTR seg, struct Library *sysbase) {
    (void)seg;
    g_sysbase = sysbase;
    lib->lib_Version = 13;
    lib->lib_Revision = 1;
    g_dos = am_OpenLibrary("dos.library", 36);
    memset(g_clients, 0, sizeof(g_clients));
    g_clients[0].xc_Next = &g_clients[1]; g_clients[0].xc_Version = 1; g_clients[0].xc_MasterVersion = 1;
    g_clients[0].xc_RecogSize = 4; g_clients[0].xc_Identifier = XAD_CLIENT_ZIP; g_clients[0].xc_ArchiverName = "ZIP";
    g_clients[1].xc_Next = &g_clients[2]; g_clients[1].xc_Version = 1; g_clients[1].xc_MasterVersion = 1;
    g_clients[1].xc_RecogSize = 512; g_clients[1].xc_Identifier = XAD_CLIENT_TAR; g_clients[1].xc_ArchiverName = "TAR";
    g_clients[2].xc_Next = &g_clients[3]; g_clients[2].xc_Version = 1; g_clients[2].xc_MasterVersion = 1;
    g_clients[2].xc_RecogSize = 10; g_clients[2].xc_Identifier = XAD_CLIENT_GZIP; g_clients[2].xc_ArchiverName = "GZIP";
    g_clients[3].xc_Next = NULL; g_clients[3].xc_Version = 1; g_clients[3].xc_MasterVersion = 1;
    g_clients[3].xc_RecogSize = 8; g_clients[3].xc_Identifier = XAD_CLIENT_LHA; g_clients[3].xc_ArchiverName = "LHA";
    return lib;
}

APTR c_xadAllocObjectA(ULONG type, const struct TagItem *tags) {
    ULONG sz = 64;
    if (type == XADOBJ_ARCHIVEINFO) sz = sizeof(struct xadArchiveInfo);
    else if (type == XADOBJ_FILEINFO) sz = sizeof(struct xadFileInfo) + am_tag_get(tags, XAD_OBJNAMESIZE, 64);
    ULONG *p = (ULONG *)am_AllocMem(sz + 8, MEMF_PUBLIC | MEMF_CLEAR);
    if (!p) return NULL;
    p[0] = type; p[1] = sz + 8;
    return p + 2;
}
void c_xadFreeObjectA(APTR obj, const struct TagItem *tags) {
    (void)tags;
    if (!obj) return;
    ULONG *p = ((ULONG *)obj) - 2;
    if (p[1] >= 8 && p[1] <= 65536) am_FreeMem(p, p[1]);
}

static int xad_is_tar(const UBYTE *m, ULONG len) {
    if (len < 512) return 0;
    if (am_memcmp(m + 257, "ustar", 5) == 0) return 1;
    return 0;
}

struct xadClient *c_xadRecogFileA(ULONG size, const UBYTE *mem, const struct TagItem *tags) {
    (void)tags;
    if (!mem || size < 4) return NULL;
    if (mem[0] == 'P' && mem[1] == 'K' && mem[2] == 3 && mem[3] == 4) return &g_clients[0];
    if (size >= 10 && mem[0] == 0x1FU && mem[1] == 0x8BU && mem[2] == 0x08U) return &g_clients[2];
    if (size >= 8 && mem[2] == '-' && mem[3] == 'l' && mem[4] == 'h' && mem[6] == '-') return &g_clients[3];
    if (xad_is_tar(mem, size)) return &g_clients[1];
    return NULL;
}

static LONG parse_octal(const UBYTE *p, int n) {
    LONG v = 0;
    for (int i = 0; i < n; i++) {
        if (p[i] >= '0' && p[i] <= '7') v = (v << 3) | (p[i] - '0');
        else if (v) break;
    }
    return v;
}

static struct xadFileInfo *xad_new_fi(ULONG num, const char *name, ULONG size, ULONG csize, ULONG dpos) {
    ULONG nlen = am_strlen(name) + 1;
    struct TagItem t[] = { { XAD_OBJNAMESIZE, nlen + 4 }, { TAG_DONE, 0 } };
    struct xadFileInfo *fi = (struct xadFileInfo *)c_xadAllocObjectA(XADOBJ_FILEINFO, t);
    if (!fi) return NULL;
    fi->xfi_EntryNumber = num;
    fi->xfi_Size = size;
    fi->xfi_CrunchSize = csize;
    fi->xfi_DataPos = dpos;
    char *ns = (char *)(fi + 1);
    am_strncpy(ns, name, nlen + 4);
    fi->xfi_FileName = ns;
    return fi;
}

LONG c_xadGetInfoA(struct xadArchiveInfo *ai, const struct TagItem *tags) {
    if (!ai) return XADERR_BADPARAMS;
    const UBYTE *mem = (const UBYTE *)(uintptr_t)am_tag_get(tags, XAD_INMEMORY, 0);
    ULONG sz = am_tag_get(tags, XAD_INSIZE, 0);
    int owns = 0;
    if (!mem) {
        CONST_STRPTR fn = (CONST_STRPTR)(uintptr_t)am_tag_get(tags, XAD_INFILENAME, 0);
        if (!fn) return XADERR_BADPARAMS;
        if (!g_dos) g_dos = am_OpenLibrary("dos.library", 36);
        if (!g_dos) return XADERR_OPENFILE;
        BPTR fh = am_dos_Open(g_dos, fn, 1005);
        if (!fh) return XADERR_OPENFILE;
        am_dos_Seek(g_dos, fh, 0, 1 /* OFFSET_END */);
        LONG fsz = am_dos_Seek(g_dos, fh, 0, -1 /* OFFSET_BEGINNING */);
        if (fsz <= 0 || fsz > 2 * 1024 * 1024) { am_dos_Close(g_dos, fh); return XADERR_FILETYPE; }
        UBYTE *buf = (UBYTE *)am_AllocMem((ULONG)fsz, MEMF_PUBLIC);
        if (!buf) { am_dos_Close(g_dos, fh); return XADERR_NOMEMORY; }
        am_dos_Read(g_dos, fh, buf, fsz);
        am_dos_Close(g_dos, fh);
        mem = buf; sz = (ULONG)fsz; owns = 1;
    }
    struct xadClient *cl = c_xadRecogFileA(sz, mem, tags);
    if (!cl) { if (owns) am_FreeMem((APTR)mem, sz); return XADERR_FILETYPE; }
    xad_priv_t *pv = (xad_priv_t *)am_AllocMem(sizeof(*pv), MEMF_PUBLIC | MEMF_CLEAR);
    if (!pv) { if (owns) am_FreeMem((APTR)mem, sz); return XADERR_NOMEMORY; }
    pv->mem = mem; pv->len = sz; pv->owns = owns;
    ai->xai_Client = cl;
    ai->xai_PrivateClient = pv;
    ai->xai_InSize = sz;
    struct xadFileInfo **tail = &ai->xai_FileInfo;
    ULONG entry = 1;
    if (cl->xc_Identifier == XAD_CLIENT_ZIP) {
        ULONG pos = 0;
        while (pos + 30 <= sz && mem[pos] == 'P' && mem[pos + 1] == 'K' && mem[pos + 2] == 3 && mem[pos + 3] == 4) {
            ULONG method = rd16le(mem + pos + 8);
            ULONG csz = rd32le(mem + pos + 18);
            ULONG usz = rd32le(mem + pos + 22);
            ULONG nlen = rd16le(mem + pos + 26);
            ULONG elen = rd16le(mem + pos + 28);
            char nm[96];
            ULONG cp = nlen < sizeof(nm) - 1 ? nlen : sizeof(nm) - 1;
            memcpy(nm, mem + pos + 30, cp); nm[cp] = '\0';
            ULONG dpos = pos + 30 + nlen + elen;
            struct xadFileInfo *fi = xad_new_fi(entry++, nm, usz, csz, dpos);
            if (fi) { fi->xfi_FileType = (UBYTE)method; *tail = fi; tail = &fi->xfi_Next; }
            pos = dpos + csz;
        }
    } else if (cl->xc_Identifier == XAD_CLIENT_TAR) {
        ULONG pos = 0;
        while (pos + 512 <= sz && mem[pos] != 0) {
            char nm[104]; memcpy(nm, mem + pos, 100); nm[100] = '\0';
            ULONG fsz = (ULONG)parse_octal(mem + pos + 124, 12);
            struct xadFileInfo *fi = xad_new_fi(entry++, nm, fsz, fsz, pos + 512);
            if (fi) { *tail = fi; tail = &fi->xfi_Next; }
            pos += 512 + ((fsz + 511U) & ~511U);
        }
    } else if (cl->xc_Identifier == XAD_CLIENT_GZIP) {
        char nm[64]; ULONG hdr = 0;
        if (zc_gzip_parse_header(mem, sz, &hdr, nm, sizeof(nm)) == ZC_OK) {
            ULONG isz = (sz >= 4) ? rd32le(mem + sz - 4) : 0;
            struct xadFileInfo *fi = xad_new_fi(1, nm[0] ? nm : "output", isz, sz - hdr - 8, hdr);
            if (fi) { *tail = fi; }
        }
    } else if (cl->xc_Identifier == XAD_CLIENT_LHA && sz >= 22) {
        ULONG hsz = mem[0];
        ULONG csz = rd32le(mem + 7);
        ULONG usz = rd32le(mem + 11);
        ULONG nlen = mem[21];
        char nm[96]; ULONG cp = (nlen < sizeof(nm) - 1 && 22 + nlen <= sz) ? nlen : 0;
        if (cp) memcpy(nm, mem + 22, cp);
        nm[cp] = '\0';
        struct xadFileInfo *fi = xad_new_fi(1, nm[0] ? nm : "lha_entry", usz, csz, hsz + 2);
        if (fi) { *tail = fi; }
    }
    return ai->xai_FileInfo ? XADERR_OK : XADERR_ILLEGALDATA;
}

void c_xadFreeInfo(struct xadArchiveInfo *ai) {
    if (!ai) return;
    struct xadFileInfo *fi = ai->xai_FileInfo;
    while (fi) {
        struct xadFileInfo *nx = fi->xfi_Next;
        c_xadFreeObjectA(fi, NULL);
        fi = nx;
    }
    ai->xai_FileInfo = NULL;
    xad_priv_t *pv = (xad_priv_t *)ai->xai_PrivateClient;
    if (pv) {
        if (pv->owns && pv->mem && pv->len) am_FreeMem((APTR)pv->mem, pv->len);
        am_FreeMem(pv, sizeof(*pv));
        ai->xai_PrivateClient = NULL;
    }
}

LONG c_xadFileUnArcA(struct xadArchiveInfo *ai, const struct TagItem *tags) {
    if (!ai || !ai->xai_PrivateClient || !ai->xai_Client) return XADERR_BADPARAMS;
    xad_priv_t *pv = (xad_priv_t *)ai->xai_PrivateClient;
    ULONG wanted = am_tag_get(tags, XAD_ENTRYNUMBER, 1);
    struct xadFileInfo *fi = ai->xai_FileInfo;
    while (fi && fi->xfi_EntryNumber != wanted) fi = fi->xfi_Next;
    if (!fi) return XADERR_BADPARAMS;
    UBYTE *outmem = (UBYTE *)(uintptr_t)am_tag_get(tags, XAD_OUTMEMORY, 0);
    ULONG outcap = am_tag_get(tags, XAD_OUTSIZE, 0);
    CONST_STRPTR outfn = (CONST_STRPTR)(uintptr_t)am_tag_get(tags, XAD_OUTFILENAME, 0);
    UBYTE *tmp = NULL;
    ULONG dcap = outmem ? outcap : (fi->xfi_Size ? fi->xfi_Size + 16 : 65536U);
    UBYTE *dst = outmem;
    if (!dst) { tmp = (UBYTE *)am_AllocMem(dcap, MEMF_PUBLIC); if (!tmp) return XADERR_NOMEMORY; dst = tmp; }
    ULONG dlen = dcap;
    LONG rc = XADERR_OK;
    ULONG cid = ai->xai_Client->xc_Identifier;
    if (cid == XAD_CLIENT_ZIP) {
        if (fi->xfi_DataPos + fi->xfi_CrunchSize > pv->len) rc = XADERR_ILLEGALDATA;
        else if (fi->xfi_FileType == 0) { /* Stored */
            if (fi->xfi_CrunchSize > dcap) rc = XADERR_BADPARAMS;
            else { memcpy(dst, pv->mem + fi->xfi_DataPos, fi->xfi_CrunchSize); dlen = fi->xfi_CrunchSize; }
        } else if (fi->xfi_FileType == 8) { /* Deflate */
            if (zc_inflate_raw(pv->mem + fi->xfi_DataPos, fi->xfi_CrunchSize, dst, dcap, &dlen, NULL) != ZC_OK)
                rc = XADERR_ILLEGALDATA;
        } else rc = XADERR_NOTSUPPORTED;
    } else if (cid == XAD_CLIENT_TAR || cid == XAD_CLIENT_LHA) {
        if (fi->xfi_DataPos + fi->xfi_Size > pv->len || fi->xfi_Size > dcap) rc = XADERR_ILLEGALDATA;
        else { memcpy(dst, pv->mem + fi->xfi_DataPos, fi->xfi_Size); dlen = fi->xfi_Size; }
    } else if (cid == XAD_CLIENT_GZIP) {
        if (zc_gzip_uncompress(dst, &dlen, pv->mem, pv->len) != ZC_OK) rc = XADERR_ILLEGALDATA;
    } else rc = XADERR_NOTSUPPORTED;
    if (rc == XADERR_OK) {
        ai->xai_OutSize = dlen;
        if (outfn) {
            if (!g_dos) g_dos = am_OpenLibrary("dos.library", 36);
            BPTR fh = g_dos ? am_dos_Open(g_dos, outfn, 1006) : 0;
            if (!fh) rc = XADERR_OPENFILE;
            else { am_dos_Write(g_dos, fh, dst, (LONG)dlen); am_dos_Close(g_dos, fh); }
        }
    }
    if (tmp) am_FreeMem(tmp, dcap);
    return rc;
}

CONST_STRPTR c_xadGetErrorText(LONG err) {
    switch (err) {
        case XADERR_OK: return "No error";
        case XADERR_BADPARAMS: return "Illegal parameters";
        case XADERR_NOMEMORY: return "Not enough memory";
        case XADERR_ILLEGALDATA: return "Corrupted archive data";
        case XADERR_NOTSUPPORTED: return "Not supported";
        case XADERR_FILETYPE: return "Unknown archive type";
        case XADERR_OPENFILE: return "Cannot open file";
        default: return "XAD error";
    }
}

struct xadClient *c_xadGetClientInfo(void) { return &g_clients[0]; }
UWORD c_xadCalcCRC16(ULONG id, ULONG init, ULONG size, const UBYTE *buf) {
    return zc_crc16(id ? (UWORD)id : 0xA001U, (UWORD)init, buf, size);
}
ULONG c_xadCalcCRC32(ULONG id, ULONG init, ULONG size, const UBYTE *buf) {
    (void)id; return zc_crc32(init, buf, size);
}
APTR c_xadAllocVec(ULONG sz, ULONG flags) { return am_AllocMem(sz, flags | MEMF_PUBLIC); }
void c_xadCopyMem(const void *src, void *dst, ULONG sz) { if (src && dst && sz) am_memmove(dst, src, sz); }
LONG c_xadGetFilenameA(ULONG bsz, STRPTR buf, CONST_STRPTR path, CONST_STRPTR name, const struct TagItem *tags) {
    (void)tags;
    if (!buf || !bsz) return XADERR_BADPARAMS;
    buf[0] = '\0';
    if (path && path[0]) { am_strncpy(buf, path, bsz); am_strcat(buf, "/"); }
    if (name && name[0]) {
        ULONG l = am_strlen(buf);
        if (l + 1 < bsz) am_strncpy(buf + l, name, bsz - l);
    }
    return XADERR_OK;
}
LONG c_xad_notsup(void) { return XADERR_NOTSUPPORTED; }
LONG c_xad_ok(void) { return XADERR_OK; }

AMINET_LIB_BASE_STUBS(xad, xad_init)
LVO_FN2(lvo_xad_aobj,   c_xadAllocObjectA, "%d0", "%a0")
LVO_FN2(lvo_xad_fobj,   c_xadFreeObjectA,  "%a0", "%a1")
LVO_FN3(lvo_xad_recog,  c_xadRecogFileA,   "%d0", "%a0", "%a1")
LVO_FN2(lvo_xad_info,   c_xadGetInfoA,     "%a0", "%a1")
LVO_FN1(lvo_xad_finfo,  c_xadFreeInfo,     "%a0")
LVO_FN2(lvo_xad_unarc,  c_xadFileUnArcA,   "%a0", "%a1")
LVO_FN0(lvo_xad_dunarc, c_xad_notsup)
LVO_FN1(lvo_xad_err,    c_xadGetErrorText, "%d0")
LVO_FN0(lvo_xad_clinfo, c_xadGetClientInfo)
LVO_FN0(lvo_xad_hook,   c_xad_notsup)
LVO_FN0(lvo_xad_cdates, c_xad_ok)
LVO_FN4(lvo_xad_crc16,  c_xadCalcCRC16,    "%d0", "%d1", "%d2", "%a0")
LVO_FN4(lvo_xad_crc32,  c_xadCalcCRC32,    "%d0", "%d1", "%d2", "%a0")
LVO_FN2(lvo_xad_avec,   c_xadAllocVec,     "%d0", "%d1")
LVO_FN3(lvo_xad_cpy,    c_xadCopyMem,      "%a0", "%a1", "%d0")
LVO_FN0(lvo_xad_okfn,   c_xad_ok)
LVO_FN5(lvo_xad_getfn,  c_xadGetFilenameA, "%d0", "%a0", "%a1", "%a2", "%a3")

static const APTR g_xad_functable[] = {
    (APTR)_xad_open_entry,
    (APTR)_xad_close_entry,
    (APTR)_xad_expunge_entry,
    (APTR)_xad_extfunc_entry,
    (APTR)lvo_xad_aobj,   /* -30 */
    (APTR)lvo_xad_fobj,   /* -36 */
    (APTR)lvo_xad_recog,  /* -42 */
    (APTR)lvo_xad_info,   /* -48 */
    (APTR)lvo_xad_finfo,  /* -54 */
    (APTR)lvo_xad_unarc,  /* -60 */
    (APTR)lvo_xad_dunarc, /* -66 */
    (APTR)lvo_xad_err,    /* -72 */
    (APTR)lvo_xad_clinfo, /* -78 */
    (APTR)lvo_xad_hook,   /* -84 */
    (APTR)lvo_xad_cdates, /* -90 */
    (APTR)lvo_xad_crc16,  /* -96 */
    (APTR)lvo_xad_crc32,  /* -102 */
    (APTR)lvo_xad_avec,   /* -108 */
    (APTR)lvo_xad_cpy,    /* -114 */
    (APTR)lvo_xad_hook,   /* -120 */
    (APTR)lvo_xad_okfn,   /* -126 */
    (APTR)lvo_xad_dunarc, /* -132 */
    (APTR)lvo_xad_dunarc, /* -138 */
    (APTR)lvo_xad_dunarc, /* -144 */
    (APTR)lvo_xad_dunarc, /* -150 */
    (APTR)lvo_xad_dunarc, /* -156 */
    (APTR)lvo_xad_dunarc, /* -162 */
    (APTR)lvo_xad_getfn,  /* -168 */
    (APTR)lvo_xad_dunarc, /* -174 */
    (APTR)-1
};

AMINET_LIB_ROMTAG(xad, "xadmaster.library", "xadmaster 13.1 (Clean-Room)", 13)
