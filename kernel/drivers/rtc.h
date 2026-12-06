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

#ifndef _KERNEL_RTC_H_
#define _KERNEL_RTC_H_

#include "../../include/handoff.h"

typedef struct {
    int sec;    /* 0-59 */
    int min;    /* 0-59 */
    int hour;   /* 0-23 (已转成 24 小时制) */
    int day;    /* 1-31 */
    int mon;    /* 1-12 */
    int year;   /* 完整年份, 例如 2026 */
} rtc_time_t;

/* 读 CMOS RTC 到 t。失败(读回值非法)时把 t 全部填 0。 */
void rtc_read(rtc_time_t *t);

#endif
