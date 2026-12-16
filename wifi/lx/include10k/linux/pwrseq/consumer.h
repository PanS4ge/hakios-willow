/* A power sequencer: none (the answer snoc.c takes for "use the supplies yourself"). */
#ifndef _LX_LINUX_PWRSEQ_CONSUMER_H
#define _LX_LINUX_PWRSEQ_CONSUMER_H

#include <linux/err.h>

#ifndef EPROBE_DEFER
#define EPROBE_DEFER	517
#endif

struct device;
struct pwrseq_desc;
static inline struct pwrseq_desc *devm_pwrseq_get(struct device *dev, const char *target) { return (ERR_PTR(-EPROBE_DEFER)); }
static inline int pwrseq_power_on(struct pwrseq_desc *sequence) { return (0); }
static inline int pwrseq_power_off(struct pwrseq_desc *sequence) { return (0); }

#endif
