#!/usr/bin/env python3
"""The OV8856's registers for willow's camera driver (xnu/files/bsd/dev/willow_camstream.h), out of Linux's ov8856.c.

    willow-camtable.py ov8856.c camera-ov8856.tab

ov8856.c: drivers/media/i2c/ov8856.c of Linux (GPL-2.0), fetched by whoever builds this. Neither it nor the table made
from it is in this repository. Two modes, four lanes of 720 Mbit/s, 30 frames a second, both in the order BGGR: 1632x1224
and 3264x2448. Their own tables begin with a reset and PLL settings for another crystal; those are left out, so that the
ones for willow's 19.2 MHz stay.
"""
import re
import sys

source = open(sys.argv[1], encoding="utf-8").read()
PAIR = re.compile(r"\{\s*0x([0-9a-fA-F]{4})\s*,\s*0x([0-9a-fA-F]{2})\s*\}")


def array(name):
    start = source.index(name)
    return PAIR.findall(source[start:source.index("\n};", start)])


rates = array("mipi_data_rate_lane_4 = {")
rates = rates[:len(rates) // 2]         # the first of the two: 720 Mbit/s
PLL = ("0103", "0302", "0303", "031e", "030b", "030d")
order = array("mipi_data_mbus_sbggr10_1x10[] = {")
out = ["# made by tools/willow-camtable.py from Linux's drivers/media/i2c/ov8856.c (GPL-2.0)"]
for width, height, table in ((1632, 1224, "lane_4_mode_1632x1224"), (3264, 2448, "lane_4_mode_3264x2448")):
    frame_lines = 2482
    out.append(f"mode {width} {height} 3 4 720 {frame_lines} {round(1e9 / 30 / frame_lines)}")
    for reg, value in rates + [r for r in array(table + "[] = {") if r[0] not in PLL] + order:
        out.append(f"r {reg} {value}")
        if (reg, value) == ("0103", "01"):
            out.append("w 10")
open(sys.argv[2], "w", newline="\n").write("\n".join(out) + "\n")
print(f"{sys.argv[2]}: {sum(l.startswith('r ') for l in out)} registers")
