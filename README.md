# Audio PC to PC

An experimental Windows audio-over-LAN project. The transmitter captures
system playback with WASAPI loopback and sends PCM audio over UDP; the receiver
plays the stream through the receiving computer's audio output.

## Components

- [`transmitter/`](./transmitter/) — WASAPI loopback transmitter,
  packet format, and transport tests.
- [`New folder/`](./New%20folder/) — receiver with WASAPI playback, protocol
  handling, and related tests and run instructions.
- [`receiver/`](./receiver/) — standalone receiver/validator
  implementation and protocol documentation.
- [`latency-test/`](./latency-test/) — separate UDP RTT probe for comparing
  network conditions. RTT is not end-to-end audio latency.

The project is under active development; use the component READMEs for
build and run instructions. Generated build directories, executables, logs,
and archives are intentionally excluded from version control.
