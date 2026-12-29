#include "wb_port.h"
#include "libraries/gadtools.h"
#include "libraries/asl.h"
#include "libraries/diskfont.h"
#include "graphics/displayinfo.h"
#include "utility/tagitem.h"

/* Clean-room gadtools.library v40.4 (all 12 gadget kinds + menus + bevel boxes)
 * and asl.library v45.0 (interactive File, Font with live 4-engine preview, & ScreenMode requesters!) */

#define GT_EXT_SLOTS 512
typedef struct gt_ext_slot {
    const struct Gadget *key;
    gt_gadget_ext_t ext;
} gt_ext_slot_t;

static gt_ext_slot_t g_gt_ext[GT_EXT_SLOTS];

gt_gadget_ext_t *gt_find_ext(const struct Gadget *g) {
    if (!g) return NULL;
    for (int i = 0; i < GT_EXT_SLOTS; i++) {
        if (g_gt_ext[i].key == g) return &g_gt_ext[i].ext;
    }
    return NULL;
}

gt_gadget_ext_t *gt_ensure_ext(struct Gadget *g) {
    if (!g) return NULL;
    gt_gadget_ext_t *ex = gt_find_ext(g);
    if (ex) return ex;
    for (int i = 0; i < GT_EXT_SLOTS; i++) {
        if (!g_gt_ext[i].key) {
            g_gt_ext[i].key = g;
            wb_memset(&g_gt_ext[i].ext, 0, sizeof(g_gt_ext[i].ext));
            return &g_gt_ext[i].ext;
        }
    }
    return NULL;
}

void gt_free_ext(struct Gadget *g) {
    if (!g) return;
    for (int i = 0; i < GT_EXT_SLOTS; i++) {
        if (g_gt_ext[i].key == g) {
            g_gt_ext[i].key = NULL;
            wb_memset(&g_gt_ext[i].ext, 0, sizeof(g_gt_ext[i].ext));
            return;
        }
    }
}

APTR GetVisualInfoA(struct Screen *scr, const struct TagItem *tags) { (void)tags; return (APTR)scr; }
void FreeVisualInfo(APTR vi) { (void)vi; }

struct Gadget *CreateContext(struct Gadget **glistptr) {
    struct Gadget *g = (struct Gadget *)wb_zalloc(sizeof(struct Gadget));
    if (glistptr) *glistptr = g;
    return g;
}

void FreeGadgets(struct Gadget *gad) {
    while (gad) {
        struct Gadget *nx = gad->NextGadget;
        gt_gadget_ext_t *ex = gt_find_ext(gad);
        if (gad->GadgetText) wb_free(gad->GadgetText);
        if (gad->SpecialInfo &&
            ((gad->GadgetType & 7U) == GTYP_STRGADGET ||
             (ex && (ex->gt_Kind == STRING_KIND || ex->gt_Kind == INTEGER_KIND)))) {
            struct StringInfo *si = (struct StringInfo *)gad->SpecialInfo;
            if (si->Buffer) wb_free(si->Buffer);
            wb_free(si);
        }
        gt_free_ext(gad);
        wb_free(gad);
        gad = nx;
    }
}

struct Gadget *CreateGadgetA(ULONG kind, struct Gadget *prev, const struct NewGadget *ng, const struct TagItem *tags) {
    if (!ng) return NULL;
    struct Gadget *g = (struct Gadget *)wb_zalloc(sizeof(struct Gadget));
    if (!g) return NULL;
    gt_gadget_ext_t *ex = gt_ensure_ext(g);
    g->LeftEdge = ng->ng_LeftEdge; g->TopEdge = ng->ng_TopEdge;
    g->Width = ng->ng_Width; g->Height = ng->ng_Height;
    g->GadgetID = ng->ng_GadgetID;
    g->UserData = ng->ng_UserData;
    if (ex) ex->gt_Kind = (UWORD)kind;
    if (ng->ng_GadgetText) {
        struct IntuiText *it = (struct IntuiText *)wb_zalloc(sizeof(struct IntuiText));
        it->IText = ng->ng_GadgetText;
        g->GadgetText = it;
    }
    if (GetTagData(GA_Disabled, 0, tags)) g->Flags |= GFLG_DISABLED;
    switch (kind) {
        case CHECKBOX_KIND:
            if (ex) ex->gt_Value = (LONG)GetTagData(GTCB_Checked, 0, tags);
            break;
        case CYCLE_KIND:
            if (ex) {
                ex->gt_Labels = (const char **)GetTagData(GTCY_Labels, 0, tags);
                ex->gt_Value  = (LONG)GetTagData(GTCY_Active, 0, tags);
            }
            break;
        case SLIDER_KIND:
            if (ex) {
                ex->gt_Min   = (LONG)GetTagData(GTSL_Min, 0, tags);
                ex->gt_Max   = (LONG)GetTagData(GTSL_Max, 100, tags);
                ex->gt_Value = (LONG)GetTagData(GTSL_Level, 0, tags);
            }
            break;
        case SCROLLER_KIND:
            if (ex) {
                ex->gt_Min = 0; ex->gt_Max = (LONG)GetTagData(GTSC_Total, 100, tags);
                ex->gt_Value = (LONG)GetTagData(GTSC_Top, 0, tags);
            }
            break;
        case NUMBER_KIND:
            if (ex) ex->gt_Value = (LONG)GetTagData(GTNM_Number, 0, tags);
            break;
        case TEXT_KIND:
            if (ex) ex->gt_Recessed = (BOOL)GetTagData(GTTX_Border, 0, tags);
            if (!g->GadgetText) {
                const char *tx = (const char *)GetTagData(GTTX_Text, 0, tags);
                if (tx) { g->GadgetText = (struct IntuiText *)wb_zalloc(sizeof(struct IntuiText)); g->GadgetText->IText = (STRPTR)tx; }
            }
            break;
        case PALETTE_KIND:
            if (ex) ex->gt_Value = (LONG)GetTagData(GTPA_Color, 0, tags);
            break;
        case LISTVIEW_KIND: {
            APTR ld = (APTR)GetTagData(GTLV_Labels, 0, tags);
            if (ex) {
                ex->gt_Value = (LONG)GetTagData(GTLV_Selected, 0, tags);
                ex->gt_ListTop = (int)GetTagData(GTLV_Top, 0, tags);
                if (ld && (ULONG)(uintptr_t)ld != ~0UL) {
                    const struct List *lst = (const struct List *)ld;
                    if (lst->lh_Tail == NULL && lst->lh_Head && lst->lh_TailPred &&
                        ((uintptr_t)lst->lh_Head & 1U) == 0) {
                        static const char *g_lv_tmp[64];
                        int c = 0;
                        for (const struct Node *n = lst->lh_Head; n && n->ln_Succ && c < 63; n = n->ln_Succ) {
                            g_lv_tmp[c++] = n->ln_Name ? n->ln_Name : "";
                        }
                        g_lv_tmp[c] = NULL;
                        const char **cp = (const char **)wb_zalloc((size_t)(c + 1) * sizeof(char *));
                        if (cp) {
                            for (int i = 0; i <= c; i++) cp[i] = g_lv_tmp[i];
                            ex->gt_ListData = cp;
                        } else {
                            ex->gt_ListData = ld;
                        }
                        ex->gt_ListCount = c;
                    } else {
                        ex->gt_ListData = ld;
                        const char **arr = (const char **)ld;
                        int c = 0; while (arr[c]) c++;
                        ex->gt_ListCount = c;
                    }
                }
            }
            break;
        }
        case STRING_KIND:
        case INTEGER_KIND: {
            struct StringInfo *si = (struct StringInfo *)wb_zalloc(sizeof(struct StringInfo));
            WORD maxc = (WORD)GetTagData(kind == INTEGER_KIND ? GTIN_MaxChars : GTST_MaxChars, 64, tags);
            if (maxc < 8) maxc = 64;
            si->MaxChars = maxc;
            si->Buffer = (STRPTR)wb_zalloc((size_t)maxc + 1);
            if (kind == INTEGER_KIND) {
                LONG num = (LONG)GetTagData(GTIN_Number, 0, tags);
                si->LongInt = num;
                wb_snprintf(si->Buffer, (size_t)maxc, "%ld", (long)num);
            } else {
                const char *ini = (const char *)GetTagData(GTST_String, 0, tags);
                if (ini) wb_strncpy(si->Buffer, ini, (size_t)maxc - 1);
            }
            si->BufferPos = si->NumChars = (WORD)wb_strlen(si->Buffer);
            g->SpecialInfo = si;
            break;
        }
        default: break;
    }
    if (prev) prev->NextGadget = g;
    return g;
}

void GT_SetGadgetAttrsA(struct Gadget *g, struct Window *win, APTR req, const struct TagItem *tags) {
    (void)req;
    if (!g) return;
    gt_gadget_ext_t *ex = gt_ensure_ext(g);
    struct TagItem *p = (struct TagItem *)tags, *ti;
    while ((ti = NextTagItem(&p)) != NULL) {
        if (ti->ti_Tag == GTCB_Checked && ex) ex->gt_Value = (LONG)ti->ti_Data;
        else if (ti->ti_Tag == GTCY_Active && ex) ex->gt_Value = (LONG)ti->ti_Data;
        else if (ti->ti_Tag == GTSL_Level && ex) ex->gt_Value = (LONG)ti->ti_Data;
        else if (ti->ti_Tag == GTNM_Number && ex) ex->gt_Value = (LONG)ti->ti_Data;
        else if (ti->ti_Tag == GTPA_Color && ex) ex->gt_Value = (LONG)ti->ti_Data;
        else if (ti->ti_Tag == GTLV_Selected && ex) ex->gt_Value = (LONG)ti->ti_Data;
        else if (ti->ti_Tag == GTLV_Labels && ex) {
            APTR ld = (APTR)ti->ti_Data;
            int c = 0;
            if (ld && (ULONG)(uintptr_t)ld != ~0UL) {
                const struct List *lst = (const struct List *)ld;
                if (lst->lh_Tail == NULL && lst->lh_Head && lst->lh_TailPred &&
                    ((uintptr_t)lst->lh_Head & 1U) == 0) {
                    const char *tmp[64];
                    for (const struct Node *n = lst->lh_Head; n && n->ln_Succ && c < 63; n = n->ln_Succ)
                        tmp[c++] = n->ln_Name ? n->ln_Name : "";
                    const char **cp = (const char **)wb_zalloc((size_t)(c + 1) * sizeof(char *));
                    if (cp) {
                        for (int i = 0; i < c; i++) cp[i] = tmp[i];
                        cp[c] = NULL;
                        ex->gt_ListData = cp;
                    } else ex->gt_ListData = ld;
                } else {
                    ex->gt_ListData = ld;
                    const char **a = (const char **)ld;
                    while (a[c]) c++;
                }
            } else ex->gt_ListData = NULL;
            ex->gt_ListCount = c;
        } else if (ti->ti_Tag == GTTX_Text && g->GadgetText) g->GadgetText->IText = (STRPTR)ti->ti_Data;
        else if (ti->ti_Tag == GTST_String && g->SpecialInfo) {
            struct StringInfo *si = (struct StringInfo *)g->SpecialInfo;
            wb_strncpy(si->Buffer, (const char *)(uintptr_t)ti->ti_Data, (size_t)si->MaxChars - 1);
            si->BufferPos = si->NumChars = (WORD)wb_strlen(si->Buffer);
        } else if (ti->ti_Tag == GTIN_Number && g->SpecialInfo) {
            struct StringInfo *si = (struct StringInfo *)g->SpecialInfo;
            si->LongInt = (LONG)ti->ti_Data;
            if (si->Buffer && si->MaxChars > 1) {
                wb_snprintf(si->Buffer, (size_t)si->MaxChars, "%ld", (long)si->LongInt);
                si->BufferPos = si->NumChars = (WORD)wb_strlen(si->Buffer);
            }
        } else if (ti->ti_Tag == GA_Disabled) {
            if (ti->ti_Data) g->Flags |= GFLG_DISABLED; else g->Flags &= ~GFLG_DISABLED;
        }
    }
    if (win) win->NeedsRedraw = TRUE;
}

LONG GT_GetGadgetAttrsA(struct Gadget *g, struct Window *win, APTR req, const struct TagItem *tags) {
    (void)win; (void)req;
    if (!g) return 0;
    gt_gadget_ext_t *ex = gt_find_ext(g);
    LONG val = ex ? ex->gt_Value : 0;
    struct TagItem *p = (struct TagItem *)tags, *ti;
    LONG n = 0;
    while ((ti = NextTagItem(&p)) != NULL) {
        if (ti->ti_Data) { *(LONG *)(uintptr_t)ti->ti_Data = val; n++; }
    }
    return n;
}

void GT_RefreshWindow(struct Window *win, APTR req) { (void)req; intuition_redraw_window(win); }
void GT_BeginRefresh(struct Window *win) { (void)win; }
void GT_EndRefresh(struct Window *win, BOOL c) { (void)win; (void)c; }
struct IntuiMessage *GT_GetIMsg(struct MsgPort *mp) { return intuition_get_imsg(mp); }
void GT_ReplyIMsg(struct IntuiMessage *imsg) { intuition_reply_imsg(imsg); }

struct Menu *CreateMenusA(const struct NewMenu *nm, const struct TagItem *tags) {
    (void)tags;
    if (!nm) return NULL;
    struct Menu *head = NULL, *cur_m = NULL;
    struct MenuItem *cur_it = NULL, *last_sub = NULL;
    for (int i = 0; nm[i].nm_Type != NM_END; i++) {
        if (nm[i].nm_Type == NM_TITLE) {
            struct Menu *m = (struct Menu *)wb_zalloc(sizeof(struct Menu));
            m->MenuName = nm[i].nm_Label;
            m->Flags = (UWORD)((nm[i].nm_Flags & NM_MENUDISABLED) ? 0 : MENUENABLED);
            if (!head) head = m; else cur_m->NextMenu = m;
            cur_m = m; cur_it = NULL; last_sub = NULL;
        } else if (nm[i].nm_Type == NM_ITEM && cur_m) {
            struct MenuItem *it = (struct MenuItem *)wb_zalloc(sizeof(struct MenuItem));
            if (!it) break;
            it->mi_Label = nm[i].nm_Label;
            if (nm[i].nm_Label && nm[i].nm_Label != (STRPTR)~0UL) {
                struct IntuiText *tx = (struct IntuiText *)wb_zalloc(sizeof(struct IntuiText));
                if (tx) { tx->FrontPen = 1; tx->IText = nm[i].nm_Label; it->ItemFill = tx; }
            }
            it->Flags = (UWORD)(ITEMTEXT | HIGHCOMP | ((nm[i].nm_Flags & NM_ITEMDISABLED) ? 0 : ITEMENABLED) |
                                (nm[i].nm_Flags & (CHECKIT | CHECKED | MENUTOGGLE)));
            it->MutualExclude = (ULONG)nm[i].nm_MutualExclude;
            if (nm[i].nm_CommKey && nm[i].nm_CommKey[0]) {
                it->Flags |= COMMSEQ;
                it->Command = (UBYTE)nm[i].nm_CommKey[0];
            }
            if (!cur_m->FirstItem) cur_m->FirstItem = it; else cur_it->NextItem = it;
            cur_it = it; last_sub = NULL;
        } else if (nm[i].nm_Type == NM_SUB && cur_it) {
            struct MenuItem *sub = (struct MenuItem *)wb_zalloc(sizeof(struct MenuItem));
            if (!sub) break;
            sub->mi_Label = nm[i].nm_Label;
            if (nm[i].nm_Label && nm[i].nm_Label != (STRPTR)~0UL) {
                struct IntuiText *tx = (struct IntuiText *)wb_zalloc(sizeof(struct IntuiText));
                if (tx) { tx->FrontPen = 1; tx->IText = nm[i].nm_Label; sub->ItemFill = tx; }
            }
            sub->Flags = (UWORD)(ITEMTEXT | HIGHCOMP | ((nm[i].nm_Flags & NM_ITEMDISABLED) ? 0 : ITEMENABLED) |
                                 (nm[i].nm_Flags & (CHECKIT | CHECKED | MENUTOGGLE)));
            sub->MutualExclude = (ULONG)nm[i].nm_MutualExclude;
            if (nm[i].nm_CommKey && nm[i].nm_CommKey[0]) {
                sub->Flags |= COMMSEQ;
                sub->Command = (UBYTE)nm[i].nm_CommKey[0];
            }
            if (!cur_it->SubItem) cur_it->SubItem = sub; else last_sub->NextItem = sub;
            last_sub = sub;
        }
    }
    return head;
}

void FreeMenus(struct Menu *m) {
    while (m) {
        struct Menu *nm = m->NextMenu;
        struct MenuItem *it = m->FirstItem;
        while (it) {
            struct MenuItem *ni = it->NextItem;
            struct MenuItem *sb = it->SubItem;
            while (sb) {
                struct MenuItem *ns = sb->NextItem;
                if ((sb->Flags & ITEMTEXT) && sb->ItemFill) wb_free(sb->ItemFill);
                wb_free(sb);
                sb = ns;
            }
            if ((it->Flags & ITEMTEXT) && it->ItemFill) wb_free(it->ItemFill);
            wb_free(it); it = ni;
        }
        wb_free(m); m = nm;
    }
}

BOOL LayoutMenusA(struct Menu *m, APTR vi, const struct TagItem *tags) {
    (void)m; (void)vi; (void)tags;
    return TRUE;
}

void DrawBevelBoxA(struct RastPort *rp, LONG l, LONG t, LONG w, LONG h, const struct TagItem *tags) {
    BOOL rec = (BOOL)GetTagData(GTBB_Recessed, 0, tags);
    gfx_draw_bevel(rp, l, t, w, h, rec, gfx_pen_to_argb(rp, 2), gfx_pen_to_argb(rp, 1));
}

/* ==================== asl.library v45.0 ==================== */
typedef struct asl_wrap {
    ULONG type;
    union {
        struct FileRequester fr;
        struct FontRequester fo;
        struct ScreenModeRequester sm;
    } u;
} asl_wrap_t;

APTR AllocAslRequest(ULONG reqType, const struct TagItem *tags) {
    asl_wrap_t *w = (asl_wrap_t *)wb_zalloc(sizeof(asl_wrap_t));
    if (!w) return NULL;
    w->type = reqType;
    if (reqType == ASL_FileRequest) {
        const char *t = (const char *)GetTagData(ASLFR_TitleText, (ULONG)(uintptr_t)"Select File", tags);
        const char *d = (const char *)GetTagData(ASLFR_InitialDrawer, (ULONG)(uintptr_t)"SYS:Samples", tags);
        const char *f = (const char *)GetTagData(ASLFR_InitialFile, (ULONG)(uintptr_t)"", tags);
        const char *p = (const char *)GetTagData(ASLFR_InitialPattern, (ULONG)(uintptr_t)"#?", tags);
        if (!t) t = "Select File";
        if (!d) d = "SYS:Samples";
        if (!f) f = "";
        if (!p) p = "#?";
        w->u.fr.fr_File = w->u.fr.fr_FileBuf;
        w->u.fr.fr_Drawer = w->u.fr.fr_DrawerBuf;
        w->u.fr.fr_Pattern = w->u.fr.fr_PatternBuf;
        wb_strncpy(w->u.fr.fr_Title, t, sizeof(w->u.fr.fr_Title) - 1);
        wb_strncpy(w->u.fr.fr_DrawerBuf, d, sizeof(w->u.fr.fr_DrawerBuf) - 1);
        wb_strncpy(w->u.fr.fr_FileBuf, f, sizeof(w->u.fr.fr_FileBuf) - 1);
        wb_strncpy(w->u.fr.fr_PatternBuf, p, sizeof(w->u.fr.fr_PatternBuf) - 1);
        w->u.fr.fr_SaveMode = (BOOL)GetTagData(ASLFR_DoSaveMode, 0, tags);
    } else if (reqType == ASL_FontRequest) {
        const char *t = (const char *)GetTagData(ASLFO_TitleText, (ULONG)(uintptr_t)"Select Font", tags);
        const char *n = (const char *)GetTagData(ASLFO_InitialName, (ULONG)(uintptr_t)"DejaVuSans.ttf", tags);
        if (!t) t = "Select Font";
        if (!n) n = "DejaVuSans.ttf";
        wb_strncpy(w->u.fo.fo_Title, t, sizeof(w->u.fo.fo_Title) - 1);
        wb_strncpy(w->u.fo.fo_Name, n, sizeof(w->u.fo.fo_Name) - 1);
        w->u.fo.fo_Attr.ta_Name = w->u.fo.fo_Name;
        w->u.fo.fo_Attr.ta_YSize = (UWORD)GetTagData(ASLFO_InitialSize, 14, tags);
        w->u.fo.fo_Attr.ta_Style = (UBYTE)GetTagData(ASLFO_InitialStyle, 0, tags);
    } else {
        const char *t = (const char *)GetTagData(ASLSM_TitleText, (ULONG)(uintptr_t)"Select Screen Mode", tags);
        if (!t) t = "Select Screen Mode";
        wb_strncpy(w->u.sm.sm_Title, t, sizeof(w->u.sm.sm_Title) - 1);
        w->u.sm.sm_DisplayWidth = 1024;
        w->u.sm.sm_DisplayHeight = 768;
        w->u.sm.sm_DisplayDepth = 32;
    }
    return &w->u;
}

void FreeAslRequest(APTR req) {
    if (!req) return;
    wb_free((UBYTE *)req - offsetof(asl_wrap_t, u));
}

/* Shared File Requester State */
typedef struct fr_modal {
    struct FileRequester *fr;
    BOOL done, ok;
    char entries[64][64];
    const char *ptrs[65];
    BOOL is_dir[64];
    int count;
    struct Gadget *g_list, *g_drawer, *g_file;
} fr_modal_t;

static void fr_populate(fr_modal_t *fm) {
    fm->count = 0;
#ifdef PFS3_FREESTANDING
    fs_dirent_t ents[64];
    int n = vfs_readdir(fm->fr->fr_Drawer, ents, 64);
    for (int i = 0; i < n && fm->count < 64; i++) {
        if (wb_strcmp(ents[i].name, ".") == 0 || wb_strcmp(ents[i].name, "..") == 0) continue;
        size_t nl = wb_strlen(ents[i].name);
        if (nl > 5 && wb_stricmp(ents[i].name + nl - 5, ".info") == 0) continue;
        if (ents[i].is_dir) {
            wb_snprintf(fm->entries[fm->count], 64, "[%s]", ents[i].name);
            fm->is_dir[fm->count] = TRUE;
        } else {
            wb_strncpy(fm->entries[fm->count], ents[i].name, 63);
            fm->is_dir[fm->count] = FALSE;
        }
        fm->ptrs[fm->count] = fm->entries[fm->count];
        fm->count++;
    }
#endif
    fm->ptrs[fm->count] = NULL;
    if (fm->g_list) {
        gt_gadget_ext_t *lex = gt_ensure_ext(fm->g_list);
        if (lex) {
            lex->gt_ListData = fm->ptrs;
            lex->gt_ListCount = fm->count;
            lex->gt_ListTop = 0;
            lex->gt_Value = 0;
        }
    }
}

static void fr_event(struct Window *w, struct IntuiMessage *m) {
    fr_modal_t *fm = (fr_modal_t *)w->UserData;
    if (!fm) return;
    if (m->Class == IDCMP_CLOSEWINDOW) { fm->done = TRUE; fm->ok = FALSE; return; }
    if (m->Class == IDCMP_GADGETUP) {
        struct Gadget *g = (struct Gadget *)m->IAddress;
        if (!g) return;
        if (g->GadgetID == 1) { /* OK */
            struct StringInfo *ds = (struct StringInfo *)fm->g_drawer->SpecialInfo;
            struct StringInfo *fs = (struct StringInfo *)fm->g_file->SpecialInfo;
            wb_strncpy(fm->fr->fr_DrawerBuf, ds->Buffer, sizeof(fm->fr->fr_DrawerBuf) - 1);
            wb_strncpy(fm->fr->fr_FileBuf, fs->Buffer, sizeof(fm->fr->fr_FileBuf) - 1);
            fm->fr->fr_Drawer = fm->fr->fr_DrawerBuf;
            fm->fr->fr_File = fm->fr->fr_FileBuf;
            fm->done = TRUE; fm->ok = TRUE;
        } else if (g->GadgetID == 2) { /* Cancel */
            fm->done = TRUE; fm->ok = FALSE;
        } else if (g->GadgetID == 3) { /* Parent */
            char *d = fm->fr->fr_DrawerBuf;
            size_t l = wb_strlen(d);
            while (l > 0 && d[l - 1] == '/') d[--l] = 0;
            char *sl = NULL;
            for (char *p = d; *p; p++) if (*p == '/') sl = p;
            if (sl) *sl = 0;
            else { char *cl = wb_strchr(d, ':'); if (cl) cl[1] = 0; }
            fm->fr->fr_Drawer = fm->fr->fr_DrawerBuf;
            struct StringInfo *ds = (struct StringInfo *)fm->g_drawer->SpecialInfo;
            wb_strcpy(ds->Buffer, d); ds->BufferPos = ds->NumChars = (WORD)wb_strlen(d);
            fr_populate(fm);
            intuition_redraw_window(w);
        } else if (g->GadgetID == 4) { /* List click */
            gt_gadget_ext_t *ex = gt_find_ext(g);
            int idx = ex ? (int)ex->gt_Value : -1;
            if (idx >= 0 && idx < fm->count) {
                if (fm->is_dir[idx]) {
                    char dn[64]; wb_strncpy(dn, fm->entries[idx] + 1, 62);
                    size_t l = wb_strlen(dn); if (l && dn[l - 1] == ']') dn[l - 1] = 0;
                    char nd[192];
                    size_t dl = wb_strlen(fm->fr->fr_DrawerBuf);
                    if (dl && (fm->fr->fr_DrawerBuf[dl - 1] == ':' || fm->fr->fr_DrawerBuf[dl - 1] == '/'))
                        wb_snprintf(nd, sizeof(nd), "%s%s", fm->fr->fr_DrawerBuf, dn);
                    else wb_snprintf(nd, sizeof(nd), "%s/%s", fm->fr->fr_DrawerBuf, dn);
                    wb_strncpy(fm->fr->fr_DrawerBuf, nd, sizeof(fm->fr->fr_DrawerBuf) - 1);
                    fm->fr->fr_Drawer = fm->fr->fr_DrawerBuf;
                    struct StringInfo *ds = (struct StringInfo *)fm->g_drawer->SpecialInfo;
                    wb_strcpy(ds->Buffer, nd); ds->BufferPos = ds->NumChars = (WORD)wb_strlen(nd);
                    fr_populate(fm);
                } else {
                    wb_strncpy(fm->fr->fr_FileBuf, fm->entries[idx], sizeof(fm->fr->fr_FileBuf) - 1);
                    fm->fr->fr_File = fm->fr->fr_FileBuf;
                    struct StringInfo *fs = (struct StringInfo *)fm->g_file->SpecialInfo;
                    wb_strcpy(fs->Buffer, fm->fr->fr_FileBuf); fs->BufferPos = fs->NumChars = (WORD)wb_strlen(fs->Buffer);
                }
                intuition_redraw_window(w);
            }
        }
    }
}

/* Font Requester State (live preview across all font engines!) */
typedef struct fo_modal {
    struct FontRequester *fo;
    BOOL done, ok;
    struct AvailFontsHeader *afh;
    int map[96];
    const char *names[96];
    int n_names;
    int sel;
    UWORD sz;
    BOOL bold, italic, under;
    struct TextFont *preview_tf;
} fo_modal_t;

static UBYTE fo_cur_style(const fo_modal_t *fm) {
    return (UBYTE)((fm->bold ? FSF_BOLD : 0) | (fm->italic ? FSF_ITALIC : 0) | (fm->under ? FSF_UNDERLINED : 0));
}

static void fo_update_preview(fo_modal_t *fm) {
    if (fm->preview_tf) { CloseFont(fm->preview_tf); fm->preview_tf = NULL; }
    if (!fm->afh || fm->sel < 0 || fm->sel >= fm->n_names) return;
    struct AvailFonts *af = &fm->afh->afh_Entries[fm->map[fm->sel]];
    struct TextAttr ta;
    ta.ta_Name = af->af_Attr.ta_Name;
    ta.ta_YSize = fm->sz;
    ta.ta_Style = fo_cur_style(fm);
    ta.ta_Flags = 0;
    fm->preview_tf = OpenDiskFont(&ta);
}

static void fo_draw(struct Window *w, struct RastPort *rp) {
    fo_modal_t *fm = (fo_modal_t *)w->UserData;
    if (!fm) return;
    gfx_fill_rect_argb(rp, 12, 174, 392, 56, 0xFFFFFFFFU);
    gfx_draw_bevel(rp, 12, 174, 392, 56, TRUE, 0xFFFFFFFFU, 0xFF000000U);
    if (fm->preview_tf) {
        BOOL old_clip = rp->HasClip;
        struct Rectangle old_bounds = rp->ClipBounds;
        LONG cx0 = rp->OriginX + 14;
        LONG cy0 = rp->OriginY + 176;
        LONG cx1 = rp->OriginX + 402;
        LONG cy1 = rp->OriginY + 228;
        if (old_clip) {
            if (old_bounds.MinX > cx0) cx0 = old_bounds.MinX;
            if (old_bounds.MinY > cy0) cy0 = old_bounds.MinY;
            if (old_bounds.MaxX < cx1) cx1 = old_bounds.MaxX;
            if (old_bounds.MaxY < cy1) cy1 = old_bounds.MaxY;
        }
        if (cx1 >= cx0 && cy1 >= cy0) {
            rp->HasClip = TRUE;
            rp->ClipBounds.MinX = (WORD)cx0;
            rp->ClipBounds.MinY = (WORD)cy0;
            rp->ClipBounds.MaxX = (WORD)cx1;
            rp->ClipBounds.MaxY = (WORD)cy1;
            SetFont(rp, fm->preview_tf);
            SetSoftStyle(rp, fo_cur_style(fm), FSF_BOLD | FSF_ITALIC | FSF_UNDERLINED);
            const char *tag = (fm->preview_tf->tf_FontKind == FONTKIND_TRUETYPE)    ? "TrueType" :
                              (fm->preview_tf->tf_FontKind == FONTKIND_OPENTYPE)    ? "OpenType CFF" :
                              (fm->preview_tf->tf_FontKind == FONTKIND_INTELLIFONT) ? "Intellifont" :
                              (fm->preview_tf->tf_FontKind == FONTKIND_BDF_PSF)     ? "BDF/PSF" : "Amiga Bitmap";
            char line[128];
            wb_snprintf(line, sizeof(line), "[%s %upt] AaBbCc 0123 \xC2\xA3\xC2\xA9\xC2\xAE \xC3\xA9\xC3\xBC\xC3\xB1",
                        tag, (unsigned)fm->sz);
            gfx_draw_text_argb(rp, 20, 208, line, -1, 0xFF000000U, 0, FALSE);
            SetSoftStyle(rp, 0, FSF_BOLD | FSF_ITALIC | FSF_UNDERLINED);
        }
        rp->HasClip = old_clip;
        rp->ClipBounds = old_bounds;
    }
}

static void fo_event(struct Window *w, struct IntuiMessage *m) {
    fo_modal_t *fm = (fo_modal_t *)w->UserData;
    if (!fm) return;
    if (m->Class == IDCMP_CLOSEWINDOW) { fm->done = TRUE; fm->ok = FALSE; return; }
    if (m->Class == IDCMP_GADGETUP) {
        struct Gadget *g = (struct Gadget *)m->IAddress;
        if (!g) return;
        if (g->GadgetID == 1) {
            if (fm->afh && fm->sel >= 0 && fm->sel < fm->n_names) {
                struct AvailFonts *af = &fm->afh->afh_Entries[fm->map[fm->sel]];
                const char *fn = af->af_Attr.ta_Name ? af->af_Attr.ta_Name : "";
                wb_strncpy(fm->fo->fo_Name, fn, sizeof(fm->fo->fo_Name) - 1);
                fm->fo->fo_Attr.ta_Name = fm->fo->fo_Name;
                fm->fo->fo_Attr.ta_YSize = fm->sz;
                fm->fo->fo_Attr.ta_Style = fo_cur_style(fm);
                fm->fo->fo_FontKind = fm->preview_tf ? fm->preview_tf->tf_FontKind
                                    : ((af->af_Type & AFF_OTAG) ? FONTKIND_INTELLIFONT : FONTKIND_BITMAP);
            }
            fm->done = TRUE; fm->ok = TRUE;
        } else if (g->GadgetID == 2) { fm->done = TRUE; fm->ok = FALSE; }
        else if (g->GadgetID == 3) { gt_gadget_ext_t *ex = gt_find_ext(g); fm->sel = ex ? (int)ex->gt_Value : 0; fo_update_preview(fm); intuition_redraw_window(w); }
        else if (g->GadgetID == 4) { gt_gadget_ext_t *ex = gt_find_ext(g); fm->sz = (UWORD)(ex ? ex->gt_Value : 14); fo_update_preview(fm); intuition_redraw_window(w); }
        else if (g->GadgetID == 5) { gt_gadget_ext_t *ex = gt_find_ext(g); fm->bold = ex ? (BOOL)ex->gt_Value : FALSE; fo_update_preview(fm); intuition_redraw_window(w); }
        else if (g->GadgetID == 6) { gt_gadget_ext_t *ex = gt_find_ext(g); fm->italic = ex ? (BOOL)ex->gt_Value : FALSE; fo_update_preview(fm); intuition_redraw_window(w); }
        else if (g->GadgetID == 7) { gt_gadget_ext_t *ex = gt_find_ext(g); fm->under = ex ? (BOOL)ex->gt_Value : FALSE; fo_update_preview(fm); intuition_redraw_window(w); }
    }
}

typedef struct sm_modal {
    struct ScreenModeRequester *sm;
    ULONG ids[64];
    char  labels[64][48];
    const char *page_ptrs[11];
    UWORD widths[64], heights[64], depths[64];
    int count, page_off, sel;
    UWORD depth;
    BOOL done, ok;
    struct Gadget *g_list, *g_dep;
} sm_modal_t;

static void sm_event(struct Window *w, struct IntuiMessage *im) {
    sm_modal_t *m = (sm_modal_t *)w->UserData;
    if (!m) return;
    static const UWORD dep_vals[5] = { 2, 4, 8, 16, 32 };
    if (im->Class == IDCMP_CLOSEWINDOW) { m->done = TRUE; return; }
    if (im->Class == IDCMP_GADGETUP) {
        struct Gadget *cg = (struct Gadget *)im->IAddress;
        if (!cg) return;
        if (cg->GadgetID == 1) {
            if (m->sel >= 0 && m->sel < m->count) {
                m->sm->sm_DisplayID = m->ids[m->sel];
                m->sm->sm_DisplayWidth = m->widths[m->sel];
                m->sm->sm_DisplayHeight = m->heights[m->sel];
                m->sm->sm_DisplayDepth = m->depth > m->depths[m->sel] ? m->depths[m->sel] : m->depth;
                m->ok = TRUE;
            }
            m->done = TRUE;
        } else if (cg->GadgetID == 2) {
            m->done = TRUE;
        } else if (cg->GadgetID == 3) {
            gt_gadget_ext_t *ex = gt_find_ext(cg);
            int pick = m->page_off + (ex ? (int)ex->gt_Value : 0);
            if (pick >= 0 && pick < m->count) m->sel = pick;
        } else if (cg->GadgetID == 4) {
            gt_gadget_ext_t *ex = gt_find_ext(cg);
            m->depth = dep_vals[(ex ? (ULONG)ex->gt_Value : 0U) % 5U];
        } else if (cg->GadgetID == 5 || cg->GadgetID == 6) {
            if (cg->GadgetID == 5 && m->page_off >= 10) m->page_off -= 10;
            else if (cg->GadgetID == 6 && m->page_off + 10 < m->count) m->page_off += 10;
            int np2 = 0;
            for (int i = m->page_off; i < m->count && np2 < 10; i++) m->page_ptrs[np2++] = m->labels[i];
            m->page_ptrs[np2] = NULL;
            struct TagItem rlt[] = { { GTLV_Labels, (IPTR)m->page_ptrs }, { GTLV_Selected, 0 }, { TAG_DONE, 0 } };
            GT_SetGadgetAttrsA(m->g_list, w, NULL, rlt);
            m->sel = m->page_off;
            intuition_redraw_window(w);
        }
    }
}

static BOOL sm_run_modal(struct Screen *scr, struct ScreenModeRequester *sm) {
    sm_modal_t *m = (sm_modal_t *)wb_zalloc(sizeof(sm_modal_t));
    if (!m) return FALSE;
    m->sm = sm;
    m->depth = sm->sm_DisplayDepth ? sm->sm_DisplayDepth : 32;
    ULONG id = NextDisplayInfo(INVALID_ID);
    while (id != INVALID_ID && m->count < 64) {
        DisplayInfoHandle h = FindDisplayInfo(id);
        struct NameInfo ni; struct DimensionInfo di;
        wb_memset(&ni, 0, sizeof(ni)); wb_memset(&di, 0, sizeof(di));
        GetDisplayInfoData(h, (UBYTE *)&ni, sizeof(ni), DTAG_NAME, id);
        GetDisplayInfoData(h, (UBYTE *)&di, sizeof(di), DTAG_DIMS, id);
        m->ids[m->count] = id;
        m->widths[m->count] = (UWORD)(di.Nominal.MaxX - di.Nominal.MinX + 1);
        m->heights[m->count] = (UWORD)(di.Nominal.MaxY - di.Nominal.MinY + 1);
        m->depths[m->count] = di.MaxDepth;
        wb_snprintf(m->labels[m->count], sizeof(m->labels[m->count]), "%s (%ux%u)",
                    (const char *)ni.Name, (unsigned)m->widths[m->count], (unsigned)m->heights[m->count]);
        if (id == sm->sm_DisplayID) m->sel = m->count;
        m->count++;
        id = NextDisplayInfo(id);
    }
    if (m->sel >= 10) m->page_off = (m->sel / 10) * 10;
    int np = 0;
    for (int i = m->page_off; i < m->count && np < 10; i++) m->page_ptrs[np++] = m->labels[i];
    m->page_ptrs[np] = NULL;

    struct Gadget *glist = NULL, *g = CreateContext(&glist);
    struct NewGadget ngl = { 16, 28, 392, 134, NULL, NULL, 3, 0, NULL, NULL };
    struct TagItem lt[] = { { GTLV_Labels, (IPTR)m->page_ptrs }, { GTLV_Selected, (IPTR)(m->sel >= m->page_off ? m->sel - m->page_off : 0) }, { TAG_DONE, 0 } };
    m->g_list = g = CreateGadgetA(LISTVIEW_KIND, g, &ngl, lt);
    struct NewGadget ngup = { 16, 168, 86, 22, (STRPTR)"Prev Page", NULL, 5, 0, NULL, NULL };
    g = CreateGadgetA(BUTTON_KIND, g, &ngup, NULL);
    struct NewGadget ngdn = { 110, 168, 86, 22, (STRPTR)"Next Page", NULL, 6, 0, NULL, NULL };
    g = CreateGadgetA(BUTTON_KIND, g, &ngdn, NULL);
    static const char *const dep_lbls[6] = { "2-bit", "4-bit", "8-bit", "16-bit", "32-bit", NULL };
    int di_idx = (m->depth <= 2) ? 0 : (m->depth <= 4 ? 1 : (m->depth <= 8 ? 2 : (m->depth <= 16 ? 3 : 4)));
    struct NewGadget ngd = { 264, 168, 144, 22, (STRPTR)"Depth", NULL, 4, 0, NULL, NULL };
    struct TagItem dt[] = { { GTCY_Labels, (IPTR)dep_lbls }, { GTCY_Active, (IPTR)di_idx }, { TAG_DONE, 0 } };
    m->g_dep = g = CreateGadgetA(CYCLE_KIND, g, &ngd, dt);
    struct NewGadget ngo = { 16, 212, 90, 22, (STRPTR)"OK", NULL, 1, 0, NULL, NULL };
    g = CreateGadgetA(BUTTON_KIND, g, &ngo, NULL);
    struct NewGadget ngc = { 318, 212, 90, 22, (STRPTR)"Cancel", NULL, 2, 0, NULL, NULL };
    CreateGadgetA(BUTTON_KIND, g, &ngc, NULL);

    struct TagItem wt[] = {
        { WA_Left, (IPTR)((scr->Width - 424) / 2) }, { WA_Top, (IPTR)((scr->Height - 252) / 2) },
        { WA_Width, 424 }, { WA_Height, 252 },
        { WA_Title, (IPTR)(sm->sm_Title[0] ? sm->sm_Title : "Select Screen Mode") },
        { WA_Flags, WFLG_DRAGBAR | WFLG_CLOSEGADGET | WFLG_DEPTHGADGET | WFLG_ACTIVATE },
        { WA_Gadgets, (IPTR)glist }, { WA_UserData, (IPTR)m }, { TAG_DONE, 0 }
    };
    struct Window *w = OpenWindowTagList(NULL, wt);
    if (!w) { FreeGadgets(glist); wb_free(m); return FALSE; }
    w->OnEvent = sm_event;
    intuition_redraw_all();
    while (!m->done) intuition_poll_input();
    BOOL ok = m->ok;
    CloseWindow(w);
    FreeGadgets(glist);
    wb_free(m);
    return ok;
}

BOOL AslRequest(APTR req, const struct TagItem *tags) {
    (void)tags;
    if (!req) return FALSE;
    asl_wrap_t *aw = (asl_wrap_t *)((UBYTE *)req - offsetof(asl_wrap_t, u));
    struct Screen *scr = intuition_get_wb_screen();
    if (!scr) return FALSE;

    if (aw->type == ASL_ScreenModeRequest) return sm_run_modal(scr, &aw->u.sm);

    if (aw->type == ASL_FileRequest) {
        fr_modal_t fm; wb_memset(&fm, 0, sizeof(fm)); fm.fr = &aw->u.fr;
        struct Gadget *glist = NULL, *g = CreateContext(&glist);
        struct NewGadget ng = { 12, 26, 356, 150, NULL, NULL, 4, 0, NULL, NULL };
        struct TagItem ltags[] = { { GTLV_Labels, 0 }, { TAG_DONE, 0 } };
        g = fm.g_list = CreateGadgetA(LISTVIEW_KIND, g, &ng, ltags);
        struct NewGadget ngd = { 76, 184, 292, 22, (STRPTR)"Drawer", NULL, 5, 0, NULL, NULL };
        struct TagItem dtags[] = { { GTST_String, (ULONG)(uintptr_t)fm.fr->fr_Drawer }, { GTST_MaxChars, 190 }, { TAG_DONE, 0 } };
        g = fm.g_drawer = CreateGadgetA(STRING_KIND, g, &ngd, dtags);
        struct NewGadget ngf = { 76, 212, 292, 22, (STRPTR)"File", NULL, 6, 0, NULL, NULL };
        struct TagItem ftags[] = { { GTST_String, (ULONG)(uintptr_t)fm.fr->fr_File }, { GTST_MaxChars, 100 }, { TAG_DONE, 0 } };
        g = fm.g_file = CreateGadgetA(STRING_KIND, g, &ngf, ftags);
        struct NewGadget ngok = { 12, 246, 84, 22, (STRPTR)"OK", NULL, 1, 0, NULL, NULL };
        g = CreateGadgetA(BUTTON_KIND, g, &ngok, NULL);
        struct NewGadget ngpr = { 148, 246, 84, 22, (STRPTR)"Parent", NULL, 3, 0, NULL, NULL };
        g = CreateGadgetA(BUTTON_KIND, g, &ngpr, NULL);
        struct NewGadget ngcn = { 284, 246, 84, 22, (STRPTR)"Cancel", NULL, 2, 0, NULL, NULL };
        CreateGadgetA(BUTTON_KIND, g, &ngcn, NULL);
        fr_populate(&fm);
        struct TagItem wt[] = {
            { WA_Left, (ULONG)((scr->Width - 380) / 2) }, { WA_Top, (ULONG)((scr->Height - 280) / 2) },
            { WA_Width, 380 }, { WA_Height, 280 }, { WA_Title, (ULONG)(uintptr_t)fm.fr->fr_Title },
            { WA_Flags, WFLG_DRAGBAR | WFLG_CLOSEGADGET | WFLG_DEPTHGADGET | WFLG_ACTIVATE },
            { WA_Gadgets, (ULONG)(uintptr_t)glist }, { WA_UserData, (ULONG)(uintptr_t)&fm }, { TAG_DONE, 0 }
        };
        struct Window *w = OpenWindowTagList(NULL, wt);
        w->OnEvent = fr_event;
        intuition_redraw_all();
        while (!fm.done) intuition_poll_input();
        CloseWindow(w);
        FreeGadgets(glist);
        return fm.ok;
    }

    if (aw->type == ASL_FontRequest) {
        fo_modal_t *fm = (fo_modal_t *)wb_zalloc(sizeof(fo_modal_t));
        if (!fm) return FALSE;
        fm->fo = &aw->u.fo;
        fm->sz = fm->fo->fo_Attr.ta_YSize ? fm->fo->fo_Attr.ta_YSize : 14;
        if (fm->sz < 8) fm->sz = 8;
        if (fm->sz > 48) fm->sz = 48;
        fm->bold = (fm->fo->fo_Attr.ta_Style & FSF_BOLD) != 0;
        fm->italic = (fm->fo->fo_Attr.ta_Style & FSF_ITALIC) != 0;
        fm->under = (fm->fo->fo_Attr.ta_Style & FSF_UNDERLINED) != 0;

        LONG af_cap = 4096;
        fm->afh = (struct AvailFontsHeader *)wb_zalloc((size_t)af_cap);
        if (fm->afh) {
            LONG deficit = AvailFonts(fm->afh, af_cap, AFF_DISK | AFF_MEMORY | AFF_TYPE);
            if (deficit > 0) {
                LONG new_cap = af_cap + deficit + 64;
                struct AvailFontsHeader *bigger = (struct AvailFontsHeader *)wb_zalloc((size_t)new_cap);
                if (bigger) {
                    wb_free(fm->afh);
                    fm->afh = bigger;
                    af_cap = new_cap;
                    (void)AvailFonts(fm->afh, af_cap, AFF_DISK | AFF_MEMORY | AFF_TYPE);
                }
            }
            int nf = (int)fm->afh->afh_NumEntries;
            fm->n_names = 0;
            for (int i = 0; i < nf && fm->n_names < 95; i++) {
                const char *nm = fm->afh->afh_Entries[i].af_Attr.ta_Name;
                if (!nm) continue;
                BOOL dup = FALSE;
                for (int j = 0; j < fm->n_names; j++) {
                    if (wb_stricmp(fm->names[j], nm) == 0) { dup = TRUE; break; }
                }
                if (dup) continue;
                int ins = fm->n_names;
                while (ins > 0 && wb_stricmp(fm->names[ins - 1], nm) > 0) {
                    fm->names[ins] = fm->names[ins - 1];
                    fm->map[ins] = fm->map[ins - 1];
                    ins--;
                }
                fm->names[ins] = nm;
                fm->map[ins] = i;
                fm->n_names++;
            }
            fm->names[fm->n_names] = NULL;
            char req_stem[64];
            wb_strncpy(req_stem, fm->fo->fo_Name, 63); req_stem[63] = 0;
            for (char *p = req_stem; *p; p++) { if (*p == '.') { *p = 0; break; } }
            fm->sel = 0;
            BOOL matched = FALSE;
            for (int i = 0; i < fm->n_names; i++) {
                if (wb_stricmp(fm->names[i], fm->fo->fo_Name) == 0) { fm->sel = i; matched = TRUE; break; }
            }
            if (!matched && req_stem[0]) {
                for (int i = 0; i < fm->n_names; i++) {
                    char ent_stem[64];
                    wb_strncpy(ent_stem, fm->names[i], 63); ent_stem[63] = 0;
                    for (char *p = ent_stem; *p; p++) { if (*p == '.') { *p = 0; break; } }
                    if (wb_stricmp(ent_stem, req_stem) == 0) { fm->sel = i; break; }
                }
            }
        }
        fo_update_preview(fm);

        struct Gadget *glist = NULL, *g = CreateContext(&glist);
        struct NewGadget ngl = { 16, 28, 392, 126, NULL, NULL, 3, 0, NULL, NULL };
        struct TagItem ltags[] = { { GTLV_Labels, (ULONG)(uintptr_t)fm->names }, { GTLV_Selected, (ULONG)fm->sel }, { TAG_DONE, 0 } };
        g = CreateGadgetA(LISTVIEW_KIND, g, &ngl, ltags);
        struct NewGadget ngs = { 76, 164, 120, 18, (STRPTR)"Size", NULL, 4, 0, NULL, NULL };
        struct TagItem stags[] = { { GTSL_Min, 8 }, { GTSL_Max, 48 }, { GTSL_Level, fm->sz }, { TAG_DONE, 0 } };
        g = CreateGadgetA(SLIDER_KIND, g, &ngs, stags);
        struct NewGadget ngb = { 208, 164, 18, 18, (STRPTR)"Bold", NULL, 5, 0, NULL, NULL };
        struct TagItem btags[] = { { GTCB_Checked, fm->bold ? 1U : 0U }, { TAG_DONE, 0 } };
        g = CreateGadgetA(CHECKBOX_KIND, g, &ngb, btags);
        struct NewGadget ngi = { 272, 164, 18, 18, (STRPTR)"Ital", NULL, 6, 0, NULL, NULL };
        struct TagItem itags[] = { { GTCB_Checked, fm->italic ? 1U : 0U }, { TAG_DONE, 0 } };
        g = CreateGadgetA(CHECKBOX_KIND, g, &ngi, itags);
        struct NewGadget ngu = { 334, 164, 18, 18, (STRPTR)"Under", NULL, 7, 0, NULL, NULL };
        struct TagItem utags[] = { { GTCB_Checked, fm->under ? 1U : 0U }, { TAG_DONE, 0 } };
        g = CreateGadgetA(CHECKBOX_KIND, g, &ngu, utags);
        struct NewGadget ngo = { 16, 270, 90, 22, (STRPTR)"OK", NULL, 1, 0, NULL, NULL };
        g = CreateGadgetA(BUTTON_KIND, g, &ngo, NULL);
        struct NewGadget ngc = { 318, 270, 90, 22, (STRPTR)"Cancel", NULL, 2, 0, NULL, NULL };
        CreateGadgetA(BUTTON_KIND, g, &ngc, NULL);

        struct TagItem wt[] = {
            { WA_Left, (ULONG)((scr->Width - 424) / 2) }, { WA_Top, (ULONG)((scr->Height - 308) / 2) },
            { WA_Width, 424 }, { WA_Height, 308 }, { WA_Title, (ULONG)(uintptr_t)fm->fo->fo_Title },
            { WA_Flags, WFLG_DRAGBAR | WFLG_CLOSEGADGET | WFLG_DEPTHGADGET | WFLG_ACTIVATE },
            { WA_Gadgets, (ULONG)(uintptr_t)glist }, { WA_UserData, (ULONG)(uintptr_t)fm }, { TAG_DONE, 0 }
        };
        struct Window *w = OpenWindowTagList(NULL, wt);
        w->OnRedraw = fo_draw; w->OnEvent = fo_event;
        intuition_redraw_all();
        while (!fm->done) intuition_poll_input();
        BOOL ok = fm->ok;
        CloseWindow(w);
        FreeGadgets(glist);
        if (fm->preview_tf) CloseFont(fm->preview_tf);
        if (fm->afh) wb_free(fm->afh);
        wb_free(fm);
        return ok;
    }

    return TRUE;
}

struct IntuiMessage *GT_FilterIMsg(const struct IntuiMessage *imsg) {
    return (struct IntuiMessage *)imsg;
}

struct IntuiMessage *GT_PostFilterIMsg(struct IntuiMessage *imsg) {
    return imsg;
}

BOOL LayoutMenuItemsA(struct MenuItem *firstitem, APTR vi, const struct TagItem *tags) {
    (void)firstitem; (void)vi; (void)tags;
    return TRUE;
}

APTR AllocFileRequest(void) {
    return AllocAslRequest(ASL_FileRequest, NULL);
}

void FreeFileRequest(struct FileRequester *fileReq) {
    FreeAslRequest(fileReq);
}

BOOL RequestFile(struct FileRequester *fileReq) {
    return AslRequest(fileReq, NULL);
}

void AbortAslRequest(APTR requester) {
    (void)requester;
}

void ActivateAslRequest(APTR requester) {
    (void)requester;
}
