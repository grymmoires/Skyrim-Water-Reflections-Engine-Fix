if(NOT DEFINED DEST_DIR)
  message(FATAL_ERROR "DEST_DIR is required")
endif()

if(NOT DEFINED RUNTIME_DLLS OR RUNTIME_DLLS STREQUAL "")
  return()
endif()

file(MAKE_DIRECTORY "${DEST_DIR}")

foreach(runtime_dll IN LISTS RUNTIME_DLLS)
  if(runtime_dll STREQUAL "")
    continue()
  endif()

  if(NOT EXISTS "${runtime_dll}")
    message(FATAL_ERROR "Runtime DLL does not exist: ${runtime_dll}")
  endif()

  get_filename_component(runtime_dll_name "${runtime_dll}" NAME)
  file(COPY_FILE "${runtime_dll}" "${DEST_DIR}/${runtime_dll_name}" ONLY_IF_DIFFERENT)
endforeach()
