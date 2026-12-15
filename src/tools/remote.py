#!/usr/bin/env python3
"""Call functions on the live HS6621CG over SWD.

A 88-byte stub in SRAM performs the call; the debugger patches its arguments
and reads the return value back.  The stock firmware stays resident, so its
already-initialised LCD panel and flash controllers can simply be used.

Known entry points on this device (CK865_E1 v002.03):
    0x0042BEC4  lcd_set_window(x0, y0, x1, y1)
    0x0042BF30  lcd_send(ctrl, line, mode, cmd, buf, len)   ctrl = 0x55000000
    0x00109998  flash_read(ctrl, line, addr, buf, len)      ctrl = 0x53000000
    0x001091D0  flash_jedec_id(ctrl, line)
"""
import os
import struct
import time

import pylink

# Which probe.  Unset means "the one that is plugged in", which is the
# normal case; set JLINK_SN if you have more than one attached.
_sn = os.environ.get("JLINK_SN")
SN = int(_sn) if _sn else None

STUB_ADDR = 0x20000900
BUF_ADDR = 0x20001000
SP_VAL = 0x2000C000
RET_ADDR = 0x200007F4
DONE_ADDR = 0x200007F0
DONE_MAGIC = 0xD09E0002

P_A0, P_A1, P_A2, P_A3, P_S0, P_S1, P_FN, P_RET, P_DONE, P_MAGIC = (
    0x30, 0x34, 0x38, 0x3C, 0x40, 0x44, 0x48, 0x4C, 0x50, 0x54)

LCD_CTRL = 0x55000000
EXT_FLASH_CTRL = 0x53000000
INT_FLASH_CTRL = 0x51000000

LCD_SET_WINDOW = 0x0042BEC4
LCD_SEND = 0x0042BF30
FLASH_READ = 0x00109998          # quad 0x6B   (ctrl, line, addr, buf, len)
FLASH_READ_03 = 0x0010982C       # plain 0x03  (ctrl, line, addr, buf, len)
FLASH_JEDEC = 0x001091D0         # (ctrl, line) -> jedec id
FLASH_ERASE_4K = 0x001092F0      # (ctrl, line, addr)
FLASH_ERASE_64K = 0x00109352     # (ctrl, line, addr)
FLASH_PAGE_PROGRAM = 0x001094BC  # (ctrl, line, addr, buf, len) len<=256, no page cross
FLASH_WRITE = 0x0010955C         # (ctrl, line, addr, buf, len) len % 4 == 0

HERE = os.path.dirname(os.path.abspath(__file__))
STUB_BIN = os.path.join(HERE, "..", "stub", "call_stub.bin")


class Remote:
    def __init__(self, speed=8000, mask_irq=True):
        self.speed = speed
        # The LCD path blocks on a DMA completion that is signalled from an
        # interrupt, so calls into it must run with interrupts enabled.
        self.mask_irq = mask_irq
        self.jl = None
        self.ridx = {}

    def __enter__(self):
        self.connect()
        return self

    def __exit__(self, *a):
        self.close()

    def connect(self):
        self.close()
        jl = pylink.JLink()
        jl.open(serial_no=SN)
        jl.set_tif(pylink.enums.JLinkInterfaces.SWD)
        jl.connect("Cortex-M0", speed=self.speed)
        jl.halt()
        self.jl = jl
        self.ridx = {}
        for i in jl.register_list():
            n = jl.register_name(i).upper()
            self.ridx[n] = i
            if "(" in n:
                self.ridx[n.split("(")[1].rstrip(")")] = i
        self.install()

    def close(self):
        if self.jl is not None:
            try:
                self.jl.close()
            except Exception:
                pass
            self.jl = None

    def install(self):
        code = bytearray(open(STUB_BIN, "rb").read())
        if not self.mask_irq:
            code[0:2] = bytes((0x00, 0xBF))    # cpsid i -> nop
        self.jl.memory_write8(STUB_ADDR, list(code))
        self.jl.memory_write32(STUB_ADDR + P_RET, [RET_ADDR])
        self.jl.memory_write32(STUB_ADDR + P_DONE, [DONE_ADDR])
        self.jl.memory_write32(STUB_ADDR + P_MAGIC, [DONE_MAGIC])

    # --- primitives -----------------------------------------------------
    def write(self, addr, data):
        if len(data) % 4:
            data = data + b"\x00" * (4 - len(data) % 4)
        words = struct.unpack("<%dI" % (len(data) // 4), data)
        self.jl.memory_write32(addr, list(words))

    def read(self, addr, n):
        words = self.jl.memory_read32(addr, (n + 3) // 4)
        return struct.pack("<%dI" % len(words), *words)[:n]

    def call(self, fn, a0=0, a1=0, a2=0, a3=0, s0=0, s1=0, timeout=3.0):
        jl = self.jl
        if not jl.halted():
            jl.halt()        # pylink's halt() sleeps a whole second: avoid it
        jl.memory_write32(STUB_ADDR + P_A0,
                          [a0 & 0xFFFFFFFF, a1 & 0xFFFFFFFF,
                           a2 & 0xFFFFFFFF, a3 & 0xFFFFFFFF,
                           s0 & 0xFFFFFFFF, s1 & 0xFFFFFFFF,
                           fn | 1])
        jl.register_write(self.ridx["SP"], SP_VAL)
        jl.register_write(self.ridx["PC"], STUB_ADDR | 1)
        jl.register_write(self.ridx["XPSR"], 0x01000000)
        jl.restart()
        t0 = time.time()
        while time.time() - t0 < timeout:
            if jl.halted():
                break
            time.sleep(0.002)
        else:
            raise RuntimeError("call to 0x%08X did not return" % fn)
        if jl.memory_read32(DONE_ADDR, 1)[0] != DONE_MAGIC:
            raise RuntimeError("call to 0x%08X aborted (reset?)" % fn)
        return jl.memory_read32(RET_ADDR, 1)[0]

    # --- convenience ----------------------------------------------------
    def lcd_window(self, x0, y0, x1, y1):
        self.call(LCD_SET_WINDOW, x0, y0, x1, y1)

    def lcd_blit(self, data, mode=0, buf=BUF_ADDR):
        """mode: 0 = one shot, 1 = first, 2 = middle, 3 = last."""
        self.write(buf, data)
        self.call(LCD_SEND, LCD_CTRL, 0, mode, 0x2C, buf, len(data))

    def flash_jedec(self, ctrl=EXT_FLASH_CTRL):
        return self.call(FLASH_JEDEC, ctrl, 0)

    def flash_read(self, addr, n, ctrl=EXT_FLASH_CTRL, buf=BUF_ADDR):
        """Read through the ROM driver, bypassing the cached XIP window.

        The internal controller runs the flash in dual mode and the external
        one in quad mode, so the read command has to match: a 0x6B quad read
        against the internal controller just returns garbage (0x22 ...).
        """
        fn = FLASH_READ if ctrl == EXT_FLASH_CTRL else FLASH_READ_03
        self.call(fn, ctrl, 0, addr, buf, n, timeout=10.0)
        return self.read(buf, n)

    def flash_erase_4k(self, addr, ctrl=EXT_FLASH_CTRL):
        self.call(FLASH_ERASE_4K, ctrl, 0, addr, timeout=10.0)

    def flash_erase_64k(self, addr, ctrl=EXT_FLASH_CTRL):
        self.call(FLASH_ERASE_64K, ctrl, 0, addr, timeout=20.0)

    def flash_program(self, addr, data, ctrl=EXT_FLASH_CTRL, buf=BUF_ADDR):
        """Program within one 256-byte page."""
        assert (addr & 0xFF) + len(data) <= 0x100, "page crossing"
        self.write(buf, data)
        self.call(FLASH_PAGE_PROGRAM, ctrl, 0, addr, buf, len(data),
                  timeout=10.0)

    def flash_write(self, addr, data, ctrl=EXT_FLASH_CTRL, buf=BUF_ADDR):
        """Multi-page write; length must be a multiple of 4."""
        assert len(data) % 4 == 0, "length must be 4-byte aligned"
        self.write(buf, data)
        self.call(FLASH_WRITE, ctrl, 0, addr, buf, len(data), timeout=30.0)
