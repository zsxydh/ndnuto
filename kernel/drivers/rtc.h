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
