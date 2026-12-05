# Contributing to Omaroom

Contributions are welcome. This guide covers how to develop, test, and submit changes cleanly.

## Getting Started

Read [docs/SETUP.md](docs/SETUP.md) for system dependencies and environment setup.

You do **not** need the proprietary Zoom Meeting SDK or Zoom credentials to contribute to the UI, layout, theming, OAuth/JWT logic, or offline core behavior:

```sh
# Build and run the offline test suite (no sdk/ directory required)
tools/build.sh test

# Launch the UI against the synthetic fake backend
./build/ui/omaroom --fake --auto-join
```

If you have the Zoom Meeting SDK for Linux extracted in `sdk/` (or pointed to by `ZC_SDK_DIR`), `tools/build.sh test` automatically builds and runs the additional SDK-linked unit tests as well.

## Building & Testing

Always build and test via `tools/build.sh`:

```sh
tools/build.sh build     # configure (if needed) and compile
tools/build.sh test      # build and run CTest (with QT_NO_GLIB=1)
tools/build.sh install   # build and run packaging/install.sh (requires real SDK)
tools/build.sh all       # build, test, and install
```

You can pass extra `ctest` arguments after `test` (for example, `tools/build.sh test -R ui-keys`) and adjust parallelism or memory caps with `OMAROOM_BUILD_JOBS`, `OMAROOM_TEST_JOBS`, and `OMAROOM_BUILD_MEM`.

## Core Invariants

Please preserve these invariants in pull requests:

1. **Single Wayland toplevel window:** Omaroom renders as exactly one Wayland window. Do not introduce Qt popups, floating overlays, or secondary windows — render dialogs, pickers, and menus inside the main window.
2. **SDK isolation & fake-backend parity:** `ui/` must never include Zoom SDK headers. Keep all SDK integration in `core/` behind `core/include/zc/`, and update `core/src/fake_client.cpp` so both SDK-on and SDK-off builds compile cleanly and pass `tools/build.sh test`.
3. **Zero secrets or proprietary SDK files in git:**
   - Never commit Zoom Meeting SDK headers, `.so` binaries, or `sdk/images/` assets.
   - Never commit credentials, OAuth tokens, real Zoom meeting IDs, user IDs, personal emails, or hardware identifiers. Use clearly synthetic values in tests and docs.
4. **Respect Zoom SDK boundaries:** Use only documented public Zoom Meeting SDK and REST APIs.

## Pull Requests & Licensing

- Keep pull requests focused and include unit tests (and `--fake` UI tests where applicable) for behavioral changes.
- Update [docs/DECISIONS.md](docs/DECISIONS.md), [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md), or [docs/SETUP.md](docs/SETUP.md) when changing architectural contracts, build dependencies, or OAuth scopes.
- By contributing to Omaroom, you agree that your contributions will be licensed under the **MIT License** (see [LICENSE](LICENSE)).
