# Per-target Fast Lock dwell

Version 8 accepts 1–48 ordered RX local oscillator frequencies and one valid-IQ dwell in whole milliseconds per entry (20 through 100 inclusive). A visit selects the calibrated profile, verifies PLL lock and the frequency, waits a fixed 20 ms guard in source-counter time, then records the requested dwell. At 10 MS/s and 8 MHz analog bandwidth, the two synchronous receivers deliver 10,000 complex CI16 samples per receiver per millisecond. A 20/100 ms pair delivers 1,600,000 and 8,000,000 bytes respectively. Profile changes, lock acquisition, scheduling and output contribute to measured revisit time.

Send `SCANCAPS8 96` before configuring the radio. The `OPENM` request, `READSCAN` stream, eight hardware slots, generation counters, and profile-bank kernel ABI follow the [variable scan](variable-scan-v7.md). The data connection runs autonomously. Use `SCANSTATUS8 <device> 48` and `SCANSTOP8 <device> 48` on a separate control connection.

| Record | Bytes | v8 layout |
|---|---:|---|
| Capabilities | 96 | At offsets 36/40 the supported minimum/maximum dwell are 20/100. |
| Setup | 2272 | The common header holds the largest active dwell at 52 and the 20 ms guard at 56. Starting at 144, each of 48 44-byte rows retains the first 40 bytes of the v7 row, followed by a little-endian u32 dwell at row offset 40. Inactive rows and the trailing 12 reserved bytes must be zero. CRC at 2268. |
| Visit | 236 | The v7 fields through offset 227 are retained; a little-endian u32 at offset 228 identifies the requested dwell even on a partial or skipped visit. CRC at 232. |
| Control / status / terminal | 48 / 128 / 128 | Existing layouts with version 8. |

A COMPLETE record must have exactly `10,000 * dwell_ms` samples per receiver, an eight-byte dual-RX sample stride and an attested post-recall guard of at least 200,000 samples. Each incomplete record advertises only the actual contiguous prefix. Operators can distinguish requested and acquired lengths even if STOP interrupts a long window. A plan must allow at least the sum of its guards and dwells in its maximum revisit budget; allow additional time for actual retunes. The longest dwell must also fit the byte budget and the worst-case DMA reservation before device ownership begins. With 200,000-sample refills, a 100 ms window can cross six blocks. The published v7 setup, receipts and fixed 20 ms dwell retain their original encoding.
