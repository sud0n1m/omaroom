add_executable(zc-spike spike_join.cpp)
target_link_libraries(zc-spike PRIVATE zc_core)
include("${CMAKE_CURRENT_SOURCE_DIR}/logging.cmake")
zc_log_metadata(zc-spike)

target_include_directories(zc-spike PRIVATE "${CMAKE_SOURCE_DIR}/core/src")
target_compile_options(zc-spike PRIVATE -Wall -Wextra)
# Portal + PipeWire capture only: no SDK, no meeting. Interactive, so no CTest.
add_executable(zc-spike-share spike_share.cpp)
target_include_directories(zc-spike-share PRIVATE "${CMAKE_SOURCE_DIR}/core/src")
target_link_libraries(zc-spike-share PRIVATE zc_core)
target_compile_options(zc-spike-share PRIVATE -Wall -Wextra)
enable_testing()
add_test(NAME spike-fake COMMAND zc-spike --fake --enable-ai --seconds 6)
set_tests_properties(spike-fake PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 20)

# Auth-only is never a network CTest: validate unsafe combinations before loading credentials.
add_test(NAME spike-auth-only-rejects-meeting COMMAND zc-spike --auth-only --meeting 123456789)
set_tests_properties(spike-auth-only-rejects-meeting PROPERTIES WILL_FAIL TRUE)
add_test(NAME spike-oauth-rejects-meeting COMMAND zc-spike --zak-login --meeting 123456789)
add_test(NAME spike-owned-rejects-join COMMAND zc-spike --owned 123456789 --meeting 123456789)
add_test(NAME spike-audio-rejects-join COMMAND zc-spike --audio-only --meeting 123456789)
set_tests_properties(spike-oauth-rejects-meeting spike-owned-rejects-join spike-audio-rejects-join PROPERTIES WILL_FAIL TRUE)
add_test(NAME spike-fake-request-video COMMAND zc-spike --fake --request-video --seconds 1)
set_tests_properties(spike-fake-request-video PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 15 RUN_SERIAL TRUE)
set_tests_properties(spike-fake PROPERTIES RUN_SERIAL TRUE)
add_test(NAME spike-fake-host COMMAND zc-spike --fake --host --meeting 123456789 --seconds 1)
set_tests_properties(spike-fake-host PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 15 RUN_SERIAL TRUE)
add_test(NAME spike-host-rejects-zak COMMAND zc-spike --fake --host --meeting 123456789 --zak token)
add_test(NAME spike-host-rejects-auth-only COMMAND zc-spike --auth-only --host)
set_tests_properties(spike-host-rejects-zak spike-host-rejects-auth-only PROPERTIES WILL_FAIL TRUE)
add_test(NAME spike-fake-virtual-camera COMMAND zc-spike --fake --virtual-camera --seconds 2)
set_tests_properties(spike-fake-virtual-camera PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 15 RUN_SERIAL TRUE)
# Offline conversion benchmark (timing only; not a CTest).
add_executable(zc-bench-convert bench_convert.cpp)
target_include_directories(zc-bench-convert PRIVATE "${CMAKE_SOURCE_DIR}/core/src")
target_link_libraries(zc-bench-convert PRIVATE zc_core)
target_compile_options(zc-bench-convert PRIVATE -Wall -Wextra)
add_test(NAME spike-fake-share-test COMMAND zc-spike --fake --share-test --seconds 5)
set_tests_properties(spike-fake-share-test PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 20 RUN_SERIAL TRUE)
# The two-process end-to-end roles, offline.
add_test(NAME spike-fake-e2e-host COMMAND zc-spike --fake --host --meeting 123456789 --enable-ai --share-test --admit-all --end-for-all --sdk-data-dir omaroom-a --seconds 7)
add_test(NAME spike-fake-e2e-participant COMMAND zc-spike --fake --meeting 123456789 --name Omaroom-B --virtual-camera --sdk-data-dir omaroom-b --seconds 3)
set_tests_properties(spike-fake-e2e-host spike-fake-e2e-participant PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 25 RUN_SERIAL TRUE)
add_test(NAME spike-rejects-bad-sdk-data-dir COMMAND zc-spike --fake --meeting 123456789 --sdk-data-dir ../escape)
set_tests_properties(spike-rejects-bad-sdk-data-dir PROPERTIES WILL_FAIL TRUE)
# Smart summary status-only (no AI action) and --subscribe-user counter decoding, offline.
add_test(NAME spike-fake-ai-status-only COMMAND zc-spike --fake --ai-status-only --seconds 2)
add_test(NAME spike-fake-subscribe-user COMMAND zc-spike --fake --name Omaroom-B --virtual-camera --subscribe-user Omaroom-B --seconds 3)
set_tests_properties(spike-fake-ai-status-only spike-fake-subscribe-user PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 20 RUN_SERIAL TRUE)
add_test(NAME spike-ai-status-only-rejects-enable COMMAND zc-spike --fake --ai-status-only --enable-ai)
add_test(NAME spike-auth-only-rejects-subscribe-user COMMAND zc-spike --auth-only --subscribe-user 2)
set_tests_properties(spike-ai-status-only-rejects-enable spike-auth-only-rejects-subscribe-user PROPERTIES WILL_FAIL TRUE)
# Full runner, including offline preflight, peer frames, host end and verdict parsing.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_test(NAME spike-fake-e2e-runner
  COMMAND ${CMAKE_COMMAND} -E env "ZC_SPIKE=$<TARGET_FILE:zc-spike>"
  bash "${CMAKE_CURRENT_SOURCE_DIR}/e2e.sh" --fake --meeting 123456789 --seconds 12)
set_tests_properties(spike-fake-e2e-runner PROPERTIES TIMEOUT 40 RUN_SERIAL TRUE)
add_test(NAME spike-e2e-parser COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/e2e_test.py")

# Camera preflight must never join or run OAuth.
add_test(NAME spike-fake-list-cameras COMMAND zc-spike --fake --list-cameras --camera synthetic)
set_tests_properties(spike-fake-list-cameras PROPERTIES PASS_REGULAR_EXPRESSION "SUCCESS.*no meeting joined; no OAuth")
add_test(NAME spike-cameras-rejects-meeting COMMAND zc-spike --list-cameras --meeting 123456789)
add_test(NAME spike-cameras-rejects-oauth COMMAND zc-spike --list-cameras --zak-login)
add_test(NAME spike-fake-camera-rejects-unknown COMMAND zc-spike --fake --list-cameras --camera missing)
set_tests_properties(spike-cameras-rejects-meeting spike-cameras-rejects-oauth spike-fake-camera-rejects-unknown PROPERTIES WILL_FAIL TRUE)
add_test(NAME spike-fake-list-meetings COMMAND zc-spike --fake --list-meetings)
add_test(NAME spike-fake-pmi COMMAND zc-spike --fake --pmi)
add_test(NAME spike-list-rejects-join COMMAND zc-spike --list-meetings --meeting 123)
add_test(NAME spike-pmi-rejects-start COMMAND zc-spike --pmi --start)
add_test(NAME spike-list-rejects-pmi COMMAND zc-spike --list-meetings --pmi)
set_tests_properties(spike-list-rejects-join spike-pmi-rejects-start spike-list-rejects-pmi PROPERTIES WILL_FAIL TRUE)

add_test(NAME spike-list-rejects-cameras COMMAND zc-spike --list-meetings --list-cameras)
add_test(NAME spike-pmi-rejects-camera COMMAND zc-spike --pmi --camera synthetic)
set_tests_properties(spike-list-rejects-cameras spike-pmi-rejects-camera PROPERTIES WILL_FAIL TRUE)

# Exact-size probes are exercised only with the fake client in CTest.
add_test(NAME spike-fake-share-size COMMAND zc-spike --fake --share-test --share-size 1920x1080 --seconds 5)
set_tests_properties(spike-fake-share-size PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 20 RUN_SERIAL TRUE)
foreach(size IN ITEMS 1921x1080 1920x0 1920x1080junk 9000x1080 bad)
  add_test(NAME spike-share-size-rejects-${size} COMMAND zc-spike --fake --share-test --share-size ${size})
  set_tests_properties(spike-share-size-rejects-${size} PROPERTIES WILL_FAIL TRUE)
endforeach()
add_test(NAME spike-share-size-requires-test COMMAND zc-spike --fake --share-size 1920x1080)
set_tests_properties(spike-share-size-requires-test PROPERTIES WILL_FAIL TRUE)

add_test(NAME tools-logreview COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/logreview_test.py")

add_test(NAME spike-meter-rejects-meeting COMMAND zc-spike --mic-meter --meeting 123456789)
add_test(NAME spike-meter-rejects-oauth COMMAND zc-spike --mic-meter --zak-login)
set_tests_properties(spike-meter-rejects-meeting spike-meter-rejects-oauth PROPERTIES WILL_FAIL TRUE)

if(ZC_BUILD_UI)
  find_package(Qt6 REQUIRED COMPONENTS Core)
  add_executable(zc-bench-framehub bench_framehub.cpp ../ui/framehub.cpp)
  target_include_directories(zc-bench-framehub PRIVATE ../ui ../core/include)
  target_link_libraries(zc-bench-framehub PRIVATE Qt6::Core zc_core)
  add_test(NAME perf-framehub-ownership COMMAND zc-bench-framehub)
endif()

add_test(NAME spike-fake-audio-levels COMMAND zc-spike --fake --host --meeting 123456789 --audio-levels --seconds 1)
set_tests_properties(spike-fake-audio-levels PROPERTIES
  WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 15 RUN_SERIAL TRUE
  PASS_REGULAR_EXPRESSION "user=[0-9]+ rms_dbfs=.*source=synthetic")
add_test(NAME spike-audio-levels-requires-host COMMAND zc-spike --fake --audio-levels)
add_test(NAME spike-audio-levels-rejects-auth COMMAND zc-spike --audio-levels --host --auth-only)
add_test(NAME spike-audio-levels-rejects-mic-meter COMMAND zc-spike --audio-levels --host --mic-meter)
set_tests_properties(spike-audio-levels-requires-host spike-audio-levels-rejects-auth spike-audio-levels-rejects-mic-meter PROPERTIES WILL_FAIL TRUE)
add_test(NAME spike-tone-rejects-auth COMMAND zc-spike --fake --auth-only --virtual-mic-tone)
add_test(NAME spike-tone-rejects-clipping COMMAND zc-spike --fake --virtual-mic-tone=440,0)
add_test(NAME spike-tone-rejects-invalid COMMAND zc-spike --fake --virtual-mic-tone=440,-20junk)
set_tests_properties(spike-tone-rejects-auth spike-tone-rejects-clipping spike-tone-rejects-invalid PROPERTIES WILL_FAIL TRUE)
add_test(NAME spike-fake-tone-custom COMMAND zc-spike --fake --host --audio-levels --virtual-mic-tone=1000,-24 --seconds 3)
set_tests_properties(spike-fake-tone-custom PROPERTIES
  WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 15 RUN_SERIAL TRUE
  PASS_REGULAR_EXPRESSION "user=1 rms_dbfs=-2(3[.]99[0-9]*|4([.]0*)?) peak_dbfs=")

add_test(NAME tools-soak-verdict COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/soak_test.py")
option(ZC_ENABLE_SOAK_TEST "Enable the optional 60-second fake UI soak" OFF)
if(ZC_ENABLE_SOAK_TEST AND TARGET omaroom)
  add_test(NAME reliability-soak-60 COMMAND bash "${CMAKE_CURRENT_SOURCE_DIR}/soak.sh"
    --binary $<TARGET_FILE:omaroom> --seconds 60 --output "${CMAKE_CURRENT_BINARY_DIR}/soak/result.json")
  set_tests_properties(reliability-soak-60 PROPERTIES LABELS "soak;optional" TIMEOUT 90 RUN_SERIAL TRUE)
endif()
add_test(NAME spike-fake-tone-lifecycle
  COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tone_lifecycle_test.py" "$<TARGET_FILE:zc-spike>")
set_tests_properties(spike-fake-tone-lifecycle PROPERTIES TIMEOUT 45)
add_test(NAME tools-perfstat COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/perfstat_test.py")

add_test(NAME tools-time-to-meeting COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/time_to_meeting_test.py")

# Capture diagnostics must reject meeting/OAuth options before initialization.
add_test(NAME spike-mic-test-rejects-meeting COMMAND zc-spike --sdk-mic-test --meeting 123456789)
add_test(NAME spike-mic-test-rejects-oauth COMMAND zc-spike --sdk-mic-test --zak-login)
set_tests_properties(spike-mic-test-rejects-meeting spike-mic-test-rejects-oauth PROPERTIES WILL_FAIL TRUE)

add_executable(omaroom-cadence-test cadence_test.cpp)
target_include_directories(omaroom-cadence-test PRIVATE ../ui)
target_compile_options(omaroom-cadence-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
add_test(NAME tools-cadence COMMAND omaroom-cadence-test)
if(TARGET omaroom)
  add_test(NAME tools-video-smoothness-fake COMMAND bash "${CMAKE_CURRENT_SOURCE_DIR}/video_smoothness.sh"
    --fake --binary $<TARGET_FILE:omaroom> --seconds 16)
  # Wall-clock cadence is load-sensitive. Keep this isolated from other CTest
  # jobs; tools/build.sh also excludes concurrent builds across worktrees.
  set_tests_properties(tools-video-smoothness-fake PROPERTIES TIMEOUT 40 RUN_SERIAL TRUE
    ENVIRONMENT "QT_NO_GLIB=1;QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software")
endif()
add_test(NAME tools-video-smoothness-verdict COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/video_smoothness_test.py")

add_executable(omaroom-memory-telemetry-test memory_telemetry_test.cpp)
target_include_directories(omaroom-memory-telemetry-test PRIVATE ../ui)
target_compile_options(omaroom-memory-telemetry-test PRIVATE -UNDEBUG -Wall -Wextra -Werror)
add_test(NAME tools-memory-telemetry COMMAND omaroom-memory-telemetry-test)

add_executable(zc-app-audio-probe app_audio_probe.cpp)
target_include_directories(zc-app-audio-probe PRIVATE ../core/src)
target_link_libraries(zc-app-audio-probe PRIVATE zc_core)
target_compile_options(zc-app-audio-probe PRIVATE -Wall -Wextra)

add_test(NAME spike-fake-share-audio-tone COMMAND zc-spike --fake --meeting 123456789 --share-audio-tone --seconds 5)
add_test(NAME spike-fake-share-audio-app COMMAND zc-spike --fake --meeting 123456789 --share-audio-app Spotify --seconds 5)
add_test(NAME spike-fake-share-audio-delayed COMMAND zc-spike --fake --meeting 123456789 --share-test --share-sound-after 1 --seconds 6)
set_tests_properties(spike-fake-share-audio-tone spike-fake-share-audio-app spike-fake-share-audio-delayed
  PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 15 RUN_SERIAL TRUE)
add_test(NAME spike-share-audio-rejects-standalone COMMAND zc-spike --audio-only --share-audio-tone)
set_tests_properties(spike-share-audio-rejects-standalone PROPERTIES WILL_FAIL TRUE)

add_test(NAME spike-fake-mic-mix-tone COMMAND zc-spike --fake --meeting 123456789 --mic-mix-tone --seconds 5)
add_test(NAME spike-fake-mic-mix-app COMMAND zc-spike --fake --meeting 123456789 --mic-mix-app Spotify --seconds 5)
add_test(NAME spike-fake-computer-audio COMMAND zc-spike --fake --meeting 123456789 --share-computer-audio --seconds 7)
set_tests_properties(spike-fake-mic-mix-tone spike-fake-mic-mix-app spike-fake-computer-audio
  PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 15 RUN_SERIAL TRUE)

add_test(NAME spike-engine-sound-requires-picture COMMAND zc-spike --fake --engine-computer-sound)
set_tests_properties(spike-engine-sound-requires-picture PROPERTIES WILL_FAIL TRUE)
add_test(NAME spike-engine-sound-rejects-custom-audio COMMAND zc-spike --fake --share-test --engine-computer-sound --share-audio-tone)
set_tests_properties(spike-engine-sound-rejects-custom-audio PROPERTIES WILL_FAIL TRUE)
add_test(NAME spike-fake-engine-computer-sound COMMAND zc-spike --fake --share-test --engine-computer-sound --seconds 5)
set_tests_properties(spike-fake-engine-computer-sound PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 20 RUN_SERIAL TRUE)
