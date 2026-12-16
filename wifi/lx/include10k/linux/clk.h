/* Clocks: the radio's device tree node names none that Linux would have to switch on. */
#ifndef _LX_LINUX_CLK_H
#define _LX_LINUX_CLK_H

struct device;
struct clk;
struct clk_bulk_data {
	const char *id;
	struct clk *clk;
};
static inline int devm_clk_bulk_get_optional(struct device *dev, int n, struct clk_bulk_data *clocks) { return (0); }
static inline int clk_bulk_prepare_enable(int n, const struct clk_bulk_data *clocks) { return (0); }
static inline void clk_bulk_disable_unprepare(int n, const struct clk_bulk_data *clocks) { }

#endif
