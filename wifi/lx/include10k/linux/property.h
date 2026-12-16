#ifndef _LX_LINUX_PROPERTY_H
#define _LX_LINUX_PROPERTY_H

#include <linux/device.h>

static inline int device_property_read_u32(struct device *dev, const char *name, u32 *out) { return (-EINVAL); }
int linuxkpi_device_get_mac_address(struct device *dev, char *address);

#endif
