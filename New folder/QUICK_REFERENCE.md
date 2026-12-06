# QUICK REFERENCE CARD

## THE EXACT COMMAND

```
receiver.exe 127.0.0.1 50000 - 60
```

---

## BUILD

```bash
# CMake (recommended)
cmake -B build && cmake --build build --config Release

# MSVC
cl /std:c++20 /EHsc /O2 receiver.cpp discovery_responder.cpp /link ws2_32.lib /OUT:receiver.exe

# GCC/Clang
g++ -std=c++20 -O2 receiver.cpp discovery_responder.cpp -pthread -o receiver -lws2_32
```

---

## RUN

```
receiver.exe 127.0.0.1 50000 - 60
```

---

## ARGUMENTS

| Position | Value | Meaning |
|----------|-------|---------|
| 1 | `127.0.0.1` | Bind address (localhost) |
| 2 | `50000` | Bind port (UDP) |
| 3 | `-` | Accept from any sender |
| 4 | `60` | Run for 60 seconds |

---

## KEY FACTS

- **Source**: Uses `transmitter/udp_audio_packet.hpp` as source of truth
- **Frame Count**: Derived from PCM payload (1920 / 4 = **240 frames**)
- **Validation**: All 13 checks match transmitter's `ParsePacket()`
- **Packet Format**: UNCHANGED (frozen protocol)
- **CMake**: Updated to use frozen protocol constants (no layout file)
- **Build**: Compiles with C++20, links ws2_32 on Windows

---

## EXPECTED OUTPUT

```
listening on 127.0.0.1:50000
received=120 accepted=120 lost=0 duplicate=0 out_of_order=0 invalid=0 session_resets=0 too_old=0 retired_session=0 overlap_packets=0 gap_events=0 session=1 highest_sequence=119 highest_sample_position=28800 highest_sample_end=28800 uncovered_frames=0
```
(Repeats every 1 second, then exits after 60 seconds)

---

## FILES

- ✅ `wire.hpp` - Frozen protocol decoder
- ✅ `receiver.cpp` - UDP listener
- ✅ `receiver.hpp` - Packet tracker
- ✅ `CMakeLists.txt` - Build config

---

## LOCATION

```
C:\Users\USER\Desktop\rojan-audio-project\New folder\
```

---

## TESTING

Terminal 1:
```bash
receiver.exe 127.0.0.1 50000 - 60
```

Terminal 2 (from transmitter/):
```bash
udp_transport_test.exe 127.0.0.1 50000
```

Both programs exchange packets using identical frozen protocol.
