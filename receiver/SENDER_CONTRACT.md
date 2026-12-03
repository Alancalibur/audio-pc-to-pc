# Sender Contract — What the Receiver Expects

This document lists the exact contract the sender must fulfill for the receiver to function correctly.

---

## Part A: Wire Format (Layout-Dependent)

The sender must provide or the integrator must derive a `.layout` file. Every value must be exact, in decimal.

### A1. Header Structure
- **Fixed size** (no variable-length headers)
- **Example:** 32 bytes total
- **Requirement:** `header_bytes` must match receiver's decode expectation exactly

### A2. Byte Order
- **One consistent byte order** across all scalar fields
- **Valid values:** `little` or `big` (not mixed)
- **Requirement:** Must match sender's native byte order or explicit serialization

### A3. Magic Number
- **Purpose:** Packet type identification
- **Format:** Unsigned integer, 1–8 bytes, in decimal
- **Example:** 48879 (0xBEEF in decimal)
- **Requirement:** Every packet must include this exact value or it is rejected as `invalid`

### A4. Version Number
- **Purpose:** Protocol version identifier
- **Format:** Unsigned integer, 1–8 bytes, in decimal
- **Example:** 1
- **Requirement:** Every packet must include this exact version or it is rejected as `invalid`
- **Migration rule:** If sender version changes, integrator must provide new `.layout` file

### A5. Flags Field
- **Purpose:** Optional feature bits
- **Format:** Unsigned integer, 1–8 bytes, in decimal
- **Mask specification:** `flags_mask` = bitmask of allowed bits
- **Example:** `flags_mask 0` (no flags allowed)
- **Requirement:** Only bits in the mask may be set. Any other bit causes rejection as `invalid`

### A6. Session ID
- **Purpose:** Identify one continuous audio stream
- **Format:** Unsigned integer, **8 bytes** (64-bit), in little-endian or big-endian per layout
- **Value:** Any 64-bit unsigned integer
- **Requirement 1:** Must be unique for every sender run. Never reuse a previous ID.
- **Requirement 2:** Must not equal the invalid-session sentinel (if one is defined in layout)
- **Requirement 3:** Must remain constant for the entire stream. Never change session IDs mid-stream.
- **Requirement 4:** If using random values: ensure CSPRNG or at least `std::random_device` + `std::mt19937_64`

### A7. Sequence Number
- **Purpose:** Packet ordering and loss detection
- **Format:** Unsigned integer, **4 bytes** (32-bit), in layout's byte order
- **Value:** 0 to 2^32-1
- **Requirement 1:** Must increment by exactly 1 per datagram
- **Requirement 2:** Must wrap naturally at 2^32 (0xFFFFFFFF → 0x00000000)
- **Requirement 3:** No reordering or gaps larger than 2^31 packets
- **Requirement 4:** Retransmissions must reuse the same sequence number
- **Consequence:** A reorder of 2^31 or more packets is detected as "old data" and dropped

### A8. Sample Position
- **Purpose:** Absolute frame index within a session
- **Format:** Unsigned integer, **8 bytes** (64-bit), in layout's byte order
- **Value:** Frame index (not byte offset), starting at 0 or higher
- **Unit:** Audio frames, not bytes
- **Example:** Packet 1 at position 0–479, Packet 2 at position 480–959
- **Requirement 1:** Must be the absolute start frame of the packet's audio
- **Requirement 2:** Should advance by exactly `frame_count` per packet (not mandatory, but expected)
- **Requirement 3:** Must not wrap within a session (use all 64 bits; no synthetic rollover)
- **Consequence:** `sample_position + frame_count` must not overflow `uint64_t`

### A9. Sender Timestamp
- **Purpose:** Timing reference (informational only)
- **Format:** Unsigned integer, **8 bytes** (64-bit), in layout's byte order
- **Value:** Nanoseconds since epoch or any monotonic reference
- **Requirement:** None (never validated by receiver)
- **Consequence:** Wrong timestamp goes unnoticed but can be observed in logs

### A10. Frame Count
- **Purpose:** Number of audio frames in this packet's payload
- **Format:** Unsigned integer, 1–8 bytes (sender's choice), in layout's byte order
- **Value:** Number of frames (not bytes)
- **Example:** 480 frames
- **Requirement 1:** Must be at least 1
- **Requirement 2:** Must never be 0 (zero-frame keepalives are invalid)
- **Consequence:** `frame_count * 4` determines payload size and must equal `payload_length`

### A11. Payload Length
- **Purpose:** Audio data byte count
- **Format:** Unsigned integer, 1–8 bytes (sender's choice), in layout's byte order
- **Value:** Exact byte count of audio data
- **Example:** 1920 (for 480 frames of PCM16 stereo)
- **Requirement:** Must equal `frame_count * 4` exactly (no padding, no gaps)
- **Consequence:** `header_bytes + payload_length` must equal total datagram size

### A12. Reserved Bytes
- **Purpose:** Unused header space for future expansion
- **Format:** Offset and byte count, treated as opaque
- **Requirement:** Specified by layout as either `zero` or `ignore`
  - If `zero`: receiver rejects packets where any reserved byte is nonzero
  - If `ignore`: receiver accepts any value

---

## Part B: Audio Format (Hard-Coded)

These are not configurable. The sender must use this exact format.

### B1. Sample Format
- **Codec:** PCM (no compression)
- **Bit depth:** 16-bit signed integer (PCM16)
- **Channels:** 2 (stereo)
- **Interleaving:** Interleaved (LRLRLR... not LLLL...RRRR...)
- **Bytes per frame:** 4 (2 channels × 2 bytes)
- **Formula:** `payload_bytes = frame_count * 4`

### B2. Sample Rate
- **Any sample rate is accepted** (receiver is sample-rate agnostic)
- **Example:** 48 kHz, 44.1 kHz, 16 kHz, etc.
- **Receiver interpretation:**
  - `frame_count` is counted as frames
  - `sample_position` is frame-based
  - Time is derived only from `frame_count` and sample rate (receiver-side only)

### B3. Payload Byte Order
- **Receiver behavior:** Payload is never inspected or validated
- **Sender requirement:** Must be consistent with application
- **Consequence:** Byte-swap errors go undetected at the receiver level

---

## Part C: Datagram Structure (Hard-Coded)

### C1. UDP Datagram Format
- **Protocol:** IPv4 UDP only
- **Maximum size:** 65507 bytes (UDP limit minus headers)
- **Structure:** `[header][payload]` with no gaps or trailing bytes
- **Example for 480-frame stream:**
  ```
  Datagram size = header_size + (480 * 4) = header_size + 1920
  ```

### C2. No Padding Between Header and Payload
- **Requirement:** Payload begins immediately after header
- **Receiver expectation:** `payload_length == datagram_size - header_size`

---

## Part D: Stream Semantics (Hard-Coded)

### D1. Session Lifetime
- **Start:** Sender chooses a unique 64-bit session ID
- **Middle:** All packets have the same session ID
- **End:** Sender stops sending or restarts with a new ID
- **Receiver behavior:** New session ID → old session is retired, all packets with old ID are dropped

### D2. Sequence Number Semantics
- **Increment rule:** Exactly +1 per packet, wraps at 2^32
- **Loss detection:** Forward jump of N implies N-1 packets lost (unless late arrival fills the gap)
- **Reordering tolerance:** Forward jump < 2^31 is accepted, >= 2^31 is old data
- **Ambiguity:** Forward jump == 2^31 is rejected as ambiguous

### D3. Sample Position Semantics
- **Absolute:** Frame index within the session, never relative
- **Monotonicity:** No hard requirement, but expected to increase
- **Gaps:** `position` jumps indicate skipped samples (e.g., network dropout or silence)
- **Late arrival:** An out-of-order packet can fill a previous gap if its range overlaps

### D4. Restart Semantics
- **Sender restart:** Choose new session ID, restart sequence at 0, restart position at 0 or higher
- **Receiver behavior:** Old session ID is retired; new session ID is accepted as fresh stream
- **Consequences:**
  - `resets` counter increments
  - `retired_session` counter increments for any stray old-ID packets
  - New session high-water marks reset to 0

---

## Part E: Reliability Semantics (Receiver Expectations)

### E1. No Implicit Acknowledgments
- Receiver sends no feedback or ACKs to sender
- Sender cannot detect loss or reordering

### E2. Network Loss
- Receiver detects and counts loss only via sequence gaps
- Receiver reports both packet loss (sequence jumps) and frame gaps (position jumps)

### E3. Duplicate Delivery
- If sender retransmits with same sequence number, receiver detects and counts it as `duplicate`
- Receiver accepts the first arrival; later duplicates are silently dropped

### E4. Out-of-Order Delivery
- Receiver accepts packets out of sequence order if they fall within the history window (1024 packets or half the sequence space)
- Counts as `out_of_order` but reduces the inferred loss count if it fills a gap

### E5. Stale Session Packets
- If receiver is tracking session ID = 100 and receives a packet with ID = 50 (from a previous stream), it is counted as `retired_session` and dropped permanently
- Session ID 50 can never be used again in the same receiver run

---

## Part F: Datagram Validation Checklist

The receiver performs these checks in this order:

| Check | Failure Result |
|---|---|
| Datagram size ≥ header size | Drop (too short) |
| Decode succeeds (magic, version, flags, reserved, sentinel) | Count as `invalid` |
| Session ID is not retired | Count as `retired_session` |
| Sequence number ≤ mask (e.g., < 2^32) | Count as `invalid` |
| frame_count ≥ 1 | Count as `invalid` |
| frame_count * 4 ≤ 2^62 (overflow check) | Count as `invalid` |
| payload_length == frame_count * 4 | Count as `invalid` |
| sample_position + frame_count ≤ 2^64 (overflow check) | Count as `invalid` |
| **If all pass:** | Accept as `accepted`, update counters |

---

## Example: Complete Layout for Your Sender

```
32 little 48879 1 0 none zero
magic 0 2
version 2 1
flags 3 1
session_id 4 8
sequence_number 12 4
sample_position 16 8
sender_timestamp_ns 24 8
frame_count 32 2
payload_length 34 2
reserved 36 0
```

**Interpretation:**
- Header: 32 bytes total
- Byte order: little-endian
- Magic: 48879 (0xBEEF)
- Version: 1
- Flags: all bits forbidden (mask = 0)
- Invalid session: none (all 64-bit values are valid)
- Reserved: none (0 bytes, all fields accounted for)
- Fields:
  - magic at offset 0, 2 bytes
  - version at offset 2, 1 byte
  - flags at offset 3, 1 byte
  - session_id at offset 4, 8 bytes
  - sequence_number at offset 12, 4 bytes
  - sample_position at offset 16, 8 bytes
  - sender_timestamp_ns at offset 24, 8 bytes
  - frame_count at offset 32, 2 bytes
  - payload_length at offset 34, 2 bytes

**Result:** Datagram = 32 (header) + 1920 (payload) = 1952 bytes ✓

---

## Verification Checklist Before Integration

- [ ] Magic number extracted from sender code (decimal)
- [ ] Version extracted from sender code (decimal)
- [ ] Flags mask extracted from sender code (decimal, or 0 if unused)
- [ ] Session ID strategy confirmed (random, counter, etc.)
- [ ] Sequence number semantics confirmed (always +1)
- [ ] Sample position semantics confirmed (absolute frame index)
- [ ] Byte order determined (little-endian or big-endian)
- [ ] All field offsets measured from sender serializer (zero-based)
- [ ] All field widths determined (1-8 bytes for scalars)
- [ ] Reserved bytes strategy confirmed (zero or ignore)
- [ ] Invalid session sentinel determined (or "none")
- [ ] One real datagram captured and hand-decoded against layout
- [ ] Layout file written and tested against loopback
- [ ] Real sender tested; `invalid=0` for all packets on a clean run
- [ ] Session reset tested; new session ID generates `resets=1`
- [ ] Sequence wrap tested; no spurious loss or invalid counts at boundary

---

## Common Integration Mistakes

1. **Session ID reuse:** Sender restarts with the same ID → receiver thinks it's the same stream with huge sequence jumps → false loss
2. **Layout magic/version wrong:** Every packet counts as `invalid` → 0% acceptance
3. **Byte order mismatch:** All numbers decode as garbage → sequence validation fails → packets invalid
4. **Field offset off by 1:** Payload length field points to wrong byte → length validation fails
5. **Sequence number not incrementing:** Receiver accepts it, but duplicates count as `duplicate` and loss is 0
6. **Sample position not absolute:** Receiver still accepts it, but coverage map is wrong
7. **Zero-frame packets:** Always `invalid` → cannot use as keepalives or end-of-stream markers
8. **Timestamps in microseconds instead of nanoseconds:** Receiver accepts it (never validated), but log interpretation is wrong
9. **Flags with wrong mask:** Packets with the flag set become `invalid`
10. **Non-unique session IDs within a run:** Reused ID is dropped as `retired_session` permanently

---

## Questions for Sender Developer

Before writing the layout file, ask the sender's developer:

1. What is the wire format serializer's struct (C/C++) or equivalent?
2. What is the byte order? (little-endian, big-endian, or native)
3. What are the magic and version constants (in hex or decimal)?
4. Are flags used? If yes, which bits and what do they mean?
5. What is the header size in bytes?
6. How is the session ID generated? (random, counter, UUID, etc.)
7. How is the sequence number incremented? (always +1, never reset)
8. Is sample_position always absolute within the session?
9. How many frames per packet?
10. How is the timestamp generated? (what clock, what unit)
11. Are reserved bytes required to be zero or can they be anything?
12. Is there an invalid session ID value?

Provide this document to the sender developer and ask them to fill in the blanks.
