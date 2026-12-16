/* The IOMMU for a firmware without TrustZone, which this phone's is not: named by snoc.c, never reached. */
#ifndef _LX_LINUX_IOMMU_H
#define _LX_LINUX_IOMMU_H

#include <linux/types.h>
#include <linux/err.h>

struct device;
struct iommu_domain;
#define IOMMU_READ	1
#define IOMMU_WRITE	2
static inline struct iommu_domain *iommu_paging_domain_alloc(struct device *dev) { return (ERR_PTR(-ENODEV)); }
static inline int iommu_attach_device(struct iommu_domain *domain, struct device *dev) { return (-ENODEV); }
static inline void iommu_detach_device(struct iommu_domain *domain, struct device *dev) { }
static inline void iommu_domain_free(struct iommu_domain *domain) { }
static inline int iommu_map(struct iommu_domain *domain, unsigned long iova, phys_addr_t paddr, size_t size, int prot, gfp_t gfp) { return (-ENODEV); }
static inline size_t iommu_unmap(struct iommu_domain *domain, unsigned long iova, size_t size) { return (0); }

#endif
