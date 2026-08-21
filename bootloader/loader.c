/* ============================================================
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

/* 读文件 (简化版: 只支持文件大小 <= 16MB, 单次 Read) */
static u8 *read_file_via_fs(efi_simple_fs_t *fs, const char *path, u64 *out_size) {
    if (!fs || !path) return 0;

    EFI_FILE_PROTOCOL *root = 0;
    u64 s = fs->OpenVolume(fs, &root);
    if (s || !root) return 0;

    u16 wpath[256];
    ascii_to_utf16(path, wpath, 256);
    /* UEFI File.Open mode: 0x8000000000000001 = Read */
    EFI_FILE_PROTOCOL *fp = 0;
    s = root->Open(root, &fp, wpath, 0x8000000000000001ULL, 0);
    if (s || !fp) {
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
    if (s || sz == 0 || sz > 16 * 1024 * 1024) {
        fp->Close(fp); root->Close(root);
        return 0;
    }
    /* 分配缓冲区: 用 kernel.elf 自带的加载地址不行, 先放临时 buffer
     * BootServices 没有 AllocatePool? 不, BS offset 0x40 is AllocatePool,
     * 但 handoff.c 里 ExitBootServices 之前用 AllocatePool 也行.
     * 简易: 直接用 AllocatePages (0x48) 或者写死一个高地址.
     * 我们用一个简单的方案: 直接用物理地址 0x200000 (2MB) 做临时缓冲.
     */
    u8 *buf = (u8*)0x2000000ULL;   /* 临时缓冲区 32MB */
    u64 buf_cap = 32 * 1024 * 1024ULL;
    if (sz > buf_cap) { fp->Close(fp); root->Close(root); return 0; }
    u64 read_size = buf_cap;
    s = fp->Read(fp, &read_size, buf);
    fp->Close(fp);
    root->Close(root);
    if (s || read_size < sz) return 0;
    *out_size = sz;
    return buf;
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
