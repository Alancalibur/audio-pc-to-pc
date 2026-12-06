# Audio PC to PC

An experimental Windows audio-over-LAN project. The transmitter captures
system playback with WASAPI loopback and sends PCM audio over UDP; the receiver
plays the stream through the receiving computer's audio output.

## Components

- [`transmitter/`](./transmitter/) — WASAPI loopback transmitter,
  packet format, and transport tests.
- [`New folder/`](./New%20folder/) — Windows receiver with WASAPI playback,
  AUDC discovery response, protocol handling, and related tests.
- [`receiver/`](./receiver/) — standalone receiver/validator
  implementation and protocol documentation.
- [`latency-test/`](./latency-test/) — separate UDP RTT probe for comparing
  network conditions. RTT is not end-to-end audio latency.

The project is under active development; use the component READMEs for
build and run instructions. Generated build directories, executables, logs,
and archives are intentionally excluded from version control.

## Desktop transmitter

The Windows desktop transmitter provides a status badge, validated and
remembered receiver IPv4, local interface details, stream format, live packet
and bitrate statistics, and per-channel peak meters. Its RMS display is an
estimate derived from sampled endpoint peak readings. The main content scrolls
vertically when it exceeds the window and relayouts when the window is resized.
WASAPI capture buffers are accumulated and sent as fixed 240-frame UDP packets,
independent of the frame count in each capture callback.
Build and run it from PowerShell:

```powershell
cd transmitter
cmake -S . -B build
cmake --build build --target audio_transmitter_gui
.\build\audio_transmitter_gui.exe
```

UDP does not provide a receiver connection handshake, so the UI reports that
streaming has started but cannot verify that the receiver is online. Interface
and local IP details are informational; they do not change the transmitter's
network behavior.

### Receiver discovery (Phase 1)

The transmitter discovers receivers through a separate UDP control channel on
port `50001`; the audio stream remains unchanged on port `50000`. A transmitter
broadcasts `DISCOVER` immediately at startup and every three seconds. Receivers
listen on `50001` and reply from that port with `ANNOUNCE`.

Control datagrams use this header:

| Field | Size | Description |
| --- | ---: | --- |
| Magic | 4 bytes | ASCII `AUDC` |
| Control version | 1 byte | `1` |
| Message type | 1 byte | `1` = `DISCOVER`, `2` = `ANNOUNCE` |
| Payload length | 2 bytes | Unsigned big-endian byte count |

`DISCOVER` has an empty payload. The `ANNOUNCE` payload contains the receiver
instance ID (`uint64`, big-endian), audio protocol version (`uint8`), audio port
(`uint16`, big-endian), device-name length (`uint8`), and the UTF-8 device name
(up to 96 bytes). The payload does not carry an IP address: the transmitter
uses the source address of the announcement and ignores packets from a source
port other than `50001`. It accepts only the current audio protocol version
and audio port `50000`.

Receivers are merged by instance ID, so a repeated announcement updates the
same row, including its source IP and last-seen time. A row expires after ten
seconds without an announcement. Selecting a row fills the existing receiver
IPv4 field; manual entry remains available. For example, the list may show
`Galaxy M22 | 192.168.1.112 | v1 | 0.1 s ago`.

The transmitter-side discovery service and UI are implemented here, and the
Windows PC receiver in [`New folder/`](./New%20folder/) responds to discovery
requests with its persistent instance ID and host name. The Android receiver
source is not included yet. This control channel does not add heartbeat or
online verification and does not modify audio packets or streaming behavior.
