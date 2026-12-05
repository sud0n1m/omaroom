cmake_minimum_required(VERSION 3.25)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(omaroom_ui LANGUAGES CXX)
  set(CMAKE_CXX_STANDARD 20)
  set(CMAKE_CXX_STANDARD_REQUIRED ON)
endif()

find_package(Qt6 6.11 REQUIRED COMPONENTS Quick Qml ShaderTools Test Network DBus GuiPrivate)
qt_standard_project_setup(REQUIRES 6.11)
qt_policy(SET QTP0001 NEW)

set(ZC_CONTRACT_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../core/include")
if(NOT TARGET zc_core)
  message(FATAL_ERROR "Omaroom UI must be configured from the repository root with zc_core")
endif()

# Omarchy theme parsing and live reload, shared by the app and its tests.
qt_add_library(omaroom_theme STATIC
  themeparser.cpp themeparser.h
  theme.cpp theme.h
)
target_include_directories(omaroom_theme PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(omaroom_theme PUBLIC Qt6::Core Qt6::Gui)

# on_ai_companion detail parsing, shared by the app and its tests.
qt_add_library(omaroom_ai STATIC aicompanionstatus.cpp aicompanionstatus.h)
target_include_directories(omaroom_ai PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(omaroom_ai PUBLIC Qt6::Core)

# Timestamped diagnostics log (~/.local/state/omaroom), shared with its test.
qt_add_library(omaroom_eventlog STATIC eventlog.cpp eventlog.h crashlog.cpp crashlog.h)
target_include_directories(omaroom_eventlog PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(omaroom_eventlog PUBLIC Qt6::Core)
include("${CMAKE_CURRENT_SOURCE_DIR}/../tools/logging.cmake")
zc_log_metadata(omaroom_eventlog)
# Resolve the SDK Qt dependencies against the same system Qt as the UI.
if(ZC_HAVE_ZOOM_SDK)
  target_link_libraries(omaroom_eventlog PRIVATE Qt6::Quick Qt6::Qml)
endif()

qt_add_executable(omaroom
  main.cpp windowactivity.cpp windowactivity.h
  appcontroller.cpp appcontroller.h roampresence.cpp roampresence.h stayawake.cpp stayawake.h
  framehub.cpp framehub.h
  yuvvideoitem.cpp yuvvideoitem.h
)

find_package(PkgConfig REQUIRED)
pkg_check_modules(WAYLAND_CLIENT REQUIRED IMPORTED_TARGET wayland-client)
find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)
pkg_get_variable(WAYLAND_PROTOCOLS_DIR wayland-protocols pkgdatadir)
find_file(IDLE_PROTOCOL ext-idle-notify-v1.xml
  PATHS
    "${WAYLAND_PROTOCOLS_DIR}/staging/ext-idle-notify"
    /usr/share/wayland-protocols/staging/ext-idle-notify
  REQUIRED)
add_custom_command(OUTPUT idle-client-protocol.h idle-protocol.c
  COMMAND ${WAYLAND_SCANNER} client-header ${IDLE_PROTOCOL} idle-client-protocol.h
  COMMAND ${WAYLAND_SCANNER} private-code ${IDLE_PROTOCOL} idle-protocol.c
  DEPENDS ${IDLE_PROTOCOL} VERBATIM)
target_sources(omaroom PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/idle-protocol.c videoidle.h)
target_include_directories(omaroom PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(omaroom PRIVATE PkgConfig::WAYLAND_CLIENT)

qt_add_qml_module(omaroom
  URI Omaroom
  VERSION 1.0
  QML_FILES
    ShareSheet.qml
    Main.qml
    AdaptiveBar.qml
    BarLayout.js
    GalleryLayout.js
    AudioLevelMeter.qml
    ControlButton.qml
    FrameTile.qml
    RoleTag.qml
    DeviceRow.qml
    DeviceList.qml
    SelfView.qml
)

qt_add_shaders(omaroom "omaroom-shaders"
  BATCHABLE
  PREFIX "/shaders"
  BASE "${CMAKE_CURRENT_SOURCE_DIR}/shaders"
  FILES
    shaders/i420.vert
    shaders/i420.frag
)

qt_add_resources(omaroom "omaroom-icons"
  PREFIX "/icons"
  BASE "${CMAKE_CURRENT_SOURCE_DIR}/assets"
  FILES assets/omaroom.svg
)

target_include_directories(omaroom PRIVATE "${ZC_CONTRACT_INCLUDE_DIR}")
target_link_libraries(omaroom PRIVATE
  Qt6::GuiPrivate
  zc_core
  omaroom_theme
  omaroom_ai
  omaroom_eventlog
  Qt6::Quick
  Qt6::Qml
  Qt6::ShaderTools Qt6::Network Qt6::DBus
)

qt_add_executable(omaroom-theme-test tests/theme_test.cpp)
target_link_libraries(omaroom-theme-test PRIVATE omaroom_theme Qt6::Test)
target_compile_definitions(omaroom-theme-test PRIVATE
  OMAROOM_THEME_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
add_test(NAME ui-theme COMMAND omaroom-theme-test)
set_tests_properties(ui-theme PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

qt_add_executable(omaroom-ai-status-test tests/ai_status_test.cpp)
target_link_libraries(omaroom-ai-status-test PRIVATE omaroom_ai Qt6::Test)
add_test(NAME ui-ai-status COMMAND omaroom-ai-status-test)
set_tests_properties(ui-ai-status PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

qt_add_executable(omaroom-eventlog-test tests/eventlog_test.cpp)
target_link_libraries(omaroom-eventlog-test PRIVATE omaroom_eventlog Qt6::Test)
add_test(NAME ui-eventlog COMMAND omaroom-eventlog-test)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  foreach(target IN ITEMS omaroom omaroom_theme omaroom-theme-test omaroom_ai omaroom-ai-status-test omaroom_eventlog omaroom-eventlog-test)
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
  endforeach()
endif()

install(TARGETS omaroom RUNTIME DESTINATION bin)
install(FILES omaroom.desktop DESTINATION share/applications)

# App icon: Icon=omaroom in the desktop entry resolves through hicolor.
# The PNGs are rendered from omaroom.svg by assets/render-icons.sh.
install(FILES assets/omaroom.svg assets/omaroom-symbolic.svg
  DESTINATION share/icons/hicolor/scalable/apps)
foreach(size IN ITEMS 16 32 48 64 128 256 512)
  install(FILES assets/icons/hicolor/${size}x${size}/apps/omaroom.png
    DESTINATION share/icons/hicolor/${size}x${size}/apps)
endforeach()

qt_add_executable(omaroom-controller-test
  tests/controller_test.cpp appcontroller.cpp appcontroller.h roampresence.cpp roampresence.h stayawake.cpp stayawake.h framehub.cpp framehub.h)
target_link_libraries(omaroom-controller-test PRIVATE
  zc_core omaroom_ai omaroom_eventlog Qt6::Quick Qt6::Test)
add_test(NAME ui-controller COMMAND omaroom-controller-test)
set_tests_properties(ui-controller PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_NO_GLIB=1;DISPLAY=")
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(omaroom-controller-test PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
endif()

qt_add_executable(omaroom-keys-test
  tests/keys_test.cpp appcontroller.cpp appcontroller.h roampresence.cpp roampresence.h stayawake.cpp stayawake.h framehub.cpp framehub.h
  yuvvideoitem.cpp yuvvideoitem.h)
target_link_libraries(omaroom-keys-test PRIVATE
  zc_core omaroom_ai omaroom_eventlog omaroom_theme Qt6::Quick Qt6::Qml Qt6::Test)
target_compile_definitions(omaroom-keys-test PRIVATE OMAROOM_UI_SOURCE="${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME ui-keys COMMAND omaroom-keys-test)
set_tests_properties(ui-keys PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_NO_GLIB=1;DISPLAY=;QT_QUICK_BACKEND=software;QT_LOGGING_RULES=*.warning=true;QT_IM_MODULE=compose")
# The share sheet's keyboard flow under the gtk3 platform theme that Omarchy
# sets for Qt apps (Return presses focused buttons there). gtk3 needs a
# display connection, so this skips (77) without a Wayland session.
add_test(NAME ui-keys-gtk3 COMMAND sh -c "[ -n \"$WAYLAND_DISPLAY\" ] && [ -S \"$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY\" ] || exit 77; exec \"$0\" shareKeysAndPickerCancel" $<TARGET_FILE:omaroom-keys-test>)
set_tests_properties(ui-keys-gtk3 PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=gtk3;QT_NO_GLIB=1;DISPLAY=;QT_QUICK_BACKEND=software;QT_LOGGING_RULES=*.warning=true;QT_IM_MODULE=compose")
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(omaroom-keys-test PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
endif()
qt_add_resources(omaroom-keys-test "omaroom-test-qml"
  PREFIX "/qt/qml/Omaroom" FILES ShareSheet.qml Main.qml AdaptiveBar.qml BarLayout.js GalleryLayout.js AudioLevelMeter.qml FrameTile.qml ControlButton.qml RoleTag.qml DeviceRow.qml DeviceList.qml SelfView.qml)

qt_add_executable(omaroom-video-fit-test tests/video_fit_test.cpp)
target_include_directories(omaroom-video-fit-test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(omaroom-video-fit-test PRIVATE Qt6::Core Qt6::Test)
add_test(NAME ui-video-fit COMMAND omaroom-video-fit-test)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(omaroom-video-fit-test PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
endif()

qt_add_library(omaroom_meetings STATIC meetingcache.cpp meetingcache.h meetinglist.cpp meetinglist.h meetinglink.cpp meetinglink.h)
target_include_directories(omaroom_meetings PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(omaroom_meetings PUBLIC Qt6::Core)
foreach(target IN ITEMS omaroom omaroom-controller-test omaroom-keys-test)
  target_link_libraries(${target} PRIVATE omaroom_meetings)
endforeach()

# Audio device names, filtering and hotplug notices (pure; tested without QML).
qt_add_library(omaroom_audiodevices STATIC audiodevices.cpp audiodevices.h)
target_include_directories(omaroom_audiodevices PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}" "${ZC_CONTRACT_INCLUDE_DIR}")
target_link_libraries(omaroom_audiodevices PUBLIC Qt6::Core)
foreach(target IN ITEMS omaroom omaroom-controller-test omaroom-keys-test)
  target_link_libraries(${target} PRIVATE omaroom_audiodevices)
endforeach()
qt_add_executable(omaroom-audiodevices-test tests/audiodevices_test.cpp)
target_link_libraries(omaroom-audiodevices-test PRIVATE omaroom_audiodevices Qt6::Test)
add_test(NAME ui-audiodevices COMMAND omaroom-audiodevices-test)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  foreach(target IN ITEMS omaroom_audiodevices omaroom-audiodevices-test)
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
  endforeach()
endif()
qt_add_executable(omaroom-meetings-test tests/meetinglist_test.cpp)
target_link_libraries(omaroom-meetings-test PRIVATE omaroom_meetings Qt6::Test)
add_test(NAME ui-meetings COMMAND omaroom-meetings-test)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  foreach(target IN ITEMS omaroom_meetings omaroom-meetings-test)
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
  endforeach()
endif()

qt_add_executable(omaroom-meetinglink-test tests/meetinglink_test.cpp)
target_link_libraries(omaroom-meetinglink-test PRIVATE omaroom_meetings Qt6::Test)
add_test(NAME ui-meetinglink COMMAND omaroom-meetinglink-test)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(omaroom-meetinglink-test PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
endif()

qt_add_executable(omaroom-bar-layout-test tests/bar_layout_test.cpp)
target_link_libraries(omaroom-bar-layout-test PRIVATE Qt6::Qml Qt6::Test)
target_compile_definitions(omaroom-bar-layout-test PRIVATE OMAROOM_UI_SOURCE="${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME ui-bar-layout COMMAND omaroom-bar-layout-test)

if(ZC_HAVE_ZOOM_SDK)
  target_sources(omaroom-keys-test PRIVATE "${CMAKE_SOURCE_DIR}/core/tests/sdk_auth_stub.cpp")
  target_include_directories(omaroom-keys-test SYSTEM PRIVATE "${ZC_SDK_DIR}/h")
  target_compile_definitions(omaroom-keys-test PRIVATE OMAROOM_TEST_REAL_SDK=1)
  target_link_options(omaroom-keys-test PRIVATE
    "LINKER:--wrap,CreateAuthService" "LINKER:--wrap,DestroyAuthService")
endif()

qt_add_executable(omaroom-roam-presence-test tests/roampresence_test.cpp roampresence.cpp roampresence.h)
target_link_libraries(omaroom-roam-presence-test PRIVATE Qt6::Core Qt6::Test)
target_include_directories(omaroom-roam-presence-test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME ui-roam-presence COMMAND omaroom-roam-presence-test)
set_tests_properties(ui-roam-presence PROPERTIES ENVIRONMENT "DISPLAY=")

qt_add_executable(omaroom-stay-awake-test tests/stayawake_test.cpp stayawake.cpp stayawake.h)
target_link_libraries(omaroom-stay-awake-test PRIVATE Qt6::Core Qt6::Test)
target_include_directories(omaroom-stay-awake-test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME ui-stay-awake COMMAND omaroom-stay-awake-test)

qt_add_executable(omaroom-crash-test tests/crash_test.cpp)
target_link_libraries(omaroom-crash-test PRIVATE omaroom_eventlog)
add_test(NAME ui-crash-safety COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/tests/crash_test.py" $<TARGET_FILE:omaroom-crash-test>)
set_tests_properties(ui-crash-safety PROPERTIES TIMEOUT 10)

foreach(target IN ITEMS omaroom omaroom-controller-test omaroom-keys-test)
  target_sources(${target} PRIVATE startup.cpp startup.h)
endforeach()
add_test(NAME ui-ttm-startup COMMAND python3 "${CMAKE_SOURCE_DIR}/tools/time_to_meeting_startup_test.py" $<TARGET_FILE:omaroom>)
set_tests_properties(ui-ttm-startup PROPERTIES TIMEOUT 25)

# Test the production activity wiring (including Qt signals and debounce timer).
foreach(target IN ITEMS omaroom-controller-test omaroom-keys-test)
  target_sources(${target} PRIVATE windowactivity.cpp windowactivity.h
    ${CMAKE_CURRENT_BINARY_DIR}/idle-protocol.c)
  target_include_directories(${target} PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
  target_link_libraries(${target} PRIVATE PkgConfig::WAYLAND_CLIENT Qt6::DBus)
endforeach()

add_executable(omaroom-playout-clock-test tests/playout_clock_test.cpp)
target_include_directories(omaroom-playout-clock-test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(omaroom-playout-clock-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
add_test(NAME ui-playout-clock COMMAND omaroom-playout-clock-test)

add_executable(omaroom-playout-test tests/playout_test.cpp framehub.cpp)
target_include_directories(omaroom-playout-test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(omaroom-playout-test PRIVATE zc_core Qt6::Core)
target_compile_options(omaroom-playout-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
add_test(NAME ui-playout COMMAND omaroom-playout-test)

qt_add_executable(omaroom-chatlinkifier-test tests/chatlinkifier_test.cpp)
target_include_directories(omaroom-chatlinkifier-test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(omaroom-chatlinkifier-test PRIVATE Qt6::Core Qt6::Test)
add_test(NAME ui-chatlinkifier COMMAND omaroom-chatlinkifier-test)

add_test(NAME ui-graphics-startup COMMAND python3 "${CMAKE_SOURCE_DIR}/tools/graphics_startup_test.py" $<TARGET_FILE:omaroom>)
set_tests_properties(ui-graphics-startup PROPERTIES TIMEOUT 110 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)

qt_add_executable(omaroom-gallery-layout-test tests/gallery_layout_test.cpp)
target_link_libraries(omaroom-gallery-layout-test PRIVATE zc_core Qt6::Qml Qt6::Test)
target_compile_definitions(omaroom-gallery-layout-test PRIVATE OMAROOM_UI_SOURCE="${CMAKE_CURRENT_SOURCE_DIR}")
target_include_directories(omaroom-gallery-layout-test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME ui-gallery-layout COMMAND omaroom-gallery-layout-test)
