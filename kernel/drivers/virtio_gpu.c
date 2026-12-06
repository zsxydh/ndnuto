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

/* ============================================================
 * GRND Kernel - virtio-gpu 驱动 (阶段 8.19 / 第一批: 探测)
 *
 * 规范: OASIS virtio v1.3
 *   §4.1  Virtio Over PCI Bus (capability/common_cfg/notify)
 *   §5.7  GPU Device (device id=16, 两队列 ctrl+cursor, 2D 命令)
 *   §3.1  初始化序列 (reset→ACK→DRIVER→feature→FEATURES_OK→…→DRIVER_OK)
 *
 * PCI 现代设备: VID=0x1AF4, DID=0x1040+设备ID → virtio-gpu = 0x1050
 * capability 链: 配置空间 0x34 起指针链, cap_vndr=0x09 (vendor-specific)
 *   cfg_type: 1=COMMON_CFG 2=NOTIFY_CFG 3=ISR_CFG 4=DEVICE_CFG 5=PCI_CFG
 *
 * 第一批范围: 扫描设备 → 解析 capability → status 序列走到 FEATURES_OK
 * (只协商 VIRTIO_F_VERSION_1) → 读 GPU device config 打印 num_scanouts。
 * 不配队列不发命令 (第二批 virtqueue, 第三批 2D 管线)。
 * 分批: 一 探测(capability+feature 协商) / 二 split virtqueue+命令收发
 *       / 三 2D 资源管线 (四象限实验) / 四 (8.20) 渲染接管:
 *       建 1024x768 资源 + 768 分散页映射到高半区窗口 + fb 切换 +
 *       present 钩子 (fb_flip/光标尾部自动 TRANSFER+FLUSH 上屏)
 *       / 五 (8.21) 硬件光标: cursorq + 64x64 B8G8R8A8 资源 (arrow/nwse)
 *       + UPDATE/MOVE_CURSOR, 设备叠加层免软件 save/restore/draw。
 *
 * 内存布局: QEMU pc 机 PCI MMIO BAR 在 0xFE000000+ 区域, 全部落在内核
 * 身份映射 0-4GB 内, MMIO 地址可直接当 volatile 指针解引用。
 * 第四批渲染窗口 0xFFFFFFFF40000000 (PML4[511]→PDPT[509] 全新表链,
 * 与内核区 PDPT[510] 2MB 大页链隔开; 内核/用户 CR3 经共享 PML4[511] 都可见)。
 * ============================================================ */
#include "virtio_gpu.h"
#include "pci.h"
#include "../lib/print.h"
#include "../lib/string.h"
#include "../mm/vmm.h"
#include "../mm/pmm.h"
#include "../fb/fb.h"          /* 8.20 第四批: fb_switch_to_virtio + present 钩子 */

/* ---- PCI (§4.1) ---- */
#define VIRTIO_VENDOR_ID   0x1AF4
#define VIRTIO_GPU_PCI_DID 0x1050          /* 0x1040 + virtio device id 16 */

#define PCI_CAP_LIST       0x34            /* capability 链表头指针 (1字节) */
#define PCI_CAP_ID_VNDR    0x09            /* vendor-specific capability */

#define VIRTIO_CAP_COMMON_CFG  1
#define VIRTIO_CAP_NOTIFY_CFG  2
#define VIRTIO_CAP_ISR_CFG     3
#define VIRTIO_CAP_DEVICE_CFG   4
#define VIRTIO_CAP_PCI_CFG      5

/* ---- 设备状态位 (§2.1) ---- */
#define VSTAT_ACKNOWLEDGE  0x01
#define VSTAT_DRIVER       0x02
#define VSTAT_DRIVER_OK    0x04
#define VSTAT_FEATURES_OK  0x08
#define VSTAT_FAILED       0x80

/* ---- 保留 feature bits (§6) ---- */
#define VIRTIO_F_VERSION_1_BIT  32         /* 1.x 现代设备标识 (MUST 接受) */

/* ---- virtio_pci_cap (§4.1.4, 头部 16 字节) ---- */
/* u8 cap_vndr; u8 cap_next; u8 cap_len; u8 cfg_type;
 * u8 bar; u8 id; u8 padding[2]; le32 offset; le32 length; */

/* ---- virtio_pci_common_cfg (§4.1.4.3, 56 字节) ---- */
struct virtio_common_cfg {
    u32 device_feature_select;   /* RW: 0=bits0-31, 1=bits32-63 */
    u32 device_feature;          /* RO: 设备支持的 feature  */
    u32 driver_feature_select;   /* RW */
    u32 driver_feature;          /* RW: 驱动接受的 feature  */
    u16 config_msix_vector;
    u16 num_queues;              /* RO */
    u8  device_status;           /* RW: 写 0 = 复位设备 */
    u8  config_generation;       /* RO */
    u16 queue_select;
    u16 queue_size;
    u16 queue_msix_vector;
    u16 queue_enable;
    u16 queue_notify_off;        /* RO: 通知地址 = notify_cap.offset + off*multiplier */
    u64 queue_desc;              /* RW: Descriptor 区物理地址 */
    u64 queue_driver;            /* RW: avail ring 物理地址 */
    u64 queue_device;            /* RW: used ring 物理地址 */
} __attribute__((packed));

/* ---- virtio_gpu_config (§5.7.4, 16 字节) ---- */
struct virtio_gpu_config {
    u32 events_read;             /* RO: 设备→驱动事件 */
    u32 events_clear;            /* W1C: 写 1 清除 events_read 对应位 */
    u32 num_scanouts;            /* RO: 最大 scanout 数 (1~16) */
    u32 num_capsets;             /* RO: 最大 capset 数 */
} __attribute__((packed));

/* ---- 探测状态 ---- */
static int g_vg_ok = 0;
static u8  g_bus = 0, g_dev = 0, g_func = 0;
static u64 g_bar_base[6];                     /* 解析后 BAR 基址 (64-bit 拼接) */
static volatile struct virtio_common_cfg *g_cc = 0;
static volatile struct virtio_gpu_config  *g_dc = 0;
static u64 g_notify_base = 0;                 /* notify MMIO 基址 */
static u32 g_notify_mult = 0;                  /* notify_off_multiplier */

int virtio_gpu_ok(void)      { return g_vg_ok; }
u32  virtio_gpu_scanouts(void) { return g_dc ? g_dc->num_scanouts : 0; }

/* MMIO 访问屏障 (x86: MMIO 自身强序, mfence 保证编译器不重排) */
static inline void mmio_sync(void) {
    __asm__ volatile("mfence" ::: "memory");
}

/* 读当前 CR3 (内核页表物理地址) */
static inline u64 read_cr3(void) {
    u64 v;
    __asm__ volatile("mov %%cr3, %0" : "=r"(v));
    return v;
}

/* 把 [addr, addr+len) 超出 0-4GB 身份映射的部分逐页补映射 (vaddr==phys)。
 * QEMU pc 机 64-bit PCI 窗口在 0xC000000000 (768GB), 内核页表只身份映射
 * 0-4GB, 不补映射访问 MMIO 必 #PF。supervisor 权限 (内核态访问)。 */
static void map_mmio_range(u64 addr, u32 len) {
    u64 start = addr & ~0xFFFULL;
    u64 end   = (addr + len + 0xFFFULL) & ~0xFFFULL;
    for (u64 pg = start; pg < end; pg += 4096) {
        if (pg < (4ULL << 30)) continue;       /* 0-4GB 已在身份映射内 */
        vmm_map_page(read_cr3(), pg, pg, 0);
    }
}

/* ============================================================
 * 第二批 (8.19-2): split virtqueue + 命令收发 (§2.7 + §5.7.6)
 * ============================================================ */

/* ---- split virtqueue (§2.7) ---- */
#define VQ_DESC_F_NEXT   1
#define VQ_DESC_F_WRITE  2

struct vq_desc { u64 addr; u32 len; u16 flags; u16 next; };  /* 16B/条 */

#define VG_QCTRL   0     /* controlq: 2D 控制命令 */
#define VG_QCURSOR 1     /* cursorq: 硬件光标命令 (8.21) */

/* 一个 split virtqueue 的驱动侧状态 (controlq/cursorq 各一实例, 8.21 参数化) */
struct vg_queue {
    u16  num;                                /* 队列大小 (条数) */
    u64  desc_pa, avail_pa, used_pa;         /* 三区物理地址 */
    volatile struct vq_desc *desc;
    volatile u16 *avail;                     /* flags@0 idx@2 ring@4 */
    volatile u16 *used;                      /* flags@0 idx@2 ring@4(8B条目) */
    u16  avail_idx;                          /* 驱动 avail idx 影子 */
    u16  last_used;                          /* 驱动已收割 used idx */
    u32  notify_off;                         /* queue_notify_off */
    int  ok;                                 /* 配置完成 */
};
static struct vg_queue g_ctrlq, g_curq;
static int g_vg_render_ok = 0;                /* 8.20 第四批: 渲染资源就绪 */
static int g_cursor_ready = 0;                /* 8.21: 硬件光标就绪 */

/* 同步收发缓冲 (BSS, DMA 需物理地址) */
static u8 g_cmd_buf[64]   __attribute__((aligned(16)));
static u8 g_resp_buf[512] __attribute__((aligned(16)));

/* 高半区内核地址 -> 物理地址 (kernel phys + 0xFFFFFFFF80000000) */
static inline u64 kvirt_to_phys(void *p) {
    u64 v = (u64)p;
    if (v >= 0xFFFFFFFF80000000ULL) return v - 0xFFFFFFFF80000000ULL;
    return v;   /* 身份映射区 (pmm 页) */
}

/* 分配 count 个物理页, 返回首地址; 失败 0 (启动期少量分配, 失败整体放弃) */
static u64 pmm_alloc_pages(u32 count) {
    if (!count) return 0;
    u64 first = pmm_alloc_frame();
    if (!first) return 0;
    for (u32 i = 1; i < count; i++)
        if (!pmm_alloc_frame()) return 0;
    return first;
}

/* 配置一个队列: 分配三区 + 写 common_cfg + enable (§4.1.5.1)
 * 必须在 DRIVER_OK 之前完成。返回 0=成功 */
static int vg_setup_queue(struct vg_queue *q, int qidx) {
    g_cc->queue_select = (u16)qidx; mmio_sync();
    u16 n = g_cc->queue_size;
    if (!n) {
        printk("[vgpu] 队列 %d 不存在 (queue_size=0)\n", qidx);
        return -1;
    }
    q->num = n;
    printk("[vgpu] 队列 %d: size=%u\n", qidx, n);

    /* 三区字节数 (§2.7: desc 16N / avail 6+2N / used 6+8N) */
    u32 dsz = n * 16, asz = 6 + 2 * n, usz = 6 + 8 * n;
    q->desc_pa  = pmm_alloc_pages((dsz + 4095) / 4096);
    q->avail_pa = pmm_alloc_pages((asz + 4095) / 4096);
    q->used_pa  = pmm_alloc_pages((usz + 4095) / 4096);
    if (!q->desc_pa || !q->avail_pa || !q->used_pa) {
        printk("[vgpu] 队列内存分配失败\n");
        return -1;
    }
    q->desc  = (volatile struct vq_desc *)q->desc_pa;
    q->avail = (volatile u16 *)q->avail_pa;
    q->used  = (volatile u16 *)q->used_pa;
    kmemset((void *)q->desc_pa, 0, dsz);
    kmemset((void *)q->avail_pa, 0, asz);
    kmemset((void *)q->used_pa, 0, usz);
    q->avail_idx = 0;
    q->last_used = 0;

    g_cc->queue_desc   = q->desc_pa;
    g_cc->queue_driver = q->avail_pa;
    g_cc->queue_device = q->used_pa;
    q->notify_off = g_cc->queue_notify_off;    /* RO, enable 前读 */
    mmio_sync();
    g_cc->queue_enable = 1;
    mmio_sync();
    q->ok = 1;
    printk("[vgpu] 队列 %d 已配置: desc@%x avail@%x used@%x notify_off=%u\n",
           qidx, (u32)q->desc_pa, (u32)q->avail_pa, (u32)q->used_pa,
           q->notify_off);
    return 0;
}

/* 同步收发: desc[0]=命令(设备读,NEXT) desc[1]=响应(设备写)
 * 提交 -> notify -> 轮询 used 收割 (无中断, 轮询驱动)。
 * 返回 0=成功, -1=超时/未初始化 */
static int vg_xfer_q(struct vg_queue *q, int qidx,
                     void *cmd, u32 cmd_len, void *resp, u32 resp_len) {
    if (!q->ok) return -1;

    q->desc[0].addr  = kvirt_to_phys(cmd);
    q->desc[0].len   = cmd_len;
    q->desc[0].flags = VQ_DESC_F_NEXT;
    q->desc[0].next  = 1;
    q->desc[1].addr  = kvirt_to_phys(resp);
    q->desc[1].len   = resp_len;
    q->desc[1].flags = VQ_DESC_F_WRITE;
    q->desc[1].next  = 0;

    /* avail ring 写链头 -> 屏障 -> idx 推进 -> 屏障 (§2.7.10 七步) */
    q->avail[2 + (q->avail_idx % q->num)] = 0;
    __asm__ volatile("mfence" ::: "memory");
    q->avail_idx++;
    q->avail[1] = q->avail_idx;
    __asm__ volatile("mfence" ::: "memory");

    /* notify: 16 位队列号写到 notify 地址 (未协商 NOTIFICATION_DATA) */
    volatile u16 *naddr = (volatile u16 *)
        (g_notify_base + (u64)q->notify_off * g_notify_mult);
    *naddr = (u16)qidx;

    /* 轮询收割: used idx 前进即设备写完响应 */
    volatile u32 spin = 0;
    while ((u16)(q->used[1] - q->last_used) == 0) {
        if (++spin > 100000000u) {
            printk("[vgpu] xfer 超时 (used_idx=%u)\n", q->used[1]);
            return -1;
        }
    }
    /* used ring 条目: 字节偏移 4 起, 每条 8B (u32 id + u32 len) */
    volatile u32 *ur = (volatile u32 *)((u8 *)q->used + 4 +
                        (q->last_used % q->num) * 8);
    (void)ur[1];   /* len 未用 */
    q->last_used++;
    return 0;
}

/* controlq 快捷方式 (2D 命令全走队列 0; cursor 命令走 vg_cursor_send) */
#define vg_xfer(cmd, cmd_len, resp, resp_len) \
        vg_xfer_q(&g_ctrlq, VG_QCTRL, cmd, cmd_len, resp, resp_len)

/* ---- GPU 2D 命令 (§5.7.6) ---- */
struct vg_ctrl_hdr {               /* 所有命令/响应共用头, 24B */
    u32 type;
    u32 flags;
    u64 fence_id;
    u32 ctx_id;
    u8  ring_idx;
    u8  pad[3];
} __attribute__((packed));

struct vg_rect { u32 x, y, width, height; };          /* 16B */
struct vg_display_one {                               /* 24B/scanout */
    struct vg_rect r;
    u32 enabled;
    u32 flags;
} __attribute__((packed));

#define VG_CMD_GET_DISPLAY_INFO  0x0100
#define VG_RESP_OK_DISPLAY_INFO  0x1101
#define VG_MAX_SCANOUTS          16

/* 发 GET_DISPLAY_INFO, 读回 scanout 分辨率
 * 返回 0=成功 (w/h/en 填 scanout0), -1=失败 */
int virtio_gpu_get_display_info(u32 *w, u32 *h, u32 *enabled) {
    if (!g_ctrlq.ok) return -1;
    kmemset(g_cmd_buf, 0, 24);
    ((struct vg_ctrl_hdr *)g_cmd_buf)->type = VG_CMD_GET_DISPLAY_INFO;
    static struct { struct vg_ctrl_hdr hdr; struct vg_display_one pm[VG_MAX_SCANOUTS]; }
        resp __attribute__((aligned(16)));
    kmemset(&resp, 0, sizeof(resp));
    if (vg_xfer(g_cmd_buf, 24, &resp, sizeof(resp)) != 0) return -1;
    if (resp.hdr.type != VG_RESP_OK_DISPLAY_INFO) {
        printk("[vgpu] GET_DISPLAY_INFO 响应异常: type=%08x\n", resp.hdr.type);
        return -1;
    }
    int total = 0;
    for (int i = 0; i < VG_MAX_SCANOUTS; i++)
        if (resp.pm[i].enabled) total++;
    printk("[vgpu] GET_DISPLAY_INFO: %u 个 scanout 启用; scanout0=%ux%u enabled=%u\n",
           total, resp.pm[0].r.width, resp.pm[0].r.height, resp.pm[0].enabled);
    if (w) *w = resp.pm[0].r.width;
    if (h) *h = resp.pm[0].r.height;
    if (enabled) *enabled = resp.pm[0].enabled;
    return 0;
}

/* ============================================================
 * 第三批 (8.19-3): 2D 资源管线 (§5.7.6.1/5.7.6.2)
 * CREATE_2D -> ATTACH_BACKING(scatter) -> 写帧缓冲 ->
 * TRANSFER_TO_HOST_2D -> SET_SCANOUT -> RESOURCE_FLUSH
 * 帧缓冲用 pmm 分散物理页 (scatter list 每页一 entry, 无需连续)
 * ============================================================ */
#define VG_CMD_RESOURCE_CREATE_2D      0x0101
#define VG_CMD_SET_SCANOUT             0x0103
#define VG_CMD_RESOURCE_FLUSH          0x0104
#define VG_CMD_TRANSFER_TO_HOST_2D     0x0105
#define VG_CMD_RESOURCE_ATTACH_BACKING 0x0106
#define VG_RESP_OK_NODATA              0x1100
#define VG_FORMAT_B8G8R8X8_UNORM       2      /* 内存字节序 [B][G][R][X] */

#define VG_FB_W   1024
#define VG_FB_H   768
#define VG_FB_BYTES  (VG_FB_W * VG_FB_H * 4)
#define VG_FB_PAGES  ((VG_FB_BYTES + 4095) / 4096)   /* 768 页 (3MB) */
#define VG_RES_ID     1

/* 渲染窗口: 高半区 0xFFFFFFFF40000000 = PML4[511]→PDPT[509] 全新表链
 * (与内核区 PDPT[510] 大页链隔开; vmm_map_page walk 自动新建 PD/PT)。
 * 内核 PML4[511] 被 vmm_alloc_user_pml4 复用 → 用户 CR3 同样可见此窗口。 */
#define VG_FB_WIN  0xFFFFFFFF40000000ULL

struct vg_mem_entry { u64 addr; u32 length; u32 pad; };        /* 16B (§5.7.6) */
struct vg_create_2d { struct vg_ctrl_hdr hdr; u32 resource_id; u32 format;
                      u32 width; u32 height; };                 /* 40B */
struct vg_set_scanout { struct vg_ctrl_hdr hdr; struct vg_rect r;
                        u32 scanout_id; u32 resource_id; };     /* 48B */
struct vg_transfer_2d { struct vg_ctrl_hdr hdr; struct vg_rect r;
                        u64 offset; u32 resource_id; u32 pad; };/* 56B */
struct vg_flush { struct vg_ctrl_hdr hdr; struct vg_rect r;
                  u32 resource_id; u32 pad; };                   /* 48B */

static u64 g_vgfb_pages[VG_FB_PAGES];
/* ATTACH 命令缓冲: hdr24 + res4 + nr4 + 1000 entry*16 = 16032B BSS */
static struct {
    struct vg_ctrl_hdr hdr;
    u32 resource_id;
    u32 nr_entries;
    struct vg_mem_entry e[VG_FB_PAGES];
} g_attach_cmd __attribute__((aligned(16)));

/* 发简单命令 (等 OK_NODATA); 返回 0=成功 */
static int vg_cmd(u32 type, void *cmd, u32 len) {
    kmemset(g_resp_buf, 0, 24);
    ((struct vg_ctrl_hdr *)cmd)->type = type;
    if (vg_xfer(cmd, len, g_resp_buf, 24) != 0) return -1;
    u32 rt = ((volatile struct vg_ctrl_hdr *)g_resp_buf)->type;
    if (rt != VG_RESP_OK_NODATA) {
        printk("[vgpu] cmd %08x 响应异常: %08x\n", type, rt);
        return -1;
    }
    return 0;
}

/* ============================================================
 * 8.20 第四批: 渲染接管 (替代 8.19-3 的四象限实验)
 *
 * guest fb 改 1024x768 (与内核 offscreen 双缓冲同尺寸): wm 的 dirty 帧
 *   fb_flip 直拷 offscreen -> 窗口; 纯移动帧只 TRANSFER 光标脏盒。
 * 窗口 = 768 个分散物理页映射到高半区 0xFFFFFFFF40000000 (PML4[511]→
 *   PDPT[509] 全新表链; 内核/用户 CR3 经共享 PML4[511] 都可见)。
 * scatter entry 用真物理页 g_vgfb_pages[i], 与窗口虚拟地址无关。
 * ============================================================ */

/* 局部/全屏上屏: TRANSFER_TO_HOST_2D(backing 偏移) + RESOURCE_FLUSH。
 * 注册为 fb.c present 钩子; 也是初始化首次上屏的实现。 */
static void vg_present_rect(int x, int y, int w, int h) {
    if (!g_vg_render_ok || !g_ctrlq.ok) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (w > VG_FB_W - x) w = VG_FB_W - x;
    if (h > VG_FB_H - y) h = VG_FB_H - y;
    if (w <= 0 || h <= 0) return;
    static struct vg_transfer_2d t __attribute__((aligned(16)));
    static struct vg_flush f __attribute__((aligned(16)));
    kmemset(&t, 0, sizeof(t));
    t.r.x = (u32)x; t.r.y = (u32)y;
    t.r.width = (u32)w; t.r.height = (u32)h;
    t.offset = (u64)y * (VG_FB_W * 4) + (u64)x * 4;   /* backing 内线性偏移 */
    t.resource_id = VG_RES_ID;
    if (vg_cmd(VG_CMD_TRANSFER_TO_HOST_2D, &t, sizeof(t)) != 0) return;
    kmemset(&f, 0, sizeof(f));
    f.r.x = t.r.x; f.r.y = t.r.y;
    f.r.width = t.r.width; f.r.height = t.r.height;
    f.resource_id = VG_RES_ID;
    if (vg_cmd(VG_CMD_RESOURCE_FLUSH, &f, sizeof(f)) != 0) return;
}

/* 建资源 + 映射窗口 + 接管 fb + 首帧上屏; 返回 0=成功 */
int virtio_gpu_init_render(void) {
    if (!g_ctrlq.ok) return -1;

    /* 1. guest fb 物理页 (768 页分散分配, scatter 不要求连续) */
    for (int i = 0; i < VG_FB_PAGES; i++) {
        g_vgfb_pages[i] = pmm_alloc_frame();
        if (!g_vgfb_pages[i]) {
            printk("[vgpu] fb 页分配失败 @%d\n", i);
            return -1;
        }
    }
    printk("[vgpu] fb: %u 页分散分配完成\n", (u32)VG_FB_PAGES);

    /* 2. RESOURCE_CREATE_2D (1024x768 B8G8R8X8, 字节序与 GOP BGR 同序) */
    static struct vg_create_2d c __attribute__((aligned(16)));
    kmemset(&c, 0, sizeof(c));
    c.resource_id = VG_RES_ID;
    c.format      = VG_FORMAT_B8G8R8X8_UNORM;
    c.width       = VG_FB_W;
    c.height      = VG_FB_H;
    if (vg_cmd(VG_CMD_RESOURCE_CREATE_2D, &c, sizeof(c)) != 0) return -1;
    printk("[vgpu] CREATE_2D OK (id=%u %ux%u B8G8R8X8)\n",
           VG_RES_ID, VG_FB_W, VG_FB_H);

    /* 3. RESOURCE_ATTACH_BACKING (每页一 scatter entry) */
    kmemset(&g_attach_cmd, 0, sizeof(g_attach_cmd));
    g_attach_cmd.resource_id = VG_RES_ID;
    g_attach_cmd.nr_entries  = VG_FB_PAGES;
    for (int i = 0; i < VG_FB_PAGES; i++) {
        g_attach_cmd.e[i].addr   = g_vgfb_pages[i];
        g_attach_cmd.e[i].length = 4096;
    }
    kmemset(g_resp_buf, 0, 24);
    g_attach_cmd.hdr.type = VG_CMD_RESOURCE_ATTACH_BACKING;
    if (vg_xfer(&g_attach_cmd, sizeof(g_attach_cmd), g_resp_buf, 24) != 0)
        return -1;
    if (((volatile struct vg_ctrl_hdr *)g_resp_buf)->type != VG_RESP_OK_NODATA) {
        printk("[vgpu] ATTACH 响应异常: %08x\n",
               ((volatile struct vg_ctrl_hdr *)g_resp_buf)->type);
        return -1;
    }
    printk("[vgpu] ATTACH_BACKING OK (%u scatter entries)\n", (u32)VG_FB_PAGES);

    /* 4. 高半区窗口映射: 逐页 vmm_map_page (PML4[511]→PDPT[509] walk 新建
     *    中间表; supervisor 权限, 与内核区 PDPT[510] 2MB 大页链互不干扰) */
    for (int i = 0; i < VG_FB_PAGES; i++) {
        if (vmm_map_page(read_cr3(), VG_FB_WIN + (u64)i * 4096,
                         g_vgfb_pages[i], 0) != 0) {
            printk("[vgpu] 窗口映射失败 @%d\n", i);
            return -1;
        }
    }

    /* 5. SET_SCANOUT (scanout0 <- res1, QEMU 窗口随之 1024x768) */
    static struct vg_set_scanout s __attribute__((aligned(16)));
    kmemset(&s, 0, sizeof(s));
    s.r.x = 0; s.r.y = 0; s.r.width = VG_FB_W; s.r.height = VG_FB_H;
    s.scanout_id = 0;
    s.resource_id = VG_RES_ID;
    if (vg_cmd(VG_CMD_SET_SCANOUT, &s, sizeof(s)) != 0) return -1;
    printk("[vgpu] SET_SCANOUT OK (scanout0 <- res%u 1024x768)\n", VG_RES_ID);

    /* 6. 窗口填桌面底色 (灰: 字节序无关) + 首帧上屏 (TRANSFER+FLUSH) */
    volatile u32 *win = (volatile u32 *)VG_FB_WIN;
    for (u32 i = 0; i < VG_FB_W * VG_FB_H; i++) win[i] = 0x2B2B2B2Bu;
    g_vg_render_ok = 1;
    vg_present_rect(0, 0, VG_FB_W, VG_FB_H);
    printk("[vgpu] 首帧已上屏 (窗口 %08x_%08x)\n",
           (u32)(VG_FB_WIN >> 32), (u32)VG_FB_WIN);

    /* 7. fb 接管: g_fb -> 窗口, 注册 present 钩子
     *    (fb_flip 尾部全屏 + 光标直写尾部脏盒 自动上屏) */
    fb_switch_to_virtio((u32 *)VG_FB_WIN, VG_FB_W, VG_FB_H);
    fb_set_present_hook(vg_present_rect);
    printk("[vgpu] 渲染接管完成: 全部 fb 绘制经 TRANSFER+FLUSH 上屏\n");
    return 0;
}

/* ============================================================
 * 8.21 第五批: 硬件光标 (§5.7.7)
 *
 * cursorq(队列1) + 两个 64x64 B8G8R8A8 资源 (arrow/nwse):
 * 光标由设备侧叠加层渲染, 像素不经窗口内存 —— 纯移动帧不再发
 * TRANSFER, 也免掉软件 save/restore/draw 三步。
 * 命令结构 (Linux UAPI 头 include/uapi/linux/virtio_gpu.h 权威):
 *   struct virtio_gpu_cursor_pos { scanout_id, x, y, padding };   16B
 *   struct virtio_gpu_update_cursor { hdr, pos, resource_id,
 *                                     hot_x, hot_y, padding };   56B
 *   UPDATE(0x0300)/MOVE(0x0301) 共用; MOVE 只填 hdr+pos。
 *   cursor 命令无响应 (fire-and-forget, 设备仅回收描述符进 used)。
 * QEMU 强制光标资源 64x64; alpha 通道生效 (Linux cursor plane 用
 * DRM_FORMAT_ARGB8888 -> B8G8R8A8)。
 * ============================================================ */
#define VG_CMD_UPDATE_CURSOR     0x0300
#define VG_CMD_MOVE_CURSOR       0x0301
#define VG_FORMAT_B8G8R8A8_UNORM 1
#define VG_CURSOR_RES_ARROW      2      /* 普通箭头 */
#define VG_CURSOR_RES_NWSE       3      /* ↖↘ 缩放双向箭头 */
#define VG_CURSOR_SZ             64
#define VG_CURSOR_PAGES   ((VG_CURSOR_SZ * VG_CURSOR_SZ * 4 + 4095) / 4096)  /* 4 页 */

struct vg_cursor_pos { u32 scanout_id, x, y, pad; };              /* 16B */
struct vg_update_cursor { struct vg_ctrl_hdr hdr; struct vg_cursor_pos pos;
                          u32 resource_id; u32 hot_x; u32 hot_y;
                          u32 pad; } __attribute__((packed));      /* 56B */

static u8  g_cur_cmd_buf[64] __attribute__((aligned(16)));   /* cursor 命令缓冲 */
static u64 g_cur_pages[2 * VG_CURSOR_PAGES];                /* 两资源物理页 */
static int g_cur_x = -1, g_cur_y = -1, g_cur_nwse = -1;     /* 去重影子 */

int virtio_gpu_hw_cursor_active(void) { return g_cursor_ready; }

/* 64x64 ARGB 画布点绘制 (u32 = A<<24|R<<16|G<<8|B, 内存字节序 [B][G][R][A]) */
static void cur_plot(u32 *c, int x, int y, u32 col) {
    if (x < 0 || y < 0 || x >= VG_CURSOR_SZ || y >= VG_CURSOR_SZ) return;
    c[y * VG_CURSOR_SZ + x] = col;
}

/* 18x18 形状 (与 fb.c 软件光标 arrow_shape/nwse_shape 同形) */
static void cur_arrow_shape(u32 *c, int x, int y, u32 col) {
    for (int r = 0; r <= 11; r++)
        for (int cc = 0; cc <= r; cc++)
            cur_plot(c, x + cc, y + r, col);
    for (int r = 12; r <= 17; r++) {
        int len = 18 - r;
        for (int cc = 0; cc < len; cc++)
            cur_plot(c, x + cc, y + r, col);
    }
}
static void cur_nwse_shape(u32 *c, int x, int y, u32 col) {
    for (int i = 0; i <= 5; i++)
        for (int j = 0; j <= 5 - i; j++) {
            cur_plot(c, x + 1 + i, y + 1 + j, col);
            cur_plot(c, x + 16 - i, y + 16 - j, col);
        }
    for (int i = 6; i <= 11; i++) {
        cur_plot(c, x + i, y + i, col);
        cur_plot(c, x + i + 1, y + i, col);
    }
}

/* 画整个 64x64 光标: 全透明打底 + 8 方向黑描边 + 白主体 */
static void cur_build(u32 *c, int nwse) {
    kmemset(c, 0, VG_CURSOR_SZ * VG_CURSOR_SZ * 4);
    static const int offs[8][2] = {
        {-1,0},{1,0},{0,-1},{0,1},{-1,-1},{1,-1},{-1,1},{1,1}
    };
    void (*shape)(u32 *, int, int, u32) = nwse ? cur_nwse_shape : cur_arrow_shape;
    for (int i = 0; i < 8; i++)
        shape(c, offs[i][0], offs[i][1], 0xFF000000u);
    shape(c, 0, 0, 0xFFFFFFFFu);
}

/* cursorq 发送 (fire-and-forget, 无响应):
 * 发送前非阻塞收割旧条目 + in-flight 上限保护 (满则丢弃本条 ——
 * 光标移动丢帧无害, 下一 poll 自然补上; desc[0] 固定单槽避免竞态) */
static void vg_cursor_send(void) {
    struct vg_queue *q = &g_curq;
    if (!q->ok || !g_cursor_ready) return;
    while ((u16)(q->used[1] - q->last_used) != 0) {
        volatile u32 *ur = (volatile u32 *)((u8 *)q->used + 4 +
                            (q->last_used % q->num) * 8);
        (void)ur[1];
        q->last_used++;
    }
    if ((u16)(q->avail_idx - q->last_used) >= (u16)(q->num - 2)) return;
    q->desc[0].addr  = kvirt_to_phys(g_cur_cmd_buf);
    q->desc[0].len   = sizeof(struct vg_update_cursor);
    q->desc[0].flags = 0;                  /* 单 out desc, 无 NEXT/WRITE */
    q->desc[0].next  = 0;
    q->avail[2 + (q->avail_idx % q->num)] = 0;
    __asm__ volatile("mfence" ::: "memory");
    q->avail_idx++;
    q->avail[1] = q->avail_idx;
    __asm__ volatile("mfence" ::: "memory");
    volatile u16 *naddr = (volatile u16 *)
        (g_notify_base + (u64)q->notify_off * g_notify_mult);
    *naddr = (u16)VG_QCURSOR;
}

/* 建两个 64x64 光标资源 + 初始显示; 失败回退软件光标。
 * CREATE/ATTACH/TRANSFER 走 controlq (带响应), UPDATE/MOVE 走 cursorq。 */
int virtio_gpu_init_cursor(void) {
    if (!g_ctrlq.ok || !g_curq.ok || !g_vg_render_ok) return -1;

    /* 1. 两资源各 4 页, 映射到渲染窗口尾部 (fb 768 页之后) */
    for (int i = 0; i < 2 * VG_CURSOR_PAGES; i++) {
        g_cur_pages[i] = pmm_alloc_frame();
        if (!g_cur_pages[i]) {
            printk("[vgpu] 光标页分配失败 @%d\n", i);
            return -1;
        }
        if (vmm_map_page(read_cr3(),
                         VG_FB_WIN + (VG_FB_PAGES + (u64)i) * 4096,
                         g_cur_pages[i], 0) != 0) {
            printk("[vgpu] 光标窗口映射失败 @%d\n", i);
            return -1;
        }
    }
    u32 *arrow_pix = (u32 *)(VG_FB_WIN + (u64)VG_FB_PAGES * 4096);
    u32 *nwse_pix  = arrow_pix + VG_CURSOR_SZ * VG_CURSOR_SZ;

    /* 2. 画形状 (8 方向黑描边 + 白主体, 其余 alpha=0 透明) */
    cur_build(arrow_pix, 0);
    cur_build(nwse_pix, 1);

    /* 3. 每资源: CREATE_2D(64x64 B8G8R8A8) + ATTACH(4 entries) + TRANSFER */
    static struct {
        struct vg_ctrl_hdr hdr;
        u32 resource_id;
        u32 nr_entries;
        struct vg_mem_entry e[VG_CURSOR_PAGES];
    } ca __attribute__((aligned(16)));
    for (int r = 0; r < 2; r++) {
        u32 resid = r ? VG_CURSOR_RES_NWSE : VG_CURSOR_RES_ARROW;

        static struct vg_create_2d cc2 __attribute__((aligned(16)));
        kmemset(&cc2, 0, sizeof(cc2));
        cc2.resource_id = resid;
        cc2.format      = VG_FORMAT_B8G8R8A8_UNORM;
        cc2.width       = VG_CURSOR_SZ;
        cc2.height      = VG_CURSOR_SZ;
        if (vg_cmd(VG_CMD_RESOURCE_CREATE_2D, &cc2, sizeof(cc2)) != 0) return -1;

        kmemset(&ca, 0, sizeof(ca));
        ca.resource_id = resid;
        ca.nr_entries  = VG_CURSOR_PAGES;
        for (int i = 0; i < VG_CURSOR_PAGES; i++) {
            ca.e[i].addr   = g_cur_pages[r * VG_CURSOR_PAGES + i];
            ca.e[i].length = 4096;
        }
        kmemset(g_resp_buf, 0, 24);
        ca.hdr.type = VG_CMD_RESOURCE_ATTACH_BACKING;
        if (vg_xfer(&ca, sizeof(ca), g_resp_buf, 24) != 0) return -1;
        if (((volatile struct vg_ctrl_hdr *)g_resp_buf)->type != VG_RESP_OK_NODATA) {
            printk("[vgpu] 光标 ATTACH 响应异常: %08x\n",
                   ((volatile struct vg_ctrl_hdr *)g_resp_buf)->type);
            return -1;
        }

        static struct vg_transfer_2d ct __attribute__((aligned(16)));
        kmemset(&ct, 0, sizeof(ct));
        ct.r.x = 0; ct.r.y = 0;
        ct.r.width = VG_CURSOR_SZ; ct.r.height = VG_CURSOR_SZ;
        ct.offset = 0;
        ct.resource_id = resid;
        if (vg_cmd(VG_CMD_TRANSFER_TO_HOST_2D, &ct, sizeof(ct)) != 0) return -1;
    }
    printk("[vgpu] 光标资源就绪: arrow res%u / nwse res%u (64x64 B8G8R8A8, 各 %u 页)\n",
           VG_CURSOR_RES_ARROW, VG_CURSOR_RES_NWSE, (u32)VG_CURSOR_PAGES);

    /* 4. 首次显示 (居中箭头; wm 后续 UPDATE/MOVE 持续跟进) */
    g_cursor_ready = 1;
    g_cur_nwse = 0;                       /* 影子对齐已显示的 arrow */
    g_cur_x = -1; g_cur_y = -1;
    struct vg_update_cursor *cur = (struct vg_update_cursor *)g_cur_cmd_buf;
    kmemset(cur, 0, sizeof(*cur));
    cur->hdr.type = VG_CMD_UPDATE_CURSOR;
    cur->pos.scanout_id = 0;
    cur->pos.x = VG_FB_W / 2;
    cur->pos.y = VG_FB_H / 2;
    cur->resource_id = VG_CURSOR_RES_ARROW;
    cur->hot_x = 0; cur->hot_y = 0;
    vg_cursor_send();
    printk("[vgpu] 硬件光标已启用 (UPDATE_CURSOR 首发位置 %u,%u)\n",
           VG_FB_W / 2, VG_FB_H / 2);
    return 0;
}

/* wm 光标流入口: 位置/形状去重, 变化才发命令。
 * nwse: 1=↖↘ 缩放光标, 0=普通箭头; x/y = 热点 (位图左上角) 屏幕坐标 */
void virtio_gpu_cursor_update(int x, int y, int nwse) {
    if (!g_cursor_ready) return;
    if (x == g_cur_x && y == g_cur_y && nwse == g_cur_nwse) return;
    struct vg_update_cursor *cur = (struct vg_update_cursor *)g_cur_cmd_buf;
    kmemset(cur, 0, sizeof(*cur));
    cur->pos.scanout_id = 0;
    cur->pos.x = (u32)x;
    cur->pos.y = (u32)y;
    if (nwse != g_cur_nwse) {
        /* 形状变化 (含首次): UPDATE_CURSOR 带资源+热点+位置 */
        cur->hdr.type = VG_CMD_UPDATE_CURSOR;
        cur->resource_id = nwse ? VG_CURSOR_RES_NWSE : VG_CURSOR_RES_ARROW;
        cur->hot_x = 0; cur->hot_y = 0;
    } else {
        cur->hdr.type = VG_CMD_MOVE_CURSOR;   /* 同形状纯移动 */
    }
    vg_cursor_send();
    g_cur_x = x; g_cur_y = y; g_cur_nwse = nwse;
}

/* 读 common_cfg status */
static inline u8 cc_status(void) {
    return g_cc ? g_cc->device_status : 0;
}
static inline void cc_set_status(u8 v) {
    if (g_cc) { g_cc->device_status = v; mmio_sync(); }
}

int virtio_gpu_probe(void) {
    /* ---- 1. 全扫 PCI 找 1AF4:1050 (不用 pci_find_class: 它只回第一个
     *      display 设备, QEMU 上会先命中 stdvga 1234:1111) ---- */
    int found = 0;
    for (u32 b = 0; b < 256 && !found; b++)
        for (u32 d = 0; d < 32 && !found; d++)
            for (u32 f = 0; f < 8; f++) {
                if ((pci_read16((u8)b, (u8)d, (u8)f, PCI_VID)) == 0xFFFF) {
                    if (f == 0) break; else continue;   /* 无此设备 */
                }
                if (pci_read16((u8)b, (u8)d, (u8)f, PCI_VID) == VIRTIO_VENDOR_ID &&
                    pci_read16((u8)b, (u8)d, (u8)f, PCI_DID) == VIRTIO_GPU_PCI_DID) {
                    g_bus = (u8)b; g_dev = (u8)d; g_func = (u8)f;
                    found = 1; break;
                }
                if (f == 0 &&
                    !(pci_read16((u8)b, (u8)d, (u8)f, PCI_STAT) & 0x0080)) {
                    break;   /* 非 multi-function, func0 后不再试 */
                }
            }
    if (!found) {
        printk("[vgpu] 未发现 virtio-gpu (1AF4:1050)\n");
        return -1;
    }
    printk("[vgpu] 发现 virtio-gpu: %02x:%02x.%d\n", g_bus, g_dev, g_func);

    /* ---- 2. 使能 I/O + Memory + BusMaster ---- */
    u16 cmd = pci_read16(g_bus, g_dev, g_func, PCI_CMD);
    pci_write16(g_bus, g_dev, g_func, PCI_CMD,
                cmd | PCI_CMD_IO | PCI_CMD_MEM | PCI_CMD_BM);
    printk("[vgpu] CMD=%04x\n", pci_read16(g_bus, g_dev, g_func, PCI_CMD));

    /* ---- 3. 读 BAR0-5 (支持 64-bit BAR: bit2:1=10 时两槽拼接) ---- */
    printk("[vgpu] BAR 原始值:");
    for (int i = 0; i < 6; i++) {
        u32 raw = pci_read32(g_bus, g_dev, g_func, PCI_BAR0 + i * 4);
        printk(" %08x", raw);
        if (raw == 0) { g_bar_base[i] = 0; continue; }
        if (raw & 1) {                        /* IO BAR (bit0=1) */
            g_bar_base[i] = raw & ~0x3ULL;
        } else if (((raw >> 1) & 3) == 2) {   /* 64-bit MMIO (bit2:1=10) */
            u32 hi = pci_read32(g_bus, g_dev, g_func, PCI_BAR0 + (i + 1) * 4);
            g_bar_base[i]     = ((u64)hi << 32) | (raw & ~0xFULL);
            g_bar_base[i + 1] = g_bar_base[i]; /* 高槽共享基址 */
            i++;                               /* 跳过高 32 位槽 */
        } else {                               /* 32-bit MMIO */
            g_bar_base[i] = raw & ~0xFULL;
        }
    }
    printk("\n");
    for (int i = 0; i < 6; i++)
        if (g_bar_base[i])
            printk("[vgpu] BAR%d 基址=%08x_%08x\n", i,
                   (u32)(g_bar_base[i] >> 32), (u32)g_bar_base[i]);

    /* ---- 4. 遍历 capability 链 (0x34 起, cap_vndr=0x09) ---- */
    u8 ptr = (u8)(pci_read16(g_bus, g_dev, g_func, PCI_CAP_LIST) & 0xFF);
    int ncaps = 0;
    while (ptr && ptr != 0xFF && ncaps < 32) {
        /* cap 头 16B: [vndr|next|len|type][bar|id|pad|pad][offset][length] */
        u32 w0 = pci_read32(g_bus, g_dev, g_func, ptr);
        if ((w0 & 0xFF) != PCI_CAP_ID_VNDR) {
            ptr = (u8)((w0 >> 8) & 0xFF);   /* 非 vendor cap, 跳过看 next */
            continue;
        }
        u8  next     = (u8)((w0 >> 8) & 0xFF);
        u8  cfg_type = (u8)((w0 >> 24) & 0xFF);
        u32 w1 = pci_read32(g_bus, g_dev, g_func, ptr + 4);
        u8  bar  = (u8)(w1 & 0xFF);
        u32 off = pci_read32(g_bus, g_dev, g_func, ptr + 8);
        u32 len = pci_read32(g_bus, g_dev, g_func, ptr + 12);
        if (bar > 5) { ptr = next; continue; }   /* 规范: bar 越界 MUST 忽略 */
        u64 mmio = g_bar_base[bar] + off;
        switch (cfg_type) {
        case VIRTIO_CAP_COMMON_CFG:
            map_mmio_range(mmio, len);
            g_cc = (volatile struct virtio_common_cfg *)mmio; break;
        case VIRTIO_CAP_NOTIFY_CFG:
            map_mmio_range(mmio, len);
            g_notify_base = mmio;
            g_notify_mult = pci_read32(g_bus, g_dev, g_func, ptr + 16);
            break;   /* multiplier 在 16B 头之后 */
        case VIRTIO_CAP_DEVICE_CFG:
            map_mmio_range(mmio, len);
            g_dc = (volatile struct virtio_gpu_config *)mmio; break;
        default: break;
        }
        printk("[vgpu] cap@%02x type=%u bar=%u off=%08x len=%u -> MMIO=%08x_%08x%s\n",
               ptr, cfg_type, bar, off, len,
               (u32)(mmio >> 32), (u32)mmio,
               (cfg_type == VIRTIO_CAP_COMMON_CFG) ? " (common)" :
               (cfg_type == VIRTIO_CAP_NOTIFY_CFG) ? " (notify)" :
               (cfg_type == VIRTIO_CAP_DEVICE_CFG) ? " (device)" : "");
        ptr = next;
        ncaps++;
    }
    if (!g_cc) {
        printk("[vgpu] 未找到 COMMON_CFG capability, 放弃\n");
        return -1;
    }

    /* ---- 5. 初始化序列 (§3.1, 第一批走到 FEATURES_OK) ---- */
    /* 5a. 复位: status 写 0, 等读回 0 */
    cc_set_status(0);
    for (int i = 0; i < 1000 && cc_status() != 0; i++) {}
    printk("[vgpu] reset: status=%u\n", cc_status());

    /* 5b. ACKNOWLEDGE | DRIVER */
    cc_set_status(VSTAT_ACKNOWLEDGE | VSTAT_DRIVER);

    /* 5c. 读设备 feature (低 32 + 高 32) */
    g_cc->device_feature_select = 0; mmio_sync();
    u32 feat_lo = g_cc->device_feature;
    g_cc->device_feature_select = 1; mmio_sync();
    u32 feat_hi = g_cc->device_feature;
    printk("[vgpu] host features: %08x %08x (EDID=%u VIRGL=%u BLOB=%u UUID=%u)\n",
           feat_lo, feat_hi,
           (feat_lo >> 1) & 1, feat_lo & 1, (feat_lo >> 3) & 1, (feat_lo >> 2) & 1);

    /* 5d. 写回驱动接受的子集: 只收 VIRTIO_F_VERSION_1 (bit32) */
    g_cc->driver_feature_select = 0; mmio_sync();
    g_cc->driver_feature = 0;
    g_cc->driver_feature_select = 1; mmio_sync();
    g_cc->driver_feature = (feat_hi & 1) ? 1u : 0;   /* VERSION_1 若设备提供才收 */

    /* 5e. FEATURES_OK + 回读确认 */
    cc_set_status(VSTAT_ACKNOWLEDGE | VSTAT_DRIVER | VSTAT_FEATURES_OK);
    u8 st = cc_status();
    if (!(st & VSTAT_FEATURES_OK)) {
        printk("[vgpu] FEATURES_OK 未置位 (status=%02x), 设备不支持, 放弃\n", st);
        return -1;
    }
    printk("[vgpu] feature 协商完成 (status=%02x)\n", st);

    /* ---- 6. 读 GPU device config ---- */
    if (g_dc) {
        printk("[vgpu] config: num_scanouts=%u num_capsets=%u events=%08x\n",
               g_dc->num_scanouts, g_dc->num_capsets, g_dc->events_read);
    }

    /* ---- 7. 第二批: 配 controlq + DRIVER_OK + 第一条命令 (§3.1 第 7-8 步) ---- */
    if (vg_setup_queue(&g_ctrlq, VG_QCTRL) == 0) {
        /* 8.21: cursorq 也是设备队列, 须在 DRIVER_OK 之前配好
         * (可选队列: 失败仅日志, 硬件光标回退软件方案) */
        vg_setup_queue(&g_curq, VG_QCURSOR);
        cc_set_status((u8)(cc_status() | VSTAT_DRIVER_OK));
        printk("[vgpu] DRIVER_OK (status=%02x)\n", cc_status());
        u32 w = 0, hh = 0, en = 0;
        if (virtio_gpu_get_display_info(&w, &hh, &en) == 0) {
            printk("[vgpu] 第一条命令收发成功: scanout0 %ux%u enabled=%u\n",
                   w, hh, en);
            /* ---- 8.20 第四批: 渲染接管 (建资源+映射窗口+fb 切换+首帧上屏) ---- */
            if (virtio_gpu_init_render() == 0) {
                /* ---- 8.21 第五批: 硬件光标 (失败回退软件光标) ---- */
                virtio_gpu_init_cursor();
            }
        } else {
            printk("[vgpu] 第一条命令失败 (后续批排查)\n");
        }
    }

    printk("[vgpu] 探测成功 (第四批: ctrl 队列 + GET_DISPLAY_INFO + 渲染接管)\n");
    g_vg_ok = 1;
    return 0;
}
