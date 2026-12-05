# Opt-in R8 rendering for builds whose ui/CMakeLists.txt cannot be changed.
# cmake -S . -B build/perf -DCMAKE_PROJECT_INCLUDE=/absolute/path/ui/perf-rhi.cmake
# QRhi requires headers matching the installed Qt build.
include_guard(GLOBAL)
if(NOT DEFINED ZC_BUILD_UI OR ZC_BUILD_UI)
  find_package(Qt6 6.11 REQUIRED COMPONENTS GuiPrivate)
  function(omaroom_enable_rhi_planes)
    foreach(target IN ITEMS omaroom omaroom-keys-test)
      if(TARGET ${target})
        target_link_libraries(${target} PRIVATE Qt6::GuiPrivate)
        target_compile_definitions(${target} PRIVATE OMAROOM_RHI_PLANES=1)
      endif()
    endforeach()
  endfunction()
  cmake_language(DEFER CALL omaroom_enable_rhi_planes)
endif()
