# Local Arch package

This recipe is for local use, not redistribution. Download/extract the Zoom
Meeting SDK separately and keep it at a stable absolute path. The package
contains no proprietary SDK files: its runtime compatibility symlink points
back to that path. The resulting binary requires that SDK at runtime, including
its adjacent resources. Do not move/delete the SDK after building.

With the root README's dependencies already installed (plus `git`, `pkgconf`
and `libjpeg-turbo` for the build/tests):

```sh
cd packaging/arch
export OMAROOM_SOURCE_DIR=/absolute/path/to/omaroom
export ZC_SDK_DIR=/absolute/path/to/omaroom/sdk
makepkg --nodeps
```

The source is a local Git clone of committed HEAD; commit changes first.
`pkgver()` derives the version from `git describe`. `prepare()` fails clearly
if the SDK is missing; a stub-only package is never built. The binary, desktop
entry and icons install below `/usr`; no home files or URL defaults are changed.
The native SDK SONAME link installs under `/usr/lib/omaroom` and the install
RPATH includes it, so the temporary package build directory can be removed.
Omarchy's per-user template/hook are managed separately by `../install.sh`.

Parsing/source preparation can be checked without installing dependencies or
building: `makepkg --nobuild --nodeps -f`. Run `namcap PKGBUILD` and, after a
build, `namcap omaroom-*.pkg.tar.zst` when namcap is available. SDK runtime
requirements outside the declared application dependencies remain governed by
the downloaded SDK. Omaroom itself is MIT-licensed (see `LICENSE`), while
the separately downloaded Zoom Meeting SDK remains proprietary and must not
be redistributed.
