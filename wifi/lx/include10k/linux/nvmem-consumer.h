/* Cells of a board's non-volatile memory, where some boards keep calibration data: none here. */
#ifndef _LX_LINUX_NVMEM_CONSUMER_H
#define _LX_LINUX_NVMEM_CONSUMER_H

#include <linux/err.h>

struct device;
struct nvmem_cell;
static inline struct nvmem_cell *devm_nvmem_cell_get(struct device *dev, const char *name) { return (ERR_PTR(-ENOENT)); }
static inline void *nvmem_cell_read(struct nvmem_cell *cell, size_t *length) { return (ERR_PTR(-ENOENT)); }

#endif
