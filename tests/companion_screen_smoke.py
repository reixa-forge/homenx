#!/usr/bin/env python3
"""Smoke test: the companion page watches the screen without WebCodecs (MSE fallback).

Manual/dev check, not wired into CI: it needs Google Chrome (H.264 in Media Source
Extensions) and ffmpeg with libx264. Run: python3 tests/companion_screen_smoke.py
Env: CHROME (default /opt/google/chrome/chrome), FFMPEG (default ffmpeg).

Case 1: VideoDecoder/EncodedVideoChunk removed -> Watch shows the stream in a <video>
        through MSE (readyState >= 2, currentTime > 0), no page errors.
Case 2: MediaSource and ManagedMediaSource removed too -> the "not available" message
        shows, no page errors.
"""
import base64
import functools
import http.server
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import threading

from playwright.sync_api import sync_playwright

ROOT = pathlib.Path(__file__).resolve().parent.parent
WEB = ROOT / "projects" / "companion" / "web"
CHROME = os.environ.get("CHROME", "/opt/google/chrome/chrome")
FFMPEG = os.environ.get("FFMPEG", shutil.which("ffmpeg") or "/usr/local/bin/ffmpeg")
KEY = "0123456789abcdef0123456789abcdef"


def make_stream() -> bytes:
    with tempfile.TemporaryDirectory() as d:
        out = pathlib.Path(d) / "s.h264"
        subprocess.run(
            [FFMPEG, "-hide_banner", "-loglevel", "error", "-f", "lavfi",
             "-i", "testsrc2=size=640x360:rate=30", "-t", "3",
             "-pix_fmt", "yuv420p", "-c:v", "libx264", "-profile:v", "high", "-g", "30",
             "-bsf:v", "h264_mp4toannexb", "-f", "h264", str(out)],
            check=True)
        return out.read_bytes()


def nal_units(data: bytes):
    """(start offset incl. start code, nal type) for each NAL unit."""
    out, i, n = [], 0, len(data)
    while i + 3 <= n:
        if data[i] == 0 and data[i + 1] == 0 and data[i + 2] == 1:
            s = i - 1 if i > 0 and data[i - 1] == 0 else i
            if i + 3 < n:
                out.append((s, data[i + 3] & 0x1F))
            i += 3
        else:
            i += 1
    return out


def access_units(data: bytes):
    """Split Annex-B into access units: a new AU starts at an AUD/SPS/PPS/SEI after a
    slice, or at a slice whose first_mb_in_slice is 0 (first byte after header >= 0x80)."""
    nals = nal_units(data)
    aus, cur_start, seen_slice = [], None, False
    for idx, (s, t) in enumerate(nals):
        hdr = data.index(b"\x00\x00\x01", s) + 3
        starts_new = False
        if t in (9, 7, 8, 6) and seen_slice:
            starts_new = True
        elif t in (1, 5):
            first_mb_zero = data[hdr + 1] & 0x80 if hdr + 1 < len(data) else 0
            if seen_slice and first_mb_zero:
                starts_new = True
        if starts_new:
            aus.append(data[cur_start:s])
            cur_start, seen_slice = s, False
        if cur_start is None:
            cur_start = s
        if t in (1, 5):
            seen_slice = True
    if cur_start is not None:
        aus.append(data[cur_start:])
    result = []
    for au in aus:
        key = any(t == 5 for _, t in nal_units(au))
        result.append((key, au))
    return result


FAKE_WS = r"""
(() => {
  const AUS = (window.__AUS || []).map((a) => {
    const raw = atob(a[1]);
    const u8 = new Uint8Array(raw.length + 1);
    u8[0] = a[0] ? 1 : 0;
    for (let i = 0; i < raw.length; i++) u8[i + 1] = raw.charCodeAt(i);
    return u8.buffer;
  });
  class FakeWS {
    constructor(url) {
      this.url = url; this.readyState = 0; this.binaryType = "blob"; this.streaming = false;
      window.__ws = this; window.__sent = [];
      setTimeout(() => {
        this.readyState = 1;
        if (this.onopen) this.onopen({});
        this._msg(JSON.stringify({ type: "hello", online: true, state: null }));
      }, 10);
    }
    _msg(data) { if (this.onmessage) this.onmessage({ data }); }
    send(s) {
      window.__sent.push(s);
      let m; try { m = JSON.parse(s); } catch { return; }
      if (m.cmd === "screen" && !this.streaming) {
        this.streaming = true;
        let i = 0;
        this.timer = setInterval(() => {
          if (i >= AUS.length) { clearInterval(this.timer); return; }
          this._msg(AUS[i++].slice(0));
        }, 1000 / 30);
      }
    }
    close() { this.readyState = 3; clearInterval(this.timer); }
  }
  FakeWS.CONNECTING = 0; FakeWS.OPEN = 1; FakeWS.CLOSING = 2; FakeWS.CLOSED = 3;
  window.WebSocket = FakeWS;
})();
"""


def serve():
    class Quiet(http.server.SimpleHTTPRequestHandler):
        def log_message(self, *a):
            pass
    handler = functools.partial(Quiet, directory=str(WEB))
    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv


def run_case(browser, url, aus_js, drop_mse):
    ctx = browser.new_context()
    drops = ["VideoDecoder", "EncodedVideoChunk"]
    if drop_mse:
        drops += ["MediaSource", "ManagedMediaSource"]
    ctx.add_init_script(
        "".join(f"try {{ delete window.{n}; }} catch {{}}\n" for n in drops)
        + f"try {{ localStorage.setItem('homenx.key', {json.dumps(KEY)}); }} catch {{}}\n"
        + aus_js + FAKE_WS)
    page = ctx.new_page()
    errors = []
    page.on("pageerror", lambda e: errors.append(str(e)))
    page.goto(url)
    page.wait_for_function("() => !document.getElementById('home').hidden && window.__ws && window.__ws.readyState === 1", timeout=10000)
    page.wait_for_timeout(200)
    ok = True
    if not drop_mse:
        try:
            page.click("#watchBtn", timeout=5000)
        except Exception as e:  # noqa: BLE001
            print(f"  FAIL: Watch button not clickable ({type(e).__name__}: hidden={page.evaluate('() => document.getElementById(\"watchBtn\").hidden')})")
            ctx.close()
            return False
        try:
            page.wait_for_function(
                "() => { const v = document.querySelector('#screenView video');"
                " return v && v.readyState >= 2 && v.currentTime > 0; }", timeout=10000)
            info = page.evaluate("() => { const v = document.querySelector('#screenView video');"
                                 " return {rs: v.readyState, t: v.currentTime, w: v.videoWidth, h: v.videoHeight}; }")
            print(f"  MSE video playing: {info}")
        except Exception as e:  # noqa: BLE001
            ok = False
            vid = page.evaluate("() => { const v = document.querySelector('#screenView video');"
                                " return v ? {rs: v.readyState, t: v.currentTime, err: v.error && v.error.message} : null; }")
            print(f"  FAIL: no playing MSE <video> in #screenView within 10 s ({vid}); {type(e).__name__}")
        page.click("#screenClose")
        if page.evaluate("() => !document.getElementById('screenView').hidden"):
            ok = False
            print("  FAIL: screen view still shown after Close")
    else:
        hidden = page.evaluate("() => document.getElementById('watchBtn').hidden")
        print(f"  Watch button hidden: {hidden}")
        page.evaluate("() => document.getElementById('watchBtn').click()")
        try:
            page.wait_for_function(
                "() => { const t = document.getElementById('toast');"
                " return !t.hidden && /isn't available/.test(t.textContent); }", timeout=3000)
            print(f"  message: {page.text_content('#toast')!r}")
        except Exception:  # noqa: BLE001
            ok = False
            print("  FAIL: no 'not available' message")
        if not page.evaluate("() => document.getElementById('screenView').hidden"):
            ok = False
            print("  FAIL: screen view opened without any decoder")
    if errors:
        ok = False
        print(f"  FAIL: page errors: {errors}")
    ctx.close()
    return ok


def main() -> int:
    aus = access_units(make_stream())
    keys = sum(1 for k, _ in aus if k)
    print(f"stream: {len(aus)} access units, {keys} keyframes (H.264 High, 640x360, 30 fps)")
    aus_js = "window.__AUS = " + json.dumps(
        [[1 if k else 0, base64.b64encode(au).decode()] for k, au in aus]) + ";\n"
    srv = serve()
    url = f"http://127.0.0.1:{srv.server_address[1]}/index.html"
    results = {}
    with sync_playwright() as p:
        browser = p.chromium.launch(executable_path=CHROME, headless=True,
                                    args=["--autoplay-policy=no-user-gesture-required"])
        try:
            print("case 1: no WebCodecs -> MSE path")
            results["mse"] = run_case(browser, url, aus_js, drop_mse=False)
            print("case 2: no WebCodecs, no MSE -> not available")
            results["none"] = run_case(browser, url, aus_js, drop_mse=True)
        finally:
            browser.close()
            srv.shutdown()
    for name, ok in results.items():
        print(f"{name}: {'PASS' if ok else 'FAIL'}")
    return 0 if all(results.values()) else 1


if __name__ == "__main__":
    sys.exit(main())
