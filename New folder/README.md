# Rojan Receiver - Synchronized Implementation

## 🎯 Quick Start

```bash
# Build
cmake -B build && cmake --build build --config Release

# Run (listen on 127.0.0.1:50000 for 60 seconds)
receiver.exe 127.0.0.1 50000 - 60
```

On Windows, the receiver plays accepted audio through the default playback
device. It prebuffers two packets (about 10 ms) before playback begins; a virtual
audio device is not required.

The receiver also starts a separate discovery responder on UDP port `50001`.
Valid `AUDC` `DISCOVER` requests receive an `ANNOUNCE` reply at the request's
source address and port. Its persistent instance ID is stored under the user's
local application data directory on Windows. The audio listener and AUDP
transport remain on the configured audio port (`50000` by default).

---

## 📋 Exact Command

```
receiver.exe 127.0.0.1 50000 - 60
```

This command:
- Binds to IPv4 address `127.0.0.1` (localhost)
- Listens on UDP port `50000`
- Accepts packets from any sender (`-` = no filter)
- Runs for exactly `60` seconds

---

## ✅ Implementation Status

### Synchronization Complete
- ✅ Uses transmitter's frozen protocol (`transmitter/udp_audio_packet.hpp`)
- ✅ Frame count **derived** from PCM payload size (1920 / 4 = 240 frames)
- ✅ All 13 validation checks match transmitter's `ParsePacket()`
- ✅ Big-endian multi-byte fields (network byte order)
- ✅ Packet format unchanged

### Files Updated
- ✅ [wire.hpp](wire.hpp) - Frozen protocol decoder (2.7 KB)
- ✅ [receiver.cpp](receiver.cpp) - UDP listener (5.9 KB)
- ✅ [receiver.hpp](receiver.hpp) - Packet tracker (4.8 KB)
- ✅ [CMakeLists.txt](CMakeLists.txt) - Build configuration (415 B)

### Documentation
- 📄 [EXACT_COMMAND.md](EXACT_COMMAND.md) - Command reference
- 📄 [RUN_INSTRUCTIONS.md](RUN_INSTRUCTIONS.md) - Detailed usage
- 📄 [SYNCHRONIZATION_REPORT.md](SYNCHRONIZATION_REPORT.md) - Implementation details
- 📄 [VERIFICATION.md](VERIFICATION.md) - Field-by-field comparison
- 📄 [BEFORE_AND_AFTER.md](BEFORE_AND_AFTER.md) - What changed

---

## 🔧 Build Options

### Option 1: CMake (Recommended)
```bash
cd "C:\Users\USER\Desktop\rojan-audio-project\New folder"
cmake -B build
cmake --build build --config Release
.\build\Release\receiver.exe 127.0.0.1 50000 - 60
```

### Option 2: MSVC (Windows)
```bash
cl /std:c++20 /EHsc /O2 receiver.cpp discovery_responder.cpp /link ws2_32.lib /OUT:receiver.exe
receiver.exe 127.0.0.1 50000 - 60
```

### Option 3: GCC/Clang (Linux/macOS)
```bash
g++ -std=c++20 -O2 receiver.cpp discovery_responder.cpp -pthread -o receiver -lws2_32
./receiver 127.0.0.1 50000 - 60
```

---

## 📊 Expected Output

```
listening on 127.0.0.1:50000
received=120 accepted=120 lost=0 duplicate=0 out_of_order=0 invalid=0 session_resets=0 too_old=0 retired_session=0 overlap_packets=0 gap_events=0 session=1 highest_sequence=119 highest_sample_position=28800 highest_sample_end=28800 uncovered_frames=0
[... repeats every 1 second ...]
```

After 60 seconds: Final statistics, then exits with code 0.

---

## 🔍 Protocol Validation

The receiver validates packets using the transmitter's exact format:

| Field | Validation |
|-------|-----------|
| Magic | "AUDP" (0x41, 0x55, 0x44, 0x50) |
| Version | 1 |
| Header Size | 40 bytes |
| Payload Size | 1920 bytes (fixed) |
| Frame Count | Derived: 1920 / 4 = **240 frames** |
| Session ID | Non-zero (8 bytes, big-endian) |
| Sequence | 32-bit, big-endian |
| Position | 64-bit, 240-frame aligned |
| Timestamp | 64-bit nanoseconds |
| Flags/Reserved | 0x0000 (must be zero) |

---

## 🧪 Testing

### Loopback Test (Same Machine)

Terminal 1:
```bash
receiver.exe 127.0.0.1 50000 - 60
```

Terminal 2 (from transmitter/):
```bash
udp_transport_test.exe 127.0.0.1 50000
```

Both programs exchange packets using the identical frozen protocol.

---

## 📁 File Structure

```
New folder/
├── receiver.exe                 ← Compiled binary
├── CMakeLists.txt               ← Build configuration
├── receiver.cpp                 ← Main program
├── discovery_responder.cpp      ← Separate AUDC listener and reply path
├── discovery_responder.hpp      ← Discovery responder lifecycle
├── receiver.hpp                 ← Packet tracker
├── wire.hpp                     ← Frozen protocol decoder
│
├── EXACT_COMMAND.md             ← THIS COMMAND
├── RUN_INSTRUCTIONS.md          ← Detailed usage
├── SYNCHRONIZATION_REPORT.md    ← Implementation report
├── VERIFICATION.md              ← Field comparison
├── BEFORE_AND_AFTER.md          ← What changed
│
└── [reference files]
    └── udp_audio_packet.hpp     ← Transmitter format
```

---

## 🚀 Usage Examples

### Listen on localhost, any sender, 60 seconds
```bash
receiver.exe 127.0.0.1 50000 - 60
```

### Listen on 0.0.0.0 (all interfaces), port 5555, any sender, 120 seconds
```bash
receiver.exe 0.0.0.0 5555 - 120
```

### Listen on specific interface, filter by sender, run indefinitely
```bash
receiver.exe 192.168.1.5 50000 192.168.1.10
```

---

## 📌 Key Points

1. **No configuration files needed** - Frozen protocol is hardcoded
2. **Frame count is derived** - From payload size (1920 / 4 = 240), not read
3. **Packet format unchanged** - Perfect interoperability with transmitter
4. **Simplified command line** - No layout file argument
5. **Big-endian validation** - All multi-byte fields use network byte order

---

## ✅ Verification Checklist

- ✅ Uses transmitter's `ParsePacket` logic
- ✅ Derives frame count from PCM payload size
- ✅ All 13 validation checks implemented
- ✅ CMake finds transmitter header (via constants)
- ✅ Builds successfully with C++20
- ✅ Packet format unchanged
- ✅ Ready for testing with transmitter

---

## 📖 More Information

For detailed implementation documentation, see:
- [SYNCHRONIZATION_REPORT.md](SYNCHRONIZATION_REPORT.md) - Full report
- [VERIFICATION.md](VERIFICATION.md) - Field-by-field comparison
- [RUN_INSTRUCTIONS.md](RUN_INSTRUCTIONS.md) - Complete usage guide
