#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Packs the Windswept companion: package.json, dualscreen/manifest.json (with the module block and
# the library's sha256 filled in), the per-build data file and the module library, as <TITLEID>-WindsweptHub-<version>.dsmod.zip.
# Usage: build_package.py <libmodule.so> <out dir> [version]
import hashlib, json, os, sys, zipfile

TITLE = "0100B3202490A000"
BUILD_IDS = ["B0A854D40EBE23AA9AB226A14B9CC57A2E1D1B6C000000000000000000000000"]  # main of update 1.0.2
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
path = os.path.join(out, f"{TITLE}-WindsweptHub-{version}.dsmod.zip")
with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
    z.writestr("package.json", json.dumps(pkg, indent=1))
    z.writestr("dualscreen/manifest.json", json.dumps(man, indent=1))
    z.writestr(f"dualscreen/modules/android-arm64-v8a/{TITLE}.so", data)
    # the per-build data file (named by main's build id, as the runtime looks for it): the HUD patches
    for b in BUILD_IDS:
        z.write(os.path.join(here, f"package/dualscreen/{b[:16]}.json"), f"dualscreen/{b[:16]}.json")
print(path)
