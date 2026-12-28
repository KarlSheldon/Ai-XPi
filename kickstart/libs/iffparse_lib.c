#include "wb_port.h"
#include "libraries/iffparse.h"

/* Clean-room EA IFF-85 iffparse.library v40.2 (FORM/LIST/CAT/PROP streaming R/W) */

static int is_container_id(LONG id) {
    return id == ID_FORM || id == ID_LIST || id == ID_CAT || id == ID_PROP;
}

static int rule_match(const struct IFFRule *rules, int cnt, LONG type, LONG id) {
    for (int i = 0; i < cnt; i++) {
        if (rules[i].id == id && (rules[i].type == 0 || rules[i].type == type)) return 1;
    }
    return 0;
}

static int iff_ensure_cap(struct IFFHandle *iff, ULONG need) {
    if (need <= iff->iff_BufCap) return 0;
    ULONG ncap = iff->iff_BufCap ? iff->iff_BufCap * 2U : 4096U;
    while (ncap < need) ncap *= 2U;
    UBYTE *nb = (UBYTE *)wb_malloc(ncap);
    if (!nb) return IFFERR_NOMEM;
    if (iff->iff_Buf && iff->iff_BufSize > 0) wb_memcpy(nb, iff->iff_Buf, iff->iff_BufSize);
    if (iff->iff_OwnsBuf && iff->iff_Buf) wb_free(iff->iff_Buf);
    iff->iff_Buf = nb;
    iff->iff_BufCap = ncap;
    iff->iff_OwnsBuf = TRUE;
    return 0;
}

struct IFFHandle *AllocIFF(void) {
    struct IFFHandle *iff = (struct IFFHandle *)wb_zalloc(sizeof(struct IFFHandle));
    if (iff) iff->iff_StackTop = -1;
    return iff;
}

void FreeIFF(struct IFFHandle *iff) {
    if (!iff) return;
    CloseIFF(iff);
    wb_free(iff);
}

void InitIFFasBuf(struct IFFHandle *iff, UBYTE *buf, ULONG size, BOOL write_mode) {
    if (!iff) return;
    iff->iff_Buf = buf;
    iff->iff_BufSize = write_mode ? 0 : size;
    iff->iff_BufCap = size;
    iff->iff_Pos = 0;
    iff->iff_OwnsBuf = FALSE;
    iff->iff_IsFile = FALSE;
    iff->iff_Flags = write_mode ? IFFF_WRITE : IFFF_READ;
}

BOOL InitIFFasFile(struct IFFHandle *iff, const char *path, BOOL write_mode) {
    if (!iff || !path) return FALSE;
    wb_strncpy(iff->iff_Path, path, sizeof(iff->iff_Path) - 1);
    iff->iff_IsFile = TRUE;
    iff->iff_Flags = write_mode ? IFFF_WRITE : IFFF_READ;
    if (!write_mode) {
        UBYTE *buf = NULL; ULONG sz = 0;
        if (wb_file_read_all(path, &buf, &sz) != 0) return FALSE;
        iff->iff_Buf = buf;
        iff->iff_BufSize = sz;
        iff->iff_BufCap = sz;
        iff->iff_OwnsBuf = TRUE;
        iff->iff_Pos = 0;
    } else {
        iff->iff_Buf = NULL;
        iff->iff_BufSize = 0;
        iff->iff_BufCap = 0;
        iff->iff_OwnsBuf = TRUE;
        iff->iff_Pos = 0;
    }
    return TRUE;
}

LONG OpenIFF(struct IFFHandle *iff, LONG rwMode) {
    if (!iff) return IFFERR_NOMEM;
    iff->iff_Flags = (ULONG)rwMode;
    iff->iff_Pos = 0;
    iff->iff_StackTop = -1;
    iff->iff_Depth = 0;
    iff->iff_AtChunkEnd = FALSE;
#ifdef PFS3_FREESTANDING
    if (iff->iff_IsFile && iff->iff_Path[0] == '\0' && iff->iff_Stream != 0) {
        extern LONG dos_Read(ULONG fh_b, APTR buf, LONG len);
        if ((rwMode & IFFF_WRITE) == 0) {
            ULONG cap = 4096U, sz = 0;
            UBYTE *buf = (UBYTE *)wb_malloc(cap);
            if (!buf) return IFFERR_NOMEM;
            for (;;) {
                if (sz + 4096U > cap) {
                    ULONG ncap = cap * 2U;
                    UBYTE *nb = (UBYTE *)wb_malloc(ncap);
                    if (!nb) { wb_free(buf); return IFFERR_NOMEM; }
                    wb_memcpy(nb, buf, sz);
                    wb_free(buf);
                    buf = nb;
                    cap = ncap;
                }
                LONG r = dos_Read(iff->iff_Stream, buf + sz, 4096);
                if (r <= 0) break;
                sz += (ULONG)r;
            }
            if (sz == 0) {
                wb_free(buf);
                iff->iff_Buf = NULL;
                iff->iff_BufSize = 0;
                iff->iff_BufCap = 0;
                return IFFERR_EOF;
            }
            iff->iff_Buf = buf;
            iff->iff_BufSize = sz;
            iff->iff_BufCap = cap;
            iff->iff_OwnsBuf = TRUE;
        } else {
            iff->iff_Buf = NULL;
            iff->iff_BufSize = 0;
            iff->iff_BufCap = 0;
            iff->iff_OwnsBuf = TRUE;
        }
    }
#endif
    return 0;
}

void CloseIFF(struct IFFHandle *iff) {
    if (!iff) return;
    if ((iff->iff_Flags & IFFF_WRITE) && iff->iff_IsFile && iff->iff_Buf && iff->iff_BufSize > 0) {
        if (iff->iff_Path[0]) {
            wb_file_write_all(iff->iff_Path, iff->iff_Buf, iff->iff_BufSize);
        }
#ifdef PFS3_FREESTANDING
        else if (iff->iff_Stream != 0) {
            extern LONG dos_Write(ULONG fh_b, CONST_APTR buf, LONG len);
            (void)dos_Write(iff->iff_Stream, iff->iff_Buf, (LONG)iff->iff_BufSize);
        }
#endif
    }
    while (iff->iff_Props) {
        struct StoredProperty *nx = iff->iff_Props->sp_Next;
        if (iff->iff_Props->sp_Data) wb_free(iff->iff_Props->sp_Data);
        wb_free(iff->iff_Props);
        iff->iff_Props = nx;
    }
    while (iff->iff_Colls) {
        struct CollectionItem *nx = iff->iff_Colls->ci_Next;
        if (iff->iff_Colls->ci_Data) wb_free(iff->iff_Colls->ci_Data);
        wb_free(iff->iff_Colls);
        iff->iff_Colls = nx;
    }
    if (iff->iff_OwnsBuf && iff->iff_Buf) {
        wb_free(iff->iff_Buf);
        iff->iff_Buf = NULL;
    }
    iff->iff_StackTop = -1;
    iff->iff_Depth = 0;
}

struct ContextNode *CurrentChunk(struct IFFHandle *iff) {
    if (!iff || iff->iff_StackTop < 0) return NULL;
    return &iff->iff_Stack[iff->iff_StackTop];
}

struct ContextNode *ParentChunk(struct ContextNode *cn) {
    if (!cn) return NULL;
    return (struct ContextNode *)cn->cn_Node.mln_Pred;
}

STRPTR IDtoStr(LONG id, STRPTR buf) {
    if (!buf) return NULL;
    buf[0] = (char)((id >> 24) & 0xFF);
    buf[1] = (char)((id >> 16) & 0xFF);
    buf[2] = (char)((id >> 8) & 0xFF);
    buf[3] = (char)(id & 0xFF);
    buf[4] = '\0';
    return buf;
}

LONG PropChunk(struct IFFHandle *iff, LONG type, LONG id) {
    if (!iff || iff->iff_PropRuleCnt >= IFF_MAX_RULES) return IFFERR_NOMEM;
    iff->iff_PropRules[iff->iff_PropRuleCnt].type = type;
    iff->iff_PropRules[iff->iff_PropRuleCnt].id = id;
    iff->iff_PropRuleCnt++;
    return 0;
}

struct StoredProperty *FindProp(struct IFFHandle *iff, LONG type, LONG id) {
    if (!iff) return NULL;
    for (struct StoredProperty *sp = iff->iff_Props; sp; sp = sp->sp_Next) {
        if (sp->sp_ID == id && (type == 0 || sp->sp_Type == type)) return sp;
    }
    return NULL;
}

LONG StopChunk(struct IFFHandle *iff, LONG type, LONG id) {
    if (!iff || iff->iff_StopRuleCnt >= IFF_MAX_RULES) return IFFERR_NOMEM;
    iff->iff_StopRules[iff->iff_StopRuleCnt].type = type;
    iff->iff_StopRules[iff->iff_StopRuleCnt].id = id;
    iff->iff_StopRuleCnt++;
    return 0;
}

LONG CollectionChunk(struct IFFHandle *iff, LONG type, LONG id) {
    if (!iff || iff->iff_CollRuleCnt >= IFF_MAX_RULES) return IFFERR_NOMEM;
    iff->iff_CollRules[iff->iff_CollRuleCnt].type = type;
    iff->iff_CollRules[iff->iff_CollRuleCnt].id = id;
    iff->iff_CollRuleCnt++;
    return 0;
}

struct CollectionItem *FindCollection(struct IFFHandle *iff, LONG type, LONG id) {
    if (!iff) return NULL;
    for (struct CollectionItem *ci = iff->iff_Colls; ci; ci = ci->ci_Next) {
        if (ci->ci_ID == id && (type == 0 || ci->ci_Type == type)) return ci;
    }
    return NULL;
}

LONG PushChunk(struct IFFHandle *iff, LONG type, LONG id, LONG size) {
    if (!iff || iff->iff_StackTop + 1 >= IFF_MAX_DEPTH) return IFFERR_NOMEM;
    if (!(iff->iff_Flags & IFFF_WRITE)) return IFFERR_WRITE;
    int hdr_len = is_container_id(id) ? 12 : 8;
    if (iff_ensure_cap(iff, iff->iff_Pos + (ULONG)hdr_len) != 0) return IFFERR_NOMEM;
    wb_wbe32(iff->iff_Buf + iff->iff_Pos, (ULONG)id);
    LONG sz_pos = (LONG)iff->iff_Pos + 4;
    wb_wbe32(iff->iff_Buf + iff->iff_Pos + 4, (size >= 0) ? (ULONG)size : 0U);
    iff->iff_Pos += 8;
    if (is_container_id(id)) {
        wb_wbe32(iff->iff_Buf + iff->iff_Pos, (ULONG)type);
        iff->iff_Pos += 4;
    }
    if (iff->iff_Pos > iff->iff_BufSize) iff->iff_BufSize = iff->iff_Pos;
    iff->iff_StackTop++;
    struct ContextNode *cn = &iff->iff_Stack[iff->iff_StackTop];
    wb_memset(cn, 0, sizeof(*cn));
    cn->cn_ID = id;
    cn->cn_Type = type;
    cn->cn_Size = size;
    cn->cn_Scan = 0;
    cn->cn_DataOff = (LONG)iff->iff_Pos;
    cn->cn_Node.mln_Pred = (iff->iff_StackTop > 0) ? (struct MinNode *)&iff->iff_Stack[iff->iff_StackTop - 1] : NULL;
    iff->iff_WriteSizePos[iff->iff_StackTop] = sz_pos;
    iff->iff_Depth = iff->iff_StackTop + 1;
    return 0;
}

LONG WriteChunkBytes(struct IFFHandle *iff, CONST_APTR buf, LONG numBytes) {
    if (!iff || iff->iff_StackTop < 0 || numBytes < 0) return IFFERR_WRITE;
    if (iff_ensure_cap(iff, iff->iff_Pos + (ULONG)numBytes) != 0) return IFFERR_NOMEM;
    if (numBytes > 0 && buf) wb_memcpy(iff->iff_Buf + iff->iff_Pos, buf, (size_t)numBytes);
    iff->iff_Pos += (ULONG)numBytes;
    if (iff->iff_Pos > iff->iff_BufSize) iff->iff_BufSize = iff->iff_Pos;
    iff->iff_Stack[iff->iff_StackTop].cn_Scan += numBytes;
    return numBytes;
}

LONG PopChunk(struct IFFHandle *iff) {
    if (!iff || iff->iff_StackTop < 0) return IFFERR_NOSCOPE;
    if (iff->iff_Flags & IFFF_WRITE) {
        int top = iff->iff_StackTop;
        struct ContextNode *cn = &iff->iff_Stack[top];
        ULONG payload = is_container_id(cn->cn_ID)
            ? (iff->iff_Pos - (ULONG)cn->cn_DataOff + 4U)
            : (iff->iff_Pos - (ULONG)cn->cn_DataOff);
        wb_wbe32(iff->iff_Buf + iff->iff_WriteSizePos[top], payload);
        /* Pad to even byte boundary */
        if (iff->iff_Pos & 1U) {
            if (iff_ensure_cap(iff, iff->iff_Pos + 1U) != 0) return IFFERR_NOMEM;
            iff->iff_Buf[iff->iff_Pos++] = 0;
            if (iff->iff_Pos > iff->iff_BufSize) iff->iff_BufSize = iff->iff_Pos;
        }
        iff->iff_StackTop--;
        iff->iff_Depth = iff->iff_StackTop + 1;
        return 0;
    } else {
        struct ContextNode *cn = &iff->iff_Stack[iff->iff_StackTop];
        ULONG end_off = (ULONG)cn->cn_DataOff + (ULONG)cn->cn_Size;
        if (cn->cn_Size & 1) end_off++;
        if (end_off > iff->iff_BufSize) end_off = iff->iff_BufSize;
        iff->iff_Pos = end_off;
        iff->iff_StackTop--;
        iff->iff_Depth = iff->iff_StackTop + 1;
        iff->iff_AtChunkEnd = FALSE;
        return 0;
    }
}

LONG ReadChunkBytes(struct IFFHandle *iff, APTR buf, LONG numBytes) {
    if (!iff || iff->iff_StackTop < 0 || numBytes < 0) return IFFERR_READ;
    struct ContextNode *cn = &iff->iff_Stack[iff->iff_StackTop];
    LONG avail = cn->cn_Size - cn->cn_Scan;
    if (avail <= 0) return 0;
    if (numBytes > avail) numBytes = avail;
    if (iff->iff_Pos + (ULONG)numBytes > iff->iff_BufSize) {
        numBytes = (LONG)(iff->iff_BufSize - iff->iff_Pos);
    }
    if (numBytes <= 0) return 0;
    if (buf) wb_memcpy(buf, iff->iff_Buf + iff->iff_Pos, (size_t)numBytes);
    iff->iff_Pos += (ULONG)numBytes;
    cn->cn_Scan += numBytes;
    return numBytes;
}

LONG ReadChunkRecords(struct IFFHandle *iff, APTR buf, LONG bytesPerRec, LONG numRecs) {
    if (bytesPerRec <= 0 || numRecs <= 0) return 0;
    LONG got = ReadChunkBytes(iff, buf, bytesPerRec * numRecs);
    return (got > 0) ? (got / bytesPerRec) : got;
}

static void store_prop(struct IFFHandle *iff, LONG type, LONG id, const UBYTE *data, LONG sz) {
    struct StoredProperty *sp = (struct StoredProperty *)wb_zalloc(sizeof(*sp));
    if (!sp) return;
    sp->sp_Type = type;
    sp->sp_ID = id;
    sp->sp_Size = sz;
    if (sz > 0) {
        sp->sp_Data = wb_malloc((size_t)sz);
        if (sp->sp_Data) wb_memcpy(sp->sp_Data, data, (size_t)sz);
    }
    sp->sp_Next = iff->iff_Props;
    iff->iff_Props = sp;
}

static void store_coll(struct IFFHandle *iff, LONG type, LONG id, const UBYTE *data, LONG sz) {
    struct CollectionItem *ci = (struct CollectionItem *)wb_zalloc(sizeof(*ci));
    if (!ci) return;
    ci->ci_Type = type;
    ci->ci_ID = id;
    ci->ci_Size = sz;
    if (sz > 0) {
        ci->ci_Data = wb_malloc((size_t)sz);
        if (ci->ci_Data) wb_memcpy(ci->ci_Data, data, (size_t)sz);
    }
    ci->ci_Next = iff->iff_Colls;
    iff->iff_Colls = ci;
}

LONG ParseIFF(struct IFFHandle *iff, LONG control) {
    if (!iff || !iff->iff_Buf) return IFFERR_READ;
    for (;;) {
        if (iff->iff_AtChunkEnd == 2) {
            iff->iff_AtChunkEnd = 0;
            PopChunk(iff);
        } else if (iff->iff_AtChunkEnd == 1) {
            if (control == IFFPARSE_SCAN) {
                iff->iff_AtChunkEnd = 0;
                PopChunk(iff);
            } else {
                iff->iff_AtChunkEnd = 2;
                return IFFERR_EOC;
            }
        }
        /* Check if current container ended */
        if (iff->iff_StackTop >= 0) {
            struct ContextNode *top = &iff->iff_Stack[iff->iff_StackTop];
            ULONG end_off = (ULONG)top->cn_DataOff + (ULONG)top->cn_Size;
            if (iff->iff_Pos >= end_off) {
                if (control != IFFPARSE_SCAN) {
                    iff->iff_AtChunkEnd = 2;
                    return IFFERR_EOC;
                }
                PopChunk(iff);
                continue;
            }
        }
        if (iff->iff_Pos + 8 > iff->iff_BufSize) return IFFERR_EOF;
        LONG id = (LONG)wb_be32(iff->iff_Buf + iff->iff_Pos);
        LONG sz = (LONG)wb_be32(iff->iff_Buf + iff->iff_Pos + 4);
        if (sz < 0) return IFFERR_MANGLED;
        iff->iff_Pos += 8;
        if (is_container_id(id)) {
            if (iff->iff_Pos + 4 > iff->iff_BufSize) return IFFERR_MANGLED;
            LONG type = (LONG)wb_be32(iff->iff_Buf + iff->iff_Pos);
            iff->iff_Pos += 4;
            if (iff->iff_StackTop + 1 >= IFF_MAX_DEPTH) return IFFERR_NOMEM;
            iff->iff_StackTop++;
            struct ContextNode *cn = &iff->iff_Stack[iff->iff_StackTop];
            wb_memset(cn, 0, sizeof(*cn));
            cn->cn_ID = id;
            cn->cn_Type = type;
            cn->cn_Size = (sz >= 4) ? (sz - 4) : 0;
            cn->cn_DataOff = (LONG)iff->iff_Pos;
            cn->cn_Node.mln_Pred = (iff->iff_StackTop > 0) ? (struct MinNode *)&iff->iff_Stack[iff->iff_StackTop - 1] : NULL;
            iff->iff_Depth = iff->iff_StackTop + 1;
            if (control != IFFPARSE_SCAN) return 0;
            continue;
        }
        /* Leaf chunk */
        LONG parent_type = (iff->iff_StackTop >= 0) ? iff->iff_Stack[iff->iff_StackTop].cn_Type : 0;
        if (iff->iff_StackTop + 1 >= IFF_MAX_DEPTH) return IFFERR_NOMEM;
        iff->iff_StackTop++;
        struct ContextNode *cn = &iff->iff_Stack[iff->iff_StackTop];
        wb_memset(cn, 0, sizeof(*cn));
        cn->cn_ID = id;
        cn->cn_Type = parent_type;
        cn->cn_Size = sz;
        cn->cn_DataOff = (LONG)iff->iff_Pos;
        cn->cn_Node.mln_Pred = (iff->iff_StackTop > 0) ? (struct MinNode *)&iff->iff_Stack[iff->iff_StackTop - 1] : NULL;
        iff->iff_Depth = iff->iff_StackTop + 1;
        iff->iff_AtChunkEnd = TRUE;

        if (rule_match(iff->iff_PropRules, iff->iff_PropRuleCnt, parent_type, id)) {
            if (iff->iff_Pos + (ULONG)sz <= iff->iff_BufSize)
                store_prop(iff, parent_type, id, iff->iff_Buf + iff->iff_Pos, sz);
        }
        if (rule_match(iff->iff_CollRules, iff->iff_CollRuleCnt, parent_type, id)) {
            if (iff->iff_Pos + (ULONG)sz <= iff->iff_BufSize)
                store_coll(iff, parent_type, id, iff->iff_Buf + iff->iff_Pos, sz);
        }
        if (control != IFFPARSE_SCAN || rule_match(iff->iff_StopRules, iff->iff_StopRuleCnt, parent_type, id)) {
            return 0;
        }
    }
}

BOOL GoodID(LONG id) {
    for (int i = 0; i < 4; i++) {
        UBYTE c = (UBYTE)((id >> (24 - i * 8)) & 0xFFU);
        if (c < 0x20 || c > 0x7E) return FALSE;
    }
    return TRUE;
}

BOOL GoodType(LONG type) {
    if (!GoodID(type)) return FALSE;
    for (int i = 0; i < 4; i++) {
        UBYTE c = (UBYTE)((type >> (24 - i * 8)) & 0xFFU);
        if (c == ' ' && i < 3) return FALSE;
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ')) return FALSE;
    }
    return TRUE;
}

LONG StopOnExit(struct IFFHandle *iff, LONG type, LONG id) {
    return StopChunk(iff, type, id);
}

LONG PropChunks(struct IFFHandle *iff, const LONG *propArray, LONG numPairs) {
    for (LONG i = 0; i < numPairs; i++) {
        LONG rc = PropChunk(iff, propArray[i * 2], propArray[i * 2 + 1]);
        if (rc != 0) return rc;
    }
    return 0;
}

LONG StopChunks(struct IFFHandle *iff, const LONG *propArray, LONG numPairs) {
    for (LONG i = 0; i < numPairs; i++) {
        LONG rc = StopChunk(iff, propArray[i * 2], propArray[i * 2 + 1]);
        if (rc != 0) return rc;
    }
    return 0;
}

LONG CollectionChunks(struct IFFHandle *iff, const LONG *propArray, LONG numPairs) {
    for (LONG i = 0; i < numPairs; i++) {
        LONG rc = CollectionChunk(iff, propArray[i * 2], propArray[i * 2 + 1]);
        if (rc != 0) return rc;
    }
    return 0;
}

LONG WriteChunkRecords(struct IFFHandle *iff, CONST_APTR buf, LONG bytesPerRec, LONG numRecs) {
    if (!iff || !buf || bytesPerRec <= 0 || numRecs <= 0) return 0;
    LONG wr = WriteChunkBytes(iff, buf, bytesPerRec * numRecs);
    return (wr >= 0) ? (wr / bytesPerRec) : wr;
}

void InitIFF(struct IFFHandle *iff, LONG flags, APTR streamHook) {
    (void)streamHook;
    if (iff) iff->iff_Flags = (ULONG)flags;
}

void InitIFFasDOS(struct IFFHandle *iff) {
    if (iff) iff->iff_IsFile = TRUE;
}

void InitIFFasClip(struct IFFHandle *iff) {
    if (!iff) return;
    iff->iff_Flags |= 0x02U;
#ifdef PFS3_FREESTANDING
    extern ULONG sys_clip_read(int unit, ULONG offset, void *data, ULONG len);
    UBYTE *cb = (UBYTE *)wb_zalloc(16384U);
    if (cb) {
        ULONG got = sys_clip_read(0, 0, cb, 16384U);
        if (got > 0) InitIFFasBuf(iff, cb, got, FALSE);
        else wb_free(cb);
    }
#endif
}

APTR OpenClipboard(LONG unitNumber) {
#ifdef PFS3_FREESTANDING
    return (APTR)(uintptr_t)((unitNumber >= 0 ? unitNumber : 0) + 1);
#else
    return (APTR)(uintptr_t)((unitNumber >= 0 ? unitNumber : 0) + 1);
#endif
}

void CloseClipboard(APTR clipHandle) {
    (void)clipHandle;
}

