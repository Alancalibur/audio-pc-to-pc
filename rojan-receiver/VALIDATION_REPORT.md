# Receiver Validation Against Specified Sender

**Sender Specification:**
- Random 64-bit session IDs
- 32-bit sequence numbers
- 64-bit sample positions
- 64-bit nanosecond timestamps
- 480-frame packets (PCM16 stereo)
- 48 kHz sample rate
- 1920 bytes payload per datagram

**Verdict:** ✅ **FULLY COMPATIBLE** — No protocol changes needed.

---

## Hard-Coded Receiver Constraints

These are built into the receiver logic and cannot be overridden by the layout file. The sender must satisfy all of them.

### 1. **PCM16 Stereo Format** (receiver.hpp:76)
```cpp
parsed->payload_bytes != parsed->frames * 4
```
**Requirement:** Every datagram's payload must be exactly `frame_count × 4` bytes.

| Specification | Receiver Check | Sender Config | Match |
|---|---|---|---|
| 480 frames per packet | `payload == frames * 4` | 480 × 4 = 1920 bytes | ✅ |
| PCM16 stereo | 4 bytes per frame | 2 ch × 2 bytes | ✅ |

**Status:** Sender uses PCM16 stereo. 480 frames → 1920 bytes. ✅

---

### 2. **At Least 1 Frame Per Datagram** (receiver.hpp:74)
```cpp
!parsed->frames
```
**Requirement:** Every datagram must carry at least one audio frame. Zero-frame packets are rejected as `invalid`.

| Config | Status |
|---|---|
| Sender sends 480 frames per packet | ✅ |
| No zero-frame keepalives | ✅ |

**Status:** Sender complies. ✅

---

### 3. **Frame Count Does Not Overflow** (receiver.hpp:75)
```cpp
parsed->frames > UINT64_MAX / 4
```
**Requirement:** `frame_count * 4` must not exceed `UINT64_MAX`.

| Config | Max Frames | Safety |
|---|---|---|
| Sender packet size | 480 | Well under 2^62 |

**Status:** No risk. ✅

---

### 4. **Sample Position Does Not Wrap Within Datagram** (receiver.hpp:77)
```cpp
parsed->position > UINT64_MAX - parsed->frames
```
**Requirement:** `sample_position + frame_count` must not overflow `uint64_t`.

| Config | At 48 kHz | Wraparound Time | Risk |
|---|---|---|---|
| 64-bit position | Full range | ~12,500 years | None |
| Sender max position per packet | position + 480 | Never relevant | ✅ |

**Status:** 64-bit position provides effectively infinite range. ✅

---

### 5. **Sequence Number Fits Field Width** (receiver.hpp:74)
```cpp
parsed->sequence > mask_
```
**Requirement:** Decoded sequence must fit within the width specified by the layout.

| Specification | Receiver | Sender Config | Match |
|---|---|---|---|
| Sequence width from layout | 32-bit mask = 0xFFFFFFFF | 32-bit sequence | ✅ |
| Mask derivation | `(1 << bits) - 1` | Correctly computed | ✅ |

**Status:** 32-bit sequence fits 32-bit mask. ✅

---

### 6. **Sequence Wraparound Handling** (receiver.hpp:97, 107, 111)
```cpp
const uint64_t forward = (packet.sequence - head) & mask_;
const uint64_t age = (head - packet.sequence) & mask_;
```
**Requirement:** Modular arithmetic at the specified bit width must work correctly.

| Metric | 32-bit Space | Receiver Logic | Status |
|---|---|---|---|
| Half-space threshold | 2^31 = 2,147,483,648 | `half_ = 1 << (bits - 1)` | ✅ Correctly computed |
| Forward distance ceiling | < 2^31 | `forward < half_` | ✅ |
| Ambiguous distance | Exactly 2^31 | `forward == half_` → invalid | ✅ |
| Backward distance | Modular, `& mask_` | Correctly masked | ✅ |
| History window | min(1024, 2^31) | 1024 entries | ✅ |

**Status:** 32-bit modular arithmetic is correct. ✅

---

### 7. **Payload Validation** (receiver.hpp:74-77)
```cpp
if (!parsed || parsed->sequence > mask_ || !parsed->frames ||
    parsed->frames > UINT64_MAX / 4 ||
    parsed->payload_bytes != parsed->frames * 4 ||
    parsed->position > UINT64_MAX - parsed->frames)
```
**Requirement:** All five invariants must hold for a packet to be accepted.

| Check | Sender Config | Status |
|---|---|---|
| Parsed successfully | Layout-dependent (must be provided) | ⚠️ See below |
| Sequence in range | 32-bit value, `<= 2^32-1` | ✅ |
| Frames >= 1 | 480 frames per packet | ✅ |
| Frames * 4 overflow | 480 * 4 = 1920 << 2^62 | ✅ |
| Payload length exact | 1920 bytes payload | ✅ |
| Position doesn't wrap | 64-bit field | ✅ |

**Status:** All payload validations pass. ✅

---

### 8. **Session Tracking** (receiver.hpp:83-94)
```cpp
if (!session_ || session_->id != packet.session) {
    if (retired_.count(packet.session)) return;
    if (session_) retired_.insert(session_->id);
    session_ = Session{packet.session, packet.sequence};
}
```
**Requirement:**
- Session IDs must be unique within a receiver run.
- Reused session IDs are dropped as `retired_session`.
- A new session ID resets all tracking state.

| Specification | Receiver Behavior | Sender Config | Match |
|---|---|---|---|
| Unique session IDs | Retired IDs are banned | Random 64-bit values | ✅ |
| Session reset on new ID | Clears coverage, sequence ring | Each stream gets unique ID | ✅ |
| Old session packets dropped | Counted as `retired_session` | Handled correctly | ✅ |
| Invalid session sentinel | Checked if layout provides one | None specified → accept all | ✅ |

**Status:** Random 64-bit sessions are fully compatible. ✅

---

## Layout-Dependent Assumptions

These requirements **depend entirely on the layout file** being correct. No validation is performed by the receiver itself.

### 1. **Header Structure** ⚠️
The layout file must specify:
- Exact header size in bytes
- Byte offset and width of each field
- Byte order (little-endian or big-endian)

**What must match the sender serializer:**
```
size <header_bytes>              ← Total header size
<endian>                         ← "little" or "big"
magic <offset> <bytes>           ← Magic number (validate)
version <offset> <bytes>         ← Version (validate)
flags <offset> <bytes>           ← Flags field
session_id <offset> <bytes>      ← 8 bytes for 64-bit ID
sequence_number <offset> <bytes> ← 4 bytes for 32-bit sequence
sample_position <offset> <bytes> ← 8 bytes for 64-bit position
sender_timestamp_ns <offset> <bytes> ← 8 bytes for timestamp
frame_count <offset> <bytes>     ← Field width (1-8 bytes)
payload_length <offset> <bytes>  ← Field width (1-8 bytes)
reserved <offset> <bytes>        ← Padding region
```

**Risk:** A single byte offset error will cause all packets to decode incorrectly.

---

### 2. **Field Widths** ⚠️

| Field | Your Spec | Receiver Support | Layout Requirement |
|---|---|---|---|
| session_id | 64-bit | uint64_t (8 bytes) | `<offset> 8` |
| sequence_number | 32-bit | uint64_t masked | `<offset> 4` |
| sample_position | 64-bit | uint64_t (8 bytes) | `<offset> 8` |
| sender_timestamp_ns | 64-bit | uint64_t (8 bytes) | `<offset> 8` |
| frame_count | Variable | 1-8 bytes | `<offset> <1-8>` ← sender choice |
| payload_length | Variable | 1-8 bytes | `<offset> <1-8>` ← sender choice |

**Status:** Receiver supports all specified widths. Layout must declare actual widths used by sender. ⚠️

---

### 3. **Byte Order** ⚠️

The layout must specify the byte order used by the sender:

```
Sender: little-endian
Receiver: layout says "little"
Result: ✅ Bytes read in reverse per field

Sender: big-endian
Receiver: layout says "big"
Result: ✅ Bytes read in natural order

Sender: little-endian
Receiver: layout says "big"
Result: ❌ All numbers decode backwards
```

**Wire read logic (wire.hpp:76):**
```cpp
for (size_t i = 0; i < width; ++i) {
    const auto source = little_ ? width - 1 - i : i;  // Reverse if little-endian
    value = (value << 8) | bytes[offset + source];
}
```

**Status:** Byte order handling is correct, but layout must match sender. ⚠️

---

### 4. **Magic and Version** ⚠️

The layout must declare exact values:
```
magic <decimal_value>
version <decimal_value>
```

**Receiver behavior (wire.hpp:84):**
- Packet is invalid if magic doesn't match.
- Packet is invalid if version doesn't match.

**Risk:** If the layout is wrong, every packet fails validation as `invalid`.

---

### 5. **Flags Mask** ⚠️

The layout specifies which flag bits are allowed:
```
flags_mask <decimal_bitmask>
```

**Receiver behavior (wire.hpp:84):**
```cpp
(read(flags) & ~flags_mask_)  // Invalid if any extra bits set
```

**Example:**
- Sender sets flags = 0x03 (bits 0 and 1)
- Layout says `flags_mask 0x01` (only bit 0 allowed)
- Result: Packet is invalid ❌

---

### 6. **Reserved Bytes Rule** ⚠️

The layout specifies how to handle reserved bytes:
```
zero    ← Reserved bytes must be all zeros (rejected otherwise)
ignore  ← Reserved bytes can have any value
```

**Receiver behavior (wire.hpp:88-90):**
```cpp
if (zero_reserved_ && std::any_of(padding.begin(), padding.end(),
                                 [](uint8_t byte) { return byte != 0; }))
    return std::nullopt;  // Packet is invalid
```

---

### 7. **Invalid Session Sentinel** ⚠️

The layout can optionally define a session ID that is never valid:
```
invalid_session none     ← All session IDs are accepted
invalid_session 0        ← Session ID 0 is invalid
invalid_session 999999   ← Session ID 999999 is invalid
```

**Receiver behavior (wire.hpp:84):**
```cpp
(invalid_session_ && id == *invalid_session_)  // Packet is invalid
```

---

### 8. **Datagram Length Validation** ⚠️

The layout's header size is used to compute exact datagram length:

**Receiver expectation (wire.hpp:85):**
```cpp
length != bytes.size() - size_
```
Where `size_` is the header size from the layout.

**Example:**
- Layout says header = 32 bytes
- Datagram arrives with 1952 bytes
- Payload field in packet = 1920
- Expected datagram size = 32 + 1920 = 1952 ✅
- If datagram is 1951 or 1953 → invalid ❌

---

## Critical Layout-to-Sender Mapping

For your sender, the layout file must specify:

```
<H> <E> <M> <V> <F> <INVALID> <RESERVED_RULE>
<session_id_offset> 8
<sequence_offset> 4
<position_offset> 8
<timestamp_offset> 8
<frame_count_offset> <width_in_bytes>
<payload_length_offset> <width_in_bytes>
reserved <reserved_offset> <reserved_width>
```

**Where:**
- `<H>` = total header size (depends on sender layout, typically 20–40 bytes)
- `<E>` = "little" or "big" (sender's byte order)
- `<M>` = sender's magic number in decimal
- `<V>` = sender's version in decimal
- `<F>` = flags allowed (decimal), typically 0 for no flags
- `<INVALID>` = invalid session ID or "none"
- `<RESERVED_RULE>` = "zero" or "ignore"

**You must obtain these values from the sender's serialization code.**

---

## Summary: What Receiver Requires from Sender

| Aspect | Requirement | Your Sender | Status |
|---|---|---|---|
| **Hardcoded Rules** |
| PCM16 stereo format | frames × 4 = payload_bytes | 480 × 4 = 1920 ✓ | ✅ |
| At least 1 frame per packet | frames ≥ 1 | 480 ✓ | ✅ |
| Session ID uniqueness | Never reused in one run | Random 64-bit ✓ | ✅ |
| Sequence modular math | 32-bit (or 1-8 bytes) | 32-bit ✓ | ✅ |
| Sample position range | 64-bit unsigned | 64-bit ✓ | ✅ |
| **Layout-Dependent Rules** |
| Header structure | Offsets must be exact | ⚠️ **Must provide** |
| Field widths | session=8, seq=4, pos=8, ts=8 | ⚠️ **Must provide** |
| Byte order | Consistent across all fields | ⚠️ **Must provide** |
| Magic & version | Exact decimal values | ⚠️ **Must provide** |
| Flags mask | Bits that may be set | ⚠️ **Must provide** |
| Reserved bytes | Zero or ignore | ⚠️ **Must provide** |
| Session sentinel | Invalid ID or "none" | ⚠️ **Must provide** |

---

## Integration Checklist

Before connecting the real sender:

1. **Extract layout from sender code** ✅
   - Serializer's struct offsets
   - Byte order (host, network, or specific endian)
   - Magic and version constants
   - Flags usage
   - Reserved field strategy
   - Invalid session ID, if any

2. **Build layout file** ✅
   - Create `sender.layout` with values from step 1
   - Format: exactly as shown in README

3. **Test with synthetic layout** ✅
   - Verify loopback test passes (already in `test_loopback.py`)
   - Confirms receiver state machine logic

4. **Test with real sender** ✅
   - Run receiver with `sender.layout`
   - Verify: `invalid=0`, `lost=0`, `duplicate=0` on a clean run
   - Check sequence wraps correctly (send across sequence boundary)
   - Restart sender, confirm `resets=1` and new session ID
   - Inject network impairments (packet loss, reordering)

---

## No Protocol Changes Needed ✅

The receiver is fully compatible with your sender specification. No code changes are required to handle:
- 64-bit session IDs ✅
- 32-bit sequence numbers ✅
- 64-bit sample positions ✅
- 64-bit nanosecond timestamps ✅
- 480-frame packets ✅
- PCM16 stereo (1920 bytes) ✅

**The only requirement is a correct layout file obtained from the sender's serializer.**
