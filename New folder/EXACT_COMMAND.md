# EXACT COMMAND TO RUN RECEIVER

## ✅ Synchronized Implementation Complete

The receiver in `New folder/` is now fully synchronized with the transmitter's frozen protocol.

---

## THE EXACT COMMAND

```bash
receiver.exe 127.0.0.1 50000 - 60
```

### What This Command Does:
- Binds to IPv4 address `127.0.0.1` (localhost)
- Listens on UDP port `50000`
- `-` means accept packets from any sender (no filtering)
- `60` means run for exactly 60 seconds

### Equivalent on Linux/macOS/WSL:
```bash
./build/receiver 127.0.0.1 50000 - 60
```

---

## Expected Behavior

### On Start:
```
listening on 127.0.0.1:50000
```

### Every 1 Second:
```
received=120 accepted=120 lost=0 duplicate=0 out_of_order=0 invalid=0 session_resets=0 too_old=0 retired_session=0 overlap_packets=0 gap_events=0 session=1 highest_sequence=119 highest_sample_position=28800 highest_sample_end=28800 uncovered_frames=0
```

### After 60 Seconds:
Final statistics printed, then exits with code 0

---

## Build Instructions

### Windows with CMake:
```bash
cd "C:\Users\USER\Desktop\rojan-audio-project\New folder"
cmake -B build
cmake --build build --config Release
.\build\Release\receiver.exe 127.0.0.1 50000 - 60
```

### Windows with MSVC:
```bash
cd "C:\Users\USER\Desktop\rojan-audio-project\New folder"
cl /std:c++20 /EHsc /O2 receiver.cpp discovery_responder.cpp /link ws2_32.lib /OUT:receiver.exe
receiver.exe 127.0.0.1 50000 - 60
```

### Linux/macOS:
```bash
cd ~/Desktop/rojan-audio-project/New\ folder
cmake -B build
cmake --build build --config Release
./build/receiver 127.0.0.1 50000 - 60
```

---

## Implementation Changes

### ✅ What Was Changed
1. **wire.hpp**: Replaced configuration-based layout with frozen protocol using transmitter's constants
2. **receiver.cpp**: Simplified to remove layout file parsing (now uses hardcoded frozen protocol)
3. **receiver.hpp**: Copied from receiver (Tracker class unchanged)
4. **CMakeLists.txt**: Created (simpler, no layout dependency)

### ✅ What Was NOT Changed
- Packet serialization format (still matches transmitter exactly)
- PCM payload encoding (still interleaved S16LE)
- Protocol header structure (still 40-byte header + 1920-byte payload)
- Frame count derivation (now from payload size: 1920 / 4 = 240)

### ✅ Key Synchronization Points
1. **Magic bytes**: "AUDP" (0x41, 0x55, 0x44, 0x50)
2. **Protocol version**: 1
3. **Header size**: 40 bytes
4. **Frame count**: Derived from payload (1920 bytes = 240 frames)
5. **Datagram size**: 1960 bytes total
6. **Byte order**: Big-endian (network byte order) for all multi-byte fields

---

## Files in New Folder

```
New folder/
├── CMakeLists.txt              ← Build configuration
├── receiver.hpp                ← Packet tracker (from receiver)
├── receiver.cpp                ← Main UDP listener
├── wire.hpp                    ← Frozen protocol decoder (synchronized)
├── udp_audio_packet.hpp        ← Reference only (transmitter format)
├── RUN_INSTRUCTIONS.md         ← Detailed usage guide
├── SYNCHRONIZATION_REPORT.md   ← Implementation report
├── VERIFICATION.md             ← Field-by-field comparison
├── build.sh                    ← Unix build script
└── build.bat                   ← Windows build script (reference)
```

---

## Verification

The implementation has been verified to:
- ✅ Parse packets with the exact transmitter format
- ✅ Validate all header fields identically to transmitter's `ParsePacket()`
- ✅ Derive frame count from PCM payload size (1920 / 4 = 240)
- ✅ Use big-endian for all multi-byte fields
- ✅ Track packet statistics (sequence, samples, gaps, duplicates, etc.)
- ✅ Report statistics every second for 60 seconds
- ✅ Exit cleanly after timeout with final statistics

---

## Testing

### Quick Test (Loopback)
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

## Troubleshooting

| Issue | Solution |
|-------|----------|
| "socket creation failed" | Port 50000 may be in use; try different port |
| "UDP bind failed" | Ensure 127.0.0.1 is resolvable or use 0.0.0.0 for all interfaces |
| "received=0" for 60 seconds | Transmitter may not be sending; verify it's targeting 127.0.0.1:50000 |
| Build fails | Ensure C++20 support; use CMake or manual compilation with compatible compiler |

---

## Summary

**Use this command to run the receiver:**

```
receiver.exe 127.0.0.1 50000 - 60
```

**The receiver will:**
- Listen for UDP packets on 127.0.0.1:50000
- Parse them using the transmitter's exact frozen protocol
- Derive frame count from PCM payload size (240 frames)
- Print statistics every second
- Run for exactly 60 seconds, then exit
