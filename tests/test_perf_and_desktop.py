#!/usr/bin/env python3
"""
End-to-end verification and performance benchmark for native mimo-asr vs Electron baseline.
All temporary state/configs are isolated in /data/scratch/.
"""
import http.server
import json
import os
import subprocess
import tempfile
import threading
import time
import wave

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BIN = os.path.join(ROOT, "build", "mimo-asr")
BRIDGE = os.path.join(ROOT, "build", "bridge-client")


def process_tree_mem(root_pid):
    out = subprocess.check_output(["ps", "-eo", "pid,ppid,rss,pcpu,comm", "--no-headers"], text=True)
    pids = {root_pid}
    changed = True
    while changed:
        changed = False
        for line in out.splitlines():
            parts = line.split(None, 4)
            pid, ppid = int(parts[0]), int(parts[1])
            if ppid in pids and pid not in pids:
                pids.add(pid)
                changed = True
    rss_kb = 0
    procs = []
    for line in out.splitlines():
        parts = line.split(None, 4)
        pid = int(parts[0])
        if pid in pids:
            kb = int(parts[2])
            rss_kb += kb
            procs.append((pid, kb, parts[3], parts[4]))
    pss_kb = 0
    priv_kb = 0
    for pid in pids:
        try:
            with open(f"/proc/{pid}/smaps_rollup") as f:
                for l in f:
                    if l.startswith("Pss:"):
                        pss_kb += int(l.split()[1])
                    elif l.startswith("Private_Dirty:"):
                        priv_kb += int(l.split()[1])
        except Exception:
            pass
    return len(pids), rss_kb / 1024.0, pss_kb / 1024.0, priv_kb / 1024.0, procs


def proc_cpu_ticks(pid):
    try:
        with open(f"/proc/{pid}/stat") as f:
            parts = f.read().split()
            return int(parts[13]) + int(parts[14])
    except Exception:
        return 0


def test_cli_with_mock_server(tmp):
    received = []

    class Handler(http.server.BaseHTTPRequestHandler):
        def log_message(self, *args):
            pass

        def do_POST(self):
            n = int(self.headers.get("Content-Length", "0"))
            body = json.loads(self.rfile.read(n).decode())
            received.append(body)
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.end_headers()
            for piece in ["原生", "引擎", "测试", "成功。"]:
                chunk = f"data: {json.dumps({'choices': [{'delta': {'content': piece}}]})}\n\n"
                self.wfile.write(chunk.encode())
                self.wfile.flush()
                time.sleep(0.02)
            self.wfile.write(b"data: [DONE]\n\n")
            self.wfile.flush()

    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    port = srv.server_address[1]
    t = threading.Thread(target=srv.serve_forever, daemon=True)
    t.start()

    try:
        wav_path = os.path.join(tmp, "sample.wav")
        with wave.open(wav_path, "wb") as wf:
            wf.setnchannels(1)
            wf.setsampwidth(2)
            wf.setframerate(16000)
            wf.writeframes(b"\x00\x00" * 3200)

        env = os.environ.copy()
        env["XDG_CONFIG_HOME"] = os.path.join(tmp, "cfg")
        env["XDG_STATE_HOME"] = os.path.join(tmp, "state")
        env["MIMO_API_KEY"] = "sk-test-cli"
        env["MIMO_BASE_URL"] = f"http://127.0.0.1:{port}/v1"

        t0 = time.monotonic()
        out_cfg = subprocess.check_output([BIN, "--config"], env=env, text=True)
        dt_cfg = (time.monotonic() - t0) * 1000
        jcfg = json.loads(out_cfg)
        assert jcfg["apiKey"].startswith("sk-tes")
        print(f"PASS: CLI --config in {dt_cfg:.1f} ms")

        out_ping = subprocess.check_output([BIN, "--ping"], env=env, text=True)
        jping = json.loads(out_ping)
        assert jping["ok"] is True
        print(f"PASS: CLI --ping ({jping['latencyMs']} ms)")

        out_tr = subprocess.check_output([BIN, "--transcribe", wav_path, "--json"], env=env, text=True)
        jtr = json.loads(out_tr)
        assert jtr["text"] == "原生引擎测试成功。"
        assert jtr["frames"] == 4
        assert received[-1]["model"] == "mimo-v2.5-asr"
        print("PASS: CLI --transcribe SSE stream verified")
    finally:
        srv.shutdown()


def benchmark_daemon_and_panel(tmp):
    for keep_warm in (False, True):
        sub_tmp = os.path.join(tmp, f"warm_{int(keep_warm)}")
        cfg_dir = os.path.join(sub_tmp, "cfg", "mimo-asr")
        os.makedirs(cfg_dir, exist_ok=True)
        with open(os.path.join(cfg_dir, "config.json"), "w") as f:
            json.dump({
                "apiKey": "sk-bench-test",
                "theme": "dark",
                "uiLang": "zh",
                "keepMicWarm": keep_warm,
                "history": [
                    {"text": "把这个接口的超时时间改成三十秒，然后重新跑一遍测试。", "durationMs": 4000, "latencyMs": 320, "at": int(time.time() * 1000)},
                    {"text": "Remember to send the invoice to the finance team before Friday.", "durationMs": 7000, "latencyMs": 410, "at": int(time.time() * 1000) - 600000}
                ]
            }, f)

        env = os.environ.copy()
        env["XDG_CONFIG_HOME"] = os.path.join(sub_tmp, "cfg")
        env["XDG_STATE_HOME"] = os.path.join(sub_tmp, "state")
        env["XDG_CACHE_HOME"] = os.path.join(sub_tmp, "cache")
        env["DISPLAY"] = env.get("DISPLAY") or ":1"
        env["WAYLAND_DISPLAY"] = env.get("WAYLAND_DISPLAY") or "wayland-1"
        env["XDG_RUNTIME_DIR"] = env.get("XDG_RUNTIME_DIR") or "/run/user/1000"

        # 1. Measure cold startup + idle daemon (--hidden)
        p = subprocess.Popen([BIN, "--hidden"], env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        time.sleep(0.8)
        assert p.poll() is None, f"Daemon exited early: {p.stderr.read().decode()}"
        n_idle, rss_idle, pss_idle, priv_idle, procs_idle = process_tree_mem(p.pid)

        # Measure idle CPU ticks over 3 seconds
        hz = os.sysconf(os.sysconf_names["SC_CLK_TCK"])
        c0 = proc_cpu_ticks(p.pid)
        time.sleep(3.0)
        c1 = proc_cpu_ticks(p.pid)
        cpu_pct = ((c1 - c0) / hz) / 3.0 * 100.0
        tag = "keepMicWarm=true" if keep_warm else "keepMicWarm=false"
        print(f"BENCHMARK (idle --hidden, {tag}): procs={n_idle}, sum(RSS)={rss_idle:.1f} MB, sum(PSS)={pss_idle:.1f} MB, PrivateDirty={priv_idle:.1f} MB, idleCPU={cpu_pct:.2f}%")
        for pid, kb, cpu, cmd in procs_idle:
            print(f"  PID {pid}: RSS={kb/1024:.1f} MB, cmd={cmd}")

        # 2. Activate window via single-instance second invocation (spawns --panel)
        t_open0 = time.monotonic()
        rc = subprocess.call([BIN], env=env)
        t_open = (time.monotonic() - t_open0) * 1000
        assert rc == 0
        time.sleep(0.9)
        n_open, rss_open, pss_open, priv_open, procs_open = process_tree_mem(p.pid)
        print(f"BENCHMARK (panel open, {tag}, activation {t_open:.1f} ms): procs={n_open}, sum(RSS)={rss_open:.1f} MB, sum(PSS)={pss_open:.1f} MB, PrivateDirty={priv_open:.1f} MB")

        # 3. Close --panel (simulating clicking X -> panel exits and returns 100% RAM to OS)
        panel_pids = [pid for pid, _, _, cmd in procs_open if pid != p.pid and "mimo-asr" in cmd]
        assert len(panel_pids) == 1, f"Expected 1 --panel child, got {procs_open}"
        for ppid in panel_pids:
            os.kill(ppid, 15)
        time.sleep(0.5)
        n_closed, rss_closed, pss_closed, priv_closed, _ = process_tree_mem(p.pid)
        print(f"BENCHMARK (after panel closed, {tag}): procs={n_closed}, sum(RSS)={rss_closed:.1f} MB, sum(PSS)={pss_closed:.1f} MB, PrivateDirty={priv_closed:.1f} MB")

        p.terminate()
        try:
            p.wait(timeout=3)
        except subprocess.TimeoutExpired:
            p.kill()


def main():
    assert os.path.exists(BIN), f"Missing binary {BIN}"
    base = "/data/scratch" if os.path.exists("/data/scratch") else "/tmp"
    with tempfile.TemporaryDirectory(prefix="mimo-native-test-", dir=base) as tmp:
        test_cli_with_mock_server(tmp)
        benchmark_daemon_and_panel(tmp)
    print("ALL TESTS & BENCHMARKS COMPLETED")


if __name__ == "__main__":
    main()
