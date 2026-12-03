# Implementation Verification: Transmitter → Receiver Synchronization

## Exact Field Mapping

Both implementations use identical byte offsets and big-endian encoding:

```
Field                 Offset  Width  Transmitter         Receiver (New folder/wire.hpp)
------                ------  -----  -----------         ---------
Magic                 0-3     4      kMagic              Check: 0x41, 0x55, 0x44, 0x50
Protocol Version      4       1      kProtocolVersion    Check: 1
Header Size           5       1      kHeaderSize         Check: 40
Flags                 6-7     2      WriteBigEndian(0)   Check: bytes[6]==0 && bytes[7]==0
Session ID            8-15    8      ReadBigEndian<u64>  read_be(8, 8)
Sequence Number       16-19   4      ReadBigEndian<u32>  read_be(16, 4) → uint32_t
Sample Position       20-27   8      ReadBigEndian<u64>  read_be(20, 8)
Timestamp (ns)        28-35   8      ReadBigEndian<u64>  read_be(28, 8)
Payload Size          36-37   2      ReadBigEndian<u16>  read_be(36, 2) → uint16_t
Reserved              38-39   2      ReadBigEndian<u16>  read_be(38, 2) → uint16_t
PCM Payload           40-1959 1920   subspan(40, 1920)   (derived from payload_size)
```

## Validation Checks (Identical Order)

### Transmitter's ParsePacket() → Receiver's decode()

```cpp
// 1. Datagram size check
Transmitter: datagram.size() != kDatagramSize
Receiver:    bytes.size() != kDatagramSize

// 2. Magic check
Transmitter: datagram[index] != kMagic[index] (loop 0-3)
Receiver:    bytes[0] != 0x41 || bytes[1] != 0x55 || bytes[2] != 0x44 || bytes[3] != 0x50

// 3. Protocol version check
Transmitter: std::to_integer<uint8_t>(datagram[4]) != kProtocolVersion
Receiver:    bytes[4] != 1

// 4. Header size check
Transmitter: std::to_integer<uint8_t>(datagram[5]) != kHeaderSize
Receiver:    bytes[5] != kHeaderSize (40)

// 5. Flags & reserved check
Transmitter: detail::ReadBigEndian<uint16_t>(datagram, 6) != 0 ||
             detail::ReadBigEndian<uint16_t>(datagram, 38) != 0
Receiver:    bytes[6] != 0 || bytes[7] != 0 (then read_be(38, 2) != 0)

// 6. Session ID extraction
Transmitter: packet.sessionId = detail::ReadBigEndian<uint64_t>(datagram, 8)
Receiver:    session = read_be(8, 8)

// 7. Session ID validation (non-zero)
Transmitter: if (packet.sessionId == 0) → PacketError::invalid_session_id
Receiver:    if (session == 0) → return std::nullopt

// 8. Sequence number extraction
Transmitter: packet.sequenceNumber = detail::ReadBigEndian<uint32_t>(datagram, 16)
Receiver:    sequence = static_cast<uint32_t>(read_be(16, 4))

// 9. Sample position extraction
Transmitter: packet.samplePosition = detail::ReadBigEndian<uint64_t>(datagram, 20)
Receiver:    position = read_be(20, 8)

// 10. Sample position validation
Transmitter: if (packet.samplePosition % kFramesPerPacket != 0) → invalid_sample_position
Receiver:    if (position % kFramesPerPacket != 0) → return std::nullopt

// 11. Timestamp extraction
Transmitter: packet.monotonicTimestampNs = detail::ReadBigEndian<uint64_t>(datagram, 28)
Receiver:    timestamp = read_be(28, 8)

// 12. Payload size extraction
Transmitter: const uint16_t payloadSize = detail::ReadBigEndian<uint16_t>(datagram, 36)
Receiver:    payload_size = static_cast<uint16_t>(read_be(36, 2))

// 13. Payload size validation
Transmitter: if (payloadSize != kPayloadSize) → PacketError::invalid_payload_size
Receiver:    if (payload_size != kPayloadSize) → return std::nullopt

// 14. Frame count DERIVATION (KEY SYNCHRONIZATION)
Transmitter: (implicit: 240 frames per kPayloadSize bytes)
Receiver:    frame_count = payload_size / kBytesPerFrame = 1920 / 4 = 240

// 15. Return result
Transmitter: return {PacketError::none, packet}
Receiver:    return Header{session, sequence, position, timestamp, frame_count, payload_size}
```

## Big-Endian Utility Functions

### Transmitter's ReadBigEndian (used in ParsePacket)
```cpp
template <typename UInt>
UInt ReadBigEndian(const std::span<const std::byte> input, const std::size_t offset) noexcept
{
    UInt value = 0;
    for (std::size_t index = 0; index < sizeof(UInt); ++index)
    {
        value = static_cast<UInt>(
            (value << 8) | std::to_integer<std::uint8_t>(input[offset + index]));
    }
    return value;
}
```

### Receiver's read_be (lambda in decode)
```cpp
const auto read_be = [&bytes](std::size_t offset, std::size_t width) -> std::uint64_t {
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < width; ++i)
        value = (value << 8) | bytes[offset + i];
    return value;
};
```

✅ **Equivalent behavior**: Both read bytes sequentially, shifting left and OR-ing each byte.

## Frame Count Derivation

**Transmitter approach**: 
- Expects payload size to be exactly `kPayloadSize` (1920 bytes)
- Frame count is implicit (240) based on the protocol constant

**Receiver approach**:
- Validates payload size matches `kPayloadSize` (1920 bytes)
- Derives frame count: `frame_count = kPayloadSize / kBytesPerFrame = 1920 / 4 = 240`

✅ **Result**: Both produce 240 frames per packet

## Protocol Constants Alignment

```cpp
// Transmitter (rojan-transmitter/udp_audio_packet.hpp)
inline constexpr std::size_t kHeaderSize = 40;
inline constexpr std::size_t kFramesPerPacket = 240;
inline constexpr std::size_t kBytesPerFrame = 2 * 2;  // 2 channels * 2 bytes
inline constexpr std::size_t kPayloadSize = 240 * 4;  // = 1920
inline constexpr std::size_t kDatagramSize = 40 + 1920;  // = 1960

// Receiver (New folder/wire.hpp)
inline constexpr std::size_t kBytesPerFrame = 2 * 2;  // 2 channels * 2 bytes
inline constexpr std::size_t kFramesPerPacket = 240;
inline constexpr std::size_t kHeaderSize = 40;
inline constexpr std::size_t kPayloadSize = 240 * 4;  // = 1920
inline constexpr std::size_t kDatagramSize = 40 + 1920;  // = 1960
```

✅ **All constants identical**

## Interoperability Guarantee

- ✅ Transmitter's `SerializePacket()` → Receiver's `decode()` ✓
- ✅ Transmitter's `PacketizeCallback()` → Receiver's `Tracker::process()` ✓
- ✅ Frame count derivation: 240 frames from 1920-byte payload ✓
- ✅ Packet format unchanged (frozen protocol) ✓
- ✅ CMake configuration simplified (no layout file needed) ✓
