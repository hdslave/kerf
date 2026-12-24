#!/bin/sh
# SPDX-License-Identifier: MIT
#
# Makes the release ZIP of a plug-in for the unit (SPEC 2.5):
#
#   ./package.sh [--data <folder>] <unit .clap> <docs folder> <out.zip>
#
# The player drags what is in the ZIP into the stick's Plugins folder. It holds exactly
#   <file>.clap        the plug-in, built with cmake/sp16plugins-unit.cmake
#   <file>/docs/...    manuals and licences from <docs folder>
#   <file>/...         optional runtime files supplied with --data
# and nothing else. There is no Plugins/ folder in it: on a Mac, replacing that folder deletes every other plug-in. It
# refuses a .clap that is not a 32-bit ARM ELF file (a desktop build), a docs folder with a .clap in it, and two names
# in the ZIP that differ only in ASCII case (FAT32 takes them for one). Needs python3 for the ZIP (its zipfile
# module), which writes the same ZIP for the same files.
set -eu

usage() {
  echo "usage: $0 [--data <folder>] <unit .clap> <docs folder> <out.zip>" >&2
  exit 2
}
data=
while [ $# -gt 0 ]; do
  case "$1" in
    --data) [ $# -ge 2 ] && [ -n "$2" ] || usage; data=$2; shift 2 ;;
    *) break ;;
  esac
done
[ $# -eq 3 ] || usage
clap=$1
docs=$2
out=$3

case "$clap" in
  *.clap) ;;
  *) echo "not a .clap file: $clap" >&2; exit 1 ;;
esac
if [ ! -f "$clap" ]; then
  echo "no such file: $clap (a macOS bundle is a desktop build)" >&2
  exit 1
fi
if [ ! -d "$docs" ]; then
  echo "no such folder: $docs" >&2
  exit 1
fi
if [ -n "$data" ] && [ ! -d "$data" ]; then
  echo "no such runtime data folder: $data" >&2
  exit 1
fi

# The ELF header: magic 7f 45 4c 46, class 1 (32-bit), data 1 (little-endian), machine 40 (ARM) at byte 18.
header=$(od -An -tx1 -N20 "$clap" | tr -d ' \n')
case "$header" in
  7f454c460101*) ;;
  *) echo "$clap is not a 32-bit ELF file: build it with cmake/sp16plugins-unit.cmake" >&2; exit 1 ;;
esac
if [ "$(printf '%s' "$header" | cut -c37-40)" != "2800" ]; then
  echo "$clap is not an ARM binary: build it with cmake/sp16plugins-unit.cmake" >&2
  exit 1
fi

file=$(basename "$clap" .clap)
python3 - "$clap" "$docs" "$data" "$out" "$file" <<'PY'
import os
import stat
import sys
import zipfile

clap, docs, data, out, file = sys.argv[1:]


def stick_component(value):
    return bool(value) and not value.endswith((" ", ".")) and not any(
        c in '/\\:*?"<>|' or ord(c) < 0x20 or ord(c) == 0x7F for c in value
    )


if file.startswith(".") or not stick_component(file) or file.lower().endswith(".clap"):
    sys.exit("rename the plug-in file: the stick cannot hold a folder named %r" % file)
# Folders of the stick itself (STICK.md 1): in the ZIP they could be dragged to the wrong place.
if file.lower() in ("plugins", "plugindocs", "presets", "projects", "samples", "apps", "pioneer dj sampler", "toraiz"):
    sys.exit("rename the plug-in file: %r is a folder of the stick" % file)
if os.path.realpath(out) == os.path.realpath(clap) or (os.path.exists(out) and os.path.samefile(clap, out)):
    sys.exit("the output ZIP would overwrite the plug-in binary")
entries = [(clap, "%s.clap" % file)]

def add_folder(source, target):
    source = os.path.realpath(source)
    output = os.path.realpath(out)
    if os.path.commonpath([output, source]) == source:
        sys.exit("put the output ZIP outside the input folder: %s" % source)
    for root, dirs, files in os.walk(source):
        dirs[:] = sorted(d for d in dirs if not d.startswith("."))
        for folder in dirs:
            path = os.path.join(root, folder)
            if os.path.islink(path) or folder.lower().endswith(".clap"):
                sys.exit("a symbolic link or .clap bundle in the input: %s" % path)
            if not stick_component(folder):
                sys.exit("not a folder name the stick can hold: %r" % path)
        for f in sorted(files):
            if f.startswith("."):  # .DS_Store and other hidden files stay out
                continue
            path = os.path.join(root, f)
            if f.lower().endswith(".clap"):
                sys.exit("the input folder holds a .clap (%s): a release ZIP has exactly one" % path)
            if not stick_component(f):
                sys.exit("not a file name the stick can hold: %r" % path)
            if not stat.S_ISREG(os.lstat(path).st_mode):
                sys.exit("not a regular file: %s" % path)
            rel = os.path.relpath(path, source).replace(os.sep, "/")
            entries.append((path, target + "/" + rel))

if data and any(n.lower() == "docs" for n in os.listdir(data)):
    sys.exit("the runtime data folder has a docs of its own, where the ZIP puts the manuals")
add_folder(docs, "%s/docs" % file)
if data:
    add_folder(data, file)

# On FAT32, names that differ only in ASCII case are the same name (SPEC 2.5): refuse two such files or folders.
def fold(s):
    return "".join(chr(ord(c) + 32) if "A" <= c <= "Z" else c for c in s)
seen = {}
for _, arc in entries:
    parts = arc.split("/")
    for n in range(1, len(parts) + 1):
        member = "/".join(parts[:n])
        other = seen.setdefault(fold(member), member)
        if other != member:
            sys.exit("%s and %s differ only in case: they would be one name on the stick" % (other, member))

with zipfile.ZipFile(out, "w") as z:
    for path, arc in entries:
        info = zipfile.ZipInfo(arc, date_time=(1980, 1, 1, 0, 0, 0))  # a fixed date: the same files, the same ZIP
        info.compress_type = zipfile.ZIP_DEFLATED
        info.external_attr = (stat.S_IFREG | 0o644) << 16
        with open(path, "rb") as fh:
            z.writestr(info, fh.read())
print("wrote %s:" % out)
for _, arc in entries:
    print("  " + arc)
PY
