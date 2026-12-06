# Variable-length continuous RX scan

Send `SCANCAPS7 96` before preparing the radio. A successful reply requires
the kernel's version 2 Fast Lock profile-bank capability and advertises up to
48 logical targets and eight resident profiles. A v7 session uses dual RX at
10 MS/s, an 8 MHz analog filter, a 20 ms guard after recall, and 20 ms of valid
CI16 IQ. The host supplies an ordered IF list and one calibrated RX profile
per entry. The device repeats the list until STOP.

For zero-based visit `v` and plan length `N`, the logical target is
`v % N`, the sweep is `v / N` (integer division), and the physical slot is
`(v % N) % 8`. Initialization preloads the first `min(N, 8)` targets with
generation 1. Each subsequent replacement increments that slot's generation.
Resident recalls retain their generation. The selected RF profile, PLL lock,
frequency and counter interval are checked with the same owner as v6.

## Wire records

Integers use little endian and the [v6 header and CRC conventions](position-scan-v6.md).
All records carry protocol version 7.

| Record | Bytes | Fields |
|---|---:|---|
| Capabilities | 96 | v6 offsets, maximum targets 48, resident slots 8 |
| Setup | 2080 | v6 prefix, active count (1–48) at byte 96, 48 rows of 40 bytes at byte 144. Inactive rows and the 12 bytes after the last row are zero. CRC at 2076. |
| Visit | 232 | v6 offsets through byte 219. Eligibility mask bits 0–31 at 124, bits 32–47 in the low 16 bits of the u32 at 220. Exactly the selected target bit is set. Active count at 224, CRC at 228. |
| Control | 48 | v6 layout with the v7 identity |
| Status / terminal | 128 | v6 layouts with v7 identity and sweep based on the active count |

Use `OPENM` with the prepared setup, `READSCAN` to drain bounded records and
their IQ, and `SCANSTATUS7 <device> 48` or `SCANSTOP7 <device> 48` on a
separate connection for status and stop. A complete visit contains 200,000
complex samples on each receiver and 1,600,000 payload bytes. Retain the
immutable setup, per-visit records and terminal accounting alongside the IQ.
