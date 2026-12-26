import json
import os
import re
import shutil
import subprocess
from html import escape
from pathlib import Path

root = Path(__file__).resolve().parents[1]
site = root / "website"
output = root / ".cache" / "pages" / "Wclar"
output.mkdir(parents=True, exist_ok=True)

release = json.loads(subprocess.check_output([
    "gh", "release", "view", "--repo", "wangh00/Wclar", "--json", "tagName,assets"
]))
before = os.getenv("BEFORE_SHA")
version = re.search(r"project\(Wclar VERSION ([\d.]+) ", (root / "CMakeLists.txt").read_text(encoding="utf-8"))
if before and release["tagName"] != f"v{version.group(1)}":
    previous = subprocess.run([
        "gh", "api", "-H", "Accept: application/vnd.github.raw+json",
        f"repos/wangh00/Wclar/contents/CMakeLists.txt?ref={before}"
    ], capture_output=True, text=True)
    if previous.returncode == 0 and version.group(0) not in previous.stdout:
        print("Deferring deployment until the release has a signed manifest.")
        with open(os.environ["GITHUB_OUTPUT"], "a") as output_file:
            print("deferred=true", file=output_file)
        raise SystemExit(0)
assets = {asset["name"]: asset for asset in release["assets"]}
exe = assets.get("Wclar.exe") or assets["PaneScout.exe"]
if any(asset["name"] == "update.json" for asset in release["assets"]):
    subprocess.run([
        "gh", "release", "download", release["tagName"], "--repo", "wangh00/Wclar",
        "--pattern", "update.json", "--dir", str(output), "--clobber"
    ], check=True)
else:
    (output / "update.json").unlink(missing_ok=True)
page = (site / "index.html").read_text(encoding="utf-8")
page = page.replace("{{version}}", escape(release["tagName"]))
page = page.replace("{{size}}", f"{exe['size'] / 1024**2:.2f}")
page = page.replace("{{asset_name}}", escape(exe["name"]))
page = page.replace("{{asset_url}}", escape(exe["url"]))
page = page.replace("{{sha256}}", exe["digest"].removeprefix("sha256:"))
(output / "index.html").write_text(page, encoding="utf-8")
for filename in ("style.css", "site.js", "ribbon.svg"):
    shutil.copyfile(site / filename, output / filename)
for view in ("dual-pane", "text-diff", "tags", "search", "preview", "home", "appearance", "space", "updates"):
    for suffix in ("", "-en"):
        filename = f"{view}{suffix}.png"
        shutil.copyfile(root / "docs" / "images" / filename, output / filename)
for filename in ("archive-zh.png", "archive-en.png", "remote-zh.png", "remote-en.png"):
    shutil.copyfile(root / "docs" / "images" / filename, output / filename)
shutil.copyfile(root / "resources" / "icons" / "Wclar.ico", output / "Wclar.ico")
