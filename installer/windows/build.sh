#!/bin/sh
# build.sh: installer/windows/out/KI Ultimate NX Setup.exe, with Mono's C# compiler (mcs): C# 5 and .NET Framework 4.5,
# which every Windows 10 / 11 PC has, as KI Ultimate's own setup. The program carries chdman.exe for KI Ultimate's setup:
#   CHDMAN=<chdman.exe from a MAME release> (default: chdman.exe in the folder above the port's repository)
# chdman is MAME's (GPL-2.0-or-later): whoever publishes the program publishes that MAME release's source with it.
set -e
cd "$(dirname "$0")"
CHDMAN="${CHDMAN:-../../../../chdman.exe}"
GPL="${GPL:-/usr/share/common-licenses/GPL-2}"
[ -f "$CHDMAN" ] || { echo "no chdman.exe at $CHDMAN (set CHDMAN)"; exit 1; }
mkdir -p out
${WINDRES:-x86_64-w64-mingw32-windres} -O res -o out/app.res app.rc   # icon, manifest and version details (app.rc)
mcs -langversion:5 -sdk:4.5 -target:winexe -optimize+ -win32res:out/app.res -out:"out/KI Ultimate NX Setup.exe" \
  -r:System.Windows.Forms.dll -r:System.Drawing.dll -r:System.IO.Compression.dll -r:System.IO.Compression.FileSystem.dll \
  -r:System.Web.Extensions.dll -r:System.Core.dll \
  -resource:"$CHDMAN",chdman.exe -resource:"$GPL",chdman-COPYING.txt -resource:chdman-README.txt,chdman-README.txt Setup.cs
ls -l "out/KI Ultimate NX Setup.exe"
