#!/usr/bin/env python3
"""Erase, program and verify the HS6621CG's flashes over SWD.

Everything goes through the mask-ROM driver, called from a RAM stub, so no
vendor tooling is needed.  The target's watchdog resets the chip every ~10 s
while the core is halted; the driver reconnects and carries on.

  python flasher.py read  int 0x3000 0x57038 app.bin
  python flasher.py write int 0x3000 myfw.bin
  python flasher.py erase int 0x60000 0x1000
  python flasher.py verify int 0x3000 app.bin

The XIP window is cached, so verification always reads through the ROM
routine, never through 0x00400000 / 0x00800000.
"""
import argparse
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import remote  # noqa: E402

SECTOR = 0x1000
PAGE = 0x100              # the ROM's page-program routine never crosses a page
CHUNK = 0x1000            # bytes per read call
CTRLS = {"int": remote.INT_FLASH_CTRL, "ext": remote.EXT_FLASH_CTRL}


class Flasher:
    def __init__(self, which="int", speed=8000):
        self.ctrl = CTRLS[which]
        self.which = which
        self.speed = speed
        self.r = None
        self.reconnects = 0
        self.connect()

    def connect(self):
        if self.r is not None:
            try:
                self.r.close()
            except Exception:
                pass
        self.r = remote.Remote(speed=self.speed, mask_irq=False)
        self.r.connect()
        jid = self.r.flash_jedec(ctrl=self.ctrl)
        if jid in (0, 0xFFFFFF):
            raise RuntimeError(
                "%s flash controller is not up (jedec=0x%06X) -- the device "
                "is powered down" % (self.which, jid))
        self.jedec = jid

    def _retry(self, name, *a, **kw):
        """Call Remote.<name>; resolve it fresh each time, because a
        reconnect replaces self.r and a bound method would keep the old
        (now closed) object."""
        for attempt in range(8):
            try:
                return getattr(self.r, name)(*a, **kw)
            except Exception as e:
                self.reconnects += 1
                if attempt == 7:
                    raise
                print("    reconnect (%s)" % e, file=sys.stderr)
                time.sleep(0.2)
                try:
                    self.connect()
                except Exception as e2:
                    print("    connect: %s" % e2, file=sys.stderr)
                    time.sleep(0.5)

    # --- operations ----------------------------------------------------
    def read(self, addr, size):
        out = bytearray()
        while len(out) < size:
            n = min(CHUNK, size - len(out))
            out += self._retry("flash_read", addr + len(out), n,
                               ctrl=self.ctrl)
        return bytes(out)

    def erase(self, addr, size):
        if addr % SECTOR or size % SECTOR:
            raise SystemExit("erase must be 4 KB aligned")
        for a in range(addr, addr + size, SECTOR):
            self._retry("flash_erase_4k", a, ctrl=self.ctrl)

    def write(self, addr, data, verify=True):
        if addr % SECTOR:
            raise SystemExit("write must start on a 4 KB boundary")
        pad = (-len(data)) % 4
        data = data + b"\xff" * pad
        esize = (len(data) + SECTOR - 1) // SECTOR * SECTOR
        print("  erasing 0x%X bytes at 0x%06X" % (esize, addr))
        self.erase(addr, esize)
        print("  programming 0x%X bytes" % len(data))
        t0 = time.time()
        # Page program only: the ROM's multi-page helper at 0x0010955C hangs
        # when called from the stub, the single-page one at 0x001094BC does not.
        for off in range(0, len(data), PAGE):
            chunk = data[off:off + PAGE]
            if chunk.count(0xFF) == len(chunk):
                continue                     # already erased
            self._retry("flash_program", addr + off, chunk, ctrl=self.ctrl)
            if off and off % 0x10000 == 0:
                print("    0x%06X  (%.1f KB/s)"
                      % (off, off / 1024 / max(time.time() - t0, 1e-6)))
        if verify:
            print("  verifying")
            back = self.read(addr, len(data))
            if back != data:
                bad = [i for i in range(len(data)) if back[i] != data[i]]
                raise SystemExit("VERIFY FAILED: %d byte(s), first at 0x%06X"
                                 % (len(bad), addr + bad[0]))
            print("  verified OK")

    def close(self):
        try:
            self.r.close()
        except Exception:
            pass


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("op", choices=["read", "write", "erase", "verify", "id"])
    ap.add_argument("which", choices=["int", "ext"])
    ap.add_argument("addr", nargs="?", type=lambda s: int(s, 0))
    ap.add_argument("arg", nargs="?")
    ap.add_argument("out", nargs="?")
    ap.add_argument("--speed", type=int, default=8000)
    ap.add_argument("--no-verify", action="store_true")
    a = ap.parse_args()

    f = Flasher(a.which, speed=a.speed)
    print("%s flash, jedec = 0x%06X" % (a.which, f.jedec))
    try:
        if a.op == "id":
            return
        if a.op == "read":
            size = int(a.arg, 0)
            data = f.read(a.addr, size)
            open(a.out, "wb").write(data)
            print("read 0x%X bytes -> %s" % (len(data), a.out))
        elif a.op == "erase":
            f.erase(a.addr, int(a.arg, 0))
            print("erased 0x%X at 0x%06X" % (int(a.arg, 0), a.addr))
        elif a.op == "write":
            data = open(a.arg, "rb").read()
            f.write(a.addr, data, verify=not a.no_verify)
            print("wrote %s (0x%X bytes) at 0x%06X" % (a.arg, len(data),
                                                       a.addr))
        elif a.op == "verify":
            data = open(a.arg, "rb").read()
            back = f.read(a.addr, len(data))
            if back == data:
                print("verify OK (0x%X bytes)" % len(data))
            else:
                bad = [i for i in range(len(data)) if back[i] != data[i]]
                print("VERIFY FAILED: %d byte(s), first at 0x%06X"
                      % (len(bad), a.addr + bad[0]))
                sys.exit(1)
    finally:
        print("(%d reconnect(s))" % f.reconnects)
        f.close()


if __name__ == "__main__":
    main()
