#!/usr/bin/env python3
"""Put the dex and the native libraries into the APK aapt2 made (android.mk; no zip tool needed).

usage: apkzip.py BASE.apk OUT.apk CLASSES.dex DIR=FILE...
  every entry of BASE.apk is copied; classes.dex is added (compressed); each DIR=FILE adds FILE as
  DIR/<its name>, stored (uncompressed: zipalign -P 16 then aligns the libraries to 16 KB pages)
"""
import os
import sys
import zipfile


def main():
    base, out, dex = sys.argv[1:4]
    extra = sys.argv[4:]
    with zipfile.ZipFile(base) as zi, zipfile.ZipFile(out, "w") as zo:
        for info in zi.infolist():
            zo.writestr(info, zi.read(info.filename), compress_type=info.compress_type)
        zo.write(dex, "classes.dex", compress_type=zipfile.ZIP_DEFLATED)
        for e in extra:
            d, f = e.split("=", 1)
            zo.write(f, d + "/" + os.path.basename(f), compress_type=zipfile.ZIP_STORED)
    print("apkzip: %s (%d bytes)" % (out, os.path.getsize(out)))


if __name__ == "__main__":
    main()
