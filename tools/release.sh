#!/bin/bash
# Publishes this commit, which is pushed, as the version that src/exvius.rc names: tools/release.sh NOTES.md
# Every player's copy then updates itself to it. DRY=1 only makes the files and shows where they are.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
notes=$(realpath "${1:?file with the notes}")
cd "$root"
version=$(sed -nE 's/^FILEVERSION ([0-9]+), ([0-9]+), ([0-9]+), ([0-9]+)$/\1.\2.\3-\4/p' src/exvius.rc)
[ -n "$version" ] || { echo "no version in src/exvius.rc"; exit 1; }
if [ -z "${DRY:-}" ]; then
    git fetch -q --tags
    [ -z "$(git status --porcelain)" ] && [ "$(git rev-parse HEAD)" = "$(git rev-parse origin/main)" ] || { echo "commit and push to main first"; exit 1; }
    ! git rev-parse -q --verify "refs/tags/v$version" > /dev/null || { echo "$version is released already: raise it in src/exvius.rc"; exit 1; }
fi
out=$(mktemp -d "${TMPDIR:-/tmp}/exvius-release.XXXXXX")
tools/package.sh "$out/Exvius"
name=Exvius-Windows-$version.zip
repo=https://github.com/hieu-lee/ffbe-pc
python3 - "$out" "$name" "$version" "$repo/releases/download/v$version/$name" <<'P'
import hashlib, json, pathlib, sys, zipfile

out, name, version, url = pathlib.Path(sys.argv[1]), *sys.argv[2:]
with zipfile.ZipFile(out / name, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
    for f in sorted((out / "Exvius").rglob("*")):
        if f.is_file():
            assert f.stat().st_size <= 64 << 20, f"{f.name} is too large: the copies of players up to 0.2.13-9 take no file of more than 64 MB (zip_read) and could never update"
            z.write(f, f.relative_to(out))
digest = hashlib.sha256((out / name).read_bytes()).hexdigest()
(out / "latest.json").write_text(json.dumps({"version": version, "url": url, "sha256": digest}, indent=2) + "\n")
P
cat "$out/latest.json"
if [ -n "${DRY:-}" ]; then echo "$out"; exit 0; fi
{ cat "$notes"; echo; echo "SHA-256 of the zip: \`$(sha256sum "$out/$name" | cut -d' ' -f1)\`"; } > "$out/notes.md"
gh release create "v$version" "$out/$name" "$out/latest.json" --target "$(git rev-parse HEAD)" --title "Exvius for Windows $version" --notes-file "$out/notes.md" --latest
curl -fsSL "$repo/releases/latest/download/latest.json" | cmp - "$out/latest.json"  # what the players' copies read
curl -fsSL "$repo/releases/download/v$version/$name" | cmp - "$out/$name"
rm -rf "$out"
echo "version $version is published"
