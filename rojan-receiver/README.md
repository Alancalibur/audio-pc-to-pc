# Rojan PC receiver validator

A C++20 IPv4 UDP console tool for checking a single PCM16 stereo sender. It processes one datagram at a time and reports observations once per second. The receiver uses the packet's frame count. At 48 kHz, 480 frames happen to span 10 ms. A frame always occupies four payload bytes.

## Connect the frozen sender

The field names and meanings are known. The sender's serialized byte offsets, widths, byte order, magic, version and field validity rules were unavailable. Supply them from the sender's serializer or wire header. The test fixture has its own synthetic layout. Use a datagram captured from the existing sender as the first integration check.

Create a plain-text layout with this token order. Numeric values are decimal. Put the actual values in place of the angle-bracket placeholders. Line breaks are optional and comments are unsupported.

```text
<header_bytes> <little|big> <magic_value> <version_value> <allowed_flags_mask> <invalid_session_id|none> <zero|ignore>
magic <offset> <bytes>
version <offset> <bytes>
flags <offset> <bytes>
session_id <offset> <bytes>
sequence_number <offset> <bytes>
sample_position <offset> <bytes>
sender_timestamp_ns <offset> <bytes>
frame_count <offset> <bytes>
payload_length <offset> <bytes>
reserved <offset> <bytes>
```

Offsets are zero-based. The header must be fully covered with disjoint fields. Scalars can span one to eight bytes. The flags mask specifies which individual bits the sender may set. Use `zero` for reserved bytes only if the contract requires zero and `none` for the invalid session sentinel only if all IDs are legal. The adapter supports a fixed header, one scalar byte order, one reserved region and at most one invalid session sentinel. If the sender uses another encoding or has additional flag/session rules, implement those rules in `WireLayout::decode` or substitute a decoder that produces the same `Header` values. Validate whether zero-frame packets are legal before integration. This implementation expects every datagram to carry at least one audio frame.

## Build and run

From a Windows developer terminal with CMake and an MSVC toolchain that supports C++20:

```powershell
cmake -S . -B build
cmake --build build --config Release
python test_loopback.py build/Release/receiver.exe
.\build\Release\receiver.exe sender.layout 0.0.0.0 5000 192.168.1.20 60
```

Replace the example port and sender address with the sender's configured values. Bind to `127.0.0.1` for same-PC capture or to the receiving PC's LAN address for PC-to-PC capture. The fourth argument optionally filters by sender IPv4 address. Pass `-` to accept any sender when supplying a duration. Without a duration the process runs until interrupted. On Linux the equivalent build is `g++ -std=c++20 -O2 receiver.cpp -o receiver`, followed by `python3 test_loopback.py ./receiver`.

## Processing flow and state machine

1. Receive a datagram into reusable socket storage and apply the optional source address filter.
2. Decode the scalar fields and validate magic, version, flags, reserved bytes, session sentinel and exact datagram length. Require `payload_length == frame_count * 4` and a representable exclusive frame end. Retain the sender timestamp in the decoded value for inspection.
3. The first valid packet moves the tracker from **Awaiting stream** to **Tracking**. A valid packet with a fresh session ID retires the existing ID and starts a new **Tracking** state with empty sequence history and timeline coverage. A packet from a retired ID leaves the current session intact. Session IDs must be unique for the validation run. When attaching after startup, the first valid datagram establishes the session baseline.
4. Classify the sequence and admit unique packets inside the supported history. For admitted packets, insert `[sample_position, sample_position + frame_count)` into the current session's interval union. Merged adjacent ranges represent continuous coverage. Intersections count as overlaps and late arrivals can fill previously uncovered frames.
5. Print cumulative counters alongside the current session's high-water marks.

## Data structures and statistics

| Interface or field | Meaning |
| --- | --- |
| `WireLayout::decode(span)` | Converts a borrowed datagram into optional decoded metadata after byte-level validation. |
| `Tracker::process(optional<Header>)` | Records one datagram from the admitted source and updates receiver state. |
| `Tracker::counters()`, `Tracker::session()` | Expose read-only references for use on the owner thread. |
| Sequence ring | Fixed array of unseen, present and missing entries. Its effective capacity is the smaller of 1,024 and half the sequence space, including the current head. |
| Coverage map | Ordered union of disjoint frame ranges, with total unique frames tracked incrementally. |
| `received`, `accepted`, `invalid` | Datagrams processed after IP filtering, datagrams admitted to the timeline, and datagrams failing validation or having ambiguous sequence distance. |
| `lost` | Sequence numbers inferred missing after a gap across the run, less any seen later within the ring. Missing slots that age out or belong to a retired session remain in this cumulative figure. Silence at the end of a stream provides no sequence evidence. |
| `duplicate`, `out_of_order`, `too_old` | Already-seen sequences within the window, newly accepted sequences behind the head, and datagrams behind the retained history, respectively. |
| `session_resets`, `retired_session` | Changes after the first session and valid datagrams carrying retired IDs, respectively. |
| `highest_sequence` | Raw sequence of the serial-order head. Its printed value can decrease on wrap. |
| `highest_sample_position`, `highest_sample_end` | Greatest admitted packet start and greatest exclusive end for the current session. |
| `gap_events`, `overlap_packets` | Admissions starting beyond the previous exclusive end, and admitted packets intersecting any previously covered frame. The first admission can register a leading gap. |
| `uncovered_frames` | Currently uncovered frame count in `[0, highest_sample_end)`. This includes any leading frames missed before the receiver joined. |

Serial comparison uses modular subtraction at the configured sequence width. A nonzero forward distance below half the sequence space advances the head. A distance of exactly half the space is ambiguous and rejected. Correct ordering assumes that forward jumps and delays stay below half the serial range. A forward jump adds its skipped count directly and updates at most one ring's worth of entries. The first packet supplies the sequence baseline. Packet gaps and sample gaps are independent, since the frame count may vary and the frame positions of missing packets are unknown.

## Ownership and eventual real-time use

The UDP receive loop owns the datagram buffer and lends it to the decoder for the duration of the call. The tracker receives header values. It owns the sequence ring, interval map, session history and counters. The socket buffer can be immediately reused once processing returns. The loop thread is the sole writer and reader of live tracking state, including timeline insertion and console reporting, so the tool needs no shared-state locks.

Keep operations that allocate, block, report, or mutate the interval map on the network side when adapting the tool. The validation map grows with the number of disjoint coverage intervals and the retired-ID set grows with the number of sessions. A future callback handoff can use a preallocated single-producer/single-consumer queue or equivalent fixed storage. Transfer slot ownership on publication with release/acquire synchronization and return it only after the consumer finishes. Include a session generation in published entries so the callback can discard previous-session work without clearing shared slots while either thread owns them. Keep reporting and the tracker itself outside the callback.

## PC-to-PC validation plan

1. Confirm the layout against a real sender datagram and check version, length, frame count, first sample position and byte order.
2. Run the synthetic loopback test on Windows. It covers sequence wrap, duplicates, late recovery, expired history, variable frame counts, gaps, overlaps, invalid lengths and session rollover.
3. Run the existing sender against the receiver on the same PC. Check that positions progress by each packet's frame count and that a clean run keeps the error counters at zero.
4. Repeat on a separate PC with the sender address filter enabled. Compare synthetic or captured test cases with the printed counters. Observe that a late packet can reduce both inferred packet loss and uncovered frames. Restart the sender and verify a session reset and fresh high-water marks.
5. Record the sender revision, matching layout and observed counters with the capture. Distinguish observed sequence gaps from confirmed network drops by checking sender-side emission and receiver-side socket delivery.

Verified here using Linux GCC with warnings treated as errors and local UDP loopback. Windows and the frozen sender require the integration checks above.
