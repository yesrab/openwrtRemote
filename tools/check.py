# Quick checks that need no board: python tools/check.py   (needs node, and sh for the helper)
#  - syntax of the web UI's scripts
#  - the ONU helper in console.cpp: no tabs, lines < 512 characters, valid shell, version in step
import os
import re
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
failed = False


def check(name, ok, detail=""):
    global failed
    failed |= not ok
    print("%s %s %s" % ("ok  " if ok else "FAIL", name, "" if ok else detail))


def run(name, cmd, text, suffix):
    with tempfile.TemporaryDirectory() as d:
        f = os.path.join(d, "x" + suffix)
        with open(f, "w", encoding="utf-8", newline="\n") as h:
            h.write(text)
        r = subprocess.run(cmd + [f], capture_output=True, text=True)
        check(name, r.returncode == 0, r.stderr)


with open(os.path.join(ROOT, "web", "index.html"), encoding="utf-8") as h:
    html = h.read()
run("web UI scripts", ["node", "--check"], "\n".join(re.findall(r"<script>(.*?)</script>", html, re.S)), ".js")

with open(os.path.join(ROOT, "src", "console.cpp"), encoding="utf-8") as h:
    src = h.read()
helper = re.search(r'R"SH\((.*?)\)SH"', src, re.S).group(1)
check("helper has no tabs", "\t" not in helper)
check("helper lines < 512", max(map(len, helper.split("\n"))) < 512)
ver = re.search(r'#define HELPER_VER "(\w+)"', src).group(1)
check("helper version", "\nV=%s\n" % ver in helper, "HELPER_VER is %s, the script has another V=" % ver)
run("helper syntax", ["sh", "-n"], helper, ".sh")
sys.exit(failed)
