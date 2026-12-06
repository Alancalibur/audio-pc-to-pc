# Running the Synchronized Receiver

## Build the Receiver

### Option 1: Using CMake (Recommended)
```bash
cd "C:\Users\USER\Desktop\rojan-audio-project\New folder"
cmake -B build
cmake --build build --config Release
```

On Windows, received audio plays through the receiver PC's default playback
device after an approximately 10 ms packet prebuffer. No virtual audio device
is required.

### Option 2: Manual Compilation with MSVC
```bash
cd "C:\Users\USER\Desktop\rojan-audio-project\New folder"
cl /std:c++20 /EHsc /O2 receiver.cpp discovery_responder.cpp /link ws2_32.lib /OUT:receiver.exe
```

### Option 3: Manual Compilation with GCC/Clang
```bash
cd "C:\Users\USER\Desktop\rojan-audio-project\New folder"
g++ -std=c++20 -O2 receiver.cpp discovery_responder.cpp -pthread -o receiver -lws2_32
```

---

## RUN THE RECEIVER ON 127.0.0.1:50000 FOR 60 SECONDS

### Exact Command (Windows)
```bash
receiver.exe 127.0.0.1 50000 - 60
```

### Exact Command (Linux/macOS/WSL)
```bash
./build/receiver 127.0.0.1 50000 - 60
```

---

## Command-Line Arguments Explained

| Arg | Value | Purpose |
|-----|-------|---------|
| 1   | `127.0.0.1` | Bind address (localhost) |
| 2   | `50000` | Bind port |
| 3   | `-` | Sender filter: `-` means accept from any sender |
| 4   | `60` | Duration in seconds |

---

## Expected Output

The receiver will:
1. Print: `listening on 127.0.0.1:50000`
2. Every 1 second, print statistics:
```
received=120 accepted=120 lost=0 duplicate=0 out_of_order=0 invalid=0 session_resets=0 too_old=0 retired_session=0 overlap_packets=0 gap_events=0 session=1 highest_sequence=119 highest_sample_position=28800 highest_sample_end=28800 uncovered_frames=0
```

3. After 60 seconds, exit and print final statistics

### Statistics Fields

- **received**: Total packets received
- **accepted**: Valid packets processed
- **lost**: Sequence gaps detected
- **duplicate**: Duplicate sequence numbers
- **out_of_order**: Packets out of sequence but not duplicates
- **invalid**: Malformed packets
- **session_resets**: New session ID detected
- **too_old**: Packets too old to track
- **retired_session**: Packets from terminated session
- **overlap_packets**: Packets with overlapping sample ranges
- **gap_events**: Gaps detected in sample coverage

---

## Testing with the Transmitter

To test with the transmitter on the same machine:

### Terminal 1: Start the Receiver
```bash
receiver.exe 127.0.0.1 50000 - 60
```

### Terminal 2: Run the Transmitter (from transmitter)
```bash
udp_transport_test.exe 127.0.0.1 50000
```

Both programs will exchange packets using the frozen protocol. The receiver will:
- Parse each packet using the transmitter's exact wire format
- Derive frame count from PCM payload size
- Track packet arrival and sequence integrity
- Display statistics every second

---

## Files Changed in "New folder"

✅ **wire.hpp**: Updated to use frozen protocol with transmitter's `ParsePacket` logic
✅ **receiver.hpp**: Packet tracker (identical to receiver/receiver.hpp)
✅ **receiver.cpp**: UDP listener (simplified from configuration-based to frozen protocol)
✅ **CMakeLists.txt**: Build configuration for receiver executable

---

## Packet Format Verification

The receiver validates:
- ✅ Magic bytes: "AUDP" (0x41, 0x55, 0x44, 0x50)
- ✅ Protocol version: 1
- ✅ Header size: exactly 40 bytes
- ✅ Flags & reserved: must be 0x0000
- ✅ Session ID: non-zero (using 32-bit sequence masking)
- ✅ Payload size: exactly 1920 bytes
- ✅ Frame count: derived as 1920 / 4 = 240 frames
- ✅ Sample position: aligned to 240-frame boundaries
- ✅ All fields: big-endian (network byte order)
