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

﻿/* ============================================================
 * GRND Bootloader: ELF64 Loader
 * 通过 UEFI SimpleFileSystemProtocol 读 /boot/kernel.elf
 * 解析 ELF64, 把 PT_LOAD 段拷贝到目标物理地址
 * ============================================================ */
#include "bootloader_internal.h"

/* ---------- ELF64 定义 (freestanding, 不依赖 elf.h) ---------- */
typedef struct {
    u8  e_ident[16];       /* 0x7F ELF */
    u16 e_type;
    u16 e_machine;
    u32 e_version;
    u64 e_entry;           /* 入口虚拟地址 */
    u64 e_phoff;           /* program header offset */
    u64 e_shoff;
    u32 e_flags;
    u16 e_ehsize;
    u16 e_phentsize;
    u16 e_phnum;
    u16 e_shentsize;
    u16 e_shnum;
    u16 e_shstrndx;
} elf64_ehdr_t;

typedef struct {
    u32 p_type;            /* 1 = PT_LOAD */
    u32 p_flags;
    u64 p_offset;
    u64 p_vaddr;
    u64 p_paddr;           /* 期望加载的物理地址 */
    u64 p_filesz;
    u64 p_memsz;
    u64 p_align;
} elf64_phdr_t;

#define PT_LOAD 1
#define ELFMAG0 0x7F
#define ELFMAG1 'E'
#define ELFMAG2 'L'
#define ELFMAG3 'F'
#define EM_X86_64 62
#define ET_EXEC 2

/* ---------- UEFI boot services 快捷函数指针 ---------- */
typedef u64 (__attribute__((ms_abi)) *locate_proto_fn)(void*, void*, void**);
typedef u64 (__attribute__((ms_abi)) *open_proto_fn)(u64, void*, void**, u64, u64, u32);
typedef u64 (__attribute__((ms_abi)) *handle_proto_fn)(u64, void*, void**);
typedef u64 (__attribute__((ms_abi)) *locate_handle_buf_fn)(u32, void*, void*, u64*, u64**);
typedef u64 (__attribute__((ms_abi)) *free_pool_fn)(void*);

/* SimpleFileSystemProtocol - 只用到 OpenVolume
 * EFI_SIMPLE_FILE_SYSTEM_PROTOCOL::OpenVolume(This, **root)
 *   -> EFI_FILE_PROTOCOL root, root->Open(root, **new, L"\\path\\file", mode, attr)
 *   -> EFI_FILE_PROTOCOL::Read(This, &size, buf)
 *   -> Close
 */
typedef struct _EFI_FILE_PROTOCOL EFI_FILE_PROTOCOL;
struct _EFI_FILE_PROTOCOL {
    u64 revision;
    u64 (__attribute__((ms_abi)) *Open)(EFI_FILE_PROTOCOL *this, EFI_FILE_PROTOCOL **new,
                                         u16 *filename, u64 openmode, u64 attr);
    u64 (__attribute__((ms_abi)) *Close)(EFI_FILE_PROTOCOL *this);
    u64 (__attribute__((ms_abi)) *Delete)(EFI_FILE_PROTOCOL *this);
    u64 (__attribute__((ms_abi)) *Read)(EFI_FILE_PROTOCOL *this, u64 *bufsize, void *buf);
    u64 (__attribute__((ms_abi)) *Write)(EFI_FILE_PROTOCOL *this, u64 *bufsize, const void *buf);
    u64 (__attribute__((ms_abi)) *GetPosition)(EFI_FILE_PROTOCOL *this, u64 *pos);
    u64 (__attribute__((ms_abi)) *SetPosition)(EFI_FILE_PROTOCOL *this, u64 pos);
    /* rest not needed */
};

typedef struct {
    u64 revision;
    u64 (__attribute__((ms_abi)) *OpenVolume)(void *this, EFI_FILE_PROTOCOL **root);
} efi_simple_fs_t;

static inline u64 *bs_table(void) { return (u64*)boot_ptr; }

/* ---------- 工具: ASCII -> UTF-16 LE (小端) ---------- */
static void ascii_to_utf16(const char *src, u16 *dst, u32 dst_len) {
    u32 i = 0;
    while (i + 1 < dst_len && src[i]) {
        dst[i] = (u16)(u8)src[i];
        i++;
    }
    dst[i] = 0;
}

/* 读文件 (简化版: 只支持文件大小 <= 32MB, 单次 Read) */
static u8 *read_file_via_fs(efi_simple_fs_t *fs, const char *path, u64 *out_size) {
    if (!fs || !path) return 0;

    EFI_FILE_PROTOCOL *root = 0;
    u64 s = fs->OpenVolume(fs, &root);
    if (s || !root) {
        dprint("[rf] OpenVolume st="); dprint_hex(s); dnl();
        return 0;
    }

    u16 wpath[256];
    ascii_to_utf16(path, wpath, 256);
    /* UEFI File.Open mode: EFI_FILE_MODE_READ = 0x1
     * 注意: 不能用 0x8000000000000001 (CREATE|READ),
     * EDK2 FAT 驱动要求 CREATE 必须伴随 WRITE, 否则返回 EFI_INVALID_PARAMETER */
    EFI_FILE_PROTOCOL *fp = 0;
    s = root->Open(root, &fp, wpath, 0x0000000000000001ULL, 0);
    if (s || !fp) {
        dprint("[rf] Open '"); dprint(path); dprint("' st="); dprint_hex(s); dnl();
        root->Close(root);
        return 0;
    }
    /* 先设 position 到末尾获取大小, 再返回 0
     * EFI_FILE_PROTOCOL::GetPosition 不支持查大小, 用 SetPosition(0xFFFFFFFFFFFFFFFF) 到尾再 GetPosition
     */
    s = fp->SetPosition(fp, 0xFFFFFFFFFFFFFFFFULL);
    u64 sz = 0;
    s |= fp->GetPosition(fp, &sz);
    s |= fp->SetPosition(fp, 0);
    if (s || sz == 0 || sz > 32 * 1024 * 1024) {
        dprint("[rf] '"); dprint(path); dprint("' size query st="); dprint_hex(s);
        dprint(" sz="); dprint_dec(sz); dnl();
        fp->Close(fp); root->Close(root);
        return 0;
    }
    /* 分配缓冲区: 用 kernel.elf 自带的加载地址不行, 先放临时 buffer
     * BootServices 没有 AllocatePool? 不, BS offset 0x40 is AllocatePool,
     * 但 handoff.c 里 ExitBootServices 之前用 AllocatePool 也行.
     * 简易: 直接用 AllocatePages (0x48) 或者写死一个高地址.
     * 我们用一个简单的方案: 写死一个高地址做临时缓冲.
     *
     * 10-16 选址变更 0x2000000(32MB) -> 0x4000000(64MB):
     * initramfs 紧跟内核 BSS 之后落位 (boot_main.c: iram_phys=kpe 对齐)。
     * 内核 BSS 增大 (锁屏壁纸静态缓冲 +4MB) 后 initramfs 尾部越过了 32MB,
     * 而旧临时缓冲恰好在 32MB —— 发布版播开机动画时 anim.tar 读进
     * 32MB 缓冲, 把 initramfs 尾部 (font.ttf 尾/lockscreen.jpg/用户表)
     * 整个冲掉, 内核 tar 解析踩进 anim 数据区, 壁纸丢失+用户表丢失。
     * 64MB 以上当前无任何占用 (内核 1MB 起 ~16MB, initramfs ~36MB 止)。 */
    u8 *buf = (u8*)0x4000000ULL;   /* 临时缓冲区 32MB (物理 64MB-96MB) */
    u64 buf_cap = 32 * 1024 * 1024ULL;
    if (sz > buf_cap) { fp->Close(fp); root->Close(root); return 0; }
    u64 read_size = buf_cap;
    s = fp->Read(fp, &read_size, buf);
    if (s || read_size < sz) {
        dprint("[rf] '"); dprint(path); dprint("' Read st="); dprint_hex(s);
        dprint(" got="); dprint_dec(read_size); dnl();
        fp->Close(fp); root->Close(root);
        return 0;
    }
    fp->Close(fp);
    root->Close(root);
    dprint("[rf] '"); dprint(path); dprint("' OK sz="); dprint_dec(sz); dnl();
    *out_size = sz;
    return buf;
}

/* 调试: 列出卷根目录的文件 (定位"找到的 FS 是谁")
 * 目录 Read 返回 EFI_FILE_INFO: GUID(16) + FileSize(8) + LastAccess(16) + ModTime(16) + Attr(8) + Name(UTF-16)
 */
static void dump_root_dir(efi_simple_fs_t *fs) {
    EFI_FILE_PROTOCOL *root = 0;
    u64 s = fs->OpenVolume(fs, &root);
    dprint("[dir] OpenVolume st="); dprint_hex(s);
    dprint(" root="); dprint_hex((u64)(u64*)root); dnl();
    if (s || !root) return;
    u8 buf[1024];
    for (int i = 0; i < 30; i++) {
        u64 sz = sizeof(buf);
        u64 rs = root->Read(root, &sz, buf);
        if (rs || sz == 0) break;
        u64 fsize = *(u64*)(buf + 16);
        u16 *name = (u16*)(buf + 64);   /* 16+8+16+16+8 = 64 */
        char nb[64];
        int k = 0;
        for (int j = 0; j < 30 && name[j]; j++) {
            u16 c = name[j];
            nb[k++] = (c >= 32 && c < 127) ? (char)c : '?';
        }
        nb[k] = 0;
        dprint("[dir] "); dprint(nb); dprint(" size="); dprint_dec(fsize); dnl();
    }
    root->Close(root);
}

/* 找一个 SimpleFileSystemProtocol (通常通过 ImageHandle->DevicePath->OpenProtocol)
 * 简易: LocateHandleBuffer 列所有有 SimpleFileSystemProtocol 的 handle, 逐个试读 /EFI/BOOT/kernel.elf
 */
static efi_simple_fs_t *find_fs_with_kernel(u8 **out_file_buf, u64 *out_file_size) {
    u64 *bs = bs_table();
    locate_handle_buf_fn lhb = (locate_handle_buf_fn)bs[BS_OFFSET_LOCATE_HANDLE_BUF/8];
    handle_proto_fn hp = (handle_proto_fn)bs[BS_OFFSET_HANDLE_PROTOCOL/8];
    free_pool_fn fp = (free_pool_fn)bs[BS_OFFSET_FREE_POOL/8];

    static u8 fs_guid[16] = { EFI_SIMPLE_FS_GUID_BYTES };
    u64 count = 0;
    u64 *handles = 0;
    u64 s = lhb(/*ByProtocol*/2, fs_guid, 0, &count, &handles);
    if (s || !handles) return 0;
    dprint("[loader] found "); dprint_dec(count); dprintln(" fs handles");

    static const char *paths[] = {
        "\\EFI\\BOOT\\kernel.elf",
        "\\boot\\kernel.elf",
        "\\kernel.elf",
        0
    };
    for (u64 i = 0; i < count; i++) {
        efi_simple_fs_t *fs = 0;
        s = hp(handles[i], fs_guid, (void**)&fs);
        if (s || !fs) continue;
        for (int p = 0; paths[p]; p++) {
            u64 sz = 0;
            u8 *buf = read_file_via_fs(fs, paths[p], &sz);
            if (buf && sz) {
                dprint("[loader] OK: found kernel at ");
                dprintln(paths[p]);
                *out_file_buf = buf;
                *out_file_size = sz;
                fp(handles);
                return fs;
            }
        }
    }
    /* 所有路径都失败 => 列出每个 FS 的根目录, 定位挂载的卷到底是谁 */
    dprintln("[loader] --- dump root dirs ---");
    for (u64 i = 0; i < count; i++) {
        efi_simple_fs_t *fs = 0;
        s = hp(handles[i], fs_guid, (void**)&fs);
        if (s || !fs) continue;
        dprint("[loader] FS handle #"); dprint_dec(i); dnl();
        dump_root_dir(fs);
    }
    fp(handles);
    return 0;
}

/* memcpy (本地版, 不依赖 string.h) */
static void bl_memcpy(void *d, const void *s, u64 n) {
    u8 *dst = (u8*)d; const u8 *src = (const u8*)s;
    while (n--) *dst++ = *src++;
}
static void bl_memset(void *d, u8 c, u64 n) {
    u8 *dst = (u8*)d;
    while (n--) *dst++ = c;
}

int loader_load_kernel(u64 *out_entry_virt,
                       u64 *out_phys_start,
                       u64 *out_phys_end,
                       u64 *out_virt_start) {
    u8 *elf_buf = 0;
    u64 elf_size = 0;
    if (!find_fs_with_kernel(&elf_buf, &elf_size)) {
        dprintln("[loader] ERR: cannot find kernel.elf in any filesystem");
        return 1;
    }
    dprint("[loader] elf size = "); dprint_dec(elf_size); dnl();

    /* 校验 ELF header */
    if (elf_size < sizeof(elf64_ehdr_t)) return 2;
    elf64_ehdr_t *eh = (elf64_ehdr_t*)elf_buf;
    if (eh->e_ident[0] != ELFMAG0 || eh->e_ident[1] != ELFMAG1 ||
        eh->e_ident[2] != ELFMAG2 || eh->e_ident[3] != ELFMAG3) {
        dprintln("[loader] ERR: bad ELF magic");
        return 3;
    }
    if (eh->e_ident[4] != 2 /*64-bit*/ || eh->e_machine != EM_X86_64) {
        dprintln("[loader] ERR: not x86_64 ELF64");
        return 4;
    }
    if (eh->e_type != ET_EXEC) {
        dprintln("[loader] ERR: not ET_EXEC (use static link)");
        return 5;
    }
    dprint("[loader] entry (virt) = "); dprint_hex(eh->e_entry); dnl();
    *out_entry_virt = eh->e_entry;

    u64 p_start = ~0ULL, p_end = 0;
    u64 v_start = ~0ULL;

    /* 遍历 program header, 把 PT_LOAD 加载到 p_paddr */
    u64 phoff = eh->e_phoff;
    u16 phnum = eh->e_phnum;
    u16 phentsize = eh->e_phentsize;
    for (u16 i = 0; i < phnum; i++) {
        elf64_phdr_t *ph = (elf64_phdr_t*)(elf_buf + phoff + (u64)i * phentsize);
        if (ph->p_type != PT_LOAD) continue;
        dprint("[loader] PT_LOAD: file_off=0x");
        dprint_hex((u64)ph->p_offset);
        dprint(" filesz=0x"); dprint_hex((u64)ph->p_filesz);
        dprint(" -> paddr=0x"); dprint_hex(ph->p_paddr);
        dprint(" vaddr=0x"); dprint_hex(ph->p_vaddr);
        dprint(" memsz=0x"); dprint_hex(ph->p_memsz);
        dnl();
        /* 目标物理地址 */
        u8 *dst_phys = (u8*)ph->p_paddr;
        /* 1. 写 file bytes */
        bl_memcpy(dst_phys, elf_buf + ph->p_offset, ph->p_filesz);
        /* 2. 用 0 填 BSS (p_memsz - p_filesz) */
        if (ph->p_memsz > ph->p_filesz) {
            bl_memset(dst_phys + ph->p_filesz, 0, ph->p_memsz - ph->p_filesz);
        }
        if (ph->p_paddr < p_start) p_start = ph->p_paddr;
        if (ph->p_paddr + ph->p_memsz > p_end) p_end = ph->p_paddr + ph->p_memsz;
        if (ph->p_vaddr < v_start) v_start = ph->p_vaddr;
    }
    if (p_start == ~0ULL) { dprintln("[loader] ERR: no PT_LOAD"); return 6; }
    /* 4KB 对齐 start */
    p_start &= ~0xFFFULL;
    p_end   = (p_end + 0xFFFULL) & ~0xFFFULL;
    *out_phys_start = p_start;
    *out_phys_end   = p_end;
    *out_virt_start = v_start & ~0xFFFULL;
    dprint("[loader] kernel phys: "); dprint_hex(p_start);
    dprint(" - "); dprint_hex(p_end); dnl();
    return 0;
}

/* ============================================================
 * GRND Bootloader: initramfs 加载
 * 复用上面的 FS 枚举逻辑, 从启动设备读 /boot/initramfs.tar
 * 直接落到 load_phys (内核镜像之后的物理地址), 不占用临时缓冲
 * ============================================================ */
int loader_load_initramfs(u64 load_phys, u64 max_size, u64 *out_size) {
    u64 *bs = bs_table();
    locate_handle_buf_fn lhb = (locate_handle_buf_fn)bs[BS_OFFSET_LOCATE_HANDLE_BUF/8];
    handle_proto_fn hp = (handle_proto_fn)bs[BS_OFFSET_HANDLE_PROTOCOL/8];
    free_pool_fn fp = (free_pool_fn)bs[BS_OFFSET_FREE_POOL/8];

    static u8 fs_guid[16] = { EFI_SIMPLE_FS_GUID_BYTES };
    u64 count = 0;
    u64 *handles = 0;
    u64 s = lhb(/*ByProtocol*/2, fs_guid, 0, &count, &handles);
    if (s || !handles) {
        dprintln("[loader] ERR: no filesystem handle");
        return 1;
    }

    static const char *paths[] = {
        "\\EFI\\BOOT\\initramfs.tar",
        "\\boot\\initramfs.tar",
        "\\initramfs.tar",
        0
    };

    for (u64 i = 0; i < count; i++) {
        efi_simple_fs_t *fs = 0;
        s = hp(handles[i], fs_guid, (void**)&fs);
        if (s || !fs) continue;
        for (int p = 0; paths[p]; p++) {
            u64 sz = 0;
            u8 *tmp = read_file_via_fs(fs, paths[p], &sz);
            if (tmp && sz) {
                if (sz > max_size) {
                    dprint("[loader] ERR: initramfs too big: "); dprint_dec(sz); dnl();
                    fp(handles);
                    return 3;
                }
                /* 10-16 护栏: initramfs 尾部绝不能碰到 0x4000000 临时缓冲
                 * (动画/文件读取都经它中转, 碰上就会被冲掉) */
                if (load_phys + sz > 0x4000000ULL) {
                    dprint("[loader] ERR: initramfs 尾部越过 64MB 临时缓冲! end=");
                    dprint_hex(load_phys + sz); dnl();
                    fp(handles);
                    return 4;
                }
                /* read_file_via_fs 读到临时缓冲 0x4000000, 这里拷到落位地址 */
                bl_memcpy((u8*)load_phys, tmp, sz);
                *out_size = sz;
                dprint("[loader] OK: initramfs at "); dprint_hex(load_phys);
                dprint(" size="); dprint_dec(sz); dnl();
                fp(handles);
                return 0;
            }
        }
    }
    fp(handles);
    dprintln("[loader] ERR: initramfs.tar not found on any volume");
    return 2;
}

/* ============================================================
 * GRND Bootloader: 任意启动设备文件原地读取 (8.22 开机动画)
 * 枚举所有 SimpleFileSystem, 找含 path 的卷, 整文件单次 Read
 * 到 0x4000000 临时缓冲 (原地, 调用方只读)。
 * 10-16 注意: 8.23 起 kernel+initramfs 在动画**之前**预载进内存,
 * 动画读文件与它们**同时存活** —— 缓冲必须避开 kernel+initramfs
 * 的物理区间, 故定在 64MB (见 read_file_via_fs 的选址注释)。
 * 返回 0=成功; 1=无 FS; 2=所有卷都找不到该文件
 * ============================================================ */
int loader_read_file_inplace(const char *path, u8 **out_buf, u64 *out_size) {
    u64 *bs = bs_table();
    locate_handle_buf_fn lhb = (locate_handle_buf_fn)bs[BS_OFFSET_LOCATE_HANDLE_BUF/8];
    handle_proto_fn hp = (handle_proto_fn)bs[BS_OFFSET_HANDLE_PROTOCOL/8];
    free_pool_fn fp = (free_pool_fn)bs[BS_OFFSET_FREE_POOL/8];

    static u8 fs_guid[16] = { EFI_SIMPLE_FS_GUID_BYTES };
    u64 count = 0;
    u64 *handles = 0;
    u64 s = lhb(/*ByProtocol*/2, fs_guid, 0, &count, &handles);
    if (s || !handles) return 1;

    for (u64 i = 0; i < count; i++) {
        efi_simple_fs_t *fs = 0;
        s = hp(handles[i], fs_guid, (void**)&fs);
        if (s || !fs) continue;
        u64 sz = 0;
        u8 *buf = read_file_via_fs(fs, path, &sz);
        if (buf && sz) {
            if (out_buf) *out_buf = buf;
            if (out_size) *out_size = sz;
            fp(handles);
            return 0;
        }
    }
    fp(handles);
    return 2;
}
