#!/usr/bin/env bash
# Builds ProjectFolderFix.exe with MinGW-w64. The exe is static: it needs no
# extra DLLs.
set -euo pipefail
cd "$(dirname "$0")"

cleanup() { rm -f app_res.o pf_build.specs; }
trap cleanup EXIT

# MinGW-w64 adds its own default manifest object to every link. Two manifests
# with resource id 1 do not merge, so strip that clause from a copy of the
# compiler specs. Our app.manifest then becomes the only manifest.
g++ -dumpspecs | sed 's/%{!shared:%:if-exists(default-manifest.o%s)}//g' \
  > pf_build.specs

windres app.rc -O coff -o app_res.o

g++ -std=c++17 -O2 -static -municode -mwindows -specs=pf_build.specs \
  ProjectFolderFix.cpp app_res.o -o ProjectFolderFix.exe \
  -lcomctl32 -lole32 -loleaut32 -luuid -lshell32 -lgdi32 -luser32

echo "Built ProjectFolderFix.exe"
