"""Package only the CLI, offline benchmark, quick start and licence. Run at repo root."""
import argparse
import hashlib
from pathlib import Path
import shutil
import subprocess
import tempfile


def package(binary, platform):
    windows = platform == "windows-x64"
    name = "kv.exe" if windows else "kv"
    if binary.name != name or not binary.is_file():
        raise ValueError(f"Expected an existing {name} for {platform}")
    base = "kv-store-" + platform
    output = Path("build/packages").resolve()
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        stage = Path(tmp) / base
        stage.mkdir()
        shutil.copy2(binary, stage / name)
        shutil.copy("LICENSE", stage)
        shutil.copy("docs/benchmark.html", stage)
        cmd = r".\kv.exe" if windows else "./kv"
        (stage / "START-HERE.txt").write_text(
            f"KV-Store for {platform}\n\nExtract the archive first. Open a terminal in this folder.\n"
            f"Use a fresh writable directory for demo-data.\n\n"
            f"{cmd} demo-data put user:01 Ada\n{cmd} demo-data get user:01\n"
            f"{cmd} demo-data scan user:\n{cmd} demo-data del user:01\n\n"
            "The get prints Ada. Each command reopens the same directory.\n"
            "Back up the entire directory with the database closed.\n"
            "Open benchmark.html locally to explore recorded Windows measurements.\n"
            "Guide: https://github.com/UMESH-042/kv-store/blob/main/docs/user-guide.md\n",
            encoding="utf-8")
        path = Path(shutil.make_archive(str(output / base), "zip" if windows else "gztar",
                                        root_dir=tmp, base_dir=base))
        verify = Path(tmp) / "unpack"
        shutil.unpack_archive(path, verify)
        cli = str(verify / base / name)
        db = str(Path(tmp) / "demo")
        for args in (["put", "id", "verified"], ["flush"], ["compact"]):
            subprocess.run([cli, db, *args], check=True)
        if subprocess.check_output([cli, db, "get", "id"], text=True).strip() != "verified":
            raise RuntimeError("Extracted CLI could not recover a value")
    digest = hashlib.sha256(path.read_bytes()).hexdigest()
    Path(str(path) + ".sha256").write_bytes(f"{digest}  {path.name}\n".encode("ascii"))
    print(path)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("platform", choices=("windows-x64", "linux-x64"))
    args = parser.parse_args()
    package(args.binary, args.platform)
