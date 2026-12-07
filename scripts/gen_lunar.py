#!/usr/bin/env python3
"""Generate offline 2026..2099 compact lunar calendar table from Hong Kong Observatory files.

Reads build-sim/hko-calendar-source/T{2026..2099}e.txt (downloaded by scripts/gen_holidays.py),
encodes each lunar year 2026..2099 into one uint32_t (leap month, 12/13 month lengths, and
Chinese New Year day-of-year), verifies EVERY SINGLE DAY of 2026-01-01..2099-12-31 against
the HKO tables, and writes components/dash_model/dash_lunar_dates.inc (~300 bytes in ROM).
"""
import datetime as dt
import pathlib
import re

ROOT = pathlib.Path(__file__).resolve().parents[1]
SRC_DIR = ROOT / "build-sim/hko-calendar-source"
OUT = ROOT / "components/dash_model/dash_lunar_dates.inc"


def parse_all_days():
    """Return ordered list of (date, lunar_month, lunar_day, is_leap) for 2026..2099."""
    days = []
    # 2026-01-01 is 2025 11th lunar month day 13 (non-leap)
    month, leap = 11, False
    for year in range(2026, 2100):
        path = SRC_DIR / f"T{year}e.txt"
        text = path.read_text(encoding="utf-8-sig")
        for line in text.splitlines():
            m = re.match(
                r"^(\d{4}/\d{1,2}/\d{1,2})\s{2,}(.+?)\s{2,}(Monday|Tuesday|Wednesday|Thursday|Friday|Saturday|Sunday)",
                line,
            )
            if not m:
                continue
            d = dt.date(*map(int, m[1].split("/")))
            if d.year != year:
                raise ValueError(f"unexpected year in {path}: {d}")
            lunar = m[2].strip()
            if mm := re.search(r"(\d+)(?:st|nd|rd|th) Lunar Month", lunar):
                new_month = int(mm[1])
                leap = new_month == month or bool(re.search(r"leap|intercalary", lunar, re.I))
                month, day = new_month, 1
            elif lunar.isdigit():
                day = int(lunar)
            else:
                raise ValueError(f"unknown lunar field in {path}: {lunar!r}")
            days.append((d, month, day, leap))
    return days


def build_table(days):
    """Build one uint32_t per lunar year 2026..2099:
      bits  0..3 : leap month (0 = none, 1..12)
      bits  4..16: month length bits (bit 4+i = 1 -> 30 days, 0 -> 29 days)
      bits 17..23: CNY day-of-year in Gregorian year (0 = Jan 1)
    """
    # Collect month start indices from 2026 CNY onwards
    starts = []
    for idx, (d, mon, day, leap) in enumerate(days):
        if day == 1:
            starts.append((idx, d, mon, leap))

    # Find CNY for each year 2026..2099
    cny_indices = []
    for pos, (idx, d, mon, leap) in enumerate(starts):
        if mon == 1 and not leap:
            cny_indices.append((d.year, pos))
    assert [y for y, _ in cny_indices] == list(range(2026, 2100)), "missing lunar year"

    entries = []
    for yi, (year, pos) in enumerate(cny_indices):
        end_pos = cny_indices[yi + 1][1] if yi + 1 < len(cny_indices) else len(starts)
        cny_idx, cny_date, _, _ = starts[pos]
        cny_yday = (cny_date - dt.date(year, 1, 1)).days
        assert 0 <= cny_yday < 64
        leap_m = 0
        mask = 0
        months_in_year = end_pos - pos
        assert (12 <= months_in_year <= 13) or (year == 2099 and months_in_year == 11), (year, months_in_year)
        for mi in range(months_in_year):
            s_idx, _, mon, is_leap = starts[pos + mi]
            if is_leap:
                assert leap_m == 0, f"double leap in {year}"
                leap_m = mon
            if pos + mi + 1 < len(starts):
                n_idx = starts[pos + mi + 1][0]
                length = n_idx - s_idx
                assert length in (29, 30), f"bad month length {length} at {year} m={mon}"
                if length == 30:
                    mask |= 1 << mi
        val = (cny_yday << 17) | (mask << 4) | leap_m
        entries.append((year, val, cny_date, leap_m))
    return entries


def decode_date(entries, d):
    """Exact mirror of the C decoder in dash_clock.c."""
    if d.year < 2026 or d.year > 2099:
        return None
    # Before 2026 CNY (2026-02-17): 2025 11th month (30d, starts 2025-12-20) and 12th month (29d, starts 2026-01-19)
    if d < dt.date(2026, 2, 17):
        if d < dt.date(2026, 1, 19):
            return (11, (d - dt.date(2025, 12, 20)).days + 1, False)
        return (12, (d - dt.date(2026, 1, 19)).days + 1, False)

    # Locate which lunar year d belongs to: either d.year or d.year - 1
    ly = d.year
    cny_yday = (entries[ly - 2026][1] >> 17) & 0x7F
    cny = dt.date(ly, 1, 1) + dt.timedelta(days=cny_yday)
    if d < cny:
        ly -= 1
        cny_yday = (entries[ly - 2026][1] >> 17) & 0x7F
        cny = dt.date(ly, 1, 1) + dt.timedelta(days=cny_yday)

    val = entries[ly - 2026][1]
    leap_m = val & 0x0F
    mask = (val >> 4) & 0x1FFF
    off = (d - cny).days
    mon = 1
    in_leap = False
    for mi in range(13):
        mlen = 30 if ((mask >> mi) & 1) else 29
        if off < mlen:
            return (mon, off + 1, in_leap)
        off -= mlen
        if leap_m and not in_leap and mon == leap_m:
            in_leap = True
        else:
            in_leap = False
            mon += 1
    raise AssertionError(f"overflow decoding {d}")


def main():
    days = parse_all_days()
    entries = build_table(days)
    # Exhaustive verification across every single day of 2026..2099
    for d, mon, day, leap in days:
        got = decode_date(entries, d)
        assert got == (mon, day, leap), f"mismatch on {d}: got {got}, expected {(mon, day, leap)}"

    lines = [
        "/* Generated by scripts/gen_lunar.py from Hong Kong Observatory 2026..2099 tables. Do not edit.",
        " * Bits 0..3 = leap month (0..12), bits 4..16 = 30-day month flags, bits 17..23 = CNY day-of-year. */",
    ]
    for year, val, cny, leap_m in entries:
        extra = f", leap {leap_m}" if leap_m else ""
        lines.append(f"    0x{val:06X}u, /* {year}: CNY {cny.isoformat()}{extra} */")
    OUT.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"verified {len(days)} days (2026..2099), wrote {OUT.relative_to(ROOT)} ({len(entries) * 4} bytes)")


if __name__ == "__main__":
    main()
