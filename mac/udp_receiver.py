"""
Receives the bin's UDP stream on the Mac and reports frame rate, dropped frames and jitter.

1. Join the Wi-Fi network "trashbin" on the Mac.
2. python udp_receiver.py            (fake frames from USE_CAMERA 0)
   python udp_receiver.py --show     (real camera: also shows the video)

Needs: pip install numpy opencv-python   (opencv only for --show)
"""
import argparse
import socket
import struct
import time

BIN_ADDR = ("192.168.4.1", 5005)
HDR = struct.Struct("<2sIHHII")        # magic, frame, idx, count, ts_ms, len  (18 bytes)

ap = argparse.ArgumentParser()
ap.add_argument("--show", action="store_true", help="decode JPEG frames and show them")
args = ap.parse_args()

sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4 * 1024 * 1024)
sock.bind(("", 5006))
sock.settimeout(0.5)

if args.show:
    import cv2
    import numpy as np

frames = {}                 # frame id -> [count, chunks dict, ts_ms, len]
last_done = -1
done = dropped = 0
gaps = []
cap_gaps = []          # spacing between captures on the ESP32 (ms)
delays = []            # arrival time minus capture time (ms, relative)
prev_ts = None
min_offset = None
t_log = t_hello = 0.0
t_prev = None

print("Sending HELLO to the bin. Make sure the Mac is on the 'trashbin' Wi-Fi.")
while True:
    # now = time.monotonic()
    # if now - t_hello > 1.0:                       # keep telling the bin where to send
    #     sock.sendto(b"HELLO", BIN_ADDR)
    #     t_hello = now

    try:
        pkt, _ = sock.recvfrom(2048)
    except socket.timeout:
        continue
    if len(pkt) < HDR.size:
        continue
    magic, fid, idx, count, ts_ms, flen = HDR.unpack_from(pkt)
    if magic != b"TB" or fid <= last_done:
        continue

    entry = frames.setdefault(fid, [count, {}, ts_ms, flen])
    entry[1][idx] = pkt[HDR.size:]
    if len(entry[1]) < count:
        continue

    # Frame complete: anything older that never completed counts as dropped.
    if last_done >= 0:
        dropped += fid - last_done - 1
    stale = [f for f in frames if f < fid]
    for f in stale:
        del frames[f]
    data = b"".join(entry[1][i] for i in range(count))
    del frames[fid]
    last_done = fid
    done += 1

    t = time.monotonic()
    if t_prev is not None:
        gaps.append((t - t_prev) * 1000)
    t_prev = t
    arrival_ms = t * 1000
    if prev_ts is not None:
        cap_gaps.append(entry[2] - prev_ts)          # entry[2] is ts_ms
    prev_ts = entry[2]
    offset = arrival_ms - entry[2]                   # clocks differ; only changes matter
    min_offset = offset if min_offset is None else min(min_offset, offset)
    delays.append(offset - min_offset)

    if args.show and data[:2] == b"\xff\xd8":
        img = cv2.imdecode(np.frombuffer(data, np.uint8), cv2.IMREAD_COLOR)
        if img is not None:
            cv2.imshow("bin camera", img)
            if cv2.waitKey(1) & 0xFF == 27:
                break

    if t - t_log > 2.0:
        if gaps:
            g = sorted(gaps)
            p95 = g[int(len(g) * 0.95) - 1] if len(g) > 1 else g[0]
            print(f"{done / (t - t_log) if t_log else 0:6.1f} fps | dropped {dropped:4d} | "
                  f"gap avg {sum(g) / len(g):5.1f} ms, p95 {p95:5.1f} ms, max {g[-1]:5.1f} ms | "
                  f"{flen} B/frame")
            if cap_gaps and delays:
                c, d = sorted(cap_gaps), sorted(delays)
                print(f"      ESP32 capture gap p95 {c[int(len(c)*0.95)-1]:5.1f} ms, max {c[-1]:5.1f} ms | "
                        f"extra delay p95 {d[int(len(d)*0.95)-1]:5.1f} ms, max {d[-1]:5.1f} ms")
        done = dropped = 0
        gaps.clear()
        cap_gaps.clear()
        delays.clear()
        t_log = t