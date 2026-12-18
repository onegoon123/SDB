"""Export a fresh, local Windows demo folder and a verified Zip64 archive."""
import argparse
import shutil
import zipfile
from pathlib import Path

root = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser()
parser.add_argument("package", help="Shipping build name under .setup")
args = parser.parse_args()
if not args.package.replace("-", "").replace("_", "").isalnum():
    parser.error("Use a build name, not a path")
source = root / ".setup" / args.package / "Build/Windows"
target = root / "Builds" / args.package
archive = target.with_suffix(".zip")
for name in ["Hanbit.exe", "README.txt", "SDB/Content/Paks/SDB-Windows.ucas"]:
    if not (source / name).is_file():
        raise SystemExit(f"Missing {name}")
if not list((source / "SDB/Binaries/Win64").glob("*Shipping.exe")):
    raise SystemExit("No Shipping game executable")
if archive.exists() or target.exists():
    raise SystemExit("Choose a fresh export name")
shutil.copytree(source, target, ignore=shutil.ignore_patterns(
    "Saved", "Intermediate", "Manifest_*.txt", "*.pdb", "*.log"))
files = sorted(p for p in target.rglob("*") if p.is_file())
print(f"Archiving {len(files)} files", flush=True)
with zipfile.ZipFile(archive, "x", zipfile.ZIP_DEFLATED, allowZip64=True, compresslevel=1) as bundle:
    for path in files:
        bundle.write(path, path.relative_to(target.parent))
print(f"Checking {archive.stat().st_size:,} bytes", flush=True)
with zipfile.ZipFile(archive) as bundle:
    bad = bundle.testzip()
    if bad or len(bundle.infolist()) != len(files):
        raise SystemExit(f"Archive validation failed at {bad}")
print(f"Verified {archive}")
