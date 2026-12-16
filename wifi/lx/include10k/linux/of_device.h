#ifndef _LX_LINUX_OF_DEVICE_H
#define _LX_LINUX_OF_DEVICE_H

#include <linux/of.h>

static inline int of_dma_configure(struct device *dev, struct device_node *np, bool force) { return (-ENODEV); }

#endif
