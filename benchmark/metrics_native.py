#!/usr/bin/env python3
"""Native-operation CPU/RAM guardrail for Agent EJ.

Every case forks + execs the agent binary in isolation, waits with wait4(2)
to obtain the child's peak RSS and user/system CPU, and measures wall time
with time.monotonic_ns().  Stdout/stderr are captured to temp files so a
case cannot hide a crash or an invalid JSON result.

With EJ_METRICS=1 the binary also appends its own tool_metrics line to
agent-ej.log.  This script records the log size before each run and reads
only the newly appended bytes, so the user's log is never truncated.  The
in-process numbers are reported next to the external ones; only absurd
divergence fails a case.

Python 3 standard library only.  Fixtures are generated deterministically
under /tmp/opencode and removed on exit.
"""

import argparse
import json
import os
import platform
import random
import shlex
import shutil
import signal
import statistics
import subprocess
import sys
import tempfile
import time
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_THRESHOLDS = os.path.join(ROOT, "benchmark", "thresholds.json")
DEFAULT_JSON = os.path.join(ROOT, "benchmark", "last-run.json")
APK_PATH = os.path.join(ROOT, "android", "app", "build", "outputs",
                        "apk", "debug", "app-debug.apk")
ELF_TARGET = "/bin/ls"
FIXTURE_BASE = "/tmp/opencode"

MIB = 1024


class Case:
    __slots__ = ("name", "tool", "args", "variant", "pre")

    def __init__(self, name, tool, args, variant, pre=None):
        self.name = name
        self.tool = tool
        self.args = list(args)
        self.variant = variant
        self.pre = pre


def human_ns(ns):
    return round(ns / 1e6, 1)


def read_mem_total_kb():
    try:
        with open("/proc/meminfo", "r", encoding="ascii", errors="replace") as fh:
            for line in fh:
                if line.startswith("MemTotal:"):
                    return int(line.split()[1])
    except (OSError, ValueError, IndexError):
        pass
    return None


def git_commit():
    try:
        out = subprocess.run(["git", "-C", ROOT, "rev-parse", "HEAD"],
                             stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                             timeout=10, check=False)
        if out.returncode == 0:
            return out.stdout.decode("ascii", "replace").strip() or None
    except (OSError, subprocess.SubprocessError):
        pass
    return None


def tool_names(binary):
    try:
        out = subprocess.run([binary, "tools"], stdout=subprocess.PIPE,
                             stderr=subprocess.DEVNULL, timeout=30,
                             check=False)
        if out.returncode != 0:
            return set()
        defs = json.loads(out.stdout.decode("utf-8", "replace"))
        return {item["function"]["name"] for item in defs
                if isinstance(item, dict) and "function" in item}
    except (OSError, ValueError, KeyError, TypeError,
            subprocess.SubprocessError):
        return set()


def parse_timer_file(path):
    """Parse the last '%M %U %S' line written by GNU or busybox time."""
    last = None
    try:
        with open(path, "r", encoding="ascii", errors="replace") as fh:
            for line in fh:
                if line.strip():
                    last = line
    except OSError:
        return None
    if not last:
        return None
    parts = last.split()
    try:
        rss = int(float(parts[0]))
        user = float(parts[1])
        sys_ = float(parts[2])
    except (ValueError, IndexError):
        return None
    if rss < 0 or user < 0 or sys_ < 0:
        return None
    return rss, (user + sys_) * 1000.0


def find_timer():
    """Find a GNU-compatible time(1) (or busybox time) with -o and %M.

    A launcher is not just convenience: Linux carries the pre-exec RSS
    high-water mark of a fork+exec child into ru_maxrss, and Python's own
    interpreter would add ~5-10 MiB to every small tool.  time(1) forks from
    a tiny process, so its %M is the target's real peak.  wait4() remains the
    fallback and is always recorded.
    """
    candidates = []
    env = os.environ.get("EJ_TIME")
    if env:
        try:
            candidates.append(shlex.split(env))
        except ValueError:
            pass
    candidates.extend([["/usr/bin/time"], ["/bin/time"]])
    busybox = shutil.which("busybox")
    if busybox:
        candidates.append([busybox, "time"])
    true_bin = "/bin/true" if os.path.isfile("/bin/true") else \
        shutil.which("true")

    for cmd in candidates:
        if not cmd:
            continue
        exe = cmd[0]
        if not os.path.isabs(exe):
            exe = shutil.which(exe) or exe
        cmd = [exe] + cmd[1:]
        if not os.path.isfile(exe) or not os.access(exe, os.X_OK):
            continue
        if not true_bin:
            continue
        fd, path = tempfile.mkstemp(prefix="EJ_TIME.")
        os.close(fd)
        try:
            proc = subprocess.run(
                cmd + ["-o", path, "-f", "%M %U %S", true_bin],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                timeout=10, check=False)
            if proc.returncode == 0 and parse_timer_file(path):
                return cmd
        except (OSError, subprocess.SubprocessError):
            pass
        finally:
            try:
                os.unlink(path)
            except OSError:
                pass
    return None


# ---------------------------------------------------------------------------
# Deterministic fixtures
# ---------------------------------------------------------------------------

def _det_random(size, seed):
    rnd = random.Random(seed)
    if hasattr(rnd, "randbytes"):
        return rnd.randbytes(size)
    return bytes(rnd.getrandbits(8) for _ in range(size))


def _write_text(path, size, label):
    line = ("bench %s lorem ipsum dolor sit amet consectetur adipiscing elit "
            "sed do eiusmod tempor incididunt ut labore et dolore magna\n"
            % label).encode("ascii")
    block = line * max(1, (64 * 1024) // len(line))
    written = 0
    with open(path, "wb") as fh:
        while written < size:
            chunk = block[:min(len(block), size - written)]
            fh.write(chunk)
            written += len(chunk)


def make_tree(root, file_count, total_bytes):
    """Create a deterministic mixed text/binary tree of exactly total_bytes."""
    shutil.rmtree(root, ignore_errors=True)
    os.makedirs(root)
    if file_count <= 0:
        return
    base = total_bytes // file_count
    for i in range(file_count):
        size = base if i < file_count - 1 else total_bytes - base * (file_count - 1)
        size = max(size, 1)
        sub = "d%02d" % (i % 7)
        binary = (i % 3 == 0)
        ext = "bin" if binary else "txt"
        path = os.path.join(root, sub, "f%04d.%s" % (i, ext))
        os.makedirs(os.path.dirname(path), exist_ok=True)
        if binary:
            with open(path, "wb") as fh:
                fh.write(_det_random(size, 0xC0FFEE + i))
        else:
            _write_text(path, size, "f%04d" % i)


def make_reference_zip(src, out):
    if os.path.exists(out):
        os.unlink(out)
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
        for dirpath, dirnames, filenames in os.walk(src):
            dirnames.sort()
            for name in sorted(filenames):
                full = os.path.join(dirpath, name)
                arc = os.path.relpath(full, src)
                zf.write(full, arc)


def make_smali(root, count):
    shutil.rmtree(root, ignore_errors=True)
    os.makedirs(root)
    for i in range(count):
        method = "greet%04d" % i
        text = """\
.class public final Lbench/C%04d;
.super Ljava/lang/Object;
.source "C%04d.java"

.method public constructor <init>()V
    .registers 1
    invoke-direct {p0}, Ljava/lang/Object;-><init>()V
    return-void
.end method

.method public static %s(Ljava/lang/String;)Ljava/lang/String;
    .registers 3
    const-string v0, "bench-string-%04d"
    new-instance v1, Ljava/lang/StringBuilder;
    invoke-direct {v1}, Ljava/lang/StringBuilder;-><init>()V
    invoke-virtual {v1, v0}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v1, p0}, Ljava/lang/StringBuilder;->append(Ljava/lang/String;)Ljava/lang/StringBuilder;
    invoke-virtual {v1}, Ljava/lang/StringBuilder;->toString()Ljava/lang/String;
    move-object v0, v1
    return-object v0
.end method
""" % (i, i, method, i)
        with open(os.path.join(root, "C%04d.smali" % i), "w",
                  encoding="ascii") as fh:
            fh.write(text)


def assemble_reference(binary, src, out, cwd):
    if os.path.exists(out):
        os.unlink(out)
    proc = subprocess.run(
        [binary, "tool", "smali_assemble", "src_dir=%s" % src,
         "out_dex=%s" % out],
        cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        timeout=120, check=False)
    if proc.returncode != 0 or not os.path.exists(out):
        raise RuntimeError(
            "reference smali_assemble failed for %s (rc=%d): %s" %
            (src, proc.returncode,
             proc.stderr.decode("utf-8", "replace")[-400:]))


def _write_random(path, size, seed):
    """Write deterministic random bytes without allocating the whole file."""
    rnd = random.Random(seed)
    remaining = size
    with open(path, "wb") as fh:
        while remaining > 0:
            n = min(64 * 1024, remaining)
            if hasattr(rnd, "randbytes"):
                chunk = rnd.randbytes(n)
            else:
                chunk = bytes(rnd.getrandbits(8) for _ in range(n))
            fh.write(chunk)
            remaining -= n


def make_disk_tree(root, count):
    """A two-level directory tree with `count` small files."""
    shutil.rmtree(root, ignore_errors=True)
    for i in range(count):
        sub = os.path.join(root, "d%02d" % (i % 10),
                           "s%02d" % ((i // 10) % 10))
        os.makedirs(sub, exist_ok=True)
        _write_text(os.path.join(sub, "f%03d.txt" % i),
                    64 + (i * 37) % 4096, "disk%03d" % i)


def make_duplicate_tree(root, groups=25, size=4096):
    """25 pairs (50 duplicate files) plus 10 unique files."""
    shutil.rmtree(root, ignore_errors=True)
    for i in range(groups):
        sub = os.path.join(root, "g%02d" % (i % 5))
        os.makedirs(sub, exist_ok=True)
        data = _det_random(size + i * 37, 0xD00D + i)
        for tag in ("orig", "copy"):
            with open(os.path.join(sub, "%s%02d.bin" % (tag, i)), "wb") as fh:
                fh.write(data)
    unique = os.path.join(root, "unique")
    os.makedirs(unique, exist_ok=True)
    for i in range(10):
        _write_text(os.path.join(unique, "u%02d.txt" % i),
                    256 + i * 11, "unique%02d" % i)


def make_rename_tree(root, count):
    shutil.rmtree(root, ignore_errors=True)
    os.makedirs(root)
    for i in range(count):
        with open(os.path.join(root, "old_%03d.txt" % i), "w",
                  encoding="ascii") as fh:
            fh.write("rename %03d\n" % i)


def make_archive_tree(root, count):
    shutil.rmtree(root, ignore_errors=True)
    for i in range(count):
        sub = os.path.join(root, "a%02d" % (i % 5))
        os.makedirs(sub, exist_ok=True)
        _write_text(os.path.join(sub, "f%02d.txt" % i),
                    512 + (i * 53) % 2048, "archive%02d" % i)


def create_reference_archive(binary, src, out, cwd):
    if os.path.exists(out):
        os.unlink(out)
    proc = subprocess.run(
        [binary, "tool", "archive_create", "dir=%s" % src,
         "out=%s" % out, "overwrite=1"],
        cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        timeout=120, check=False)
    if proc.returncode != 0 or not os.path.exists(out):
        raise RuntimeError(
            "reference archive_create failed for %s (rc=%d): %s" %
            (src, proc.returncode,
             proc.stderr.decode("utf-8", "replace")[-400:]))


# ---------------------------------------------------------------------------
# Case construction
# ---------------------------------------------------------------------------

def build_cases(selected, names, work, binary, cwd):
    cases = []

    def add(name, tool, args, variant, pre=None):
        cases.append(Case(name, tool, args, variant, pre))

    common = "quick" in selected or "full" in selected
    if common:
        add("sysinfo", "sysinfo", ["interval_ms=0"], "common")
        add("elf_info", "elf_info", ["path=%s" % ELF_TARGET], "common")
        add("elf_symbols", "elf_symbols",
            ["path=%s" % ELF_TARGET, "limit=50000"], "common")
        add("elf_strings", "elf_strings",
            ["path=%s" % ELF_TARGET, "min=4", "limit=50000"], "common")

    for variant in ("quick", "full"):
        if variant not in selected:
            continue
        if variant == "quick":
            files, total = 20, 1 * MIB
            classes = 1
        else:
            files, total = 500, 20 * MIB
            classes = 200

        src = os.path.join(work, "zsrc_%s" % variant)
        ref_zip = os.path.join(work, "zref_%s.zip" % variant)
        created = os.path.join(work, "zcreated_%s.zip" % variant)
        zout = os.path.join(work, "zout_%s" % variant)
        make_tree(src, files, total)
        make_reference_zip(src, ref_zip)

        add("zip_create_%s" % variant, "zip_create",
            ["dir=%s" % src, "out=%s" % created], variant,
            pre=lambda p=created: os.path.exists(p) and os.unlink(p))
        add("zip_list_%s" % variant, "zip_list",
            ["path=%s" % ref_zip], variant)
        add("zip_test_%s" % variant, "zip_test",
            ["path=%s" % ref_zip], variant)
        add("zip_extract_%s" % variant, "zip_extract",
            ["path=%s" % ref_zip, "out=%s" % zout], variant,
            pre=lambda p=zout: shutil.rmtree(p, ignore_errors=True))

        smali = os.path.join(work, "smali_%s" % variant)
        ref_dex = os.path.join(work, "ref_%s.dex" % variant)
        diff_smali = os.path.join(work, "smali_diff_%s" % variant)
        diff_dex = os.path.join(work, "diff_%s.dex" % variant)
        made_dex = os.path.join(work, "made_%s.dex" % variant)
        make_smali(smali, classes)
        assemble_reference(binary, smali, ref_dex, cwd)
        # A real diff workload: one class carries a different const-string.
        shutil.copytree(smali, diff_smali)
        first = os.path.join(diff_smali, "C0000.smali")
        with open(first, "r", encoding="ascii") as fh:
            text = fh.read()
        with open(first, "w", encoding="ascii") as fh:
            fh.write(text.replace("bench-string-0000", "bench-string-diff"))
        assemble_reference(binary, diff_smali, diff_dex, cwd)

        add("smali_assemble_%s" % variant, "smali_assemble",
            ["src_dir=%s" % smali, "out_dex=%s" % made_dex], variant,
            pre=lambda p=made_dex: os.path.exists(p) and os.unlink(p))
        add("dex_stats_%s" % variant, "dex_stats",
            ["path=%s" % ref_dex], variant)
        add("dex_refs_find_%s" % variant, "dex_refs",
            ["path=%s" % ref_dex, "find=greet", "limit=100"], variant)
        add("dex_diff_%s" % variant, "dex_diff",
            ["path=%s" % ref_dex, "path_b=%s" % diff_dex], variant)

    if "quick" in selected:
        # MT-parity file/process/archive tools.  These are size-independent,
        # so they run in quick and all (not in the full-only size sweep).
        parity = os.path.join(work, "parity")
        os.makedirs(parity, exist_ok=True)

        hash_path = os.path.join(parity, "hash_8m.bin")
        _write_random(hash_path, 8 * MIB, 0x8A5)
        add("hash_file", "hash_file",
            ["path=%s" % hash_path, "algo=md5,sha1,sha256,crc32"], "quick")

        disk_root = os.path.join(parity, "disk")
        make_disk_tree(disk_root, 200)
        add("disk_usage", "disk_usage",
            ["root=%s" % disk_root, "depth=2", "limit=10"], "quick")

        dup_root = os.path.join(parity, "dups")
        make_duplicate_tree(dup_root, groups=25)
        add("find_duplicates", "find_duplicates",
            ["root=%s" % dup_root], "quick")

        rename_root = os.path.join(parity, "rename")
        make_rename_tree(rename_root, 100)
        add("batch_rename", "batch_rename",
            ["dir=%s" % rename_root, "pattern=old_",
             "replacement=new_", "prefix=pre_", "dry_run=1"], "quick")

        add("proc_list", "proc_list", ["limit=20"], "quick")
        add("term_exec", "term_exec", ["command=printf hi"], "quick")

        archive_root = os.path.join(parity, "archive")
        make_archive_tree(archive_root, 50)
        # Unmeasured tool-created reference: archive_list stays a usable
        # case even if the measured archive_create run fails.
        archive_ref = os.path.join(parity, "archive_ref.tar.gz")
        archive_made = os.path.join(parity, "archive_made.tar.gz")
        create_reference_archive(binary, archive_root, archive_ref, cwd)
        add("archive_create", "archive_create",
            ["dir=%s" % archive_root, "out=%s" % archive_made,
             "overwrite=1"], "quick",
            pre=lambda p=archive_made: os.path.exists(p) and os.unlink(p))
        add("archive_list", "archive_list",
            ["path=%s" % archive_ref], "quick")

    if common and os.path.isfile(APK_PATH):
        if "verify_apk" in names:
            add("verify_apk", "verify_apk", ["path=%s" % APK_PATH], "common")
        if "arsc_info" in names:
            add("arsc_info", "arsc_info", ["path=%s" % APK_PATH], "common")
        if "analyze_apk" in names:
            add("analyze_apk", "analyze_apk",
                ["path=%s" % APK_PATH], "common")
        if "quick" in selected and "apk_icon_list" in names:
            add("apk_icon_list", "apk_icon_list",
                ["path=%s" % APK_PATH], "quick")

    return cases


# ---------------------------------------------------------------------------
# Measurement
# ---------------------------------------------------------------------------

def read_internal(log_path, offset, tool):
    try:
        size = os.path.getsize(log_path)
        if size <= offset:
            return None
        with open(log_path, "rb") as fh:
            fh.seek(offset)
            data = fh.read()
    except OSError:
        return None
    for raw in reversed(data.splitlines()):
        try:
            outer = json.loads(raw.decode("utf-8", "replace"))
        except ValueError:
            continue
        if outer.get("event") != "tool_metrics":
            continue
        details = outer.get("details")
        if not isinstance(details, str):
            continue
        try:
            inner = json.loads(details)
        except ValueError:
            continue
        if inner.get("tool") == tool:
            return inner
    return None


def wait_child(pid, deadline_ns):
    while True:
        try:
            wpid, status, usage = os.wait4(pid, os.WNOHANG)
        except InterruptedError:
            continue
        if wpid == pid:
            return status, usage, False
        if time.monotonic_ns() > deadline_ns:
            for killer in (lambda: os.killpg(pid, signal.SIGKILL),
                           lambda: os.kill(pid, signal.SIGKILL)):
                try:
                    killer()
                except OSError:
                    pass
            while True:
                try:
                    wpid, status, usage = os.wait4(pid, 0)
                    break
                except InterruptedError:
                    continue
            return status, usage, True
        time.sleep(0.001)


def run_once(case, binary, cwd, timeout_ms, run_dir, timer):
    if case.pre:
        case.pre()

    out_fd, out_path = tempfile.mkstemp(dir=run_dir, prefix="stdout.")
    err_fd, err_path = tempfile.mkstemp(dir=run_dir, prefix="stderr.")
    metrics_fd, metrics_path = tempfile.mkstemp(dir=run_dir, prefix="timer.")
    os.close(metrics_fd)
    log_path = os.path.join(cwd, "agent-ej.log")
    try:
        log_before = os.path.getsize(log_path)
    except OSError:
        log_before = 0

    env = os.environ.copy()
    env["EJ_METRICS"] = "1"
    argv = [binary, "tool", case.tool] + case.args
    if timer:
        argv = list(timer) + ["-o", metrics_path, "-f", "%M %U %S"] + argv
    start_ns = time.monotonic_ns()
    timed_out = False
    try:
        pid = os.fork()
    except OSError as exc:
        for fd in (out_fd, err_fd):
            os.close(fd)
        for path in (out_path, err_path, metrics_path):
            os.unlink(path)
        return {"error": "fork failed: %s" % exc}

    if pid == 0:  # child
        try:
            os.setsid()
            devnull = os.open(os.devnull, os.O_RDONLY)
            os.dup2(devnull, 0)
            os.dup2(out_fd, 1)
            os.dup2(err_fd, 2)
            os.chdir(cwd)
            os.execve(argv[0], argv, env)
        except BaseException as exc:  # noqa: BLE001 - must not return
            try:
                os.write(2, ("exec failed: %s\n" % exc).encode("utf-8", "replace"))
            finally:
                os._exit(127)

    os.close(out_fd)
    os.close(err_fd)
    deadline = start_ns + max(1, timeout_ms) * 1000000
    status, usage, timed_out = wait_child(pid, deadline)
    wall_ns = time.monotonic_ns() - start_ns

    if os.WIFSIGNALED(status):
        rc = -os.WTERMSIG(status)
    else:
        rc = os.waitstatus_to_exitcode(status)

    try:
        with open(out_path, "rb") as fh:
            stdout = fh.read()
    except OSError:
        stdout = b""
    try:
        with open(err_path, "rb") as fh:
            stderr = fh.read()
    except OSError:
        stderr = b""
    os.unlink(out_path)
    os.unlink(err_path)

    timed = parse_timer_file(metrics_path)
    os.unlink(metrics_path)

    wait_rss = usage.ru_maxrss // 1024 if sys.platform == "darwin" \
        else int(usage.ru_maxrss)
    wait_cpu = round((usage.ru_utime + usage.ru_stime) * 1000.0, 3)
    timer_cpu = None
    if timed:
        rss_kb, timer_cpu = timed
        rss_source = "timer"
    else:
        rss_kb = wait_rss
        rss_source = "wait4"

    # Wall and CPU always include the launcher when one is used; it is a
    # single fork+exec and costs ~1-3 ms, while wait4 CPU is tick-accurate
    # for both small and large tools (busybox only prints %U/%S at 10 ms).
    internal = read_internal(log_path, log_before, case.tool)
    return {
        "rc": rc,
        "wall_ms": human_ns(wall_ns),
        "cpu_ms": wait_cpu,
        "rss_kb": rss_kb,
        "rss_wait4_kb": wait_rss,
        "cpu_wait4_ms": wait_cpu,
        "cpu_timer_ms": round(timer_cpu, 3) if timer_cpu is not None else None,
        "rss_source": rss_source,
        "stdout": stdout.decode("utf-8", "replace"),
        "stderr": stderr.decode("utf-8", "replace"),
        "internal": internal,
        "timed_out": timed_out,
    }


def median(values):
    return statistics.median(values) if values else None


def evaluate(case, runs, budget, repeat):
    reasons = []
    rc = 0
    for run in runs:
        if run.get("error"):
            reasons.append(run["error"])
            rc = 127
            continue
        if run["rc"] != 0:
            reasons.append("run rc=%d" % run["rc"])
            rc = run["rc"]
        if run["timed_out"]:
            reasons.append("timed out after %dms" % timeout_for(budget))
            rc = -9

    wall_ms = median([r["wall_ms"] for r in runs if "wall_ms" in r])
    cpu_ms = median([r["cpu_ms"] for r in runs if "cpu_ms" in r])
    rss_kb = max([r["rss_kb"] for r in runs if "rss_kb" in r] or [0])
    rss_source = runs[0].get("rss_source") if runs else None

    json_ok = True
    parsed = []
    for run in runs:
        if "stdout" not in run:
            json_ok = False
            continue
        text = run["stdout"].strip()
        try:
            obj = json.loads(text)
        except ValueError:
            json_ok = False
            reasons.append("stdout is not valid JSON")
            parsed.append(None)
            continue
        parsed.append(obj)
        if isinstance(obj, dict):
            err = obj.get("error")
            if err not in (None, "", False):
                reasons.append("tool error: %s" % str(err)[:160])
            for key in ("status", "rc"):
                val = obj.get(key)
                if isinstance(val, (int, float)) and val != 0:
                    reasons.append("tool reported %s=%s" % (key, val))
                    break

    if not json_ok:
        reasons.append("JSON validation failed")

    if "max_wall_ms" in budget and wall_ms is not None and \
            wall_ms > budget["max_wall_ms"]:
        reasons.append("wall_ms %.1f > %s" % (wall_ms, budget["max_wall_ms"]))
    if "max_cpu_ms" in budget and cpu_ms is not None and \
            cpu_ms > budget["max_cpu_ms"]:
        reasons.append("cpu_ms %.1f > %s" % (cpu_ms, budget["max_cpu_ms"]))
    if "max_rss_kb" in budget and rss_kb > budget["max_rss_kb"]:
        reasons.append("rss_kb %d > %s" % (rss_kb, budget["max_rss_kb"]))

    internals = [r["internal"] for r in runs
                 if isinstance(r.get("internal"), dict)]
    internal_summary = None
    deltas = None
    if internals:
        int_wall = median([i.get("wall_ms", 0) for i in internals])
        int_cpu = median([i.get("cpu_ms", 0) for i in internals])
        int_rss = max([i.get("rss_kb", 0) for i in internals])
        int_peak = max([i.get("peak_rss_kb", 0) for i in internals])
        internal_summary = {
            "wall_ms": int_wall, "cpu_ms": int_cpu,
            "rss_kb": int_rss, "peak_rss_kb": int_peak,
        }
        int_limit = max(int_rss, int_peak)
        deltas = {
            "wall_ms": round(wall_ms - int_wall, 1) if wall_ms is not None else None,
            "cpu_ms": round(cpu_ms - int_cpu, 1) if cpu_ms is not None else None,
            "rss_kb": rss_kb - int_limit,
            "rss_vs_end_kb": rss_kb - int_rss,
        }
        # External peaking much higher than the in-process peak means the
        # tool_metrics numbers cannot describe the real process footprint.
        if int_limit > 0 and rss_kb > 2 * int_limit + 8 * MIB:
            reasons.append("external RSS %dKB > 2x internal %dKB + 8MiB"
                           % (rss_kb, int_limit))
        if int_wall is not None and wall_ms is not None and \
                abs(wall_ms - int_wall) > 2000:
            reasons.append("wall divergence %.1fms vs internal %sms"
                           % (wall_ms, int_wall))

    return {
        "case": case.name,
        "tool": case.tool,
        "variant": case.variant,
        "args": case.args,
        "repeat": repeat,
        "rc": rc,
        "wall_ms": wall_ms,
        "cpu_ms": cpu_ms,
        "rss_kb": rss_kb,
        "rss_source": rss_source,
        "json_ok": json_ok,
        "budget": budget,
        "internal": internal_summary,
        "delta": deltas,
        "result": "pass" if not reasons else "fail",
        "reasons": reasons,
        "runs": [{
            "rc": r.get("rc"), "wall_ms": r.get("wall_ms"),
            "cpu_ms": r.get("cpu_ms"), "rss_kb": r.get("rss_kb"),
            "rss_wait4_kb": r.get("rss_wait4_kb"),
            "cpu_wait4_ms": r.get("cpu_wait4_ms"),
            "cpu_timer_ms": r.get("cpu_timer_ms"),
            "rss_source": r.get("rss_source"),
            "timed_out": r.get("timed_out"),
            "stdout_tail": r.get("stdout", "")[:300],
            "stderr_tail": r.get("stderr", "")[:300],
            "internal": r.get("internal"),
        } for r in runs],
        "_stdout": [r.get("stdout", "") for r in runs],
        "_stderr": [r.get("stderr", "") for r in runs],
        "_parsed": parsed,
    }


def timeout_for(budget):
    wall = budget.get("max_wall_ms")
    if wall:
        return int(max(30000, min(300000, wall * 5)))
    return 120000


# ---------------------------------------------------------------------------
# Thresholds / reporting
# ---------------------------------------------------------------------------

def load_thresholds(path):
    with open(path, "r", encoding="utf-8") as fh:
        doc = json.load(fh)
    table = doc.get("cases", doc)
    if not isinstance(table, dict):
        raise ValueError("thresholds must be a JSON object")
    return {k: v for k, v in table.items() if isinstance(v, dict)}


def budget_for(name, table):
    budget = dict(table.get("default", {}))
    budget.update(table.get(name, {}))
    return budget


def budget_text(budget):
    parts = []
    if "max_wall_ms" in budget:
        parts.append("wall<=%g" % budget["max_wall_ms"])
    if "max_cpu_ms" in budget:
        parts.append("cpu<=%g" % budget["max_cpu_ms"])
    if "max_rss_kb" in budget:
        parts.append("rss<=%d" % budget["max_rss_kb"])
    return " ".join(parts) if parts else "-"


def print_table(records):
    headers = ("case", "rc", "wall_ms", "cpu_ms", "rss_kb", "budget", "result")
    rows = []
    for rec in records:
        rows.append((
            rec["case"],
            str(rec["rc"]),
            "-" if rec["wall_ms"] is None else "%.1f" % rec["wall_ms"],
            "-" if rec["cpu_ms"] is None else "%.1f" % rec["cpu_ms"],
            str(rec["rss_kb"]),
            budget_text(rec["budget"]),
            rec["result"],
        ))
    widths = [len(h) for h in headers]
    for row in rows:
        for i, cell in enumerate(row):
            widths[i] = max(widths[i], len(cell))
    fmt = "  ".join("{:<%d}" % w for w in widths)
    print(fmt.format(*headers))
    print("  ".join("-" * w for w in widths))
    for row in rows:
        print(fmt.format(*row))


def write_json(path, payload):
    parent = os.path.dirname(os.path.abspath(path))
    os.makedirs(parent, exist_ok=True)
    tmp = "%s.tmp.%d" % (path, os.getpid())
    with open(tmp, "w", encoding="utf-8") as fh:
        json.dump(payload, fh, indent=2, sort_keys=False)
        fh.write("\n")
    os.replace(tmp, path)


# ---------------------------------------------------------------------------
# Main
# ---------------------------------------------------------------------------

def main(argv=None):
    parser = argparse.ArgumentParser(
        description="Measure wall time, CPU and peak RSS of native Agent EJ "
                    "tools and enforce per-case budgets.")
    parser.add_argument("--binary", default="./agent-ej",
                        help="agent-ej binary (default: ./agent-ej)")
    parser.add_argument("--suite", choices=("quick", "full", "all"),
                        default="quick", help="case set (default: quick)")
    parser.add_argument("--json", default=DEFAULT_JSON,
                        help="JSON report path (default: benchmark/last-run.json)")
    parser.add_argument("--repeat", type=int, default=1,
                        help="runs per case (default: 1)")
    parser.add_argument("--thresholds", default=DEFAULT_THRESHOLDS,
                        help="threshold JSON (default: benchmark/thresholds.json)")
    parser.add_argument("--verbose", action="store_true",
                        help="print internal/delta details and failure output")
    args = parser.parse_args(argv)

    if args.repeat < 1:
        parser.error("--repeat must be >= 1")

    cwd = os.getcwd()
    binary = os.path.abspath(args.binary)
    if not os.path.isfile(binary):
        print("skip: binary not found: %s (build it first)" % binary,
              file=sys.stderr)
        return 2
    if not os.access(binary, os.X_OK):
        print("skip: binary is not executable: %s" % binary, file=sys.stderr)
        return 2

    try:
        thresholds = load_thresholds(args.thresholds)
    except (OSError, ValueError) as exc:
        print("error: cannot load thresholds %s: %s" % (args.thresholds, exc),
              file=sys.stderr)
        return 2

    names = tool_names(binary)
    timer = find_timer()
    selected = {"quick", "full"} if args.suite == "all" else {args.suite}

    base = FIXTURE_BASE
    try:
        os.makedirs(base, exist_ok=True)
    except OSError:
        base = tempfile.gettempdir()
    work = tempfile.mkdtemp(prefix="ej-metrics-", dir=base)
    try:
        try:
            cases = build_cases(selected, names, work, binary, cwd)
        except (OSError, RuntimeError, subprocess.SubprocessError) as exc:
            print("error: fixture setup failed: %s" % exc, file=sys.stderr)
            return 2

        if not cases:
            print("error: no cases selected", file=sys.stderr)
            return 2

        print("binary: %s (%d bytes)" % (binary, os.path.getsize(binary)))
        print("suite: %s  repeat: %d  thresholds: %s" %
              (args.suite, args.repeat, os.path.abspath(args.thresholds)))
        print("rss source: %s" %
              (" ".join(timer) if timer else
               "wait4 (includes harness pre-exec high-water)"))
        print("fixtures: %s" % work)
        skipped = []
        if not ({"verify_apk", "arsc_info", "analyze_apk"} & names):
            skipped.append("APK tools not registered")
        if not os.path.isfile(APK_PATH):
            skipped.append("APK fixture missing (%s)" % APK_PATH)
        for item in skipped:
            print("skip: %s" % item)

        records = []
        for case in cases:
            budget = budget_for(case.name, thresholds)
            runs = []
            for _ in range(args.repeat):
                runs.append(run_once(case, binary, cwd, timeout_for(budget),
                                     work, timer))
            records.append(evaluate(case, runs, budget, args.repeat))

        print()
        print_table(records)

        fails = [r for r in records if r["result"] != "pass"]
        total_wall = round(sum(r["wall_ms"] or 0 for r in records), 1)
        total_cpu = round(sum(r["cpu_ms"] or 0 for r in records), 1)
        peak_rss = max([r["rss_kb"] for r in records] or [0])
        print()
        print("summary: %d cases, %d pass, %d fail, wall %.1fms, cpu %.1fms, "
              "peak_rss %dKB" %
              (len(records), len(records) - len(fails), len(fails),
               total_wall, total_cpu, peak_rss))

        if args.verbose:
            for rec in records:
                print("\n[%s] internal=%s delta=%s" %
                      (rec["case"], json.dumps(rec["internal"]),
                       json.dumps(rec["delta"])))
                if rec["result"] != "pass":
                    for i, out in enumerate(rec["_stdout"]):
                        if out.strip():
                            print("  run %d stdout: %s" % (i + 1, out[:500]))
                    for i, err in enumerate(rec["_stderr"]):
                        if err.strip():
                            print("  run %d stderr: %s" % (i + 1, err[:500]))
        else:
            for rec in fails:
                print("FAIL %s: %s" % (rec["case"], "; ".join(rec["reasons"])))

        payload = {
            "schema": 1,
            "generated_at": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
            "suite": args.suite,
            "repeat": args.repeat,
            "rss_source": " ".join(timer) if timer else "wait4-inherited",
            "binary": {
                "path": binary,
                "size": os.path.getsize(binary),
                "git_commit": git_commit(),
            },
            "machine": {
                "ncpu": os.cpu_count(),
                "mem_total_kb": read_mem_total_kb(),
                "kernel": platform.release(),
                "machine": platform.machine(),
            },
            "thresholds": os.path.abspath(args.thresholds),
            "totals": {
                "cases": len(records),
                "pass": len(records) - len(fails),
                "fail": len(fails),
                "wall_ms": total_wall,
                "cpu_ms": total_cpu,
                "max_rss_kb": peak_rss,
            },
            "cases": [{k: v for k, v in rec.items()
                       if not k.startswith("_")} for rec in records],
        }
        try:
            write_json(args.json, payload)
        except OSError as exc:
            print("error: cannot write JSON %s: %s" % (args.json, exc),
                  file=sys.stderr)
            return 1
        print("json: %s" % os.path.abspath(args.json))
        return 1 if fails else 0
    finally:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
