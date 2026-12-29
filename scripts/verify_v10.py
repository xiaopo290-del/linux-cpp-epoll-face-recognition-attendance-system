"""Live v1.0 upgrade verification suite (schema, BLOB dual-write, SQLi, calibrated-cosine, net mode, token TTL)."""
import os
import secrets
import select
import socket
import struct
import subprocess
import time
from pathlib import Path


def wire(t: int, v: bytes = b"") -> bytes:
    return struct.pack("!II", t, len(v)) + v


def exact(s: socket.socket, n: int) -> bytes:
    buf = bytearray()
    while len(buf) < n:
        c = s.recv(n - len(buf))
        if not c:
            raise RuntimeError("short reply")
        buf.extend(c)
    return bytes(buf)


def reply(s: socket.socket):
    t, n = struct.unpack("!II", exact(s, 8))
    return t, exact(s, n)


def sql(q: str) -> str:
    env = dict(os.environ, MYSQL_PWD=os.environ["FACE_PASS"])
    return subprocess.check_output(
        ["mysql", "--no-defaults", "--socket=" + env["FACE_SOCKET"], "-u", env["FACE_USER"], env["FACE_DB"], "-NB", "-e", q],
        env=env, text=True
    ).strip()


def start(port: int, *extra, extra_env=None):
    env = dict(os.environ)
    if extra_env:
        env.update(extra_env)
    p = subprocess.Popen(["build/face_server", str(port), *extra], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, env=env)
    if not select.select([p.stdout], [], [], 30)[0]:
        p.kill(); p.wait(); raise TimeoutError("startup")
    line = p.stdout.readline().strip()
    assert line.startswith("ready"), line
    return p, line


def stop(p):
    p.terminate()
    assert p.wait(timeout=30) == 0


def client(port: int, *args, ok=True, pw="Pass123456!"):
    env = dict(os.environ, FACE_PORT=str(port))
    p = subprocess.run(["build/face_client", *args], input=pw + "\n", text=True, capture_output=True, timeout=60, env=env)
    out = (p.stdout + p.stderr).strip()
    assert (p.returncode == 0) == ok, (args, p.returncode, out)
    return out


def main():
    port = 19290
    pw = "V10SecurePass!"
    tag = secrets.token_hex(4)
    alice, admin = f"alice_{tag}", f"admin_{tag}"

    # (a) Schema verification
    role_type = sql("SELECT COLUMN_TYPE FROM information_schema.columns WHERE table_schema=DATABASE() AND table_name='user_info' AND column_name='role'")
    assert "normal" in role_type and "admin" in role_type, role_type
    fp_len = int(sql("SELECT CHARACTER_MAXIMUM_LENGTH FROM information_schema.columns WHERE table_schema=DATABASE() AND table_name='face_features' AND column_name='feature_path'"))
    assert fp_len >= 255, fp_len
    blob_type = sql("SELECT DATA_TYPE FROM information_schema.columns WHERE table_schema=DATABASE() AND table_name='face_features' AND column_name='feature_blob'")
    assert blob_type.lower() == "blob", blob_type
    idx_cnt = int(sql("SELECT COUNT(*) FROM information_schema.statistics WHERE table_schema=DATABASE() AND table_name='attendance' AND index_name='idx_attendance_user_time'"))
    assert idx_cnt == 2, idx_cnt
    print(f"[OK] Schema: role={role_type}, feature_path=VARCHAR({fp_len}), feature_blob={blob_type}, idx_cols={idx_cnt}")

    # (b) Admin role + normal register + 1056-byte dual-write consistency + net=parallel
    subprocess.run(["build/face_server", "--admin", admin], input=pw + "\n", text=True, check=True, timeout=10)
    p, ready = start(port)
    try:
        assert "net=parallel" in ready and "rule=euclidean" in ready, ready
        reg_out = client(port, "register", alice, "samples/a.jpg", pw=pw)
        assert reg_out == f"registered {alice}", reg_out

        # Verify role column
        r_admin = sql(f"SELECT role FROM user_info WHERE username='{admin}'")
        r_alice = sql(f"SELECT role FROM user_info WHERE username='{alice}'")
        assert r_admin == "admin" and r_alice == "normal", (r_admin, r_alice)

        # Verify 1056-byte feature_blob matches .state/f/<id>.bin byte-for-byte
        uid = sql(f"SELECT id FROM user_info WHERE username='{alice}'")
        blob_len = int(sql(f"SELECT OCTET_LENGTH(feature_blob) FROM face_features WHERE user_id={uid}"))
        assert blob_len == 1056, blob_len
        blob_hex = sql(f"SELECT LOWER(HEX(feature_blob)) FROM face_features WHERE user_id={uid}")
        file_hex = Path(f".state/f/{uid}.bin").read_bytes().hex()
        assert blob_hex == file_hex, "file vs BLOB mismatch"
        print(f"[OK] Dual-Write & Role: admin={r_admin}, normal={r_alice}, blob_len={blob_len}B, sha_match=EXACT")

        # (c) SQLi payloads rejected safely (MYSQL_STMT + input validation)
        users_before = int(sql("SELECT COUNT(*) FROM user_info"))
        for bad_user in ["admin' OR '1'='1", "x; DROP TABLE user_info;--", "a' UNION SELECT 1--"]:
            out_l = client(port, "mine", bad_user, ok=False, pw=pw)
            out_r = client(port, "register", bad_user, "samples/a.jpg", ok=False, pw=pw)
            assert len(out_l) > 0 and len(out_r) > 0, (out_l, out_r)
        out_e = client(port, "edit", admin, "1 OR 1=1", "2025-03-01 08:00:00", ok=False, pw=pw)
        assert len(out_e) > 0, out_e
        assert int(sql("SELECT COUNT(*) FROM user_info")) == users_before
        print("[OK] SQLi Defense: malicious username/edit payloads rejected, DB untouched")

        # (f) Token TTL expiry (15s TTL -> sleep 16s)
        with socket.create_connection(("127.0.0.1", port), 25) as s:
            s.sendall(wire(8, b"1:N"))
            t, tok = reply(s)
            assert t == 0 and len(tok) == 32, (t, tok)
            time.sleep(16.0)
            s.sendall(wire(9, tok))
            t, msg = reply(s)
            assert t == 1 and b"token" in msg.lower(), (t, msg)
        print("[OK] Token TTL: expired after 16s and rejected upload")
    finally:
        stop(p)

    # (d) --calibrated-cosine mode (cos >= 0.9100): same person PASS, different person REJECT
    p, ready = start(port, "--calibrated-cosine")
    try:
        assert "rule=calibrated-cosine" in ready and "cached=1" in ready, ready
        same_out = client(port, "punch", alice, "samples/a2.jpg", ok=True, pw=pw)
        assert "cosine=" in same_out and alice in same_out, same_out
        diff_out = client(port, "punch", alice, "samples/b.jpg", ok=False, pw=pw)
        assert len(diff_out) > 0, diff_out
        print(f"[OK] Calibrated Cosine (>=0.9100): same-person PASS ({same_out}), diff-person REJECT")
    finally:
        stop(p)

    # (e) FACE_SERIAL_NET=1 mode check
    p, ready = start(port, extra_env={"FACE_SERIAL_NET": "1"})
    try:
        assert "net=serial" in ready, ready
        assert client(port, "ping") == "pong"
        print(f"[OK] Serial/Parallel Toggle: {ready}")
    finally:
        stop(p)

    print("V10_VERIFY_PASS")


if __name__ == "__main__":
    main()
