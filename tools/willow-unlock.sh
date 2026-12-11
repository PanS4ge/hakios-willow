#!/bin/bash
# willow-unlock.sh: make sure iOS shows something other than the lock screen or a dark display, so that
# what comes next (uiopen, taps) is not left waiting for an unlock. A dark screenshot means the display
# is asleep: the lock button wakes it; then a swipe up from the bottom edge unlocks (no passcode).
cd "$(dirname "$0")/.."
export MSYS_NO_PATHCONV=1
W="python tools/willow.py"
shot=${TEMP:-/tmp}/willow-unlock.png
bright() {
	$W screenshot "$shot" >/dev/null 2>&1
	python -W ignore -c "import sys; from PIL import Image; im=Image.open(sys.argv[1]).convert('L').resize((54,117)); print(int(sum(im.getdata())/len(im.getdata())))" "$shot"
}
b=$(bright)
first=$b
# (the first press after the display went dark is often taken as "lock" by a display that was only
# dimmed to black, and the second one wakes it: press until there is a picture, three times at most)
for try in 1 2 3; do
	[ "${b:-0}" -ge 8 ] && break
	$W run /redwood/bin/rwtouch button lock wait 2 >/dev/null 2>&1
	b=$(bright)
done
$W run /redwood/bin/rwtouch swipe 0.5 0.985 0.5 0.35 300 wait 1.5 >/dev/null 2>&1
echo "screen brightness before: $first, after: $(bright)"
