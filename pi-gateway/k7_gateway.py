#!/usr/bin/env python3
"""K7 Controller Plus — Raspberry Pi gateway service.

Commands:
  wifi     list the WiFi dongles and their MAC addresses (to fill gateway.conf)
  render   write the per-lamp files from /etc/k7-gateway/gateway.conf
  check    tell whether each lamp's dongle is plugged in
  run      background service: time sync, update checks, status page
  status   print the current state of every controller
  update   install the latest firmware on one lamp now (k7-gateway update gauche)

Python standard library only, so it runs as-is on a Raspberry Pi 1.
"""
import configparser
import hashlib
import json
import os
import re
import socket
import struct
import sys
import threading
import time
import urllib.error
import urllib.request
import uuid
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

CONF_DIR = Path(os.environ.get("K7_GATEWAY_CONF_DIR", "/etc/k7-gateway"))
CONF = CONF_DIR / "gateway.conf"
NM_CONF = Path("/etc/NetworkManager/conf.d/k7-gateway.conf")
NAME_RE = re.compile(r"^[a-z0-9]{1,10}$")
MAC_RE = re.compile(r"^([0-9a-f]{2}:){5}[0-9a-f]{2}$")


def log(msg):
    print(time.strftime("%H:%M:%S"), msg, flush=True)


# ── Configuration ────────────────────────────────────────────────────────────
def load_conf():
    cp = configparser.ConfigParser(inline_comment_prefixes=(";",))
    if not cp.read(CONF):
        sys.exit(f"Missing {CONF}. Copy gateway.conf.example there first.")
    g = cp["gateway"] if cp.has_section("gateway") else {}
    lamps = []
    for idx, name in enumerate([s for s in cp.sections() if s != "gateway"], start=1):
        sec = cp[name]
        lamps.append({
            "name": name,
            "idx": idx,
            "mac": sec.get("mac", "").strip().lower(),
            "ssid": sec.get("ssid", "").strip(),
            "psk": sec.get("psk", "").strip(),
            "port": sec.getint("port", 8080 + idx),
            # Optional override, mostly for testing: where to reach the controller
            "url": sec.get("controller_url", f"http://10.77.{idx}.2").rstrip("/"),
        })
    gw = {
        "country": g.get("country", "FR"),
        "timezone": g.get("timezone", "Europe/Paris"),
        "time_sync_minutes": int(g.get("time_sync_minutes", "60")),
        "flash_page": g.get("flash_page", "https://maxvlhll.github.io/k7-led-controller-plus").rstrip("/"),
        "auto_update": str(g.get("auto_update", "false")).lower() in ("1", "true", "yes", "oui"),
        "status_port": int(g.get("status_port", "8080")),
    }
    return lamps, gw


def check_conf(lamps):
    errors = []
    if not lamps:
        errors.append("no lamp section in gateway.conf")
    ports, macs = set(), set()
    for l in lamps:
        if not NAME_RE.match(l["name"]):
            errors.append(f"[{l['name']}] name: 1-10 lowercase letters or digits")
        if not MAC_RE.match(l["mac"]) or l["mac"].startswith("00:00:00:00:00"):
            errors.append(f"[{l['name']}] mac: put the dongle's MAC address (sudo k7-gateway wifi)")
        if not l["ssid"] or "XXXX" in l["ssid"] or "YYYY" in l["ssid"]:
            errors.append(f"[{l['name']}] ssid: put the lamp's WiFi name")
        if l["psk"] and not 8 <= len(l["psk"]) <= 63:
            errors.append(f"[{l['name']}] psk: WiFi passwords are 8 to 63 characters")
        if l["port"] in ports or l["mac"] in macs:
            errors.append(f"[{l['name']}] port and mac must differ between lamps")
        ports.add(l["port"]); macs.add(l["mac"])
    return errors


# ── wifi / render ────────────────────────────────────────────────────────────
def cmd_wifi():
    found = False
    for d in sorted(Path("/sys/class/net").iterdir()):
        if (d / "wireless").exists() or (d / "phy80211").exists():
            found = True
            mac = (d / "address").read_text().strip()
            driver = (d / "device" / "driver").resolve().name if (d / "device" / "driver").exists() else "?"
            print(f"{d.name:12} {mac}   driver: {driver}")
    if not found:
        print("No WiFi interface on the Pi itself. Dongles already handed to a lamp are inside")
        print("its namespace: sudo ip netns exec k7-<lamp> ip link")


def cmd_render():
    lamps, gw = load_conf()
    errors = check_conf(lamps)
    if errors:
        sys.exit("gateway.conf needs fixing:\n  - " + "\n  - ".join(errors))
    for l in lamps:
        env = {
            "LAMP": l["name"], "NS": f"k7-{l['name']}", "MAC": l["mac"],
            "WIFI_IF": f"wl-{l['name']}", "WIFI_IP": "192.168.4.250/24",
            "VETH": f"veth-{l['name']}", "VETH_HOST": f"10.77.{l['idx']}.1", "VETH_NS": f"10.77.{l['idx']}.2",
            "CONTROLLER": "192.168.4.200", "LAN_PORT": str(l["port"]),
        }
        (CONF_DIR / f"{l['name']}.env").write_text("".join(f"{k}={v}\n" for k, v in env.items()))
        ssid = l["ssid"].replace('"', '\\"')
        net = f'  ssid="{ssid}"\n'
        if l["psk"]:
            net += '  psk="' + l["psk"].replace('"', '\\"') + '"\n'
        else:
            net += "  key_mgmt=NONE\n"
        wpa = (f"ctrl_interface=DIR=/run/wpa_supplicant-k7-{l['name']}\n"
               f"country={gw['country']}\n"
               f"network={{\n{net}  scan_ssid=1\n}}\n")
        wpa_path = CONF_DIR / f"{l['name']}.wpa.conf"
        wpa_path.write_text(wpa)
        os.chmod(wpa_path, 0o600)
    # Remove files of lamps no longer in gateway.conf
    names = {l["name"] for l in lamps}
    for f in list(CONF_DIR.glob("*.env")) + list(CONF_DIR.glob("*.wpa.conf")):
        if f.name.split(".")[0] not in names:
            f.unlink()
    if NM_CONF.parent.exists():
        NM_CONF.write_text("[keyfile]\nunmanaged-devices=" + ";".join(f"mac:{l['mac']}" for l in lamps) + "\n")
    print("Wrote: " + ", ".join(f"{l['name']} (port {l['port']})" for l in lamps))


def macs_present():
    """MACs of WiFi interfaces on the Pi and inside the lamp namespaces."""
    import subprocess
    found = {}
    for d in Path("/sys/class/net").iterdir():
        if (d / "phy80211").exists() or (d / "wireless").exists():
            found[(d / "address").read_text().strip().lower()] = d.name
    try:
        names = subprocess.run(["ip", "netns", "list"], capture_output=True, text=True).stdout.split()
    except FileNotFoundError:
        names = []
    for ns in [n for n in names if n.startswith("k7-")]:
        out = subprocess.run(["ip", "-n", ns, "-o", "link"], capture_output=True, text=True).stdout
        for line in out.splitlines():
            m = re.search(r"^\d+: ([^:@]+).*link/ether ([0-9a-f:]{17})", line)
            if m:
                found[m.group(2)] = f"{m.group(1)} (in {ns})"
    return found


def cmd_check():
    lamps, _ = load_conf()
    present = macs_present()
    missing = 0
    for l in lamps:
        where = present.get(l["mac"])
        print(f"{l['name']:10} {l['mac']}  " + (f"found: {where}" if where else "MISSING"))
        missing += where is None
    if missing:
        sys.exit(1)


# ── Talking to a controller ──────────────────────────────────────────────────
def http(method, url, body=None, headers=None, timeout=10):
    req = urllib.request.Request(url, data=body, method=method, headers=headers or {})
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return r.status, r.read()


def get_json(url, timeout=8):
    return json.loads(http("GET", url, timeout=timeout)[1] or b"{}")


def post_json(url, obj, timeout=10):
    data = json.dumps(obj).encode()
    status, raw = http("POST", url, data, {"Content-Type": "application/json"}, timeout)
    return json.loads(raw or b"{}")


def local_wall_ms():
    """What the browser sends: local wall-clock time as if it were UTC."""
    now = time.time()
    return int((now + time.localtime(now).tm_gmtoff) * 1000)


def version_key(v):
    m = re.match(r"^(\d+)\.(\d+)\.(\d+)(?:-plus\.(\d+))?", v or "")
    return tuple(int(x or 0) for x in m.groups()) if m else (0, 0, 0, 0)


def multipart_upload(url, payload, timeout=300):
    boundary = "k7gw" + uuid.uuid4().hex
    head = (f"--{boundary}\r\nContent-Disposition: form-data; name=\"file\"; filename=\"part.bin\"\r\n"
            f"Content-Type: application/octet-stream\r\n\r\n").encode()
    body = head + payload + f"\r\n--{boundary}--\r\n".encode()
    try:
        status, raw = http("POST", url, body, {"Content-Type": f"multipart/form-data; boundary={boundary}"}, timeout)
    except urllib.error.HTTPError as e:
        raw = e.read()
    res = json.loads(raw or b"{}")
    if not res.get("ok"):
        raise RuntimeError(res.get("error", "upload failed"))


def parse_package(blob):
    if blob[:8] != b"K7PLUS01":
        raise RuntimeError("not a K7 Controller Plus update file")
    hlen = struct.unpack("<I", blob[8:12])[0]
    h = json.loads(blob[12:12 + hlen])
    app_start = 12 + hlen
    fs_start = app_start + h["app_size"]
    if fs_start + h["fs_size"] != len(blob):
        raise RuntimeError("update file is incomplete")
    app, fs = blob[app_start:fs_start], blob[fs_start:]
    if hashlib.md5(app).hexdigest() != h["app_md5"] or hashlib.md5(fs).hexdigest() != h["fs_md5"]:
        raise RuntimeError("update file checksum mismatch")
    return h, app, fs


# ── The service ──────────────────────────────────────────────────────────────
class Gateway:
    def __init__(self):
        self.lamps, self.gw = load_conf()
        self.state = {l["name"]: {"online": False} for l in self.lamps}
        self.latest = {}          # target -> version on the flash page
        self.lock = threading.Lock()
        self.updating = set()

    def lamp(self, name):
        return next((l for l in self.lamps if l["name"] == name), None)

    # Time: the Pi has internet, the controllers do not.
    def sync_time(self, l):
        if time.time() < 1700000000:
            return                     # the Pi's own clock is not set yet
        post_json(l["url"] + "/api/time", {"timestamp": local_wall_ms()})
        with self.lock:
            self.state[l["name"]]["last_time_sync"] = time.strftime("%Y-%m-%d %H:%M:%S")

    def poll(self, l):
        s = {"online": False, "port": l["port"]}
        try:
            info = get_json(l["url"] + "/api/update/info")
            s.update(online=True, firmware=info.get("firmware"), target=info.get("target"),
                     ota_ready=bool(info.get("ota_ready")))
            st = get_json(l["url"] + "/api/state")
            s.update(mode=st.get("mode"), active_preset=st.get("active_preset"), clock_set=st.get("clock_set"),
                     lamp_name=st.get("name"))
            ver = get_json(l["url"] + "/api/version")
            s["rtc"] = ver.get("rtc")
            if ver.get("controller_name"):
                s["controller_name"] = ver["controller_name"]
            try:
                cl = get_json(l["url"] + "/api/clouds/status")
                s.update(clouds_enabled=cl.get("enabled"), cloud_passing=cl.get("active"))
            except Exception:
                pass
            for fx in ("feed", "maintenance"):
                try:
                    s[f"{fx}_active"] = bool(get_json(l["url"] + f"/api/{fx}/status").get("active"))
                except Exception:
                    pass
            out = get_json(l["url"] + "/api/output/status")
            if isinstance(out.get("sent"), list):
                s["output"] = out["sent"]
                s["output_percent"] = round(sum(out["sent"]) / max(1, len(out["sent"])))
        except Exception as e:
            s["error"] = str(e)
        latest = self.latest.get(s.get("target"))
        if latest:
            s["latest"] = latest
            s["update_available"] = version_key(latest) > version_key(s.get("firmware"))
        with self.lock:
            keep = {k: v for k, v in self.state[l["name"]].items() if k in ("last_time_sync", "last_update")}
            self.state[l["name"]] = {**s, **keep, "checked": time.strftime("%Y-%m-%d %H:%M:%S")}
        return s

    def check_latest(self):
        for target in {s.get("target") for s in self.state.values() if s.get("target")}:
            try:
                m = get_json(f"{self.gw['flash_page']}/releases/latest/manifest-{target}.json", timeout=20)
                self.latest[target] = m.get("version")
            except Exception as e:
                log(f"update check for {target} failed: {e}")

    def install_update(self, l):
        name = l["name"]
        if name in self.updating:
            raise RuntimeError("an update is already running")
        self.updating.add(name)
        try:
            info = get_json(l["url"] + "/api/update/info")
            if not info.get("ota_ready"):
                raise RuntimeError("this controller needs one USB flash before WiFi updates")
            url = f"{self.gw['flash_page']}/releases/latest/k7plus-update-{info['target']}.k7plus"
            log(f"[{name}] downloading {url}")
            h, app, fs = parse_package(http("GET", url, timeout=120)[1])
            if h["target"] != info["target"]:
                raise RuntimeError(f"package is for {h['target']}, controller is {info['target']}")
            if h["version"] == info["firmware"]:
                return f"{name} already runs {h['version']}"
            log(f"[{name}] installing {h['version']} (was {info['firmware']})")
            multipart_upload(f"{l['url']}/api/update/app?size={h['app_size']}&md5={h['app_md5']}&target={h['target']}", app)
            for attempt in range(1, 4):
                try:
                    multipart_upload(f"{l['url']}/api/update/fs?size={h['fs_size']}&md5={h['fs_md5']}", fs)
                    break
                except Exception as e:
                    if attempt == 3:
                        raise RuntimeError(f"web UI not installed: {e}")
                    log(f"[{name}] web UI attempt {attempt} failed: {e}, retrying")
            try:
                post_json(l["url"] + "/api/update/reboot", {})
            except Exception:
                pass
            deadline = time.time() + 120
            while time.time() < deadline:
                time.sleep(5)
                try:
                    if get_json(l["url"] + "/api/update/info", timeout=5).get("firmware") == h["version"]:
                        try:
                            self.sync_time(l)
                        except Exception:
                            pass
                        with self.lock:
                            self.state[name]["last_update"] = f"{h['version']} on {time.strftime('%Y-%m-%d %H:%M')}"
                        log(f"[{name}] now running {h['version']}")
                        return f"{name} updated to {h['version']}"
                except Exception:
                    pass
            raise RuntimeError("controller did not come back with the new version")
        finally:
            self.updating.discard(name)

    def loop(self):
        last_sync = {l["name"]: 0 for l in self.lamps}
        last_check = 0
        while True:
            for l in self.lamps:
                s = self.poll(l)
                due = time.time() - last_sync[l["name"]] >= self.gw["time_sync_minutes"] * 60
                if s["online"] and (due or s.get("clock_set") is False):
                    try:
                        self.sync_time(l)
                        last_sync[l["name"]] = time.time()
                    except Exception as e:
                        log(f"[{l['name']}] time sync failed: {e}")
            if time.time() - last_check >= 6 * 3600:
                last_check = time.time()
                self.check_latest()
                for l in self.lamps:
                    s = self.poll(l)
                    if s.get("update_available"):
                        log(f"[{l['name']}] update available: {s.get('firmware')} -> {s.get('latest')}")
                        if self.gw["auto_update"] and s.get("ota_ready"):
                            threading.Thread(target=self.safe_update, args=(l,), daemon=True).start()
            time.sleep(60)

    def safe_update(self, l):
        try:
            log(self.install_update(l))
        except Exception as e:
            log(f"[{l['name']}] update failed: {e}")
            with self.lock:
                self.state[l["name"]]["last_update"] = f"failed: {e}"

    # Status page and small API (for Home Assistant)
    def serve(self):
        gw = self

        class H(BaseHTTPRequestHandler):
            def log_message(self, *a):
                pass

            def send(self, code, body, ctype="application/json"):
                b = body if isinstance(body, bytes) else body.encode()
                self.send_response(code)
                self.send_header("Content-Type", ctype + "; charset=utf-8")
                self.send_header("Content-Length", str(len(b)))
                self.end_headers()
                self.wfile.write(b)

            def do_GET(self):
                if self.path in ("/status", "/api/status"):
                    with gw.lock:
                        return self.send(200, json.dumps(gw.state, indent=1))
                if self.path == "/":
                    return self.send(200, gw.page(self.headers.get("Host", "")), "text/html")
                self.send(404, '{"error":"not found"}')

            def do_POST(self):
                m = re.match(r"^/update/([a-z0-9]+)$", self.path)
                if m and gw.lamp(m.group(1)):
                    l = gw.lamp(m.group(1))
                    threading.Thread(target=gw.safe_update, args=(l,), daemon=True).start()
                    return self.send(202, '{"ok":true,"started":true}')
                m = re.match(r"^/sync-time/([a-z0-9]+)$", self.path)
                if m and gw.lamp(m.group(1)):
                    try:
                        gw.sync_time(gw.lamp(m.group(1)))
                        return self.send(200, '{"ok":true}')
                    except Exception as e:
                        return self.send(502, json.dumps({"ok": False, "error": str(e)}))
                self.send(404, '{"error":"not found"}')

        ThreadingHTTPServer(("0.0.0.0", self.gw["status_port"]), H).serve_forever()

    def page(self, host_header):
        host = host_header.split(":")[0] or socket.gethostname()
        rows = []
        with self.lock:
            for l in self.lamps:
                s = self.state[l["name"]]
                link = f"http://{host}:{l['port']}/"
                if s.get("online"):
                    detail = f"v{s.get('firmware')} · {s.get('mode', '?')} · sortie {s.get('output_percent', '?')} %"
                    if s.get("rtc") == "ok":
                        detail += " · RTC"
                    if s.get("update_available"):
                        detail += f" · mise à jour {s.get('latest')} disponible"
                    dot = "#4BD18A"
                else:
                    detail = "injoignable" + (f" ({s['error']})" if s.get("error") else "")
                    dot = "#FF8A7A"
                label = s.get("controller_name") or l["name"].capitalize()
                label = label.replace("&", "&amp;").replace("<", "&lt;")
                rows.append(f'<li><span class="dot" style="background:{dot}"></span>'
                            f'<a href="{link}">{label}</a><br><small>{detail}</small></li>')
        return f"""<!DOCTYPE html><html lang="fr"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1"><meta http-equiv="refresh" content="60">
<title>Passerelle K7</title><style>
body{{margin:0;background:#0D2B3E;color:#E9F4F2;font:17px/1.5 system-ui,-apple-system,sans-serif}}
main{{max-width:520px;margin:0 auto;padding:28px 18px}} h1{{font-size:1.5rem;margin:0 0 18px}} h1 span{{color:#8E7DFF}}
ul{{list-style:none;padding:0;margin:0}} li{{background:#123C52;border-radius:14px;padding:16px 18px;margin-bottom:12px}}
a{{color:#E9F4F2;font-weight:700;font-size:1.15rem;text-decoration-color:#8E7DFF;text-underline-offset:3px}}
small{{color:#A3C4C7}} .dot{{display:inline-block;width:10px;height:10px;border-radius:50%;margin-right:8px}}
p{{color:#A3C4C7;font-size:.9rem}}</style></head><body><main>
<h1>Passerelle K7 <span>+</span></h1><ul>{''.join(rows)}</ul>
<p>Heure renvoyée toutes les {self.gw['time_sync_minutes']} min. État en JSON : <a href="/status" style="font-size:.9rem">/status</a></p>
</main></body></html>"""


def cmd_run():
    g = Gateway()
    log(f"K7 gateway: {', '.join(l['name'] for l in g.lamps)}; status page on port {g.gw['status_port']}")
    threading.Thread(target=g.serve, daemon=True).start()
    g.loop()


def cmd_status():
    g = Gateway()
    for l in g.lamps:
        g.poll(l)
    g.check_latest()
    for l in g.lamps:
        print(json.dumps({l["name"]: g.poll(l)}, indent=1, ensure_ascii=False))


def cmd_update(name):
    g = Gateway()
    l = g.lamp(name)
    if not l:
        sys.exit(f"No lamp named {name!r} in gateway.conf")
    print(g.install_update(l))


if __name__ == "__main__":
    cmd = sys.argv[1] if len(sys.argv) > 1 else ""
    if cmd == "wifi":
        cmd_wifi()
    elif cmd == "render":
        cmd_render()
    elif cmd == "check":
        cmd_check()
    elif cmd == "run":
        cmd_run()
    elif cmd == "status":
        cmd_status()
    elif cmd == "update" and len(sys.argv) > 2:
        cmd_update(sys.argv[2])
    else:
        print(__doc__)
        sys.exit(1)
