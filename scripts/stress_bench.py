"""Comprehensive live Linux C++ face_server concurrency & 1:N gallery stress benchmark.

Measures:
  1. Short-command PING throughput & P50/P95/P99 latency across concurrency (1, 4, 8, 16, 32)
  2. Authenticated DB-backed LOGIN + NORMAL_QUERY throughput & P50/P95/P99 latency (tests DbPool + MYSQL_STMT)
  3. Concurrent 1:1 image recognition (punch) throughput & P50/P95/P99 latency across concurrency (1, 2, 4, 8)
  4. Long-Short command isolation: measure PING & NORMAL_QUERY latency while image pool is saturated
  5. 1:N gallery search benchmark (N=50 real distinct LFW identities enrolled via live server)
  6. Server RSS memory & open FD leak verification before/after all stress runs
"""
import concurrent.futures as cf
import json
import os
import secrets
import select
import socket
import struct
import subprocess
import sys
import time
from pathlib import Path


def wire(t: int, v: bytes = b"") -> bytes:
    return struct.pack("!II", t, len(v)) + v


def exact(s: socket.socket, n: int) -> bytes:
    buf = bytearray()
    while len(buf) < n:
        chunk = s.recv(n - len(buf))
        if not chunk:
            raise RuntimeError("short reply")
        buf.extend(chunk)
    return bytes(buf)


def reply(s: socket.socket):
    t, n = struct.unpack("!II", exact(s, 8))
    return t, exact(s, n)


def upload_frames(data: bytes, frame_type: int = 9) -> bytes:
    return b"".join(wire(frame_type, data[i:i + 1000]) for i in range(0, len(data), 1000)) + wire(frame_type)


def percentiles(lat_ms):
    if not lat_ms:
        return {"count": 0, "p50_ms": 0.0, "p95_ms": 0.0, "p99_ms": 0.0, "mean_ms": 0.0}
    s = sorted(lat_ms)
    n = len(s)
    def pct(p):
        idx = min(n - 1, max(0, int(round((p / 100.0) * (n - 1)))))
        return round(s[idx], 3)
    return {
        "count": n,
        "mean_ms": round(sum(s) / n, 3),
        "p50_ms": pct(50),
        "p95_ms": pct(95),
        "p99_ms": pct(99),
        "max_ms": round(s[-1], 3),
    }


def proc_metrics(pid: int):
    fds = len(os.listdir(f"/proc/{pid}/fd"))
    rss_kb = 0
    for line in Path(f"/proc/{pid}/status").read_text().splitlines():
        if line.startswith("VmRSS:"):
            rss_kb = int(line.split()[1])
            break
    return {"fd_count": fds, "rss_kb": rss_kb, "rss_mb": round(rss_kb / 1024.0, 2)}


def start_server(port: int, extra_env=None):
    env = dict(os.environ)
    if extra_env:
        env.update(extra_env)
    p = subprocess.Popen(
        ["build/face_server", str(port)],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        env=env,
    )
    if not select.select([p.stdout], [], [], 30)[0]:
        p.kill()
        out, err = p.communicate()
        raise RuntimeError(f"server startup timeout: {out} {err}")
    line = p.stdout.readline().strip()
    if not line.startswith("ready"):
        p.kill()
        out, err = p.communicate()
        raise RuntimeError(f"bad startup line: {line} | {err}")
    return p, line


def stop_server(p):
    p.terminate()
    try:
        rc = p.wait(timeout=30)
        return rc
    except subprocess.TimeoutExpired:
        p.kill()
        p.wait()
        return -9


def do_ping(addr):
    t0 = time.perf_counter()
    with socket.create_connection(addr, 10) as s:
        s.sendall(wire(13, b"bench"))
        t, v = reply(s)
        assert t == 0 and v == b"pong", (t, v)
    return (time.perf_counter() - t0) * 1000.0


def do_normal_query(addr, user: bytes, pw: bytes):
    t0 = time.perf_counter()
    with socket.create_connection(addr, 15) as s:
        s.sendall(wire(4, user) + wire(5, pw) + wire(10))
        t, v = reply(s)
        assert t == 0, (t, v)
    return (time.perf_counter() - t0) * 1000.0


def do_register(addr, user: bytes, pw: bytes, img_bytes: bytes):
    with socket.create_connection(addr, 30) as s:
        s.sendall(wire(2, user) + wire(3, pw) + wire(6))
        t, key = reply(s)
        assert t == 0, (t, key)
        s.sendall(wire(7, key) + upload_frames(img_bytes, 7))
        t, v = reply(s)
        assert t == 0, (t, v)
        return v.decode()


def do_punch_1v1(addr, user: bytes, pw: bytes, img_bytes: bytes):
    t0 = time.perf_counter()
    with socket.create_connection(addr, 45) as s:
        s.sendall(wire(4, user) + wire(5, pw) + wire(8))
        t, key = reply(s)
        assert t == 0, (t, key)
        s.sendall(wire(9, key) + upload_frames(img_bytes, 9))
        t, v = reply(s)
        if t != 0:
            return None, v.decode()
    return (time.perf_counter() - t0) * 1000.0, v.decode()


def do_scan_1vN(addr, img_bytes: bytes):
    t0 = time.perf_counter()
    with socket.create_connection(addr, 45) as s:
        s.sendall(wire(8, b"1:N"))
        t, key = reply(s)
        assert t == 0, (t, key)
        s.sendall(wire(9, key) + upload_frames(img_bytes, 9))
        t, v = reply(s)
    return (time.perf_counter() - t0) * 1000.0, t, v.decode()


def run_bench_round(label: str, port: int, extra_env=None, run_gallery: bool = False):
    addr = ("127.0.0.1", port)
    pw = b"BenchPass123!"
    img_a = Path("samples/a.jpg").read_bytes()
    img_a2 = Path("samples/a2.jpg").read_bytes()
    img_b = Path("samples/b.jpg").read_bytes()

    p, ready_line = start_server(port, extra_env=extra_env)
    result = {"label": label, "ready_line": ready_line, "extra_env": extra_env or {}}
    try:
        time.sleep(0.2)
        result["proc_start"] = proc_metrics(p.pid)
        tag = secrets.token_hex(3)
        u1 = f"bench_a_{tag}".encode()
        u2 = f"bench_b_{tag}".encode()
        do_register(addr, u1, pw, img_a)
        do_register(addr, u2, pw, img_b)
        # Warm up 1 punch so thread_local models / DB pool warm up
        lat0, msg0 = do_punch_1v1(addr, u1, pw, img_a2)
        assert lat0 is not None, msg0

        # 1. PING concurrency sweep
        ping_sweep = {}
        for conc in (1, 4, 8, 16, 32):
            n_reqs = 200 if conc >= 8 else 100
            t_start = time.perf_counter()
            with cf.ThreadPoolExecutor(max_workers=conc) as ex:
                lats = list(ex.map(lambda _: do_ping(addr), range(n_reqs)))
            elapsed = time.perf_counter() - t_start
            stats = percentiles(lats)
            stats["qps"] = round(n_reqs / elapsed, 2)
            stats["elapsed_s"] = round(elapsed, 3)
            ping_sweep[str(conc)] = stats
        result["ping_sweep"] = ping_sweep

        # 2. DB-backed LOGIN + NORMAL_QUERY sweep (tests DbPool + MYSQL_STMT vs per-op connect)
        query_sweep = {}
        for conc in (1, 4, 8, 16):
            n_reqs = 64 if conc >= 4 else 24
            t_start = time.perf_counter()
            with cf.ThreadPoolExecutor(max_workers=conc) as ex:
                lats = list(ex.map(lambda _: do_normal_query(addr, u1, pw), range(n_reqs)))
            elapsed = time.perf_counter() - t_start
            stats = percentiles(lats)
            stats["qps"] = round(n_reqs / elapsed, 2)
            stats["elapsed_s"] = round(elapsed, 3)
            query_sweep[str(conc)] = stats
        result["normal_query_sweep"] = query_sweep

        # 3. Concurrent 1:1 Image Recognition (punch) sweep
        punch_sweep = {}
        for conc in (1, 2, 4, 8):
            n_reqs = 16 if conc >= 2 else 8
            # Warmup all worker threads first
            t_start = time.perf_counter()
            def one_punch(i):
                return do_punch_1v1(addr, u1 if i % 2 == 0 else u2, pw, img_a2 if i % 2 == 0 else img_b)
            with cf.ThreadPoolExecutor(max_workers=conc) as ex:
                outs = list(ex.map(one_punch, range(n_reqs)))
            elapsed = time.perf_counter() - t_start
            lats = [x[0] for x in outs if x[0] is not None]
            errors = [x[1] for x in outs if x[0] is None]
            stats = percentiles(lats)
            stats["succeeded"] = len(lats)
            stats["rejected"] = len(errors)
            stats["qps"] = round(len(lats) / elapsed, 2)
            stats["elapsed_s"] = round(elapsed, 3)
            punch_sweep[str(conc)] = stats
        result["punch_1v1_sweep"] = punch_sweep

        # 4. Long-Short Command Isolation Test: saturate image pool with 4 concurrent workers
        # while simultaneously measuring 120 PING + 32 NORMAL_QUERY latencies
        stop_load = False
        heavy_done = [0]
        def heavy_worker(wid):
            while not stop_load:
                lat, _ = do_punch_1v1(addr, u1 if wid % 2 == 0 else u2, pw, img_a2 if wid % 2 == 0 else img_b)
                if lat is not None:
                    heavy_done[0] += 1
        with cf.ThreadPoolExecutor(max_workers=4) as hexec:
            futs = [hexec.submit(heavy_worker, i) for i in range(4)]
            time.sleep(0.15)
            t_p = time.perf_counter()
            with cf.ThreadPoolExecutor(max_workers=8) as pex:
                ping_under_load = list(pex.map(lambda _: do_ping(addr), range(120)))
            ping_load_s = time.perf_counter() - t_p

            t_q = time.perf_counter()
            with cf.ThreadPoolExecutor(max_workers=4) as qex:
                query_under_load = list(qex.map(lambda _: do_normal_query(addr, u1, pw), range(32)))
            query_load_s = time.perf_counter() - t_q

            stop_load = True
            for f in futs:
                f.result(timeout=60)

        p_iso = percentiles(ping_under_load)
        p_iso["qps"] = round(len(ping_under_load) / ping_load_s, 2)
        q_iso = percentiles(query_under_load)
        q_iso["qps"] = round(len(query_under_load) / query_load_s, 2)
        result["isolation_under_heavy_cv"] = {
            "background_cv_jobs_completed": heavy_done[0],
            "ping_under_load": p_iso,
            "normal_query_under_load": q_iso,
        }

        # 5. Optional 1:N Gallery Identification Benchmark on real LFW identities
        if run_gallery and Path("lfw").is_dir():
            lfw_root = Path("lfw")
            # Pick 50 people with >= 2 images each
            gallery_people = []
            for person_dir in sorted(lfw_root.iterdir()):
                if not person_dir.is_dir():
                    continue
                imgs = sorted(person_dir.glob("*.jpg"))
                if len(imgs) >= 2:
                    gallery_people.append((person_dir.name, imgs[0], imgs[1]))
                if len(gallery_people) >= 70:
                    break
            enrolled = []
            for idx, (pname, enroll_img, probe_img) in enumerate(gallery_people):
                if len(enrolled) >= 50:
                    break
                uname = f"g{idx:03d}_{tag}".encode()
                try:
                    do_register(addr, uname, pw, enroll_img.read_bytes())
                    enrolled.append((uname.decode(), pname, probe_img))
                except AssertionError:
                    continue  # skip 0-face or multi-face LFW images cleanly

            # Probe all enrolled identities via 1:N scan
            hits, wrong_id, rejected = 0, 0, 0
            scan_lats = []
            for uname, pname, probe_img in enrolled:
                lat_ms, code, msg = do_scan_1vN(addr, probe_img.read_bytes())
                scan_lats.append(lat_ms)
                if code == 0:
                    parts = msg.split()
                    if len(parts) >= 3 and parts[2] == uname:
                        hits += 1
                    else:
                        wrong_id += 1
                else:
                    rejected += 1
            result["gallery_1vN"] = {
                "enrolled_identities": len(enrolled),
                "total_probes": len(enrolled),
                "top1_hits": hits,
                "wrong_identity": wrong_id,
                "rejected_or_unscored": rejected,
                "top1_accuracy": round(hits / max(1, len(enrolled)), 4),
                "scan_latency": percentiles(scan_lats),
            }

        # Wait briefly for sockets to close & measure final RSS/FD
        time.sleep(0.5)
        result["proc_end"] = proc_metrics(p.pid)
    finally:
        result["shutdown_rc"] = stop_server(p)
    return result


def main():
    mode = sys.argv[1] if len(sys.argv) > 1 else "v10"
    out_file = Path(sys.argv[2]) if len(sys.argv) > 2 else Path("stress_bench_result.json")
    all_res = {"mode": mode, "runs": []}
    if mode == "v09":
        all_res["runs"].append(run_bench_round("v0.9_baseline_2w_serial_no_pool", 19191, {}, run_gallery=False))
    else:
        # Controlled A/B comparison on v1.0:
        # Run 1: Serialized net_lock (FACE_SERIAL_NET=1, 4 workers)
        all_res["runs"].append(run_bench_round(
            "v1.0_4w_serial_net_ab", 19192,
            {"FACE_IMG_WORKERS": "4", "FACE_CTRL_WORKERS": "4", "FACE_SERIAL_NET": "1", "FACE_DB_POOL_SIZE": "8"},
            run_gallery=False,
        ))
        # Run 2: Lock-Free Thread-Local ResNet (FACE_SERIAL_NET=0, 4 workers) + 1:N Gallery
        all_res["runs"].append(run_bench_round(
            "v1.0_4w_parallel_threadlocal_resnet", 19193,
            {"FACE_IMG_WORKERS": "4", "FACE_CTRL_WORKERS": "4", "FACE_SERIAL_NET": "0", "FACE_DB_POOL_SIZE": "8"},
            run_gallery=True,
        ))
    out_file.write_text(json.dumps(all_res, indent=2, ensure_ascii=False), encoding="utf-8")
    print(json.dumps(all_res, indent=2, ensure_ascii=False))


if __name__ == "__main__":
    main()
