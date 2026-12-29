"""Package unsigned wired-flash release artifacts from a clean ESP-IDF build.

This fork does not bundle a private OTA signing key, so it distributes verified
wired-flash images (merged factory.bin, app-only bin, and install ZIP with
SHA256SUMS) without signed .ota packages.
"""
from pathlib import Path
from shutil import copy2, copytree
import argparse
import gzip
import hashlib
import re
import subprocess
import sys
from zipfile import ZIP_DEFLATED, ZipFile

ROOT = Path(__file__).resolve().parents[1]


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def check(cond: bool, msg: str) -> None:
    if not cond:
        raise SystemExit(msg)


def main() -> None:
    parser = argparse.ArgumentParser(
        description="Package unsigned wired-flash PrintBridge release artifacts."
    )
    parser.add_argument("--out", type=Path, required=True, help="Empty output directory")
    parser.add_argument("--tag", help="Optional git tag (e.g. v2.4.12) to verify against PROJECT_VER")
    args = parser.parse_args()

    ver = re.search(
        r'set\(PROJECT_VER "([0-9.]+)"\)', (ROOT / "CMakeLists.txt").read_text()
    ).group(1)
    if args.tag:
        want = args.tag[1:] if args.tag.startswith("v") else args.tag
        check(want == ver, f"Tag {args.tag} does not match CMakeLists.txt PROJECT_VER {ver}")

    name = f"PrintBridge-v{ver}"
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    dst = out / name
    zip_path = out / f"{name}.zip"
    factory_top = out / f"{name}-factory.bin"
    app_top = out / f"{name}-app.bin"
    sums_top = out / "SHA256SUMS.txt"

    for p in (dst, zip_path, factory_top, app_top, sums_top):
        check(not p.exists(), f"Refusing to overwrite existing output: {p}")

    build = ROOT / "build"
    app_src = build / "hp1020lan.bin"
    check(app_src.is_file(), f"Missing built firmware: {app_src}")
    app = app_src.read_bytes()
    embedded_ver = app[48:80].split(b"\0")[0].decode()
    check(embedded_ver == ver, f"Build version mismatch: binary={embedded_ver}, CMake={ver}")
    check(
        (ROOT / "assets/bingo-wechat.jpg").read_bytes() in app,
        "Embedded support image mismatch",
    )

    subprocess.run([sys.executable, "package.py"], cwd=ROOT, check=True)
    web = (ROOT / "main/web.gz").read_bytes()
    check(
        web in app and f"V{ver} ·".encode() in gzip.decompress(web),
        "Embedded web.gz mismatch; rebuild before packaging",
    )

    for sub in ("images", "tools", "licenses", "compatibility", "docs"):
        (dst / sub).mkdir(parents=True, exist_ok=True)

    pairs = {
        "0x0": ("bootloader/bootloader.bin", "bootloader.bin"),
        "0x8000": ("partition_table/partition-table.bin", "partition-table.bin"),
        "0x10000": ("hp1020lan.bin", "app.bin"),
        "0x507000": ("ota_data_initial.bin", "ota_data_initial.bin"),
    }
    merge_args = []
    for addr, (src_rel, tgt_name) in pairs.items():
        src = build / src_rel
        check(src.is_file(), f"Missing build artifact: {src}")
        copy2(src, dst / "images" / tgt_name)
        merge_args += [addr, str(src)]

    factory_in_zip = dst / f"{name}-factory.bin"
    subprocess.run(
        [
            sys.executable,
            "-m",
            "esptool",
            "--chip",
            "esp32s3",
            "merge_bin",
            "-o",
            str(factory_in_zip),
            "--flash_mode",
            "dio",
            "--flash_freq",
            "80m",
            "--flash_size",
            "16MB",
            *merge_args,
        ],
        check=True,
    )
    copy2(factory_in_zip, factory_top)
    copy2(app_src, app_top)

    for rel in (
        "LICENSE",
        "NOTICE.md",
        "SECURITY.md",
        "CHANGELOG.md",
        "README.md",
        "docs/INSTALL.md",
        "docs/AIRPRINT1200.md",
        "tools/install.py",
        "tools/setup.html",
        "compatibility/README.md",
        "compatibility/printers.json",
    ):
        copy2(ROOT / rel, dst / rel)
    copytree(ROOT / "licenses", dst / "licenses", dirs_exist_ok=True)

    files = sorted(x for x in dst.rglob("*") if x.is_file() and x.name != "SHA256SUMS")
    (dst / "SHA256SUMS").write_text(
        "".join(f"{sha256(x)}  {x.relative_to(dst).as_posix()}\n" for x in files)
    )

    with ZipFile(zip_path, "w", compression=ZIP_DEFLATED) as z:
        for x in files + [dst / "SHA256SUMS"]:
            z.write(x, x.relative_to(out).as_posix())

    # Self-verify all packaged artifacts.
    merged = factory_top.read_bytes()
    check(merged == factory_in_zip.read_bytes(), "Top-level factory.bin differs from ZIP copy")
    for addr, (_, tgt_name) in pairs.items():
        data = (dst / "images" / tgt_name).read_bytes()
        start = int(addr, 16)
        check(merged[start : start + len(data)] == data, f"Factory offset mismatch: {tgt_name}")
    check(app_top.read_bytes() == app, "Top-level app.bin mismatch")
    with ZipFile(zip_path) as z:
        for f in files + [dst / "SHA256SUMS"]:
            check(z.read(f.relative_to(out).as_posix()) == f.read_bytes(), f"ZIP differs: {f.name}")
        check(z.read(f"{name}/images/app.bin") == app, "ZIP app.bin mismatch")

    top_assets = [factory_top, app_top, zip_path]
    sums_top.write_text("".join(f"{sha256(x)}  {x.name}\n" for x in top_assets))
    print(f"Packaged and verified {name} ({len(files)} files in ZIP):")
    for x in top_assets + [sums_top]:
        print(f"  {x.name}  ({x.stat().st_size} bytes)")


if __name__ == "__main__":
    main()
