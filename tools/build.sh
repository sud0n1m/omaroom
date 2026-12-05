#!/usr/bin/env bash
# Build, test, or install Omaroom without starving the desktop.
#
# Usage: tools/build.sh [build|test|install|all] [extra ctest args...]
#   build    configure if needed, then build            (default)
#   test     build, then run ctest
#   install  build, then packaging/install.sh
#   all      build, test, install
#
# Why: unconstrained C++/Qt builds can starve a Wayland desktop and push
# memory into swap. Every step here runs in a systemd user scope with idle CPU
# priority and a memory ceiling, at reduced parallelism, and only one build
# runs at a time across all worktrees (concurrent runs wait on a shared lock).
#
# Tunables (environment):
#   OMAROOM_BUILD_JOBS   compile jobs        (default 6)
#   OMAROOM_TEST_JOBS    ctest jobs          (default 4)
#   OMAROOM_BUILD_MEM    soft memory ceiling (default 6G; MemoryMax is +2G)
#   OMAROOM_BUILD_DIR    build directory     (default <repo>/build)
#   OMAROOM_TOOLS_BIN    optional extra bin dir prepended to PATH
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
action="${1:-build}"; [[ $# -gt 0 ]] && shift
jobs="${OMAROOM_BUILD_JOBS:-6}"
test_jobs="${OMAROOM_TEST_JOBS:-4}"
mem="${OMAROOM_BUILD_MEM:-6G}"
build_dir="${OMAROOM_BUILD_DIR:-$root/build}"
if [[ -n ${OMAROOM_TOOLS_BIN:-} && -d $OMAROOM_TOOLS_BIN ]]; then
  export PATH="$OMAROOM_TOOLS_BIN:$PATH"
fi
export CMAKE_BUILD_PARALLEL_LEVEL="$jobs" CTEST_PARALLEL_LEVEL="$test_jobs"

case "$action" in build|test|install|all) ;; *)
  sed -n '2,21p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 2 ;;
esac

mem_max() {  # 6G -> 8G, 6144M -> 8192M
  local n="${mem%[GgMm]}" unit="${mem: -1}"
  case "$unit" in G|g) echo "$((n + 2))G" ;; M|m) echo "$((n + 2048))M" ;; *) echo "$((mem + 2*1024*1024*1024))" ;; esac
}

# Run a command low-priority and memory-capped; fall back to nice/ionice
# alone when there is no systemd user manager (e.g. a bare container).
capped() {
  if systemd-run --user --scope -q true 2>/dev/null; then
    systemd-run --user --scope -q --collect \
      -p CPUWeight=idle -p IOWeight=10 -p MemoryHigh="$mem" -p MemoryMax="$(mem_max)" \
      nice -n 19 ionice -c 3 "$@"
  else
    nice -n 19 ionice -c 3 "$@"
  fi
}

lock_dir="${XDG_RUNTIME_DIR:-/tmp}/omaroom"
mkdir -p "$lock_dir"
exec 9>"$lock_dir/build.lock"
if ! flock -n 9; then
  echo "omaroom build: another build is running; waiting for it..." >&2
  flock 9
fi

if [[ ! -f "$build_dir/CMakeCache.txt" ]]; then
  # The SDK is not in git; worktrees fall back to the main checkout's copy.
  sdk="${ZC_SDK_DIR:-$root/sdk}"
  if [[ -z ${ZC_SDK_DIR:-} && ! -f $sdk/h/zoom_sdk.h ]]; then
    if common=$(git -C "$root" rev-parse --path-format=absolute --git-common-dir 2>/dev/null); then
      sdk="$(dirname "$common")/sdk"
    fi
  fi
  sdk_args=(); [[ -n ${ZC_SDK_DIR:-} || -f $sdk/h/zoom_sdk.h ]] && sdk_args=(-DZC_SDK_DIR="$sdk")
  capped cmake -S "$root" -B "$build_dir" -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DZC_BUILD_UI=ON "${sdk_args[@]}"
fi
capped cmake --build "$build_dir" -j "$jobs"

if [[ $action == test || $action == all ]]; then
  QT_NO_GLIB=1 capped ctest --test-dir "$build_dir" -j "$test_jobs" --output-on-failure "$@"
fi
if [[ $action == install || $action == all ]]; then
  capped "$root/packaging/install.sh"
fi
