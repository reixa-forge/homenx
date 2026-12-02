#!/usr/bin/env python3
"""CardsNX Android companion: guard rails the CI checks on every build.

    python3 tools/check_android_app.py <android dir> <deps.txt>

<deps.txt> is the output of
    gradle :app:dependencies --configuration releaseRuntimeClasspath

Exit 1 if
  * the release runtime classpath holds a forbidden dependency group
    (Google Play services, Firebase, ML Kit, or any analytics/crash/ads SDK);
  * app/src/main has an http(s):// or ws(s):// literal other than the two
    Switch URL templates (ws://<ip>:8765/ws?key=... and
    http://<ip>:8765/icon/<TID16>?key=...);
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
ALLOWED_URLS = (
    re.compile(r"^ws://[^/]*:8765/ws\?key="),
    re.compile(r"^http://[^/]*:8765/icon/"),
)
# XML namespace declarations (xmlns:android="http://schemas.android.com/...") are not network URLs.
XMLNS_RE = re.compile(r"xmlns(?::\w+)?\s*=\s*\"[^\"]*\"")
TEXT_EXT = {".kt", ".kts", ".java", ".xml", ".json", ".properties", ".pro"}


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
            if os.path.splitext(name)[1].lower() not in TEXT_EXT:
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


def main():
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
