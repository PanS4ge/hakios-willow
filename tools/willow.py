#!/usr/bin/env python3
"""
willow.py: the phone's console over the USB cable (the phone runs userland/src/rcon.c, boot-arg usb=9).

    python tools/willow.py                       interactive: lines go to the phone, the answers come back
    python tools/willow.py run CMD [ARG...]      one command; the exit status is the command's
    python tools/willow.py push LOCAL REMOTE     a file to the phone (mode 0755)
    python tools/willow.py pull REMOTE LOCAL     a file from the phone
    python tools/willow.py dmesg                 the kernel's message buffer
    python tools/willow.py screenshot [OUT.png]  what the panel shows (default out/screen.png)
    python tools/willow.py note [TEXT]          tell the user what is being done (Settings > HackiOS Willow, and on the screen)
    python tools/willow.py ping                  is it there?

The phone is 169.254.20.20 port 2323 (WILLOW=host[:port] says otherwise). Windows gives its end of the
cable an address of 169.254/16 by itself, a minute or so after the adapter appears.
"""
import os
import socket
import sys

END = b"\x1e"


def target():
    spec = os.environ.get("WILLOW", "169.254.20.20:2323")
    host, _, port = spec.partition(":")
    return host, int(port or 2323)


_local = []


def local_address(fresh=False):
    """
    The PC's own address on the phone's adapter, or None. Other adapters have 169.254/16 too (Tailscale,
    VirtualBox, a cable without DHCP), and Windows sends to 169.254.20.20 by whichever of them it likes;
    bound to this address, a socket goes out by the phone's adapter (Windows' strong host model).
    """
    if not _local:
        address = os.environ.get("WILLOW_LOCAL")
        cache = os.path.join(os.environ.get("TEMP", "."), "willow-local-address.txt")
        if address is None and not fresh and os.path.isfile(cache):
            address = open(cache).read().strip() or None
            if address:
                _local.append(address)
                return address
        if address is None and os.name == "nt":
            import subprocess
            try:
                address = subprocess.run(
                    ["powershell", "-NoProfile", "-Command",
                     "Get-NetAdapter | Where-Object { $_.InterfaceDescription -match 'HackiOS|NCM' -and "
                     "$_.Status -eq 'Up' } | Get-NetIPAddress -AddressFamily IPv4 -ErrorAction SilentlyContinue "
                     # the 169.254 one first: with the PC's connection shared over the cable (ICS) the adapter
                     # has 192.168.137.1 as well, and the phone answers 169.254.20.20 only from 169.254/16
                     "| Sort-Object { -not $_.IPAddress.StartsWith('169.254.') } "
                     "| Select-Object -First 1 -ExpandProperty IPAddress"],
                    capture_output=True, text=True, timeout=20).stdout.strip() or None
            except (OSError, subprocess.SubprocessError):
                address = None
            if address:
                with open(cache, "w") as f:
                    f.write(address)
        _local.append(address)
    return _local[0]


LAST = os.path.join(os.environ.get("TEMP", "."), "willow-last-phone.txt")


def connect(timeout):
    """By the address remembered from last time; if that fails, Windows is asked again (it changes per plug-in)."""
    # the phone where it answered last time (its DHCP address, when the PC shares its connection), first
    if not os.environ.get("WILLOW") and not os.environ.get("WILLOW_LOCAL") and os.path.isfile(LAST):
        try:
            host, local = open(LAST).read().split()
            return socket.create_connection((host, target()[1]), timeout=min(timeout, 3), source_address=(local, 0))
        except (OSError, ValueError):
            pass
    for fresh in (False, True):
        if fresh:
            _local.clear()
        local = local_address(fresh)
        try:
            return socket.create_connection(target(), timeout=timeout, source_address=(local, 0) if local else None)
        except OSError:
            if os.environ.get("WILLOW_LOCAL") or os.environ.get("WILLOW"):
                raise
            if fresh:
                found = by_dhcp(timeout)
                if found:
                    return found
                raise


PHONE_MAC = "02-48-69-4F-53-02"     # en0 of the phone (bsd/dev/redwood_net.c)


def by_dhcp(timeout):
    """
    With the PC's connection shared over the cable (ICS, 192.168.137.1) the phone takes an address by DHCP
    (com.willow.usbnet) and configd drops 169.254.20.20: the phone is wherever Windows' neighbour table
    has its adapter's MAC, reached from the PC's address on the same /24.
    """
    if os.name != "nt":
        return None
    import subprocess
    try:
        out = subprocess.run(
            ["powershell", "-NoProfile", "-Command",
             "$a = Get-NetAdapter | Where-Object { $_.InterfaceDescription -match 'HackiOS|NCM' -and $_.Status -eq 'Up' }; "
             "if ($a) { (Get-NetNeighbor -InterfaceIndex $a.ifIndex -AddressFamily IPv4 -ErrorAction SilentlyContinue "
             "| Where-Object { $_.LinkLayerAddress -eq '" + PHONE_MAC + "' } | Select-Object -ExpandProperty IPAddress) -join ' '; "
             "'|'; (Get-NetIPAddress -InterfaceIndex $a.ifIndex -AddressFamily IPv4 -ErrorAction SilentlyContinue "
             "| Select-Object -ExpandProperty IPAddress) -join ' ' }"],
            capture_output=True, text=True, timeout=20).stdout
    except (OSError, subprocess.SubprocessError):
        return None
    phones, _, locals_ = " ".join(out.split()).partition("|")
    port = target()[1]
    for host in ["192.168.137.20"] + phones.split():         # (rcon's second address, where the radio is en0)
        for local in locals_.split():
            if host.rsplit(".", 1)[0] != local.rsplit(".", 1)[0]:
                continue
            try:
                sock = socket.create_connection((host, port), timeout=timeout, source_address=(local, 0))
            except OSError:
                continue
            with open(LAST, "w") as f:
                f.write(host + " " + local)
            return sock
    return None


class Phone:
    def __init__(self, timeout=10):
        self.sock = connect(timeout)
        self.sock.settimeout(None)
        self.buf = b""
        self.answer()               # the greeting

    def _fill(self):
        data = self.sock.recv(65536)
        if not data:
            raise ConnectionError("the phone closed the connection")
        self.buf += data

    def answer(self, echo=None):
        """Everything up to the end line; returns (output, status). With echo, output is written as it comes."""
        out = b""
        while True:
            i = self.buf.find(END)
            if i >= 0:
                j = self.buf.find(b"\n", i)
                if j >= 0:
                    chunk, status = self.buf[:i], int(self.buf[i + 1:j] or b"0")
                    self.buf = self.buf[j + 1:]
                    out += chunk
                    if echo:
                        echo.write(chunk)
                        echo.flush()
                    return out, status
            else:
                # what cannot be the start of an end line can go out now
                if echo and self.buf:
                    echo.write(self.buf)
                    echo.flush()
                    out += self.buf
                    self.buf = b""
            self._fill()

    def run(self, line, echo=None):
        self.sock.sendall(line.encode() + b"\n")
        return self.answer(echo)

    def push(self, local, remote):
        data = open(local, "rb").read()
        self.sock.sendall(f'put "{remote}" {len(data)}\n'.encode() + data)
        return self.answer()

    def screenshot(self, local):
        """rcon's "screen" (kern.redwood.screen): "RWSC", width, height, bytes a row, then 32-bit pixels; as PNG."""
        import struct
        import zlib
        self.sock.sendall(b"screen\n")
        data = self._sized()
        magic, width, height, row = struct.unpack_from("<4I", data)
        if magic != 0x43535752:
            raise ValueError("not a screen (%#x)" % magic)
        pixels = data[16:]
        raw = bytearray()
        for y in range(height):
            line = pixels[y * row:y * row + 4 * width]
            rgb = bytearray(3 * width)
            rgb[0::3] = line[2::4]          # the panel's words are B, G, R, x in memory
            rgb[1::3] = line[1::4]
            rgb[2::3] = line[0::4]
            raw += b"\0" + rgb

        def chunk(kind, body):
            return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xffffffff)

        with open(local, "wb") as f:
            f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)) +
                    chunk(b"IDAT", zlib.compress(bytes(raw), 6)) + chunk(b"IEND", b""))
        return width, height

    def _sized(self):
        """A "size N" line, N bytes, then the end line (get, screen)."""
        while b"\n" not in self.buf:
            self._fill()
        head, self.buf = self.buf.split(b"\n", 1)
        size = int(head.split()[1])
        if size < 0:
            self.answer()
            raise FileNotFoundError(head.decode(errors="replace"))
        while len(self.buf) < size:
            self._fill()
        data, self.buf = self.buf[:size], self.buf[size:]
        self.answer()
        return data

    def pull(self, remote, local):
        self.sock.sendall(f'get "{remote}"\n'.encode())
        while b"\n" not in self.buf:
            self._fill()
        head, self.buf = self.buf.split(b"\n", 1)
        size = int(head.split()[1])
        if size < 0:
            self.answer()
            raise FileNotFoundError(head.decode(errors="replace"))
        while len(self.buf) < size:
            self._fill()
        data, self.buf = self.buf[:size], self.buf[size:]
        with open(local, "wb") as f:
            f.write(data)
        self.answer()
        return size


def main(argv):
    out = sys.stdout.buffer
    if len(argv) > 1 and argv[1] == "ping":
        try:
            phone = Phone(timeout=3)
            print("the phone answers at %s:%d" % phone.sock.getpeername()[:2])
            return 0
        except OSError as e:
            local = local_address()
            print("no answer at %s:%d (%s); %s" % (target() + (e,) + (
                "from %s, the phone's adapter" % local if local else
                "the phone's adapter has no address (not plugged in, or Windows still waits for DHCP)",)))
            return 1
    phone = Phone()
    if len(argv) > 1 and argv[1] == "run":
        _, status = phone.run(" ".join(f'"{a}"' if " " in a else a for a in argv[2:]), echo=out)
        return status
    if len(argv) > 1 and argv[1] == "note":
        text = " ".join(argv[2:]).replace('"', "'")
        _, status = phone.run("/redwood/bin/willowd note" + (f' "{text}"' if text else ""), echo=out)
        return status
    if len(argv) > 1 and argv[1] == "dmesg":
        _, status = phone.run("dmesg", echo=out)
        return status
    if len(argv) == 4 and argv[1] == "push":
        text, status = phone.push(argv[2], argv[3])
        out.write(text)
        return status
    if len(argv) in (2, 3) and argv[1] == "screenshot":
        local = argv[2] if len(argv) == 3 else os.path.join(os.path.dirname(__file__), "..", "out", "screen.png")
        width, height = phone.screenshot(local)
        print(f"{local}: {width} x {height}")
        return 0
    if len(argv) == 4 and argv[1] == "pull":
        size = phone.pull(argv[2], argv[3])
        print(f"{argv[2]} -> {argv[3]}: {size} bytes")
        return 0
    if len(argv) > 1:
        print(__doc__)
        return 2
    print("willow console (exit to leave)")
    while True:
        try:
            line = input("willow# ")
        except EOFError:
            break
        if line.strip() == "exit":
            break
        _, status = phone.run(line, echo=out)
        if status:
            print(f"[{status}]")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
