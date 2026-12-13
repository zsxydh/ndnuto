/*
 * Copyright (C) 2026 zsxydh
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#ifndef KERNEL_WM_H
#define KERNEL_WM_H

#include "../../include/handoff.h"

/* ---- 绐楀彛绠＄悊鍣?(WM)  [闃舵 4] ----
 * 闆忓舰绐楀彛绠＄悊鍣? 绐楀彛 + 鎸夐挳/鏍囩鎺т欢 + 榧犳爣浜嬩欢鍒嗗彂銆? * 鍩轰簬鐜版湁 fb.c 缁樺埗鍘熻; 鍗曞眰娓叉煋 (鏃犲弻缂撳啿, 鍚庣画鍙姞)銆? * 榧犳爣浜嬩欢鏉ヨ嚜 ps2 椹卞姩鐨勫叏灞€鍧愭爣/鎸夐敭鐘舵€併€?*/

/* ---- 鎺т欢绫诲瀷 ---- */
typedef enum {
    WM_CTRL_NONE = 0,
    WM_CTRL_LABEL,     /* 鏍囩: 鍙樉绀烘枃瀛?*/
    WM_CTRL_BUTTON,    /* 鎸夐挳: 鍙偣鍑? 鏈夎竟妗?*/
    WM_CTRL_MENU,      /* 闃舵 8.2: 鑿滃崟椤? 鏃犺竟妗?宸﹀榻?鎸変笅楂樹寒 (鍙抽敭鑿滃崟鐢? */
    WM_CTRL_ICON,      /* 闃舵 8.2: 妗岄潰鍥炬爣: 鑹插潡缂╃暐鍥?+ 涓嬫柟鏂囧瓧, 鍙偣鍑?鍙€変腑 */
    WM_CTRL_INPUT,     /* 闃舵 8.8: 杈撳叆妗?(.jui): 鐐瑰嚮鑾风劍鐐? 鐒︾偣鑷姩鍚冮敭鐩?*/
    WM_CTRL_IMAGE,     /* 闃舵 8.8: 鍥剧墖 (.jui): RLE 瑙ｇ爜鍚庡儚绱犳睜 blit, A=0 閫忔槑 */
    WM_CTRL_VSCROLL,   /* 8.15: 鍨傜洿婊氬姩鏉? 鐐瑰嚮绠ご/妲芥粴鍔? 鍊肩粡 syscall 璇诲啓 */
    WM_CTRL_TEXTAREA,  /* 12-14: 澶氳鏂囨湰鍖?(璁颁簨鏈?: 鑷姩鎹㈣+瑙嗗彛+婊氬姩鏉¤仈鍔?*/
} wm_ctrl_type;

/* ---- 鎺т欢 ---- */
typedef struct wm_ctrl {
    wm_ctrl_type  type;
    int  x, y, w, h;          /* 鐩稿绐楀彛瀹㈡埛鍖?*/
    char *text;               /* UTF-8 瀛楄妭 (12-14: INPUT/TEXTAREA 鎸囧悜鍐呮牳姹?
                                *  128B 璧疯烦鍙墿; 瑙?wm.c g_textbuf) */
    int  px;                  /* 瀛楀彿 (0=榛樿); 闃舵 7 瀛椾綋寮曟搸鐢?*/
    int  clicked;             /* 鎸夐挳琚寜涓?(WM 姣忓抚娓? 浜嬩欢澶勭悊妫€鏌? */
    u32  color;               /* 闃舵 8.2: 鍥炬爣鑹插潡棰滆壊 */
    int  img_slot;            /* 闃舵 8.8: 鍥剧墖姹犳Ы鍙?(WM_CTRL_IMAGE) */
    int  img_w, img_h;        /* 闃舵 8.8: 鍥剧墖鍍忕礌灏哄 */
    int  value, vmax;         /* 8.15: 婊氬姩鏉″綋鍓嶅€?鏈€澶у€?(0..vmax) */
    int  radius;              /* 9a (8.23): 鍦嗚鍗婂緞 (0=鐩磋; .jui radius=N / ctrl_radius) */
    int  scroll;              /* 12-14: TEXTAREA 瑙嗗彛棣栬 (0..n-1, 婊氬姩鏉¤仈鍔? */
    void (*on_click)(struct wm_ctrl *self);   /* 鎸夐挳鍥炶皟 */
} wm_ctrl_t;

/* ---- 绐楀彛 ---- */
#define WM_MAX_WINDOWS 8
#define WM_MAX_CTRLS 16
#define WM_TITLE_H   32    /* 鏍囬鏍忛珮搴?(闃舵 7: 24->32 閰?20px 瀛椾綋) */
#define WM_DEFAULT_PX 20   /* 榛樿瀛楀彿 (px) */
#define WM_MIN_W     240   /* 闃舵 8.10: 瑙掕惤缂╂斁鏈€灏忓昂瀵?*/
#define WM_MIN_H     160

/* 闃舵 8.8: 鍏ㄥ眬瀛楀彿缂╂斁 (璁剧疆搴旂敤鏀? 鎵€鏈夋柊鎺т欢鐢ㄦ鍊? */
void wm_set_default_px(int px);
int  wm_get_default_px(void);

/* 闃舵 8.8: 璁剧獥鍙ｅ眰绾?(0=鏅€?1=澹佺焊缃簳 2=鍥炬爣缃《) */
void wm_set_layer(int win_idx, int layer);

/* 9a (8.23): 鎺т欢鍑犱綍/鍦嗚 (SYS 73/75/76 -> qithon 鍙栨帶浠朵綅缃?绉诲姩鎺т欢/.jui radius) */
int  wm_ctrl_radius(int ctrl_id, int r);          /* 0=鎴愬姛 -1=鏃犳鎺т欢 */
long wm_ctrl_get_pos(int ctrl_id);                 /* x | y<<12; 瓒婄晫 -1 */
int  wm_ctrl_set_pos(int ctrl_id, int x, int y);  /* 0=鎴愬姛 */

/* 8.23d: 瀹夊叏妯″紡 (UAC/閿佸睆鍏辩敤): on=鍏ㄥ睆绾粦+浠诲姟鏍忛殣钘?浠呭睘涓荤獥鍙ｅ彲鎿嶄綔;
 * off=涓€鍒囧鍘熴€傚睘涓?鍙戣捣杩涚▼銆倃m_mouse_pos() -> x|y<<12 (閿佸睆鍒掑姩妫€娴? */
int  wm_secure_mode(int on, int owner_pid);
int  wm_secure_active(void);
int  wm_secure_owner_windowless(void);   /* 10-17: 鏃犵獥鍙ｉ攣灞忔€?yield娓叉煋閽╁瓙涓撶敤) */
int  wm_feed_key_input(long pid, const void *ev); /* 12-13g: sys渚х洿鍠傜劍鐐硅緭鍏ユ(1=宸插悆) */
int  wm_secure_restore_minimized(void);  /* 10-31f: 閿佸睆鎬佸敜閱?杩樺師灞炰富鏈€灏忓寲绐楀彛, 鐐瑰嚮/閿洏鍏辩敤) */
void wm_lockscreen_thread(void *arg);   /* 12-MT: 閿佸睆娓叉煋绾跨▼ (kthread 鐢ㄦ埛) */
long wm_mouse_pos(void);
void wm_mouse_warp(int x, int y);      /* 10-31i: 鍏夋爣褰掍腑 (閿佸睆鎵嬪娍瑙ｉ攣鍚? */

typedef struct {
    int  x, y, w, h;          /* 绐楀彛澶栨 (鍚爣棰樻爮) */
    const char *title;        /* 鏍囬鏍忔枃瀛?(UTF-8) */
    int  visible;
    int  dead;                /* 闃舵 8: 妲藉凡闅忓睘涓昏繘绋嬮€€鍑哄簾寮? 鍙鐢?*/
    int  plain;               /* 闃舵 8: 鏃犳绐楀彛 (绌烘爣棰?: 鏃犳爣棰樻爮/杈规, 鏁寸獥鍗冲鎴峰尯 */
    int  layer;               /* 闃舵 8.8: 0=鏅€?1=澹佺焊(姘镐箙缃簳) 2=鍥炬爣灞?姘歌繙鍦ㄥ簲鐢ㄤ箣涓? */
    int  owner_pid;           /* 闃舵 8: 灞炰富杩涚▼ pid (0=鍐呮牳); 閫€鍑烘椂鏀跺案鍏剁獥鍙?*/
    u32  bg_color;            /* 闃舵 8: 瀹㈡埛鍖哄簳鑹?(win_paint 鍙敼, 妗岄潰鑳屾櫙鐢? */
    int  dragging;            /* 姝ｅ湪鎷栧姩鏍囬鏍?*/
    int  drag_off_x, drag_off_y;  /* 鎷栧姩鍋忕Щ */
    int  resizing;            /* 闃舵 8.10: 姝ｅ湪鎷栧彸涓嬭缂╂斁 */
    int  minimized;           /* 闃舵 8.5: 鏈€灏忓寲 (涓嶆覆鏌? 浠诲姟鏍忓彲杩樺師) */
    int  maximized;           /* 闃舵 8.5: 鏈€澶у寲 (鏁村睆鍑忎换鍔℃爮) */
    int  resizable;           /* 8.17: 鍙媺浼?(1=榛樿; 0=绂佹渶澶у寲閿?鍙抽敭鑿滃崟椤?
                               *           鍙充笅瑙掔缉鏀?杈圭紭鍙屽悜绠ご) */
    int  prev_x, prev_y, prev_w, prev_h;  /* 鏈€澶у寲鍓嶇殑鍑犱綍 (杩樺師鐢? */
    int  ctrl_count;
    wm_ctrl_t ctrls[WM_MAX_CTRLS];
    /* 鏍囬鏍忎繚瀛樺尯 (鎷栧姩鏃朵繚瀛?鎭㈠鑳屾櫙) */
    u32  *bg_buf;             /* 鏁寸獥鍙ｈ儗鏅繚瀛樺尯 (w*h) */
} wm_window_t;

/* ---- 浜嬩欢 ---- */
typedef struct {
    int mouse_x, mouse_y;
    int mouse_btn;            /* bit0=宸﹂敭 */
    int prev_btn;             /* 涓婁竴甯у乏閿姸鎬?*/
} wm_event_t;

/* ---- API ---- */
void wm_init(void);

/* 棰勫畾涓嬩竴涓獥鍙ｆЫ搴忓彿 (浼樺厛澶嶇敤搴熷純妲? 婊¤繑鍥?-1)銆? * SYS_win_create 鍏堢敤瀹冧笌 wm_create_window 淇濇寔鍚屼竴妲戒綅 鈫?鏂囨湰姹犵储寮曚竴鑷?*/
int wm_alloc_slot(void);

/* 鍒涘缓绐楀彛 (灞呬腑); 杩斿洖绐楀彛鎸囬拡; 鏍囬涓虹┖涓?-> 鏃犳绐楀彛 (plain) */
wm_window_t *wm_create_window(const char *title, int w, int h);

/* 寰€绐楀彛娣诲姞鎺т欢 (鍧愭爣鐩稿瀹㈡埛鍖哄乏涓婅); px=瀛楀彿(0=榛樿) */
wm_ctrl_t *wm_add_label(wm_window_t *win, int x, int y, const char *text, int px);
wm_ctrl_t *wm_add_button(wm_window_t *win, int x, int y, int w, int h,
                         const char *text, void (*on_click)(wm_ctrl_t *), int px);
/* 闃舵 8.2: 鑿滃崟椤?(鏃犺竟妗?宸﹀榻?鎸変笅楂樹寒) 涓?妗岄潰鍥炬爣 (鑹插潡+涓嬫柟鏂囧瓧) */
wm_ctrl_t *wm_add_menuitem(wm_window_t *win, int x, int y, int w,
                           const char *text, int px);
wm_ctrl_t *wm_add_icon(wm_window_t *win, int x, int y, u32 color,
                       const char *text, int px);

/* ---- 闃舵 8.8: .jui 鎺т欢 ---- */
/* 杈撳叆妗? 鐧藉簳榛戞; 鐐瑰嚮鑾风劍鐐? 鐒︾偣鍚?wm_sys_poll 鑷姩鍚冮敭鐩?(瀛楃杩藉姞/閫€鏍煎垹灏? */
wm_ctrl_t *wm_add_input(wm_window_t *win, int x, int y, int w, int h,
                        const char *text, int px);
/* 鍥剧墖: 鍍忕礌鎷峰叆鍐呮牳鍥剧墖姹?(寰幆澶嶇敤, 鈮?28脳128); rgba 涓?A<<24|B<<16|G<<8|R */
wm_ctrl_t *wm_add_image(wm_window_t *win, int x, int y, int w, int h,
                        const u32 *rgba, int iw, int ih, int px);

/* ---- 8.15: 鍨傜洿婊氬姩鏉?----
 * x 鍐呮牳鑷姩璐寸獥鍙ｅ彸缂?(win->w-24); h=杞ㄩ亾楂樺害; vmax=鏈€澶у€笺€? * 鐐瑰嚮涓?涓嬬澶?卤1, 妲戒笂鍗?涓嬪崐 卤3; 鐐瑰嚮閿佸瓨杩?poll 浜嬩欢娴?(鍚屾寜閽?,
 * qithon 缁戝畾鍥炶皟鍚庨噸璇诲€奸噸缁樺垪琛ㄣ€傛嫋婊戝潡 v2 鍐嶅姞銆?*/
wm_ctrl_t *wm_add_vscroll(wm_window_t *win, int y, int h, int vmax);
int  wm_vscroll_get(int ctrl_id);          /* 璇诲綋鍓嶅€?(闈炴粴鍔ㄦ潯杩斿洖 -1) */
void wm_vscroll_set(int ctrl_id, int vmax); /* 璁炬渶澶у€?(褰撳墠鍊煎悓姝ラ拻浣? */
void wm_vscroll_pos(int ctrl_id, int value); /* 璁惧綋鍓嶅€?(鍒楄〃閲嶅缓鍚庢仮澶嶄綅缃? */
void wm_set_resizable(int win_idx, int on);   /* 8.17: 璁剧獥鍙ｅ彲鎷変几 (1/0) */

/* 璁?鍙栫劍鐐硅緭鍏ユ (鍏ㄥ眬 1 鍩烘帶浠跺彿; 0=鍙栨秷) */
void wm_set_focus_input(int ctrl_id);
int  wm_get_focus_input(void);

/* 鐒︾偣杈撳叆妗嗗悆閿洏: wm_sys_poll 姣忓抚璋冪敤; 鍚冩帀鐨勬洿鏂版枃鏈? 涓嶅悆鐨?push_back
 * 杩斿洖 1=鏈夋洿鏂伴渶閲嶇粯 */
int wm_poll_key_input(long pid);

/* 璇绘帶浠舵枃鏈?(SYS_win_gettext; 鎺т欢鍙峰叏灞€ 1 鍩? 瓒婄晫杩斿洖 0) */
const char *wm_ctrl_text(int ctrl_id);

/* 缁樺埗鎵€鏈夊彲瑙佺獥鍙?*/
void wm_render(void);

/* 闃舵 6: 璋冩暣绐楀彛灏哄 (閲嶆柊灞呬腑, 鏍囪閲嶇粯) */
void wm_resize(wm_window_t *win, int w, int h);

/* ---- 闃舵 6: syscall GUI 鏀拺 ---- */
/* 鏍囪闇€瑕侀噸缁?(绐楀彛绉诲姩/鎺т欢鐘舵€?鏂囨湰鍙樺寲) */
void wm_mark_dirty(void);

/* 鎸夊簭鍙峰彇绐楀彛 (0 鍩?; 瓒婄晫杩斿洖 0 */
wm_window_t *wm_win(int idx);

/* 鍙栫獥鍙ｅ簭鍙?(0 鍩? */
int wm_win_index(wm_window_t *w);

/* 鐢绘闈㈠簳鑹?+ 椤堕儴鐘舵€佹爮 (ASCII 鏍囬 + 鏃堕挓; 閲嶇粯鏃舵渶鍚庣敾 = 姘歌繙缃《) */
void wm_draw_desktop(void);

/* 闃舵 8: 鍏抽棴鏌愬睘涓昏繘绋嬬殑鍏ㄩ儴绐楀彛 (杩涚▼閫€鍑烘敹灏? */
void wm_close_owner_windows(int pid);

/* 闃舵 8.1: 鍏抽棴鍗曚釜绐楀彛 (SYS_win_close, 鍙抽敭鑿滃崟娑堜骸; 姝绘Ы鍙鐢? */
void wm_close_window(wm_window_t *w);

/* 12-14: 澶氳鏂囨湰鍖?(璁颁簨鏈緭鍏ユā鍧? */
wm_ctrl_t *wm_add_textarea(wm_window_t *win, int x, int y, int w, int h,
                           int px);   /* jui textarea 琛?-> 鍐呮牳鎺т欢 */
void wm_textarea_putc(wm_ctrl_t *c, char ch);  /* 閿洏鍠傚叆 (\n\ b) */

/* 闃舵 8.1: 鏈€杩戜竴娆″彸閿?绌虹櫧鐐瑰嚮浜嬩欢淇℃伅 (SYS_ev_info 鐢?:
 * 杩斿洖 win(8b, 1鍩虹獥鍙ｅ彿, 0=鏃? | x(12b)<<8 | y(12b)<<20 */
long wm_ev_info(void);

/* 闃舵 8.2: 閫変腑/鍙栨秷閫変腑鏌愭帶浠?(鍗曞嚮閫変腑楂樹寒; 0=鍏ㄩ儴鍙栨秷) */
void wm_select_ctrl(int ctrl_id);

/* 闃舵 8.5: 绐楀彛涓夐敭鎿嶄綔 (鐢?wm_handle_mouse 鏍囬鏍忓懡涓皟鐢? */
void wm_minimize(wm_window_t *w);
void wm_maximize(wm_window_t *w);   /* 鍐嶈皟涓€娆¤繕鍘?*/
void wm_restore(wm_window_t *w);   /* 浠庢渶澶у寲杩樺師 */

/* 闃舵 8: 鏁寸獥娑傝壊 (妗岄潰鑳屾櫙) */
void wm_paint_window(wm_window_t *win, u32 rgb);

/* 渚?SYS_win_poll: 娉佃緭鍏ヤ簨浠?-> WM 澶勭悊 -> 鑴忎簡灏遍噸缁樻闈?绐楀彛+榧犳爣,
 * 杩斿洖: >0 = 琚偣鍑绘帶浠?1 鍩虹紪鍙?(win_idx*WM_MAX_CTRLS + ctrl_idx + 1);
 *       -2 = 鍙抽敭鎸変笅 (淇℃伅缁?wm_ev_info 鏌ヨ);
 *       -3 = 宸﹂敭绌虹櫧鐐瑰嚮 (鏃犳帶浠跺懡涓? 淇℃伅鍚屼笂); 0 = 鏃犱簨浠躲€? * 闃舵 8.2: 浜嬩欢鎸夊睘涓昏矾鐢?鈥斺€?pid 鏄皟鐢ㄨ€? 浜嬩欢绐楀彛灞炰富涓嶆槸 pid 鏃? * 涓嶆秷璐逛笉杩斿洖 (鐣欏湪閿佸瓨鍣ㄧ瓑灞炰富 poll), 澶氬簲鐢ㄥ叡瀛樺悇鎷垮悇鐨勮緭鍏ャ€?*/
long wm_sys_poll(long pid);

/* 澶勭悊榧犳爣浜嬩欢 (鏇存柊鎺т欢鐘舵€?鎷栧姩/鐐瑰嚮) */
void wm_handle_mouse(int mx, int my, int btn, int prev_btn);

/* 闃舵 8.11: 閿洏鐒︾偣灞炰富 鈥斺€?z 搴忔渶椤跺彲瑙佺獥鍙ｇ殑灞炰富 pid (鏃犵獥鍙ｈ繑鍥?-1)銆? * SYS_key_poll 鎹璺敱閿洏: 缁堢/璁颁簨鏈瓑澶氬簲鐢ㄥ苟瀛樻椂璋侀《缃皝鎷块敭 */
long wm_key_focus_pid(void);

/* 闃舵 8.14: 榧犳爣鏄惁鎮仠鍦ㄦ帶浠跺唴 (SYS_ctrl_hover; 妫€娴嬫寜閽娉曠敤)銆? * ctrl_id 鏄?qithon 鍏ㄥ眬鎺т欢鍙?(win*16+ctrl+1); 杩斿洖 1=鍦? 0=鍚?*/
int wm_ctrl_hover(int ctrl_id);

#endif
