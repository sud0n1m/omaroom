#!/usr/bin/env python3
"""Compile the adapter against Zoom's published API declarations, without linking.
This is a documentation compatibility check, NOT a substitute for the SDK build.
All retrieved declarations and build output stay in a temporary directory.
"""
import concurrent.futures
import html
from pathlib import Path
import re
import subprocess
import tempfile
import urllib.request

source = Path(__file__).resolve().parents[1]
root = Path(tempfile.mkdtemp(prefix="zc-public-sdk-check-"))
headers = root / "headers"
headers.mkdir()
base = "https://marketplacefront.zoom.us/sdk/meeting/linux/"
pending = ["zoom_sdk.h", "auth_service_interface.h", "meeting_service_interface.h",
           "setting_service_interface.h", "zoom_sdk_raw_data_def.h",
           "rawdata/zoom_rawdata_api.h", "rawdata/rawdata_renderer_interface.h"]
pending += ["meeting_service_components/" + n + ".h" for n in (
    "meeting_participants_ctrl_interface", "meeting_audio_interface", "meeting_video_interface",
    "meeting_sharing_interface", "meeting_chat_interface", "meeting_recording_interface",
    "meeting_ai_companion_interface")]


def fetch(path):
    relative = Path(path)
    if relative.is_absolute() or ".." in relative.parts:
        raise ValueError("Unexpected include path from documentation")
    url = base + relative.stem.replace("_", "__") + "_8h_source.html"
    with urllib.request.urlopen(url, timeout=30) as response:
        page = response.read().decode()
    lines = re.findall(r'<div class="line">(.*?)</div>', page)
    code = "\n".join(re.sub(r"^[ \t]*\d+", "", html.unescape(re.sub("<[^>]*>", "", line))
                            .replace("\xa0", " ")) for line in lines)
    if not code:
        raise ValueError("No API declarations at " + url)
    target = headers / relative
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_text(code)
    return re.findall(r'#include\s+"([^"]+)"', code)


seen = set()
while pending:
    batch = sorted(set(pending) - seen)
    seen.update(batch)
    pending = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=8) as executor:
        for dependencies in executor.map(fetch, batch):
            pending.extend(dependencies)

(root / "CMakeLists.txt").write_text(f'''cmake_minimum_required(VERSION 3.25)
project(zc_public_api_check LANGUAGES CXX)
find_package(PkgConfig REQUIRED)
pkg_check_modules(GLIB REQUIRED IMPORTED_TARGET glib-2.0)
add_library(api_check OBJECT "{source}/core/src/zoom_client.cpp")
target_compile_features(api_check PRIVATE cxx_std_20)
target_compile_options(api_check PRIVATE -Wall -Wextra -Werror)
target_include_directories(api_check PRIVATE "{source}/core/include")
target_include_directories(api_check SYSTEM PRIVATE "{headers}")
target_link_libraries(api_check PRIVATE PkgConfig::GLIB)
''')
subprocess.run(["cmake", "-S", str(root), "-B", str(root / "build"), "-G", "Ninja",
                "-DCMAKE_BUILD_TYPE=RelWithDebInfo"], check=True)
subprocess.run(["cmake", "--build", str(root / "build")], check=True)
print(f"Public API object compilation passed against {len(seen)} published headers: {root}")
print("Proprietary SDK linking, ABI, and meeting behavior remain unverified.")
