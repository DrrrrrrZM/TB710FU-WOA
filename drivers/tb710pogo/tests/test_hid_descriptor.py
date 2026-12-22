#!/usr/bin/env python3
"""Static checks for the tb710pogo HID descriptor and KMDF/VHF source contract.

This is a host-side test only.  It does not load the driver or prove anything
about the target tablet.
"""
from __future__ import annotations

import math
import pathlib
import re
import sys

HERE = pathlib.Path(__file__).resolve().parent
DRV = HERE.parent
POGO_C = DRV / "pogo.c"
INF = DRV / "tb710pogo.inf"
BUILD = DRV / "build.sh"


def fail(msg: str) -> None:
    print("FAIL:", msg)
    raise SystemExit(1)


def check(cond: bool, msg: str) -> None:
    if not cond:
        fail(msg)
    print("PASS:", msg)


def extract_descriptor(src: str) -> list[int]:
    defs: dict[str, int] = {}
    for name, value in re.findall(
        r"^\s*#define\s+(POGO_REPORT_ID_[A-Z0-9_]+)\s+(\d+)u?",
        src,
        re.MULTILINE,
    ):
        defs[name] = int(value)
    m = re.search(
        r"static\s+const\s+UCHAR\s+g_HidReportDesc\[\]\s*=\s*\{(.*?)\n\};",
        src,
        re.DOTALL,
    )
    if not m:
        fail("g_HidReportDesc initializer not found")
    body = re.sub(r"/\*.*?\*/", "", m.group(1), flags=re.DOTALL)
    body = re.sub(r"//[^\n]*", "", body)
    out: list[int] = []
    for token in body.replace("\n", " ").split(","):
        t = token.strip()
        if not t:
            continue
        if t in defs:
            out.append(defs[t])
        else:
            try:
                out.append(int(t, 0))
            except ValueError:
                fail(f"unexpanded descriptor token: {t!r}")
    return out


class DescParser:
    def __init__(self, data: list[int]):
        self.data = data
        self.pos = 0
        self.global_state = {
            "page": 0,
            "size": 0,
            "count": 0,
            "id": 0,
            "lmin": 0,
            "lmax": 0,
            "pmin": 0,
            "pmax": 0,
            "unit": 0,
            "unit_exp": 0,
        }
        self.stack: list[dict[str, int]] = []
        self.usages: list[int] = []
        self.umin: int | None = None
        self.umax: int | None = None
        self.collections: list[tuple[int, int]] = []
        self.stack_collections: list[tuple[int, int] | None] = []
        self.reports: dict[tuple[str, int], int] = {}
        self.fields: list[tuple[int, int, int, int, int, bool]] = []
        self.geometry: list[dict[str, int | str | bool]] = []
        # (tlc_index, kind, report_id, usage_page, usage, is_data)

    def current_tlc(self) -> int:
        for c in reversed(self.stack_collections):
            if c is not None:
                return self.collections.index(c)
        return -1

    def parse(self) -> None:
        d = self.data
        while self.pos < len(d):
            prefix = d[self.pos]
            self.pos += 1
            if prefix == 0xFE:
                if self.pos + 2 > len(d):
                    fail("long item truncated")
                size = d[self.pos]
                self.pos += 2 + size
                continue
            size = 4 if (prefix & 3) == 3 else (prefix & 3)
            kind = (prefix >> 2) & 3
            tag = prefix >> 4
            if self.pos + size > len(d):
                fail("item value truncated")
            value = sum(d[self.pos + i] << (8 * i) for i in range(size))
            self.pos += size
            if kind == 1:
                self._global(tag, value, size)
            elif kind == 2:
                self._local(tag, value, size)
            elif kind == 0:
                self._main(tag, value, size)
                self.usages = []
                self.umin = self.umax = None
            else:
                fail(f"reserved HID item kind {kind}")
        if self.stack_collections:
            fail("unbalanced HID collections")
        if self.stack:
            fail("unbalanced HID global push/pop stack")
        if not self.reports:
            fail("descriptor contains no reports")

    def _global(self, tag: int, value: int, size: int) -> None:
        g = self.global_state
        if tag == 0:
            g["page"] = value
        elif tag == 1:
            g["lmin"] = value
        elif tag == 2:
            g["lmax"] = value
        elif tag == 3:
            g["pmin"] = value
        elif tag == 4:
            g["pmax"] = value
        elif tag == 5:
            nib = value & 0xF
            g["unit_exp"] = nib - 16 if nib >= 8 else nib
        elif tag == 6:
            g["unit"] = value
        elif tag == 7:
            g["size"] = value
        elif tag == 8:
            if not (1 <= value <= 255):
                fail("invalid Report ID")
            g["id"] = value
        elif tag == 9:
            g["count"] = value
        elif tag == 10:
            self.stack.append(g.copy())
        elif tag == 11:
            if not self.stack:
                fail("HID pop without push")
            self.global_state = self.stack.pop()
        # Physical/logical bounds, units, exponents: not needed for shape checks.

    def _local(self, tag: int, value: int, size: int) -> None:
        if tag == 0:
            self.usages.append(value)
        elif tag == 1:
            self.umin = value
        elif tag == 2:
            self.umax = value

    def _usage_values(self) -> list[int]:
        vals = list(self.usages)
        if self.umin is not None and self.umax is not None:
            if self.umax >= self.umin and self.umax - self.umin <= 512:
                vals.extend(range(self.umin, self.umax + 1))
        return vals

    def _main(self, tag: int, value: int, size: int) -> None:
        g = self.global_state
        if tag == 10:  # Collection
            top = None
            if size == 1 and value == 1 and not any(self.stack_collections):
                usages = self._usage_values()
                if len(usages) != 1:
                    fail("top-level collection must have one usage")
                top = (g["page"], usages[0])
                self.collections.append(top)
            self.stack_collections.append(top)
            return
        if tag == 12:  # End Collection
            if not self.stack_collections:
                fail("End Collection without collection")
            self.stack_collections.pop()
            return
        if tag not in (8, 9, 11):
            return
        kind = {8: "input", 9: "output", 11: "feature"}[tag]
        if g["size"] == 0 or g["count"] == 0:
            fail(f"{kind} report has zero size/count")
        key = (kind, g["id"])
        self.reports[key] = self.reports.get(key, 0) + g["size"] * g["count"]
        tlc = self.current_tlc()
        if tlc < 0:
            fail("report item outside top-level collection")
        # HID Input/Output/Feature item bit0: 0 = Data, 1 = Constant.
        is_data = (value & 0x1) == 0
        page = g["page"]
        for u in self._usage_values():
            self.fields.append((tlc, kind, g["id"], page, u, is_data))
            self.geometry.append({
                "tlc": tlc, "kind": kind, "id": g["id"], "page": page,
                "usage": u, "is_data": is_data,
                "lmin": g["lmin"], "lmax": g["lmax"],
                "pmin": g["pmin"], "pmax": g["pmax"],
                "unit": g["unit"], "unit_exp": g["unit_exp"],
            })


def report_bytes(bits: int, rid: int) -> int:
    return math.ceil(bits / 8) + (1 if rid else 0)


def main() -> int:
    src = POGO_C.read_text(encoding="utf-8")
    keys_src = (DRV / "pogo_keys.h").read_text(encoding="utf-8")
    inf = INF.read_text(encoding="utf-8")
    build = BUILD.read_text(encoding="utf-8")

    # Report ID macros moved to pogo_keys.h so the host F-row tests share them.
    desc = extract_descriptor(src + "\n" + keys_src)
    p = DescParser(desc)
    p.parse()
    check(len(desc) == 546, f"v1.0.0.17 PTP report descriptor is 546 bytes (was 491; +48 finger +7 scan)")
    check(p.collections == [(1, 6), (0x0C, 1), (0x0D, 5), (0x0D, 0x0E)],
          f"top-level collections are Keyboard, Consumer, Touch Pad, Configuration: {p.collections}")

    # v1.0.0.17: only physical dimensions/units were added.  Logical maxima,
    # report IDs/sizes, Feature reports and Button layout must stay untouched.
    def geo(kind, rid, page, usage):
        return [g for g in p.geometry
                if g["tlc"] == 2 and g["kind"] == kind and g["id"] == rid and
                g["page"] == page and g["usage"] == usage and g["is_data"]]

    xs = geo("input", 3, 0x01, 0x30)
    ys = geo("input", 3, 0x01, 0x31)
    st = geo("input", 3, 0x0D, 0x56)
    check(len(xs) == 4 and len(ys) == 4,
          f"four finger blocks each expose X and Y (got {len(xs)} X/{len(ys)} Y)")
    for i, g in enumerate(xs):
        check(g["lmin"] == 0 and g["lmax"] == 3211 and
              g["pmin"] == 0 and g["pmax"] == 870 and
              g["unit_exp"] == -2 and g["unit"] == 0x11,
              f"finger {i} X: logical 0..3211 unchanged; phys 0..870; Unit 0x11 cm; exponent -2 (0.1mm -> 87.0mm)")
    for i, g in enumerate(ys):
        check(g["lmin"] == 0 and g["lmax"] == 1879 and
              g["pmin"] == 0 and g["pmax"] == 490 and
              g["unit_exp"] == -2 and g["unit"] == 0x11,
              f"finger {i} Y: logical 0..1879 unchanged; phys 0..490; Unit 0x11 cm; exponent -2 (0.1mm -> 49.0mm)")
    check(len(st) == 1 and st[0]["lmin"] == 0 and st[0]["lmax"] == 65535 and
          st[0]["pmin"] == 0 and st[0]["pmax"] == 65535 and
          st[0]["unit_exp"] == -4 and st[0]["unit"] == 0x1001,
          "ScanTime keeps logical 0..65535/unit exponent -4 and adds phys 0..65535")

    expected = {
        ("input", 1): (9, 64, 1),
        ("output", 1): (2, 8, 1),
        ("input", 2): (5, 32, 2),
        ("input", 3): (29, 224, 3),
        ("feature", 4): (2, 8, 4),
        ("feature", 5): (3, 16, 5),
        ("feature", 6): (2, 8, 6),
        ("feature", 7): (257, 2048, 7),
    }
    for key, (want_bytes, want_bits, rid) in expected.items():
        bits = p.reports.get(key, 0)
        got_bytes = report_bytes(bits, rid) if bits else 0
        check(got_bytes == want_bytes and bits == want_bits,
              f"{key} report is {want_bytes} bytes ({want_bits} bits), got {got_bytes} bytes ({bits} bits)")

    key_fields = set(p.fields)

    def has(tlc: int, kind: str, rid: int, page: int, usage: int) -> bool:
        return any(f[0] == tlc and f[1] == kind and f[2] == rid and
                   f[3] == page and f[4] == usage and f[5]
                   for f in key_fields)

    for usage, label in [
        (0x47, "Confidence"), (0x42, "Tip Switch"), (0x51, "Contact Identifier"),
        (0x56, "Scan Time"), (0x54, "Contact Count"), (0x55, "Contact Count Maximum"),
        (0x59, "Pad Type"),
    ]:
        check(has(2, "input" if usage not in (0x55, 0x59) else "feature", 3 if usage not in (0x55, 0x59) else 5,
                  0x0D, usage), f"Touch Pad exposes {label} usage 0x{usage:02X}")
    check(has(2, "input", 3, 0x01, 0x30) and has(2, "input", 3, 0x01, 0x31),
          "Touch Pad exposes Generic Desktop X/Y")
    check(has(2, "input", 3, 0x09, 0x01) and has(2, "input", 3, 0x09, 0x02),
          "Touch Pad exposes Button 1 and Button 2")
    check(has(3, "feature", 4, 0x0D, 0x52), "Configuration exposes Input Mode (0x52)")
    check(has(3, "feature", 6, 0x0D, 0x57) and has(3, "feature", 6, 0x0D, 0x58),
          "Configuration exposes Button/Surface Switch")
    check(has(2, "feature", 7, 0xFF00, 0xC5),
          "Touch Pad exposes PTPHQA certification feature 0xFF00/0xC5")

    # Source contract: root KMDF + VHF, not HIDClass minidriver/ACPI.
    for token in ("WdfDriverCreate", "VhfCreate", "VhfStart", "VhfReadReportSubmit",
                  "EvtVhfReadyForNextReadReport", "VhfDelete", "POGO_LOG"):
        check(token in src, f"pogo.c uses {token}")
    check("PogoLogPrintf" in (DRV / "pogo_log.c").read_text(encoding="utf-8"),
          "pogo_log.c implements PogoLogPrintf")
    check("HidRegisterMinidriver" not in src and "HID_MINIDRIVER_REGISTRATION" not in src,
          "no HID minidriver registration remains in pogo.c")
    check("ACPI\\TB7100A0" not in src and "ACPI\\TB7100A0" not in inf,
          "new driver/INF have no ACPI\\TB7100A0 binding")
    check("ROOT\\TB710POGO" in inf and "LowerFilters" in inf and '"vhf"' in inf,
          "INF binds ROOT\\TB710POGO with LowerFilters=vhf")
    check("KmdfLibraryVersion = 1.15" in inf, "INF declares KMDF 1.15")
    for lib in ("wdfdriverentry.lib", "wdfldr.lib", "vhfkm.lib", "bufferoverflowfastfailk.lib",
                "libcntpr.lib"):
        check(lib in build, f"build.sh links {lib}")

    # Avoid an accidental dependency on the old GT/ACPI-only WDM header.
    for fn in ("pogo_hw.c", "pogo_hw.h", "pogo_proto.c", "pogo_proto.h", "pogo.c"):
        t = (DRV / fn).read_text(encoding="utf-8")
        check("wdm_arm64.h" not in t, f"{fn} does not include the old freestanding WDM header")

    print(f"ALL HID/VHF SOURCE CONTRACT CHECKS PASSED ({len(desc)} descriptor bytes)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
