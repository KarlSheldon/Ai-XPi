#ifndef AMIGAOS68K_AMIGA_LVO_H
#define AMIGAOS68K_AMIGA_LVO_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Generic MC68060 AmigaOS library LVO invocation trampoline.
 * regs14 layout: [0..7] = D0..D7, [8..13] = A0..A5; A6 = base. */
unsigned long __amiga_lvo_call(void *base, long neg_lvo, const unsigned long *regs14);

typedef struct amiga_dt_info {
    uint32_t group_id;
    uint32_t w;
    uint32_t h;
    uint32_t frames;
    uint32_t pcm_rate;
    uint32_t pcm_len;
    uint32_t arc_count;
    char     base_name[36];
} amiga_dt_info_t;

#define AMIGA_WB_EV_NONE       0U
#define AMIGA_WB_EV_CLOSE      1U
#define AMIGA_WB_EV_MOUSE_DOWN 2U
#define AMIGA_WB_EV_MOUSE_UP   3U
#define AMIGA_WB_EV_MOUSE_MOVE 4U
#define AMIGA_WB_EV_KEY        5U
#define AMIGA_WB_EV_RAWKEY     6U
#define AMIGA_WB_EV_RESIZE     7U
#define AMIGA_WB_EV_MENUPICK   8U
#define AMIGA_WB_EV_TOOLBAR    9U

typedef struct amiga_wb_event {
    uint32_t type;
    int32_t  x;
    int32_t  y;
    uint32_t code;
    uint32_t qual;
    uint32_t w;
    uint32_t h;
} amiga_wb_event_t;

typedef struct amiga_wb_menu_item_spec {
    uint16_t menu_idx;
    uint16_t flags;       /* bit0=sep, bit1=disabled, bit2=checkit, bit3=checked, bit4=toggle */
    uint8_t  shortcut;
    uint8_t  pad[3];
    char     label[40];
} amiga_wb_menu_item_spec_t;

typedef struct amiga_wb_menu_spec {
    uint32_t attach_to_win;
    uint32_t menu_count;
    char     menu_titles[8][24];
    uint32_t item_count;
    amiga_wb_menu_item_spec_t items[48];
} amiga_wb_menu_spec_t;

typedef struct amiga_wb_tb_tile_spec {
    uint16_t tile_id;
    uint16_t menu_code;   /* 0xFFFF = none (emit AMIGA_WB_EV_TOOLBAR) */
    uint16_t flags;       /* TBF_* */
    uint16_t gfx_type;    /* TBG_* */
    uint32_t gfx_ptr;     /* user-space ARGB32 ptr for TBG_ARGB32, or TBI_* for TBG_BUILTIN */
    uint16_t gfx_w;
    uint16_t gfx_h;
    uint32_t accent_argb;
    char     label[24];
    char     tooltip[48];
} amiga_wb_tb_tile_spec_t;

typedef struct amiga_wb_tb_strip_spec {
    uint32_t dock_edge;   /* 0=TOP, 1=BOTTOM, 2=LEFT, 3=RIGHT */
    uint16_t tile_w;
    uint16_t tile_h;
    uint16_t pad;
    uint16_t gap;
    uint32_t bg_argb;     /* 0 = themed default */
    uint32_t count;
    amiga_wb_tb_tile_spec_t tiles[24];
} amiga_wb_tb_strip_spec_t;

#ifdef __AMIGAOS68K_POSIX__
void *amiga_sysbase(void);
void *amiga_open_library(const char *name, unsigned long version);
void  amiga_close_library(void *lib_base);
int   amiga_mount_container(const char *image_path, const char *dev_hint, char out_dev[32]);
int   amiga_unmount_container(const char *dev_or_path);
int   amiga_dt_probe(const char *path, amiga_dt_info_t *out_info);
#define AMIGA_WB_WIN_BORDERLESS 0x0001UL
#define AMIGA_WB_WIN_POS        0x0002UL
#define AMIGA_WB_WIN_MENU       0x0004UL

typedef struct amiga_cpu_info {
    uint32_t profile;
    uint32_t fpu_mode;
    uint32_t mmu_flags;
    uint32_t compat_flags;
    uint32_t cacr;
    uint32_t cycles_lo;
    uint32_t cycles_hi;
    uint32_t insns_lo;
    uint32_t insns_hi;
} amiga_cpu_info_t;

int   amiga_wb_win_open(const char *title, unsigned long w, unsigned long h, unsigned long flags);
int   amiga_wb_win_open_at(const char *title, long x, long y, unsigned long w, unsigned long h, unsigned long flags);
int   amiga_wb_win_blit(int handle, const uint32_t *argb, unsigned long w, unsigned long h);
int   amiga_wb_win_poll_event(int handle, amiga_wb_event_t *out_ev, unsigned long wait_ms);
int   amiga_wb_win_set_title(int handle, const char *title);
int   amiga_wb_win_close(int handle);
int   amiga_wb_win_chrome(int handle, int subop, void *arg1, unsigned long arg2);
int   amiga_wb_open_file(const char *path);
int   amiga_wb_open_drawer(const char *path);
int   amiga_downloads_get_dir(char *out_buf, unsigned long cap, int posix_mode);
int   amiga_downloads_set_dir(const char *new_path, int move_existing);
typedef struct amiga_mem_info {
    uint32_t exec_free_bytes;
    uint32_t exec_fast_bytes;
    uint32_t hmem_total_mib;
    uint32_t hmem_free_mib;
    uint32_t hmem_bank_count;
    uint32_t rad_count;
    char     rad_path[32];
} amiga_mem_info_t;

int   amiga_dt_decode_argb(const char *path, amiga_dt_info_t *out_info, uint32_t *out_argb, unsigned long max_bytes);
int   amiga_mem_query(amiga_mem_info_t *out);
int   amiga_cpu_query(amiga_cpu_info_t *out);
int   amiga_audio_ctl(int subop, void *buf, unsigned long len, unsigned long rate);
int   amiga_net_ctl(int subop, void *arg1, void *arg2);
int   amiga_printer_ctl(int subop, void *out_buf);
int   amiga_scanner_ctl(int subop, void *out_buf);
int   amiga_usb_enum(void *out_buf, unsigned long max_devs);
int   amiga_dt_decode_text(const char *path, amiga_dt_info_t *out_info, char *out_text, unsigned long max_bytes);
int   amiga_wb_print_window(int handle, const char *job_title, unsigned long y_off, unsigned long crop_h);
int   amiga_wb_print_file(const char *path);

/* Hybrid POSIX <-> ARexx bridge (SYS_AMIGA_LVO ops 27..30) */
int   amiga_rexx_send(const char *port_name, const char *cmd, char *res_out, unsigned long res_cap);
int   amiga_rexx_exec(const char *script_or_path, int is_file, const char *argstr, char *res_out, unsigned long res_cap);
int   amiga_rexx_port_open(const char *base_name, char *out_port_name, unsigned long cap);
int   amiga_rexx_port_close(int handle);
int   amiga_rexx_port_poll(int handle, char *cmd_out, unsigned long cmd_cap);
int   amiga_rexx_port_reply(int handle, int msg_id, int rc, const char *result_str);

/* Hardware GPU / 2D Blitter bridge (SYS_AMIGA_LVO op 38) */
#define AMIGA_LVO_GPU_BLT_CTL 38
typedef struct amiga_gpu_info {
    uint16_t vendor_id;
    uint16_t device_id;
    uint32_t caps;
    uint32_t vram_mb;
    char     name[64];
} amiga_gpu_info_t;

typedef struct amiga_gpu_fill_req {
    uint32_t dst_ptr;
    uint32_t dst_stride;
    int32_t  x, y, w, h;
    uint32_t color;
} amiga_gpu_fill_req_t;

typedef struct amiga_gpu_blit_req {
    uint32_t src_ptr;
    uint32_t src_stride;
    int32_t  sx, sy;
    uint32_t dst_ptr;
    uint32_t dst_stride;
    int32_t  dx, dy, w, h;
    uint32_t op_param;
    uint32_t key_argb;
} amiga_gpu_blit_req_t;

int   amiga_gpu_ctl(int subop, void *arg1, unsigned long arg2);

/* Safe Memory & Task Inspection bridge (SYS_AMIGA_LVO op 39) */
#define AMIGA_LVO_MEM_INSPECT 39
typedef struct amiga_task_mem_info {
    uint32_t pid;         /* 0 = system/Exec region, >0 = POSIX/Workbench proc pid */
    uint32_t state;
    uint32_t code_start;  /* executable VMA or ROM/Exec base */
    uint32_t code_size;
    uint32_t data_start;  /* brk_base or data base */
    uint32_t data_size;
    uint32_t sp;          /* USP / stack pointer */
    uint32_t pc;          /* current PC */
    char     name[32];
} amiga_task_mem_info_t;

typedef struct amiga_mem_rw_req {
    int32_t  pid;         /* 0 = physical RAM/ROM safe ranges, >0 = task virtual address */
    uint32_t addr;
    uint32_t buf;
    uint32_t len;
} amiga_mem_rw_req_t;

int   amiga_mem_list_tasks(amiga_task_mem_info_t *out, unsigned long max_tasks);
int   amiga_mem_read(long pid, unsigned long addr, void *dst, unsigned long len);
int   amiga_mem_write(long pid, unsigned long addr, const void *src, unsigned long len);

/* Mixed-Mode Z-Order Screens, Enhanced Sprites & BOBs (SYS_AMIGA_LVO op 40) */
#define AMIGA_LVO_GFX_SCENE_CTL     40
#define AMIGA_GFX_SCR_OPEN          0
#define AMIGA_GFX_SCR_CLOSE         1
#define AMIGA_GFX_SCR_DEPTH         2
#define AMIGA_GFX_SCR_MOVE          3
#define AMIGA_GFX_SCR_SET_PALETTE   4
#define AMIGA_GFX_SCR_BLIT_RECT     5
#define AMIGA_GFX_SCR_QUERY_STACK   6

#define AMIGA_GFX_SPR_ALLOC         10
#define AMIGA_GFX_SPR_FREE          11
#define AMIGA_GFX_SPR_SET_PIXELS    12
#define AMIGA_GFX_SPR_MOVE          13
#define AMIGA_GFX_SPR_COLLISIONS    14
#define AMIGA_GFX_SPR_SHOW          15

#define AMIGA_GFX_BOB_CREATE        20
#define AMIGA_GFX_BOB_DESTROY       21
#define AMIGA_GFX_BOB_SET_PIXELS    22
#define AMIGA_GFX_BOB_UPDATE        23
#define AMIGA_GFX_BOB_DRAW_ALL      24
#define AMIGA_GFX_BOB_COLLISIONS    25

#define AMIGA_GFX_SPR_F_ATTACHED    (1U << 0)
#define AMIGA_GFX_SPR_F_SOFTSPRITE  (1U << 1)
#define AMIGA_GFX_BOB_F_ARGB32      (1U << 0)
#define AMIGA_GFX_BOB_F_ALPHA       (1U << 1)
#define AMIGA_GFX_BOB_F_DBUF        (1U << 2)
#define AMIGA_GFX_BOB_F_SAVEBACK    (1U << 3)

typedef struct amiga_gfx_scr_open {
    int16_t  left, top;
    uint16_t w, h;
    uint16_t depth, flags;
    uint32_t display_id;
    char     title[64];
} amiga_gfx_scr_open_t;

typedef struct amiga_gfx_scr_info {
    int32_t  handle;
    int16_t  left, top;
    uint16_t w, h;
    uint16_t depth;
    int16_t  z_order;
    uint32_t display_id;
    uint32_t mode_flags;
    char     title[64];
} amiga_gfx_scr_info_t;

typedef struct amiga_gfx_scr_blit {
    int32_t  handle;
    int16_t  x, y;
    uint16_t w, h;
    uint16_t fmt; /* 0 = ARGB32, 1 = indexed 8-bit pens */
    uint16_t pad;
    uint32_t src_ptr;
} amiga_gfx_scr_blit_t;

typedef struct amiga_gfx_scr_pal {
    int32_t  handle;
    uint16_t start_pen;
    uint16_t count;
    uint32_t argb_ptr;
} amiga_gfx_scr_pal_t;

typedef struct amiga_gfx_spr_alloc {
    int16_t  req_num; /* -1 = any */
    uint16_t w, h;    /* 16/32/64 wide, 1..128 tall */
    uint16_t depth;   /* 2, 4, or 32 */
    uint32_t flags;   /* AMIGA_GFX_SPR_F_* */
    int32_t  screen_handle; /* 0 = global, >0 = ViewPort-bound */
} amiga_gfx_spr_alloc_t;

typedef struct amiga_gfx_spr_pixels {
    int32_t  slot;
    uint16_t fmt; /* 0 = ARGB32, 1 = indexed 8-bit */
    uint16_t has_pal;
    uint32_t src_ptr;
    uint32_t pal16_ptr;
} amiga_gfx_spr_pixels_t;

typedef struct amiga_gfx_spr_move {
    int32_t  slot;
    int16_t  x, y;
    int16_t  z_priority;
    uint8_t  x_rep, y_rep;
    int32_t  screen_handle; /* -1 = unchanged, 0 = global, >0 = ViewPort-bound */
} amiga_gfx_spr_move_t;

typedef struct amiga_gfx_bob_create {
    int32_t  screen_handle; /* 0 = active WB screen, >0 = custom screen */
    uint16_t w, h;
    uint16_t depth;
    uint16_t me_mask, hit_mask;
    int16_t  z_order;
    uint16_t pad;
    uint32_t flags; /* AMIGA_GFX_BOB_F_* */
} amiga_gfx_bob_create_t;

typedef struct amiga_gfx_bob_update {
    int32_t  handle;
    int16_t  x, y;
    int16_t  z_order;
    uint16_t me_mask, hit_mask;
    uint16_t visible;
} amiga_gfx_bob_update_t;

int   amiga_gfx_scene_ctl(int subop, unsigned long a1, unsigned long a2, unsigned long a3);
int   amiga_gfx_scr_open(const amiga_gfx_scr_open_t *req);
int   amiga_gfx_scr_close(int handle);
int   amiga_gfx_scr_depth(int handle, unsigned long flags);
int   amiga_gfx_scr_move(int handle, int x, int y, unsigned long spos_flags);
int   amiga_gfx_scr_set_palette(int handle, unsigned long start_pen, unsigned long count, const uint32_t *argb);
int   amiga_gfx_scr_blit(int handle, int x, int y, unsigned long w, unsigned long h, int fmt, const void *src);
int   amiga_gfx_scr_query_stack(amiga_gfx_scr_info_t *out, unsigned long max_screens);
int   amiga_gfx_spr_alloc(const amiga_gfx_spr_alloc_t *req);
int   amiga_gfx_spr_free(int slot);
int   amiga_gfx_spr_set_pixels(int slot, int fmt, const void *src, const uint32_t *pal16);
int   amiga_gfx_spr_move(const amiga_gfx_spr_move_t *req);
int   amiga_gfx_spr_show(int slot, int visible);
unsigned long amiga_gfx_spr_collisions(int clear);
int   amiga_gfx_bob_create(const amiga_gfx_bob_create_t *req);
int   amiga_gfx_bob_destroy(int handle);
int   amiga_gfx_bob_set_pixels(int handle, const void *src);
int   amiga_gfx_bob_update(const amiga_gfx_bob_update_t *req);
int   amiga_gfx_bob_draw_all(int screen_handle);
unsigned long amiga_gfx_bob_collisions(void);

/* Dynamic Workbench Menu Engine Bridge (SYS_AMIGA_LVO op 41) */
#define AMIGA_LVO_WB_MENU_CTL       41
#define AMIGA_WBM_RELOAD            0
#define AMIGA_WBM_RESET             1
#define AMIGA_WBM_EXPORT            2
#define AMIGA_WBM_TRIGGER           3
#define AMIGA_WBM_SHOW              4

int   amiga_wb_menu_ctl(int subop, int a, int b, int c);
#endif

#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define AMIGA_LVO_MESA_CTL          42
typedef struct amiga_mesa_req {
    unsigned int buf_va;
    unsigned int zbuf_va;
    unsigned int pkt_va;
    unsigned int pkt_len;
    unsigned int a0, a1, a2, a3, a4, a5;
    unsigned int cmd;
} amiga_mesa_req_t;

#ifdef __m68k__
static inline int __amiga_mesa_trap(int subop, int a, int b) {
    register int d0 __asm__("d0") = 499;
    register int d1 __asm__("d1") = AMIGA_LVO_MESA_CTL;
    register int d2 __asm__("d2") = subop;
    register int d3 __asm__("d3") = a;
    register int d4 __asm__("d4") = b;
    __asm__ __volatile__("trap #0"
                         : "+d"(d0)
                         : "d"(d1), "d"(d2), "d"(d3), "d"(d4)
                         : "memory");
    return d0;
}
#else
static inline int __amiga_mesa_trap(int subop, int a, int b) {
    (void)subop; (void)a; (void)b; return -1;
}
#endif

static inline unsigned int amiga_mesa_rd(unsigned int off) {
    return (unsigned int)__amiga_mesa_trap(0, (int)off, 0);
}
static inline int amiga_mesa_wr(unsigned int off, unsigned int val) {
    return __amiga_mesa_trap(1, (int)off, (int)val);
}
static inline int amiga_mesa_submit(const amiga_mesa_req_t *req) {
    return __amiga_mesa_trap(2, (int)(unsigned long)req, 0);
}
static inline int amiga_mesa_set_auth(int auth, unsigned int caps) {
    return __amiga_mesa_trap(3, auth ? 1 : 0, (int)caps);
}

#ifdef __cplusplus
}
#endif

#endif /* AMIGAOS68K_AMIGA_LVO_H */
