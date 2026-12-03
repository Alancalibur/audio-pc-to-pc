"""Exercise the receiver over UDP using a synthetic layout, independent of Rojan's sender."""
import pathlib
import socket
import struct
import subprocess
import sys
import tempfile

LAYOUT = """32 little 48879 1 0 0 zero
magic 0 2
version 2 1
flags 3 1
session_id 4 4
sequence_number 8 2
sample_position 10 8
sender_timestamp_ns 18 8
frame_count 26 2
payload_length 28 2
reserved 30 2
"""


def packet(seq, pos, frames, session=1, *, version=1, declared=None):
    size = 4 * frames
    return struct.pack("<HBBIHQQHH2x", 48879, version, 0, session, seq, pos, 0,
                       frames, size if declared is None else declared) + bytes(size)


def run(executable, packets):
    with tempfile.TemporaryDirectory() as directory, socket.socket(
        socket.AF_INET, socket.SOCK_DGRAM
    ) as udp:
        layout = pathlib.Path(directory) / "synthetic.layout"
        layout.write_text(LAYOUT, encoding="ascii")
        udp.bind(("127.0.0.1", 0))
        port = udp.getsockname()[1]
        udp.close()
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sender:
            with subprocess.Popen(
                [str(executable), str(layout), "127.0.0.1", str(port), "127.0.0.1", "1"],
                stdout=subprocess.PIPE, text=True
            ) as receiver:
                assert receiver.stdout.readline().strip() == "listening"
                for data in packets:
                    sender.sendto(data, ("127.0.0.1", port))
                stdout, _ = receiver.communicate(timeout=5)
                assert receiver.returncode == 0
        return {key: int(value) for key, value in
                (field.split("=") for field in stdout.splitlines()[-1].split())}


def expect(actual, **expected):
    assert all(actual[name] == value for name, value in expected.items()), (actual, expected)


if __name__ == "__main__":
    exe = pathlib.Path(sys.argv[1]).resolve()
    expect(run(exe, [
        packet(65534, 0, 240), packet(0, 720, 120),
        packet(65535, 240, 480), packet(65535, 240, 480),
        packet(1, 800, 80), packet(2, 900, 100),
        packet(3, 1000, 100, version=2), packet(3, 1000, 100, declared=1),
        packet(3, 1000, 100, session=0), b"",
        packet(32770, 1000, 10), packet(3, (1 << 64) - 1, 2),
    ]), received=12, accepted=5, lost=0, duplicate=1, out_of_order=1,
        invalid=6, session_resets=0, highest_sequence=2, highest_sample_position=900,
        highest_sample_end=1000, uncovered_frames=20, overlap_packets=1, gap_events=2)
    expect(run(exe, [
        packet(10, 0, 10), packet(2000, 100, 10),
        packet(11, 10, 10), packet(1999, 90, 10),
        packet(5, 0, 60, session=2), packet(2001, 110, 10),
    ]), received=6, lost=1988, too_old=1, out_of_order=1, retired_session=1,
        accepted=4, session_resets=1, session=2, highest_sequence=5,
        highest_sample_position=0, highest_sample_end=60, uncovered_frames=0)
    print("UDP loopback tests passed")
