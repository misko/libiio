# Processed scan result ABI v1

This offline C codec describes compact result streams from a 60 MS/s physical RX1 receiver. Readers advertise their own availability, and an ordered visit can request more than one advertised reader when their calibrated IF views overlap. A reader is an observation algorithm with a specific on-air field or pilot. A station uses its immutable scan plan to bind channel, actual tuning geometry, decoder revision and calibration. Code5 lower-15 and FULLSAMP D24 16-bit are separate reader IDs; neither is a catalog identity. The existing BIT1 FPGA produces XYZ words and masks. The new format has no iiOD command, FPGA register changes or qualified on-device producer.

## Framing

The first record is CAPS, followed by finalized VISIT records. Each VISIT immediately precedes the exact number of observations it declares. A TERMINAL ends the stream. Finalized batches allow acquisition and result processing to proceed independently of host read timing. There are no IQ payloads. Each record begins with four ASCII bytes `P60R`, u8 version 1, u8 kind and u16 total size including its trailing u32 CRC-32/ISO-HDLC (same bytes as Python `zlib.crc32` over the preceding record). Integers are little-endian. All records carry nonzero u64 session and generation at offsets 8 and 16. Kind determines the exact size. Receivers reject unknown kinds, lengths, flags, nonzero reserved words, CRC failures and noncanonical absent values.

| Kind | Bytes | Meaning |
|---|---:|---|
| 1 | 156 | Session/reader capabilities and epoch |
| 2 | 148 | Scan-visit acquisition and result summary |
| 3 | 156 | XYZ decisions and confidence masks |
| 4 | 116 | Code5 lower-15 on-air ID observation |
| 5 | 116 | FULLSAMP D24 16-bit on-air ID observation |
| 6 | 128 | Lower/upper edge-pilot candidate, side and template defined in the plan |
| 7 | 92 | End-of-stream accounting and radio restoration |

## Capabilities and time

CAPS stores 16 opaque boot-identity bytes at 24, a SHA-256 digest of the exact out-of-band plan bytes at 40, and a nonzero u64 sample-counter epoch token at 72. A firmware reload, source-clock discontinuity or counter reset requires a new epoch and session. The plan identifies the logical target sequence, RF/LNB mapping, tuning, requested reader(s), decoder definitions and guard/dwell per visit. A consumer needing an attested plan verifies this digest against its independently supplied bytes, then checks each visit against the target sequence.

The u32 words at 80, 84 and 88 are sample rate (60,000,000 complex samples/s), RX mask (1) and supported readers. Reader bits 0–3 select XYZ, Code5 lower-15, FULLSAMP D24 and Edge, respectively. Four u32 metric masks at 92–104 describe those readers in the same order. An unsupported reader has a zero mask. A producer advertises only operations it actually implements.

Anchor flags at 108 select a monotonic-clock bracket (bit 0) and an optional UTC estimate with uncertainty (bit 1, requires bit 0). Five u64 fields from 112 hold the absolute anchor sample, monotonic before and after in nanoseconds, Unix UTC nanoseconds at the anchor, and UTC uncertainty in nanoseconds. Consumers using clocks must retain the bracket as well as any reported UTC uncertainty. Absent values have zero storage; the corresponding validity flag determines presence. A u64 sample counter describes received sample ticks, not civil time.

## Visits

VISIT carries a zero-based u64 visit number at 24, then u32 target index (0–47), logical downlink channel (1–8), reader mask and flags at 32–44. The u64 words at 48–112 are requested IF in Hz, verified IF in Hz, load-before counter, load-after counter, recall-before counter, recall-after counter, decoder arm, end of covered samples and observed stop. The u32 words at 120–132 are requested post-recall guard in samples, requested dwell in samples, emitted rows and observed drops. An i32 error at 136 is zero on success or negative errno on failure. Word 140 is reserved. A station can run a 20 ms guard by requesting 1,200,000 ticks. At 60 MS/s a nominal frame slot is 80,000 ticks.

Flag bits from 0 to 4 mean tuned/verified, armed, table full, acquisition interrupted/partial and unknown loss. A tuned visit binds the actual returned IF to its request within 2 Hz and orders all four retune receipts. An armed visit starts after the measured post-recall guard. The half-open observation window starts at arm and ends at the earlier of the declared coverage end or the requested dwell end. A late STOP never expands the requested window. Early stop requires partial or failure. A full table may freeze before STOP. This yields a shorter coverage interval and potentially uncounted later frames: `dropped` counts observed rejections only. Zero rows are legitimate, including an empty search or a named failed visit. A visit without tuning evidence clears the recall fields. A visit without an actual arm clears the coverage and counts and carries an error.

## Observations

All observation kinds store u64 visit at 24, u32 zero-based row index at 32, and u32 valid-metric mask at 36. Three u64 fields at 40, 48 and 56 give the absolute first sample and exclusive end of supporting data and an observed event anchor within that interval. Use the corrected native frame-start counter for a single-frame XYZ row, an explicitly chosen contributing frame for a multi-frame ID, and the reference sample of the accepted probe for Edge. An EDGE pilot phase is modulo a frame and is carried separately from the absolute anchor.

| Valid bit | Offset, representation | Measurement |
|---:|---|---|
| 0 | 64, i32 | Signed carrier offset in Hz |
| 1 | 68, i32 | Measured power in milli-dBFS |
| 2 | 72, i32 | Measured SNR in milli-dB |
| 3 | 80, u64 | Measured samples per frame slot in unsigned Q16.16 units held in 64 bits. Bounds are 40,000 inclusive to 120,000 exclusive samples per slot. Relative stretch is `period_q16 / (80000 * 65536) - 1`. |
| 4 | 88, u32 | Measured or disambiguated missed slots since the last accepted frame of this clock within a tracking interval, 0–65,535 |
| 5 | 76, i32 | Signed observed minus predicted frame-start error in native samples, strictly within ±40,000 |
| 6 | 92, u32 | Bit 0 locked, bit 1 first confirmation. First confirmation requires lock. |
| 7 | 96, u32 | Reader-specific quality with definition pinned by the plan. For a BIT1 adapter, the 14-bit PSS quality can be preserved here. |

Word 100 is reserved. Each metric must be supported by its reader and individually marked valid in this row. In particular a zero CFO, zero missed slots and zero slip are measurements only if their bits are set. Invalidate predictions on a retune or clock reset until the new observation independently establishes the association. A frame slot predicted during a missed interval is never itself a received observation.

XYZ payloads contain six u64 words at 104–151: X value/mask, Y value/mask and Z value/mask. A set mask bit qualifies the corresponding raw decision. Partial masks remain representable. ID payloads place four u16 values at 104–111: on-air value, confidence mask, count of contributing frames and a checks bitset. Code5 requires both value and mask to fit in 15 bits; D24 admits all 16. Checks bit 0 records a passed marker check and bit 1 a passed repeat check when supplied. These flags apply to this particular reader and its documented check. Edge carries its phase within a nominal 80,000-sample period in Q16 native ticks at 104, followed by u32 candidate rank, detector confirmation and fractional margin in millionths at 112, 116 and 120.

## Completion and verification

TERMINAL has u64 totals for visits, emitted rows, observed drops and full-table visits at 24–48. The next u64 words are the final acquisition counter, restoration before and restoration after at 56–72. An i32 error at 80 and a u32 restoration-confirmed flag (0/1) at 84 complete the payload. A failed restoration must carry an error; unavailable restoration counters have zero storage. A completed stream with a failure terminal remains a failed acquisition.

Zero-initialize `struct spf_processed_verifier`. Decode each complete packet, pass the resulting record to `spf_processed_consume`, and call `spf_processed_finish` at EOF. The verifier checks identities, continuous visit/row numbering, reader and metric membership, sample support, visit chronology, lost rows and terminal accounting. Payload validity flags and errors still determine scientific and operational success. The consumer can retain one visit and one row at a time. Independently acquired observations across IFs remain distinct records; the format does not infer emitter identity from channel, timing or CFO alone.
