/* SPDX-License-Identifier: GPL-2.0-only */
#include <linux/ktime.h>
#include <linux/timekeeping.h>
#include <linux/vmalloc.h>
#include <linux/rtc.h>
#include <linux/irq.h>
#include <uapi/linux/sched/types.h>
#include <linux/io.h>
#include <linux/sched/clock.h>
#include <linux/version.h>
static inline int ares_scheduler(struct task_struct *task, int policy,
				 const struct sched_param *p)
{
	struct sched_attr attr = { .size = sizeof(attr), .sched_policy = policy,
		.sched_priority = p->sched_priority };
	return sched_setattr_nocheck(task, &attr);
}
static inline void ares_timestamp(struct __kernel_old_timeval *tv)
{
	struct timespec64 ts;
	ktime_get_real_ts64(&ts);
	tv->tv_sec = ts.tv_sec;
	tv->tv_usec = ts.tv_nsec / NSEC_PER_USEC;
}
#define mt_reg_sync_writel(v,a) do { writel(v, (void __iomem *)(a)); mb(); } while (0)
#define mt_reg_sync_writeb(v,a) do { writeb(v, (void __iomem *)(a)); mb(); } while (0)
#define mt_reg_sync_writew(v,a) do { writew(v, (void __iomem *)(a)); mb(); } while (0)
static inline char *ares_strncpy(char *dst, const char *src, size_t len)
{
	size_t n = strnlen(src, len);
	memcpy(dst, src, n);
	memset(dst + n, 0, len - n);
	return dst;
}
