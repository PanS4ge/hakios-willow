/*
 * What ath10k uses of Linux and neither LinuxKPI's headers (FreeBSD 15.1) nor lx_more.h declare. This
 * directory (include10k) is searched first when tools/mk-ath10k.sh builds, and not at all for ath11k.
 *
 * The headers beside it are the platform its bus file (snoc.c) is written for -- supplies, clocks, a
 * power sequencer, an IOMMU, the modem's restarts --, as far as that file names them. On this phone
 * the kernel has done all of it by the time the driver starts (bsd/dev/redwood_mss.c switches the
 * radio's supplies on, willow_wlan.c gives the firmware its memory), so they say "done" and do nothing.
 */
#ifndef _LX_ATH10K_H_
#define _LX_ATH10K_H_

#include <linux/types.h>
#include <linux/err.h>
#include <linux/delay.h>
#include <linux/spinlock.h>
#include <linux/cleanup.h>
#include <linux/of.h>

DEFINE_LOCK_GUARD_1(spinlock_bh, spinlock_t, spin_lock_bh(_T->lock), spin_unlock_bh(_T->lock))

#define IRQF_NO_AUTOEN		(1 << 19)	/* request_irq() leaves the interrupt disabled */

/* --- the device tree, of which there is none */
static inline int
of_property_read_u8_array(const struct device_node *np, const char *name, u8 *out, size_t count)
{
	return (-EINVAL);
}

static inline int
of_property_read_u8(const struct device_node *np, const char *name, u8 *out)
{
	return (-EINVAL);
}

#endif
