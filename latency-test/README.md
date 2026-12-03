# UDP RTT Latency Probe

This small client/server measures UDP round-trip time (RTT), response loss,
and RTT variation between two Windows PCs. It sends 1000-byte datagrams by
default, matching the audio application's UDP datagram size.

## Build

From this directory:

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

## Run

On the PC that will echo probes:

```powershell
.\build\latency_probe.exe server 50001
```

Allow inbound UDP port `50001` through Windows Firewall on that PC.

On the other PC, replace `192.168.1.49` with the echo server PC's LAN IPv4
address:

```powershell
.\build\latency_probe.exe client 192.168.1.49 50001 500 20 1000 250
```

Arguments after the IP are port, probe count, interval in milliseconds,
datagram size in bytes, and per-probe timeout in milliseconds. The defaults
are `50001`, `500`, `20`, `1000`, and `250`.

Run once with audio streaming stopped for a baseline, then again while the
audio stream is active to see how load affects RTT variation and timeouts.
Keep both runs on the same wired/Wi-Fi setup for a fair comparison.

## What the result means

The reported RTT includes the forward and return network paths, plus endpoint
and echo-server scheduling. `median RTT / 2` is only a rough estimate if both
directions are similar; it is not measured one-way audio latency.

Big-O describes how an algorithm's resource use scales with input size. It
does not establish that the audio path is faster than a measured RTT. Audio
also adds capture, packetization, jitter-buffer, and playback-device delays.
Use this probe to compare network conditions, not as a substitute for an
end-to-end audio latency measurement.
