# Shared build metadata for session diagnostics. Reconfigure after changing HEAD.
execute_process(COMMAND git describe --always --tags --dirty
  WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" OUTPUT_VARIABLE ZC_LOG_VERSION
  OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT ZC_LOG_VERSION)
  set(ZC_LOG_VERSION unknown)
endif()
function(zc_log_metadata target)
  target_compile_definitions(${target} PRIVATE ZC_LOG_VERSION="${ZC_LOG_VERSION}")
  if(ZC_HAVE_ZOOM_SDK)
    target_compile_definitions(${target} PRIVATE ZC_LOG_HAS_SDK=1)
    target_include_directories(${target} SYSTEM PRIVATE "${ZC_SDK_DIR}/h")
    target_link_libraries(${target} PRIVATE zc_core)
  endif()
endfunction()
