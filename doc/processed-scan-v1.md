# Processed scan result ABI v1

The processed scan protocol returns compact result streams from a physical RX1 receiver at 60 MS/s. Readers advertise their own availability, and an ordered visit can request more than one advertised reader when their calibrated IF views overlap. A reader is an observation algorithm with a specific on-air field or pilot. A station uses its immutable scan plan to bind channel, actual tuning geometry, decoder revision and calibration. Code5 lower-15 and FULLSAMP D24 16-bit are separate reader IDs; neither is a catalog identity. The existing BIT1 FPGA produces XYZ words and masks. The iiOD adapter uses the hardware Fast Lock bank and the BIT1 or SCN1 committed result table. The local simulator tests command framing, scheduling and failure recovery. Physical qualification is recorded separately for each firmware image and tuning geometry.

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

## Request and command sequence

A normal iiOD TCP connection carries LF-terminated ASCII commands. Responses begin with a decimal integer line. A negative value is a Linux errno. A positive value is the exact number of binary bytes immediately following it. An empty success response is `0\n`. Discovery and preflight can use a fresh connection.

1. Send `PROC60CAPS`. Read 32 bytes of discovery. Send `PROC60GEOM` to identify the loaded detector and the enabled channel masks. Send `PROC60CHECK <bytes>` followed immediately by the prospective binary plan. The device checks topology, recorder layout, reader mask, channel/IF geometry, limits and CRCs before the host prepares the radio. The check can use sixteen zero bytes with their real CRC for each prospective Fast Lock image.
2. Generate nonzero session and generation identifiers and a fresh 128-bit random secret. Keep these for the entire operation. On a connection kept open through RUN, send `PROC60CLAIM <session> <generation> <secret>`. The identifiers are unsigned decimal u64 values, and the secret is exactly 32 lower-case hexadecimal characters. Only a successful claim permits the client to save settings, configure the native rate/bandwidth and prepare calibrated Fast Lock images. Another processed client gets `-EBUSY`. The daemon takes the local BIT1 advisory lock at `/run/lock/bit-rx.lock`. Other processes that can write the RF front end must honor the station's exclusive operation during host calibration and restoration. The nonce is a bearer credential on the trusted iiOD transport.
3. Send `PROC60RUN <bytes>` on the claim connection with the final P60Q request. CLAIM permits exactly one RUN with matching identifiers. A different connection or fenced session gets `-EACCES`. The radio performs all visits before writing its response. The maximum scheduled exposure and settling sum is 30.72 s (256 × 120 ms), plus hardware recall, handshakes and cleanup. Set the network timeout accordingly.
4. On success or a lost RUN response, use `PROC60IDLE <session> <generation> <secret>` on any connection. Repeat while the status is `-EINPROGRESS`. A zero response atomically fences even a RUN that has not arrived, confirms that the daemon has left its radio code and retains the reservation for host restoration. It does not prove a successful measurement or driver restoration. Inspect the terminal record, or retain the run as failed/unknown when its response was lost. Never replay RUN to recover a lost reply.
5. After a successful IDLE, restore and verify saved settings and profile slots. Send `PROC60RELEASE <session> <generation> <secret>` only after restoration. It returns zero for the current fenced claim, `-EPERM` for an unfenced reservation, and `-EINPROGRESS` for an active run. A fresh claim is necessary for a subsequent acquisition.

Closing a connection does not release or reassign the claim. Autonomous work already accepted completes its normal cleanup. An unused or fenced reservation expires 600 s after CLAIM, the end of RUN, or the most recent successful IDLE. The expiration never runs while the daemon holds the radio for a RUN. A daemon restart, expired reservation, wrong identity/secret or already released claim produces `-ESTALE` on IDLE or RELEASE. The host then lacks an ownership fence and must preserve its failure evidence and leave restoration to a separately coordinated recovery. Never log the secret.

### Discovery and plan bytes

P60C consists of ASCII `P60C`, u16 version 1, u16 size 32, and six u32 words giving sample rate, reader bitmask, maximum target count, maximum visits, maximum spool bytes, and CRC over the first 28 bytes. The target, visit and spool limits are 48, 256 and 4,194,304 respectively. Use CHECK for the exact target set even when all requested reader bits are present.

P60G consists of ASCII `P60G`, u16 version 1, u16 byte length 40, a u32 recorder signature (BIT1 0x42495431 or SCN1 0x53434e31), u32 legacy row format, u32 flags (bit zero identifies an engineering image), four u32 channel masks in XYZ/Code5/D24/Edge order, and a trailing CRC over the first 36 bytes. Channel 1 uses bit zero. Each mask describes admitted geometry on this image. A separate bench report identifies which frequencies and readers actually passed.

P60Q has a 72-byte header, N 44-byte target records, and a trailing little-endian u32 CRC over the full preceding request. The header consists of ASCII `P60Q`, u16 version 1, u16 header size 72, u64 session, u64 generation, u32 N, u32 sweeps, u32 spool capacity, u32 settle guard, and the 32-byte SHA-256 of the host's immutable science plan. The digest binds host-side provenance and is echoed verbatim. The request CRC and profile image CRCs independently protect the wire representation. Each target contains u32 channel, u32 reader mask, u32 dwell ticks, u32 edge side (0 none, 1 lower, 2 upper), u64 IF in Hz, u32 profile CRC, and 16 calibrated Fast Lock bytes. The initial slot is the zero-based target index modulo 8. The kernel checks slot replacement generations, profile identity, synthesizer readback and actual RX VCO lock on each recall.

Use 1–48 ordered targets, 1–256 total visits, a guard of 1,200,000 ticks, and dwell of 1,200,000–6,000,000 ticks in steps of 60,000. Each list is traversed in order for the requested number of complete sweeps. Results always reserve space for TERMINAL. Known omitted rows increment drop accounting. A full hardware table can conceal further observations and sets unknown-loss. Under spool pressure the daemon ends early with `-ENOSPC` in TERMINAL and restores the leased radio. Callers must verify total visits against their plan in addition to decoding the returned records.

### Hardware adapter

Enable `-DIIOD_PROCESSED_SCAN_BIT1=ON` with the SPF metadata provider only on board images that implement the AXI aperture at `0x7c460000`. The ordinary iiOD build has the feature disabled. The adapter verifies physical RX1 I/Q topology, RFIC and FPGA 60 MS/s settings, RX LO powered up, RF bandwidth 56 MHz, FIR off and FPGA decimator bypass before acquiring the driver. Discovery intersects hardware reader bits with `IIOD_SCN1_QUALIFIED_READERS` (default 1). The pinned BIT1 geometry admits channel 2 XYZ at 1,341,810,376 Hz with a ±2 Hz RFIC readback tolerance. When qualified SCN1 bits are enabled, the implemented channel-2 checks admit Code5/D24 at 1,308,476,563 Hz, lower Edge at 1,209,687,500 Hz and upper Edge at 1,440,312,500 Hz, with the same tolerance. SCN1 engineering builds may admit a channel bitmap via `IIOD_SCN1_CHANNEL_MASK` and `IIOD_PROCESSED_SCAN_ENGINEERING=ON`. Each channel translates the channel-2 IF by (channel−2) × 250 MHz. Legacy BIT1 always admits channel 2 only. Build-time qualification never adds a capability absent in hardware.

The acquirer brackets its initial full native counter using the kernel counter and a short, private BIT1 arm/seal. This replaces the prior contents of the readout table. It snapshots the counter during each guard and exposure. A recall receipt records the loader, actual PLL lock and readback transition. Only rows whose supporting samples fall entirely inside the requested and hardware-covered exposure are delivered. BIT1 has 40 committed rows per arm, with software stop. SCN1 supplies a 96-row extended table with hardware duration and may emit two independent ID records for one table row. After the native deadline, iiOD waits up to 10 ms for the FPGA to publish the frozen result table before lowering ARM. The native end timestamp remains the exposure boundary while the FPGA finishes computation for accepted observations. A timeout forces STOP and is reported as a failed, partial visit with unknown loss. A full recorder can freeze before the requested end. All time comparisons use native counters and preserve the covered prefix, observed stop, known drops and partial or unknown coverage. An endpoint may return a valid failed acquisition with zero observations.

The daemon releases the kernel Fast Lock owner and verifies restored LO readback before returning results. The resulting restore receipt describes the state immediately before the daemon took the kernel lease. The host also restores the settings and profile slots it changed during preparation. No RX DMA buffer or host command per frame is involved.

### Local verification

Build the `test_spf_processed_server`, `test_spf_processed_results`, and `test_spf_processed_rows` targets with `WITH_IIOD`, `WITH_TESTS` and `WITH_XML_BACKEND` enabled. Run the XML-backed entry-point test with the built server path. It uses ephemeral loopback TCP, simulated PLL/counters/results, and the genuine iiOD interpreter and scheduler.

```sh
cmake --build "$build" --target test_spf_processed_server test_spf_processed_results test_spf_processed_rows
"$build/tests/test_spf_processed_results"
"$build/tests/test_spf_processed_rows"
python3 tests/test_spf_processed_transport.py "$build/iiod/test_spf_processed_server"
```
