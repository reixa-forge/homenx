#!/usr/bin/env python3
"""CardsNX Android companion: guard rails the CI checks on every build.

    python3 tools/check_android_app.py <android dir> <deps.txt>
    python3 tools/check_android_app.py --self-test

<deps.txt> is the output of
    gradle :app:dependencies --configuration releaseRuntimeClasspath

Exit 1 if
  * the release runtime classpath holds a forbidden dependency group
    (Google Play services, Firebase, ML Kit, or any analytics/crash/ads SDK);
  * any text file under app/src/main has an http(s):// or ws(s):// literal
    other than the two Switch URL templates, whose host must be a Kotlin
    template variable ($ip or ${...}):
        ws://$ip:8765/ws?key=...   http://$ip:8765/icon/<TID16>?key=...
    (only res/raw/lexend_license.txt, the font's OFL text, is exempt);
  * app/src/main mentions WebView.
"""
import os
import re
import sys

FORBIDDEN_PREFIXES = ("com.google.android.gms", "com.google.firebase", "com.google.mlkit")
# Words that mark analytics, crash reporting or ads SDKs, matched against the
# group and artifact split on . - _ :
FORBIDDEN_WORDS = {
    "analytics", "crashlytics", "crash", "crashreporting", "ads", "admob", "adservices",
    "sentry", "bugsnag", "appcenter", "appsflyer", "adjust", "mixpanel", "amplitude",
    "flurry", "segment", "datadog", "newrelic", "instabug", "acra", "facebook", "applovin",
    "unity3d", "ironsource", "mopub", "branch",
}
# "group:artifact:version" as Gradle prints it after the tree drawing.
DEP_RE = re.compile(r"^[\s|+\\-]*([A-Za-z0-9_.\-]+):([A-Za-z0-9_.\-]+)(?::\S+)?")

URL_RE = re.compile(r"\b(?:https?|wss?)://[^\s\"'<>`)]*")
# Host = a Kotlin string-template variable only: $ip or ${...}.
_HOST = r"\$(?:[A-Za-z_][A-Za-z0-9_]*|\{[^{}/\s]+\})"
ALLOWED_URLS = (
    re.compile(r"^ws://" + _HOST + r":8765/ws\?key="),
    re.compile(r"^http://" + _HOST + r":8765/icon/"),
)
# XML namespace declarations (xmlns:android="http://schemas.android.com/...") are not network URLs.
XMLNS_RE = re.compile(r"xmlns(?::\w+)?\s*=\s*\"[^\"]*\"")
# The bundled font's OFL licence text names the OFL's own web pages.
EXEMPT = {os.path.join("res", "raw", "lexend_license.txt")}


def is_binary(path):
    with open(path, "rb") as f:
        return b"\0" in f.read(8192)


def check_deps(path):
    errors = []
    seen = set()
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            if not line[:1] in "+|\\ " or "---" not in line:
                continue
            m = DEP_RE.match(line)
            if not m:
                continue
            group, artifact = m.group(1), m.group(2)
            if (group, artifact) in seen:
                continue
            seen.add((group, artifact))
            words = set(re.split(r"[.\-_]", group.lower())) | set(re.split(r"[.\-_]", artifact.lower()))
            bad = group.startswith(FORBIDDEN_PREFIXES) or words & FORBIDDEN_WORDS
            if bad:
                errors.append(f"forbidden dependency: {group}:{artifact}")
    if not seen:
        errors.append(f"no dependencies found in {path} (wrong file or configuration?)")
    return errors


def check_sources(android_dir):
    errors = []
    root = os.path.join(android_dir, "app", "src", "main")
    if not os.path.isdir(root):
        return [f"missing {root}"]
    for dirpath, _, files in os.walk(root):
        for name in files:
            p = os.path.join(dirpath, name)
            if os.path.relpath(p, root) in EXEMPT or is_binary(p):
                continue
            rel = os.path.relpath(p, android_dir)
            with open(p, encoding="utf-8", errors="replace") as f:
                for n, line in enumerate(f, 1):
                    if "WebView" in line:
                        errors.append(f"{rel}:{n}: WebView is not allowed")
                    for url in URL_RE.findall(XMLNS_RE.sub("", line)):
                        if not any(a.match(url) for a in ALLOWED_URLS):
                            errors.append(f"{rel}:{n}: URL not allowed: {url}")
    return errors


def self_test():
    import tempfile
    failures = []

    def run(files, deps):
        with tempfile.TemporaryDirectory() as d:
            for rel, text in files.items():
                p = os.path.join(d, "app", "src", "main", rel)
                os.makedirs(os.path.dirname(p), exist_ok=True)
                with open(p, "w", encoding="utf-8") as f:
                    f.write(text)
            dp = os.path.join(d, "deps.txt")
            with open(dp, "w", encoding="utf-8") as f:
                f.write(deps)
            return check_deps(dp) + check_sources(d)

    good_deps = "+--- androidx.core:core-ktx:1.15.0\n\\--- com.squareup.okhttp3:okhttp:4.12.0\n"
    kt = os.path.join("java", "x", "A.kt")
    good = {
        kt: 'val a = "ws://$ip:8765/ws?key=$key"\n'
            'val b = "http://${host.ip}:8765/icon/$tid?key=$key"\n'
            'val c = "ws://${ip}:8765/ws?key=${k}"\n',
        "AndroidManifest.xml": '<manifest xmlns:android="http://schemas.android.com/apk/res/android" />\n',
        os.path.join("res", "raw", "lexend_license.txt"): "https://openfontlicense.org\n",
    }
    if run(good, good_deps):
        failures.append(f"good tree rejected: {run(good, good_deps)}")
    bad_cases = {
        "foreign ws host": ({kt: 'val a = "ws://evil.com:8765/ws?key=x"\n'}, good_deps),
        "literal ws ip": ({kt: 'val a = "ws://192.168.1.9:8765/ws?key=$k"\n'}, good_deps),
        "foreign http": ({kt: 'val a = "http://1.2.3.4/x"\n'}, good_deps),
        "https": ({kt: 'val a = "https://example.com"\n'}, good_deps),
        "url in asset": ({os.path.join("assets", "a.js"): 'fetch("https://x.io")\n'}, good_deps),
        "url in raw txt": ({os.path.join("res", "raw", "n.txt"): "see http://x.io\n"}, good_deps),
        "WebView": ({kt: "import android.webkit.WebView\n"}, good_deps),
        "firebase": ({}, good_deps + "+--- com.google.firebase:firebase-messaging:24.0.0\n"),
        "gms": ({}, good_deps + "|    \\--- com.google.android.gms:play-services-base:18.0.0\n"),
        "analytics": ({}, good_deps + "+--- io.sentry:sentry-android:7.0.0\n"),
        "empty deps": ({}, "nothing here\n"),
    }
    for name, (files, deps) in bad_cases.items():
        if not run(files, deps):
            failures.append(f"not rejected: {name}")
    for f in failures:
        print("check_android_app self-test FAILED:", f, file=sys.stderr)
    if failures:
        return 1
    print(f"check_android_app self-test: OK ({1 + len(bad_cases)} cases)")
    return 0


def main():
    if sys.argv[1:] == ["--self-test"]:
        return self_test()
    if len(sys.argv) != 3:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    errors = check_deps(sys.argv[2]) + check_sources(sys.argv[1])
    for e in errors:
        print("check_android_app:", e, file=sys.stderr)
    if errors:
        return 1
    print("check_android_app: OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
