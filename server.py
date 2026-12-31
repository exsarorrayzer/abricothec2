#!/usr/bin/env python3
import json
import os
import signal
import subprocess
import sys
import time
import webbrowser

ROOT = os.path.dirname(os.path.abspath(__file__))
CONFIG = os.path.join(ROOT, "config.json")
BIN_DIR = os.path.join(ROOT, "bin")
BIN = os.path.join(BIN_DIR, "server.exe")

DEFAULT_CONFIG = {
    "bind": "127.0.0.1",
    "panel_port": 8080,
    "c2_port": 7777,
    "external_ip": "",
    "builder": {
        "ip": "127.0.0.1",
        "port": 7777,
        "raw_url": "",
        "app_name": "SecurityHealthService",
        "assembly": {
            "product": "Windows Security Health",
            "description": "Security Health Service",
            "company": "Microsoft Corporation",
            "copyright": "Copyright (c) Microsoft Corporation",
            "file_version": "1.0.0.0",
            "product_version": "1.0.0.0",
            "output": "client",
        },
        "options": {"antikill": True, "registry": True, "schtasks": True},
    },
}


def load_config():
    if not os.path.exists(CONFIG):
        with open(CONFIG, "w", encoding="utf-8") as f:
            json.dump(DEFAULT_CONFIG, f, indent=2, ensure_ascii=False)
        print("[*] config.json oluşturuldu (varsayılan)")
    with open(CONFIG, encoding="utf-8") as f:
        return json.load(f)


def source_mtime():
    newest = 0.0
    for base, _dirs, files in os.walk(ROOT):
        rel = os.path.relpath(base, ROOT)
        if rel.split(os.sep)[0] in (".git", "bin", "build", "panel", "client", "data", "docs"):
            if rel != ".":
                continue
        for fn in files:
            if fn.endswith((".go", ".mod", ".sum")) or rel.startswith("static"):
                try:
                    newest = max(newest, os.path.getmtime(os.path.join(base, fn)))
                except OSError:
                    pass
    static_dir = os.path.join(ROOT, "static")
    if os.path.isdir(static_dir):
        for base, _d, files in os.walk(static_dir):
            for fn in files:
                try:
                    newest = max(newest, os.path.getmtime(os.path.join(base, fn)))
                except OSError:
                    pass
    return newest


def needs_build():
    if not os.path.exists(BIN):
        return True
    return source_mtime() > os.path.getmtime(BIN)


def build():
    print("[*] Go derleniyor: bin/server.exe ...")
    os.makedirs(BIN_DIR, exist_ok=True)
    r = subprocess.run(
        ["go", "build", "-o", BIN, "."],
        cwd=ROOT,
        capture_output=True,
        text=True,
    )
    if r.returncode != 0:
        print(r.stdout)
        print(r.stderr, file=sys.stderr)
        sys.exit("[!] go build başarısız — yukarıdaki hatalara bak")


def main():
    cfg = load_config()
    panel_port = int(cfg.get("panel_port", 8080))
    bind = cfg.get("bind", "127.0.0.1")
    if bind in ("0.0.0.0", "::"):
        browse_host = "127.0.0.1"
    else:
        browse_host = bind

    if needs_build():
        build()

    print(f"[*] panel : http://{browse_host}:{panel_port}")
    print(f"[*] c2    : 0.0.0.0:{cfg.get('c2_port', 7777)}")
    print("[*] başlatılıyor... (durdurmak için Ctrl+C)")

    kwargs = {}
    if sys.platform == "win32":
        kwargs["creationflags"] = subprocess.CREATE_NEW_PROCESS_GROUP
    proc = subprocess.Popen([BIN], cwd=ROOT, **kwargs)

    def open_browser():
        time.sleep(1.2)
        webbrowser.open(f"http://{browse_host}:{panel_port}")

    import threading
    threading.Thread(target=open_browser, daemon=True).start()

    def shutdown(*_a):
        print("\n[*] kapatılıyor...")
        if proc.poll() is None:
            if sys.platform == "win32":
                subprocess.run(
                    ["taskkill", "/T", "/F", "/PID", str(proc.pid)],
                    capture_output=True,
                )
            else:
                proc.terminate()
        sys.exit(0)

    signal.signal(signal.SIGINT, shutdown)
    signal.signal(signal.SIGTERM, shutdown)

    rc = proc.wait()
    if rc != 0:
        sys.exit(rc)


if __name__ == "__main__":
    main()
