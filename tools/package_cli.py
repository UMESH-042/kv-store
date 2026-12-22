"""Build and test the CLI and local HTTP developer kit. Run at repo root."""
import argparse
import hashlib
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile


def check_kit_docs(kit):
    """Check simple inline Markdown links against actual extracted paths."""
    for page in (kit / "docs").glob("*.md"):
        text = page.read_text(encoding="utf-8")
        for url in re.findall(r"\]\(([^)\s]+)\)", text):
            if url.startswith(("#", "https://", "http://", "mailto:")):
                continue
            path = (page.parent / url.split("#", 1)[0]).resolve()
            if kit.resolve() not in path.parents or not path.is_file():
                raise ValueError(f"{page.name} links outside the kit or to a missing file: {url}")
    guide = (kit / "docs/user-guide.md").read_text(encoding="utf-8")
    for command in (r".\kv.exe ", "./kv "):
        if not any(line.startswith(command) for line in guide.splitlines()):
            raise ValueError(f"Missing extracted CLI example: {command}")


def package(binary, platform):
    windows = platform == "windows-x64"
    name = "kv.exe" if windows else "kv"
    if binary.name != name or not binary.is_file():
        raise ValueError(f"Expected an existing {name} for {platform}")
    server = binary.with_name("kv-server.exe" if windows else "kv-server")
    base = "kv-store-" + platform
    output = Path("build/packages").resolve()
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        stage = Path(tmp) / base
        stage.mkdir()
        files = {
            name: binary,
            server.name: server,
            "benchmark.html": Path("docs/benchmark.html"),
            "START-HERE.txt": Path("docs/START-HERE.txt"),
            "docs/user-guide.md": Path("docs/kit-guide.md"),
        }
        for item in ("LICENSE", "THIRD-PARTY-NOTICES.txt", "docs/http-api.md",
                     "docs/http-windows.csv", "examples/shop.mjs",
                     "examples/postman/Connection.postman_collection.json",
                     "examples/postman/Inventory.postman_collection.json"):
            files[item] = Path(item)
        if windows:
            files["start-server.ps1"] = Path("tools/start-server.ps1")
        for item, source in files.items():
            target = stage / item
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(source, target)
        html = (stage / "benchmark.html").read_text(encoding="utf-8")
        if files["docs/http-windows.csv"].read_text().strip() not in html:
            raise ValueError("Refresh the HTTP dataset in benchmark.html")
        path = Path(shutil.make_archive(str(output / base), "zip" if windows else "gztar",
                                        root_dir=tmp, base_dir=base))
        verify = Path(tmp) / "unpack"
        shutil.unpack_archive(path, verify)
        kit = verify / base
        for item, source in files.items():
            if (kit / item).read_bytes() != source.read_bytes():
                raise ValueError(f"Archive mismatch for {item}")
        check_kit_docs(kit)
        cli = str(kit / name)
        db = str(Path(tmp) / "demo")
        for args in (["put", "id", "verified"], ["flush"], ["compact"]):
            subprocess.run([cli, db, *args], check=True)
        if subprocess.check_output([cli, db, "get", "id"], text=True).strip() != "verified":
            raise RuntimeError("Extracted CLI could not recover a value")
        subprocess.run([sys.executable, "tests/http_api.py", str(kit / server.name)],
                       check=True, timeout=90)
        subprocess.run(["node", str(Path("tests/kit_client.mjs").resolve())],
                       cwd=kit, check=True, timeout=60)
        if windows:
            subprocess.run(["powershell.exe", "-NoProfile", "-File", "tests/kit_windows.ps1",
                            str(kit)], check=True, timeout=60)
    digest = hashlib.sha256(path.read_bytes()).hexdigest()
    Path(str(path) + ".sha256").write_bytes(f"{digest}  {path.name}\n".encode("ascii"))
    print(path)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("platform", choices=("windows-x64", "linux-x64"))
    args = parser.parse_args()
    package(args.binary, args.platform)
