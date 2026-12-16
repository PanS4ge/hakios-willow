/* The bus without a bus that a system-on-chip's blocks are on: one device (lx_snoc.c). */
#ifndef _LX_LINUX_PLATFORM_DEVICE_H
#define _LX_LINUX_PLATFORM_DEVICE_H

#include <linux/device.h>
#include <linux/ioport.h>
#include <linux/err.h>
#include <linux/fwnode.h>

struct platform_device {
	const char *name;
	struct device dev;
	void *data;
};
struct platform_driver {
	int (*probe)(struct platform_device *);
	void (*remove)(struct platform_device *);
	void (*shutdown)(struct platform_device *);
	struct {
		const char *name;
		const struct of_device_id *of_match_table;
	} driver;
};
struct platform_device_info {
	struct device *parent;
	struct fwnode_handle *fwnode;
	const char *name;
	u64 dma_mask;
};
#define to_platform_device(d)		container_of(d, struct platform_device, dev)
#define module_platform_driver(driver)
static inline void platform_set_drvdata(struct platform_device *pdev, void *data) { pdev->data = data; }
static inline void *platform_get_drvdata(struct platform_device *pdev) { return (pdev->data); }
static inline struct platform_device *platform_device_register_full(const struct platform_device_info *info) { return (ERR_PTR(-ENODEV)); }
static inline void platform_device_unregister(struct platform_device *pdev) { }
struct resource *platform_get_resource_byname(struct platform_device *pdev, unsigned type, const char *name);
int platform_get_irq(struct platform_device *pdev, unsigned index);

#endif
