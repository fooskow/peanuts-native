#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Packs the Super Mario Galaxy 2 companion: package.json, dualscreen/manifest.json (with the module block and the library's sha256 filled in) and the module
# library, as <TITLEID>-GalaxyObservatory-<version>.dsmod.zip.
# Usage: build_package.py <libmodule.so> <out dir> [version]
import hashlib, json, os, sys, zipfile

TITLE = "0100FD8022DAA000"
BUILD_IDS = ["4C4513D976582B4A7A766401A8EA6DBF199E2769" + "0" * 24]  # main of update 1.4.0: its whole 20-byte id as the launcher hands it (PN_BUILD_ID), padded to 64
here = os.path.dirname(os.path.abspath(__file__))
lib, out = sys.argv[1], sys.argv[2]
version = sys.argv[3] if len(sys.argv) > 3 else "1.0.0"
data = open(lib, "rb").read()
module = {"abi": 1, "build_ids": BUILD_IDS,
          "libraries": {"android-arm64-v8a": {"path": f"modules/android-arm64-v8a/{TITLE}.so",
                                              "sha256": hashlib.sha256(data).hexdigest()}}}
man = json.load(open(os.path.join(here, "package/dualscreen/manifest.json")))
man["module"] = module
pkg = {"format": 1, "type": "dual-screen-mod", "title_id": TITLE, "name": man["name"], "version": version,
       "requires_module": True, "module": module, "min_runtime": man["min_runtime"]}
os.makedirs(out, exist_ok=True)
path = os.path.join(out, f"{TITLE}-GalaxyObservatory-{version}.dsmod.zip")
with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
    z.writestr("package.json", json.dumps(pkg, indent=1))
    z.writestr("dualscreen/manifest.json", json.dumps(man, indent=1))
    z.writestr(f"dualscreen/modules/android-arm64-v8a/{TITLE}.so", data)
print(path)
