/* The radio's supplies: on since redwood_mss.c started the modem (through the RPM), and not the driver's to switch. */
#ifndef _LX_LINUX_REGULATOR_CONSUMER_H
#define _LX_LINUX_REGULATOR_CONSUMER_H

struct device;
struct regulator;
struct regulator_bulk_data {
	const char *supply;
	struct regulator *consumer;
};
static inline int devm_regulator_bulk_get(struct device *dev, int n, struct regulator_bulk_data *supplies) { return (0); }
static inline int regulator_bulk_enable(int n, struct regulator_bulk_data *supplies) { return (0); }
static inline int regulator_bulk_disable(int n, struct regulator_bulk_data *supplies) { return (0); }

#endif
