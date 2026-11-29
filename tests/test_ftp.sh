#!/usr/bin/env bash
# FTP server tests: build the native server + launcher in /tmp, start it on
# 127.0.0.1:0 (the launcher prints the bound port), then drive it with Python
# ftplib for listing, RETR/STOR, rename/delete, read-only refusals, traversal
# and symlink-escape rejection, and idle timeout.  Plain and ASan/UBSan builds.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"; WORK="${FTP_WORK:-/tmp/opencode/ftp-work}/run.$$"
CC="${CC:-cc}"; rm -rf "$WORK"; mkdir -p "$WORK"
command -v python3 >/dev/null 2>&1 || { echo "FAIL: python3 is required for the ftplib scenarios"; exit 1; }
cd "$ROOT"
SRCS=(
    tests/test_ftp.c
    src/net/ftp_server.c
    src/net/ftp_server_cmd.c
    src/net/ftp_server_data.c
    src/net/ftp_server_fs.c
    src/net/ftp_server_socket.c
)
CFLAGS=(-std=c11 -D_POSIX_C_SOURCE=200809L -DFTP_IDLE_SECONDS=2
        -I"$ROOT/include" -Wall -Wextra -Werror -pthread)
FAIL=0; BIN=""; SERVER_PID=0; SERVER_PORT=""

cleanup() {
    if [ "$SERVER_PID" -gt 0 ] 2>/dev/null; then
        kill -TERM "$SERVER_PID" 2>/dev/null || true
        wait "$SERVER_PID" 2>/dev/null || true
    fi
    rm -rf "$WORK"
}
trap cleanup EXIT INT TERM

fail() { echo "  FAIL - $*"; FAIL=1; }

build() {
    local out=$1
    shift
    if ! "$CC" "${CFLAGS[@]}" "$@" -o "$out" "${SRCS[@]}"; then
        echo "FAIL compile $out"
        exit 1
    fi
}

start_server() {
    local tag=$1 user=$2 pass=$3 ro=$4
    : > "$WORK/$tag.log"
    "$BIN" "$WORK/root" 0 "$user" "$pass" "$ro" >"$WORK/$tag.log" 2>&1 &
    SERVER_PID=$!
    SERVER_PORT=""
    for _ in $(seq 1 100); do
        SERVER_PORT=$(awk '/^PORT /{print $2; exit}' "$WORK/$tag.log")
        [ -n "$SERVER_PORT" ] && return 0
        if ! kill -0 "$SERVER_PID" 2>/dev/null; then
            cat "$WORK/$tag.log"
            SERVER_PID=0
            return 1
        fi
        sleep 0.05
    done
    cat "$WORK/$tag.log"
    return 1
}

stop_server() {
    local tag=$1
    kill -TERM "$SERVER_PID" 2>/dev/null || true
    if ! wait "$SERVER_PID"; then
        cat "$WORK/$tag.log"
        SERVER_PID=0
        return 1
    fi
    SERVER_PID=0
    return 0
}

mkdir -p "$WORK/root/sub"
printf 'hello ftp\n' > "$WORK/root/hello.txt"
printf 'nested\n' > "$WORK/root/sub/nested.txt"
printf 'outside secret\n' > "$WORK/outside.txt"
ln -s /etc "$WORK/root/escape"

cat > "$WORK/client.py" <<'PY'
import ftplib
import io
import socket
import sys
import time

port = int(sys.argv[1])
user = sys.argv[2]
password = sys.argv[3]
mode = sys.argv[4]
root = sys.argv[5]

def connect():
    f = ftplib.FTP()
    f.connect("127.0.0.1", port, timeout=8)
    if user == "-":
        f.login()
    else:
        f.login(user, "" if password == "-" else password)
    return f

def recvline(sock):
    data = b""
    while not data.endswith(b"\n"):
        chunk = sock.recv(1)
        if not chunk:
            break
        data += chunk
    return data

def expect_550(command, ftp=None):
    ftp = ftp or connect()
    try:
        ftp.sendcmd(command)
    except ftplib.error_perm as exc:
        assert str(exc).startswith("550"), (command, str(exc))
    else:
        raise AssertionError("command unexpectedly accepted: " + command)

if mode == "rw":
    f = connect()
    assert f.pwd() == "/"
    names = f.nlst()
    assert "hello.txt" in names and "sub" in names, names
    lines = []
    f.retrlines("LIST", lines.append)
    assert any("hello.txt" in line for line in lines), lines
    assert f.size("hello.txt") == len("hello ftp\n")
    assert f.sendcmd("MDTM hello.txt").startswith("213 ")
    buf = io.BytesIO()
    f.retrbinary("RETR hello.txt", buf.write)
    assert buf.getvalue() == b"hello ftp\n"
    f.cwd("sub")
    assert f.pwd() == "/sub"
    assert "nested.txt" in f.nlst()
    assert "nested.txt" in f.nlst(".")
    f.sendcmd("CDUP")
    assert f.pwd() == "/"
    payload = b"x" * 5000
    f.storbinary("STOR upload.bin", io.BytesIO(payload))
    assert f.size("upload.bin") == len(payload)
    f.rename("upload.bin", "renamed.bin")
    assert f.size("renamed.bin") == len(payload)
    f.mkd("newdir")
    assert "newdir" in f.nlst()
    f.rmd("newdir")
    f.delete("renamed.bin")
    assert "renamed.bin" not in f.nlst()
    assert f.sendcmd("FEAT").startswith("211")
    assert "UNIX" in f.sendcmd("SYST")
    assert f.sendcmd("TYPE A").startswith("200")
    assert f.sendcmd("TYPE I").startswith("200")
    assert f.sendcmd("EPSV").startswith("229")
    assert f.sendcmd("NOOP").startswith("200")
    f.set_pasv(False)
    assert "hello.txt" in f.nlst()
    f.set_pasv(True)

    for cmd in ("RETR ../../etc/passwd", "RETR ../outside.txt", "CWD ..",
                "CWD /..", "STOR ../escape.txt", "DELE ../outside.txt",
                "RNFR ../outside.txt", "MKD ../newdir", "RMD ../x"):
        expect_550(cmd, f)
    try:
        f.retrbinary("RETR escape/passwd", lambda _: None)
    except ftplib.error_perm as exc:
        assert str(exc).startswith("550"), str(exc)
    else:
        raise AssertionError("symlink escape was served")

    other = connect()
    assert "hello.txt" in other.nlst()
    other.quit()

    raw = socket.create_connection(("127.0.0.1", port), timeout=8)
    assert recvline(raw).startswith(b"220")
    raw.sendall(b"USER test\r\n")
    assert recvline(raw).startswith(b"331")
    raw.sendall(b"PASS secret\r\n")
    assert recvline(raw).startswith(b"230")
    raw.sendall(b"NOOP\x01\r\n")
    assert recvline(raw).startswith(b"501")
    raw.sendall(b"QUIT\r\n")
    assert recvline(raw).startswith(b"221")
    raw.close()
    f.quit()

    wrong = ftplib.FTP()
    wrong.connect("127.0.0.1", port, timeout=8)
    try:
        wrong.login("test", "wrong")
    except ftplib.error_perm as exc:
        assert str(exc).startswith("530"), str(exc)
    else:
        raise AssertionError("wrong password accepted")
    wrong.close()

    # The server was built with FTP_IDLE_SECONDS=2.  A connected control
    # channel must receive 421 and be closed without a command.
    idle = socket.create_connection(("127.0.0.1", port), timeout=8)
    idle.settimeout(8)
    assert recvline(idle).startswith(b"220")
    start = time.time()
    data = b""
    while time.time() - start < 8:
        try:
            chunk = idle.recv(256)
        except socket.timeout:
            break
        if not chunk:
            break
        data += chunk
    assert b"421" in data, data
    assert time.time() - start >= 1.0
    idle.close()

elif mode == "ro":
    f = connect()
    assert "hello.txt" in f.nlst()
    buf = io.BytesIO()
    f.retrbinary("RETR hello.txt", buf.write)
    assert buf.getvalue() == b"hello ftp\n"
    for cmd in ("STOR nope.txt", "DELE hello.txt", "RNFR hello.txt",
                "RNTO renamed.txt", "MKD newdir", "RMD sub"):
        expect_550(cmd, f)
    assert f.size("hello.txt") == len("hello ftp\n")
    f.quit()
else:
    raise AssertionError("unknown mode " + mode)
PY

run_suite() {
    local bin=$1 label=$2
    BIN=$bin
    echo "== $label"

    if ! start_server rw test secret 0; then
        fail "$label: server did not start"
        return
    fi
    if ! python3 "$WORK/client.py" "$SERVER_PORT" test secret rw "$WORK/root"; then
        fail "$label: read-write ftplib scenario"
    fi
    if ! stop_server rw; then
        fail "$label: read-write server exit"
    fi

    if ! start_server ro - - 1; then
        fail "$label: read-only server did not start"
        return
    fi
    if ! python3 "$WORK/client.py" "$SERVER_PORT" - - ro "$WORK/root"; then
        fail "$label: read-only ftplib scenario"
    fi
    if ! stop_server ro; then
        fail "$label: read-only server exit"
    fi
}

build "$WORK/ftpd" -O2
build "$WORK/ftpd_san" -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer
run_suite "$WORK/ftpd" "plain"
ASAN_OPTIONS="detect_leaks=1:abort_on_error=1" \
UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1" \
    run_suite "$WORK/ftpd_san" "asan/ubsan"

if [ "$FAIL" -eq 0 ]; then
    echo "ok: FTP server tests passed (plain + ASan/UBSan)"
else
    echo "FAIL: FTP server tests"
fi
exit "$FAIL"
