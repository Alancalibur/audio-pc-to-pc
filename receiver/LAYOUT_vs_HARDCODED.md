# Layout-Driven vs. Hard-Coded: What the Receiver Actually Requires

This document clarifies the boundary between receiver logic (which is frozen and correct) and configuration requirements (which depend entirely on the layout file).

---

## The Two-Layer Architecture

The receiver is designed in two layers:

### Layer 1: Generic Wire Decoder (`WireLayout`)
- Reads header format from `.layout` file (layout-driven)
- Converts raw bytes to structured `Header` values
- Validates against wire-format constraints
- **Testable independently with synthetic packets**
- **No audio knowledge, no protocol semantics**

### Layer 2: Stream Tracker (`Tracker`)
- Receives decoded `Header` values
- Tracks sequence numbers, sample positions, sessions
- Implements protocol semantics (loss detection, session management)
- **Completely independent of wire format**
- **Works the same for any sender that provides valid `Header` values**

---

## Layer 1: What is Layout-Driven (Wire Decoder)

These behaviors are **entirely controlled by the `.layout` file** and **have no hard-coded defaults**:

### 1. Header Structure
**Layout Specifies:**
```
<header_size_bytes> <little|big> <magic> <version> <flags_mask> <sentinel> <reserved_rule>
magic <offset> <width>
version <offset> <width>
flags <offset> <width>
session_id <offset> <width>
sequence_number <offset> <width>
sample_position <offset> <width>
sender_timestamp_ns <offset> <width>
frame_count <offset> <width>
payload_length <offset> <width>
reserved <offset> <width>
```

**Receiver Behavior:**
- Parses layout file at startup
- Validates that all offsets + widths fit within header size with no gaps/overlaps
- Uses specified offsets and widths for all decoding

**Impact if Wrong:**
- Off-by-one offset: Every field decoded from wrong byte position
- Result: All numbers are garbage, every packet fails validation

### 2. Byte Order
**Layout Specifies:** `little` or `big`

**Receiver Behavior:**
```cpp
for (size_t i = 0; i < width; ++i) {
    const auto source = little_ ? width - 1 - i : i;  // Reverses bytes if little-endian
    value = (value << 8) | bytes[offset + source];
}
```

**Impact if Wrong:**
- Sender uses little-endian, layout says big-endian
- Result: Every 16-bit, 32-bit, 64-bit value decodes backwards
- Example: 0x48879 (magic) becomes 0xBEEF00... (garbage)

### 3. Magic Number
**Layout Specifies:** Decimal value (e.g., `48879`)

**Receiver Behavior:**
```cpp
if (read(magic) != magic_) return std::nullopt;  // Packet invalid
```

**Impact if Wrong:**
- Sender sends 0xBEEF (48879 decimal)
- Layout says 0xDEAD (57005 decimal)
- Result: **100% packet rejection** as `invalid`

### 4. Version Number
**Layout Specifies:** Decimal value (e.g., `1`)

**Receiver Behavior:**
```cpp
if (read(version) != version_) return std::nullopt;  // Packet invalid
```

**Impact if Wrong:**
- Sender version: 1
- Layout says: 2
- Result: **100% packet rejection** as `invalid`

### 5. Flags Mask
**Layout Specifies:** Bitmask (decimal, e.g., `0` or `1`)

**Receiver Behavior:**
```cpp
if ((read(flags) & ~flags_mask_) != 0) return std::nullopt;  // Packet invalid
```

**Example:**
- Sender sets flags = 0x03 (bits 0 and 1)
- Layout says `flags_mask 0x01` (only bit 0 allowed)
- Result: Packet rejected (bit 1 is out of mask)

**Impact if Wrong:**
- Layout has wrong mask → packets with valid flags become invalid

### 6. Invalid Session Sentinel
**Layout Specifies:** A 64-bit value or `none`

**Receiver Behavior:**
```cpp
if (invalid_session_ && id == *invalid_session_) return std::nullopt;  // Packet invalid
```

**Example:**
- Sender treats 0 as "no session"
- Layout says `invalid_session none` (all IDs accepted)
- Result: Session ID 0 is accepted (might be wrong if sender uses 0 as special)

**Impact if Wrong:**
- Sender uses 0 as special → should be in layout
- Layout says `none` → packets with ID 0 are accepted

### 7. Reserved Bytes Rule
**Layout Specifies:** `zero` or `ignore`

**Receiver Behavior:**
```cpp
if (zero_reserved_ && std::any_of(padding.begin(), padding.end(),
                                 [](uint8_t byte) { return byte != 0; }))
    return std::nullopt;  // Packet invalid
```

**Impact if Wrong:**
- Sender leaves reserved bytes uninitialized (garbage)
- Layout says `zero` (must be all zeros)
- Result: Many packets rejected as invalid
- Mitigation: Layout should say `ignore` if sender doesn't zero reserved

---

## Layer 2: What is Hard-Coded (Stream Tracker)

These behaviors are **implemented in receiver code** and **cannot be changed by layout**:

### 1. PCM16 Stereo Format
**Hard-Coded Check:**
```cpp
parsed->payload_bytes != parsed->frames * 4
```

**Requirement:** Every datagram's payload must be exactly `frame_count × 4` bytes.

**Why:** Audio format is 2 channels × 2 bytes per sample = 4 bytes per frame.

**Your Sender:** 480 frames × 4 = 1920 bytes ✅

**Impact if Different:**
- Sender uses mono: frame_count × 2 bytes
- Receiver rejects all packets as `invalid`
- Cannot be fixed by layout
- **Would require receiver code change** (or use different receiver)

---

### 2. At Least 1 Frame Per Packet
**Hard-Coded Check:**
```cpp
!parsed->frames
```

**Requirement:** Frame count must be at least 1.

**Why:** Datagrams carry audio data; zero-frame packets are control messages (not supported).

**Your Sender:** 480 frames ✅

**Impact if Different:**
- Sender tries to send zero-frame keepalive
- Receiver rejects it as `invalid`
- Cannot be fixed by layout
- **Would require receiver code change**

---

### 3. Frame Count * 4 Fits in uint64_t
**Hard-Coded Check:**
```cpp
parsed->frames > UINT64_MAX / 4
```

**Requirement:** Overflow check to prevent multiplication overflow.

**Why:** Defensive programming; ensures `frame_count * 4` is safe.

**Your Sender:** 480 << 2^62 ✅

**Impact if Different:**
- Very unlikely (would need massive frame counts)
- Receiver rejects oversized packets as `invalid`

---

### 4. Sample Position + Frame Count Fits in uint64_t
**Hard-Coded Check:**
```cpp
parsed->position > UINT64_MAX - parsed->frames
```

**Requirement:** Overflow check to ensure position + frames doesn't wrap.

**Why:** Interval math: `[position, position + frames)` must not overflow.

**Your Sender:** 64-bit position, +480 frames ✅

**Impact if Different:**
- Very unlikely (would need position near 2^64)
- Receiver rejects oversized packets as `invalid`

---

### 5. Sequence Number Width: 1–8 Bytes, Configurable
**Hard-Coded Constraint:**
```cpp
explicit Tracker(unsigned bits) {
    if (bits < 8 || bits > 64 || bits % 8)
        throw std::invalid_argument("sequence width must be 1 to 8 bytes");
    mask_ = std::numeric_limits<uint64_t>::max() >> (64 - bits);
    half_ = uint64_t{1} << (bits - 1);
}
```

**Receiver Behavior:**
- Accepts sequence fields of 1, 2, 3, 4, 5, 6, 7, or 8 bytes
- Computes mask and half-space dynamically based on width
- Uses modular arithmetic within that space

**Your Sender:** 32-bit (4 bytes) ✅

**Why This is Flexible:**
- Layout specifies: `sequence_number <offset> 4`
- Receiver computes: mask = 0xFFFFFFFF, half = 2^31
- Works the same for any sender, any sequence width (1–8 bytes)

---

### 6. Modular Sequence Arithmetic
**Hard-Coded Logic:**
```cpp
const uint64_t forward = (packet.sequence - head) & mask_;
if (forward && forward < half_) {
    stats_.lost += forward - 1;
    // ... mark missing ...
    head = packet.sequence;
} else if (forward == half_) {
    ++stats_.invalid;  // Ambiguous, reject
    return;
} else {
    // Backward distance, check window ...
}
```

**Requirement:**
- Forward jumps < half-space are accepted (new packets)
- Forward jump == half-space is rejected (ambiguous)
- Backward distances are checked against window history

**Why:** RFC 3550 (RTP) sequence number semantics. Standard for packet ordering.

**Your Sender:** 32-bit incrementing sequence ✅

**Impact if Different:**
- Sender doesn't increment sequence (stays same)
- Receiver treats every packet as duplicate
- Receiver detects loss correctly only if sequence advances
- **Cannot be fixed by layout**

---

### 7. Session ID Uniqueness Enforcement
**Hard-Coded Logic:**
```cpp
if (!session_ || session_->id != packet.session) {
    if (retired_.count(packet.session)) {
        ++stats_.retired_session;
        return;  // Reject packet from retired session
    }
    if (session_) {
        retired_.insert(session_->id);
        ++stats_.resets;
    }
    // ... start new session ...
}
```

**Requirement:** Session IDs must be unique within a receiver run. Reused IDs are permanently retired.

**Why:** Prevents confusion between old and new streams. Restarting sender needs new ID.

**Your Sender:** Random 64-bit ✅

**Impact if Different:**
- Sender restart reuses old session ID
- Receiver drops all packets as `retired_session`
- Data loss until new ID introduced
- **Cannot be fixed by layout**
- **Must be fixed in sender**

---

### 8. Sample Position Is Absolute Frame Index
**Hard-Coded Logic:**
```cpp
insert(packet.position, packet.position + packet.frames);  // [start, end) interval
```

**Requirement:** `sample_position` is treated as the absolute start frame of the packet.

**Why:** Receiver tracks coverage as interval union; relies on absolute positions.

**Your Sender:** 64-bit absolute frame index ✅

**Impact if Different:**
- Sender sends relative positions (offset from last)
- Receiver computes wrong intervals
- Coverage map is incorrect
- **Cannot be fixed by layout**
- **Must be fixed in sender**

---

## Verification Table: Hard-Coded vs. Layout-Dependent

| Aspect | Layer | Configurable? | Your Sender | Status |
|---|---|---|---|---|
| **Wire Format** | 1 | Yes (layout) | ⚠️ Must provide | |
| Header structure | 1 | Layout file | Unknown | ⚠️ |
| Byte order | 1 | Layout file | Unknown | ⚠️ |
| Magic number | 1 | Layout file | Unknown | ⚠️ |
| Version number | 1 | Layout file | Unknown | ⚠️ |
| Flags mask | 1 | Layout file | Unknown | ⚠️ |
| Reserved rule | 1 | Layout file | Unknown | ⚠️ |
| Session sentinel | 1 | Layout file | Unknown | ⚠️ |
| **Audio Format** | 2 | No (hard-coded) | PCM16 stereo | ✅ |
| Sample format | 2 | Hard-coded | PCM16 stereo | ✅ |
| Bytes per frame | 2 | Hard-coded | 4 | ✅ |
| **Stream Semantics** | 2 | No (hard-coded) | | |
| Session ID uniqueness | 2 | Hard-coded | Random 64-bit | ✅ |
| Sequence incrementing | 2 | Hard-coded | +1 per packet | ✅ |
| Sample position absolute | 2 | Hard-coded | Absolute | ✅ |
| At least 1 frame | 2 | Hard-coded | 480 frames | ✅ |
| **Sequence Math** | 2 | Configurable by width | | |
| Modular arithmetic | 2 | Layout width | 32-bit | ✅ |
| Half-space detection | 2 | Computed from width | 2^31 | ✅ |
| Wraparound handling | 2 | Computed from width | 32-bit wrap | ✅ |

---

## Why This Matters for Integration

### Scenario 1: Wrong Layout File
**Problem:** Offsets are wrong, magic is wrong
**Receiver Behavior:** Every packet fails validation, 0% acceptance
**Fix:** Obtain correct layout from sender code
**Timeline:** 30 minutes

### Scenario 2: Sender Reuses Session ID
**Problem:** Sender restart doesn't generate new session ID
**Receiver Behavior:** All restart packets drop as `retired_session`
**Fix:** Modify sender to use random or counter-based IDs
**Timeline:** May require sender code change

### Scenario 3: Sender Doesn't Increment Sequence
**Problem:** Sequence number stays the same for all packets
**Receiver Behavior:** All packets after the first are duplicates, no loss detection
**Fix:** Modify sender to increment sequence counter
**Timeline:** May require sender code change

### Scenario 4: Sender Sends Mono Audio
**Problem:** Payload is 2 bytes/frame, not 4
**Receiver Behavior:** Every packet fails `payload_bytes != frames * 4` check
**Fix:** Modify sender or receiver (audio format is part of contract)
**Timeline:** Receiver code change required

---

## Summary: What You Must Do

| Task | Layer | Effort | Timeline |
|---|---|---|---|
| Obtain layout from sender serializer | 1 | Extract constants/offsets | 30 min |
| Write sender.layout file | 1 | Copy values to format | 15 min |
| Verify layout with one real datagram | 1 | Hand-decode, compare | 15 min |
| Confirm sender uses unique session IDs | 2 | Review sender code | 5 min |
| Run loopback test | Both | Build, run pytest | 10 min |
| Run integration test | Both | Live sender, observe stats | 30 min |

**Total:** ~2 hours before first success (layout + validation)
**Risk:** Session ID reuse (requires sender code change)
**No Receiver Changes Needed:** ✅ Confirmed by this review

---

## Frozen Contract

The receiver implements these behaviors and they cannot be changed:

1. **PCM16 Stereo Only** — `payload_bytes == frames * 4` or reject
2. **Session ID Uniqueness** — Reused IDs are banned
3. **Sequence Incrementing** — Modular arithmetic, standard semantics
4. **Sample Positions Absolute** — Not relative, not resetting per packet
5. **At Least 1 Frame** — Never zero-frame packets
6. **Fixed Header Size** — No variable-length encoding

If your sender can satisfy all of these (which it appears to), **no protocol changes are needed**.

The only remaining work is to provide the layout file and confirm the sender details.
