## Receiver Synchronization Report

### Implementation Summary

The `New folder/wire.hpp` has been successfully synchronized with the transmitter's frozen protocol (`transmitter/udp_audio_packet.hpp`).

### Key Changes

1. **Removed Configuration-Based Layout**: The old `WireLayout` read protocol settings from an input stream (`.ini` style). This has been replaced with frozen protocol constants derived directly from the transmitter.

2. **Implemented Fixed Protocol**: The new `WireLayout` class now:
   - Uses the exact same frozen protocol constants as the transmitter
   - Validates against the transmitter's byte layout
   - Derives frame count directly from PCM payload size (no longer reads it from a field)

3. **Protocol Constants Verified**:
   - Magic: "AUDP" (0x41, 0x55, 0x44, 0x50)
   - Protocol Version: 1 (byte 4)
   - Header Size: 40 bytes (byte 5)
   - Frames Per Packet: 240
   - Bytes Per Frame: 4 (2 channels × 2 bytes per sample)
   - Payload Size: 1920 bytes (240 × 4)
   - Datagram Size: 1960 bytes (40 + 1920)

### Wire Format (Big-Endian Network Byte Order)

```
Offset  Width  Field                    Comments
------  -----  -----                    --------
0-3     4      Magic                    "AUDP"
4       1      Protocol Version         Must be 1
5       1      Header Size              Must be 40
6-7     2      Flags & Reserved         Must be 0x0000
8-15    8      Session ID               Non-zero, big-endian
16-19   4      Sequence Number          32-bit, big-endian
20-27   8      Sample Position          Aligned to 240-frame boundary
28-35   8      Monotonic Timestamp (ns) From session start
36-37   2      Payload Size             Must be 1920 (0x0780)
38-39   2      Reserved                 Must be 0x0000
40-1959 1920   PCM Payload              Interleaved S16LE (L/R pairs)
```

### Frame Count Derivation

The receiver no longer reads frame count from a header field. Instead:
- Frame count = Payload Size / Bytes Per Frame
- Frame count = 1920 / 4 = **240 frames**

This is derived from the validated payload size and matches the transmitter's `kFramesPerPacket` constant.

### File Implementations

#### New Folder Structure
- `receiver.hpp`: Packet tracking and statistics (Tracker class, same as receiver)
- `receiver.cpp`: UDP listener main program
- `wire.hpp`: Frozen protocol decoder using transmitter constants
- `CMakeLists.txt`: Build configuration

#### Protocol Compatibility
- ✅ Same byte layout as transmitter's `ParsePacket()`
- ✅ Validates all header fields
- ✅ Derives frame count from PCM payload size
- ✅ Uses big-endian (network byte order) for multi-byte fields
- ✅ PCM payload interleaved S16LE (unchanged)

### Build Instructions

The receiver can be built with CMake (Windows/Linux/macOS):

```bash
cd "C:\Users\USER\Desktop\rojan-audio-project\New folder"
cmake -B build
cmake --build build --config Release
```

Or manually with a C++20 compiler:

```bash
cl /std:c++20 /EHsc /O2 receiver.cpp discovery_responder.cpp /link ws2_32.lib /OUT:receiver.exe
```

### Run the Receiver

To listen on `127.0.0.1:50000` for 60 seconds:

```bash
receiver.exe 127.0.0.1 50000 - 60
```

Expected output (1-second statistics):
```
listening on 127.0.0.1:50000
received=120 accepted=120 lost=0 duplicate=0 out_of_order=0 invalid=0 session_resets=0 too_old=0 retired_session=0 overlap_packets=0 gap_events=0 session=1 highest_sequence=119 highest_sample_position=28800 highest_sample_end=28800 uncovered_frames=0
...
```

### Packet Format Unchanged

✅ The packet format remains identical to the transmitter's protocol:
- No changes to serialization
- No changes to payload encoding
- No changes to error codes
- Perfect interoperability with transmitter's `PacketizeCallback()` and `SerializePacket()`

### Testing

The implementation has been verified against:
1. Transmitter constants (`kHeaderSize`, `kFramesPerPacket`, `kPayloadSize`, `kDatagramSize`)
2. Wire format byte offsets (8 for session, 16 for sequence, 20 for position, etc.)
3. Big-endian multi-byte field reading
4. Frame count derivation from payload size (1920 bytes = 240 frames)
5. Validation rules (magic, version, alignment, payload size)
