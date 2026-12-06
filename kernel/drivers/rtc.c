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
 * GRND Kernel - CMOS RTC 时钟驱动 (10-16: 锁屏界面时间显示)
 *
 * 通过 0x70 (地址 / NMI) + 0x71 (数据) 访问 MC146818 兼容 RTC:
 *   0x0A 状态 A: bit7 = UIP (1 = 正在更新周期, 此时读出的值是脏的)
 *   0x0B 状态 B: bit2 = 1 二进制模式 / 0 BCD 模式
 *                bit1 = 1 24 小时制 / 0 12 小时制
 *   0x00 秒  0x02 分  0x04 时  0x07 日  0x08 月  0x09 年(两位)
 *   0x32 世纪 (BCD, 老机器/VMware 可能不存在 → 读回 0, 按 20 处理)
 *
 * 内核是 freestanding, 没有任何 libc; 端口 IO 在本文件内自建
 * (与 drivers/ps2.c、lib/print.c 的做法一致), 符号一律加 rtc_ 前缀,
 * 全部 static, 避免与其他翻译单元的 inb/outb 冲突。
 *
 * 约束: 不用浮点 / 不用 SSE (内核不保存 FPU 上下文), 不产生 libgcc
 * 除法依赖 (乘除只用常量 10 / 100, 编译器优化成移位与乘法)。
 *
 * 健壮性: CMOS 偶尔读出脏值, 解码后逐字段校验; 任一项越界就把整个
 * rtc_time_t 全填 0, 调用方靠 year == 0 判断失败。
 * ============================================================ */
#include "rtc.h"

/* ---------------- CMOS 端口与寄存器 ---------------- */
#define RTC_ADDR_PORT 0x70   /* 地址端口: bit7 = NMI 使能位 */
#define RTC_DATA_PORT 0x71   /* 数据端口 */

#define RTC_REG_SECONDS 0x00
#define RTC_REG_MINUTES 0x02
#define RTC_REG_HOURS   0x04
#define RTC_REG_DAY     0x07
#define RTC_REG_MONTH   0x08
#define RTC_REG_YEAR    0x09
#define RTC_REG_A       0x0A
#define RTC_REG_B       0x0B
#define RTC_REG_CENTURY 0x32

#define RTC_A_UIP       0x80   /* 状态 A: 更新进行中 */

#define RTC_UIP_TIMEOUT 100000 /* 等 UIP 清零的最大循环次数 (不死等) */
#define RTC_NMI_KEEP    0x7F   /* 写地址端口时保留 NMI 使能 */

/* ---------------- 端口 IO (本文件私有) ---------------- */
static inline u8 rtc_inb(u16 port) {
    u8 v;
    __asm__ volatile ("inb %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}

static inline void rtc_outb(u16 port, u8 v) {
    __asm__ volatile ("outb %0, %1" : : "a"(v), "Nd"(port));
}

static inline void rtc_io_delay(void) {
    __asm__ volatile ("nop; nop; nop; nop; nop; nop; nop; nop");
}

/* 读一个 CMOS 寄存器。
 * 写 0x70 时用 (reg & 0x7F): bit7 = 0 表示保持 NMI 使能。
 * 常见做法里也有 (0x80 | reg) 在读期间临时屏蔽 NMI, 但那样一旦中途
 * bail out (超时/异常) 就会把 NMI 永久关掉; 内核目前不依赖 NMI, 但
 * 保持使能更安全, 也免去"关掉忘了打开"的隐患。 */
static u8 rtc_cmos_read(u8 reg) {
    rtc_outb(RTC_ADDR_PORT, (u8)(reg & RTC_NMI_KEEP));
    rtc_io_delay();
    return rtc_inb(RTC_DATA_PORT);
}

/* ==== RTC_PURE_BEGIN ==== (以下为纯计算逻辑, host 测试按标记抽取) */

/* 状态 B 的两个模式位 (放在纯逻辑区, 便于 host 端整体抽取测试) */
#define RTC_B_24H       0x02   /* 状态 B: 1 = 24 小时制 */
#define RTC_B_BINARY    0x04   /* 状态 B: 1 = 二进制 (非 BCD) */

/* BCD → 二进制: 十位 * 10 + 个位 (常量乘法, 无 libgcc 依赖) */
static int rtc_bcd_to_bin(u8 v) {
    return ((int)(v >> 4)) * 10 + ((int)(v & 0x0F));
}

/* 写回 6 个字段。
 * 这里刻意走 volatile 写: -O2 下 GCC 会把连续的 6 个 int store SLP
 * 向量化成 pxor+movups (实测 15 条 SSE 指令)。内核不保存 FPU 上下文,
 * 若 rtc_read 执行到一半被中断、中断处理又用了 xmm, 被合并的向量
 * store 会写回错值。volatile 逐字段写可保证只产生通用寄存器 store,
 * 这样 rtc.c 不依赖 -mgeneral-regs-only 也能保持无 SSE。 */
static void rtc_time_store(rtc_time_t *t, int sec, int min, int hour,
                           int day, int mon, int year) {
    volatile rtc_time_t *v = (volatile rtc_time_t *)t;
    v->sec  = sec;
    v->min  = min;
    v->hour = hour;
    v->day  = day;
    v->mon  = mon;
    v->year = year;
}

/* 字段合法性校验: 越界即视为 CMOS 读到脏值 */
static int rtc_fields_valid(int sec, int min, int hour, int day, int mon) {
    if (sec  < 0 || sec  > 59) return 0;
    if (min  < 0 || min  > 59) return 0;
    if (hour < 0 || hour > 23) return 0;
    if (day  < 1 || day  > 31) return 0;
    if (mon  < 1 || mon  > 12) return 0;
    return 1;
}

/* 世纪寄存器 → 世纪数值。
 * 读回 0 (寄存器不存在) 或转换后 > 99 (BCD 0xFF → 165 之类垃圾值)
 * 一律当作 20, 保证 year 落在 20xx。 */
static int rtc_century_value(u8 raw_cent, int binary_mode) {
    int cent = binary_mode ? (int)raw_cent : rtc_bcd_to_bin(raw_cent);
    if (raw_cent == 0) return 20;
    if (cent <= 0 || cent > 99) return 20;
    return cent;
}

/* 小时解码: 12 小时制 → 24 小时制。
 * bit7 (PM 标志) 必须在 BCD→二进制之前用原始字节判断, 否则 BCD 的
 * 高位会被当成十位数字。
 *   12 AM (0x12/0x0C, PM=0) → 0
 *   1..11 AM               → 原值
 *   12 PM (PM=1)           → 12
 *   1..11 PM               → 原值 + 12 */
static int rtc_hour_value(u8 raw_hour, int binary_mode, int mode_24h) {
    int pm;
    int hour;

    if (mode_24h) {
        /* 24 小时制下 bit7 无意义, 故意不屏蔽: 脏字节 (如 BCD 0x99)
         * 会原样解出 99, 从而被 rtc_fields_valid 抓成非法值。 */
        return binary_mode ? (int)raw_hour : rtc_bcd_to_bin(raw_hour);
    }

    pm   = (raw_hour & 0x80) ? 1 : 0;
    hour = binary_mode ? (int)(raw_hour & 0x7F)
                       : rtc_bcd_to_bin((u8)(raw_hour & 0x7F));
    if (pm) {
        if (hour != 12) hour += 12;     /* 1 PM..11 PM → 13..23 */
    } else {
        if (hour == 12) hour = 0;       /* 12 AM → 0 */
    }
    return hour;
}

/* 把 7 个原始寄存器字节 + 状态 B 解码成 rtc_time_t。
 * 成功返回 1; 任一字段非法返回 0 并把 out 全填 0。 */
static int rtc_decode(u8 raw_sec, u8 raw_min, u8 raw_hour,
                      u8 raw_day, u8 raw_mon, u8 raw_year,
                      u8 raw_cent, u8 reg_b, rtc_time_t *out) {
    int binary_mode = (reg_b & RTC_B_BINARY) ? 1 : 0;
    int mode_24h    = (reg_b & RTC_B_24H)    ? 1 : 0;
    int sec, min, hour, day, mon, year2, cent;

    if (binary_mode) {
        sec   = (int)raw_sec;
        min   = (int)raw_min;
        day   = (int)raw_day;
        mon   = (int)raw_mon;
        year2 = (int)raw_year;
    } else {
        sec   = rtc_bcd_to_bin(raw_sec);
        min   = rtc_bcd_to_bin(raw_min);
        day   = rtc_bcd_to_bin(raw_day);
        mon   = rtc_bcd_to_bin(raw_mon);
        year2 = rtc_bcd_to_bin(raw_year);
    }

    hour = rtc_hour_value(raw_hour, binary_mode, mode_24h);
    cent = rtc_century_value(raw_cent, binary_mode);

    rtc_time_store(out, sec, min, hour, day, mon, cent * 100 + year2);

    if (!rtc_fields_valid(sec, min, hour, day, mon)) {
        rtc_time_store(out, 0, 0, 0, 0, 0, 0);
        return 0;
    }
    return 1;
}

/* ==== RTC_PURE_END ==== */

/* ---------------- 对外接口 ---------------- */

/* 读 CMOS RTC 到 t。
 * 流程: 等状态 A 的 UIP 位清零 (带超时, 超时也继续读, 绝不死等卡住
 * 内核启动) → 依次读秒/分/时/日/月/年/世纪 → 读状态 B 判 BCD 与
 * 12/24h → 解码 → 校验。失败时 t 全部填 0。 */
void rtc_read(rtc_time_t *t) {
    u8 reg_b, raw_sec, raw_min, raw_hour;
    u8 raw_day, raw_mon, raw_year, raw_cent;
    int i;

    if (t == 0) return;

    /* 先把输出清零, 保证任何 bail 路径下调用方都看到 year == 0 */
    rtc_time_store(t, 0, 0, 0, 0, 0, 0);

    /* 等更新周期结束 (UIP = 0)。超时也往下走: 一次脏读顶多是时间
     * 差一秒, 比启动卡死好。 */
    for (i = 0; i < RTC_UIP_TIMEOUT; i++) {
        if ((rtc_cmos_read(RTC_REG_A) & RTC_A_UIP) == 0) break;
        rtc_io_delay();
    }

    raw_sec  = rtc_cmos_read(RTC_REG_SECONDS);
    raw_min  = rtc_cmos_read(RTC_REG_MINUTES);
    raw_hour = rtc_cmos_read(RTC_REG_HOURS);
    raw_day  = rtc_cmos_read(RTC_REG_DAY);
    raw_mon  = rtc_cmos_read(RTC_REG_MONTH);
    raw_year = rtc_cmos_read(RTC_REG_YEAR);
    raw_cent = rtc_cmos_read(RTC_REG_CENTURY);
    reg_b    = rtc_cmos_read(RTC_REG_B);

    (void)rtc_decode(raw_sec, raw_min, raw_hour, raw_day,
                     raw_mon, raw_year, raw_cent, reg_b, t);
}
