cmake_minimum_required(VERSION 3.28)

project(
  WaterReflectionsEngineFix
  VERSION 0.9.1
  LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_DEBUG OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(COMMONLIBSSE_NG_DIR
    "${CMAKE_CURRENT_SOURCE_DIR}/../../_deps/CommonLibSSE-NG"
    CACHE PATH
    "Path to CommonLibSSE-NG source checkout")

if(NOT EXISTS "${COMMONLIBSSE_NG_DIR}/CMakeLists.txt")
  message(FATAL_ERROR "COMMONLIBSSE_NG_DIR does not point to a CommonLibSSE-NG checkout: ${COMMONLIBSSE_NG_DIR}")
endif()

if(MSVC)
  cmake_path(
    CONVERT "${CMAKE_CURRENT_SOURCE_DIR}/../.."
    TO_NATIVE_PATH_LIST WREF_PATHMAP_ROOT
    NORMALIZE
  )
  add_compile_options(
    "$<$<COMPILE_LANGUAGE:CXX>:/experimental:deterministic>"
    "$<$<COMPILE_LANGUAGE:CXX>:/pathmap:${WREF_PATHMAP_ROOT}=WREF_BUILD_ROOT>"
  )
endif()

set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_VR OFF CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_SE ON CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_AE ON CACHE BOOL "" FORCE)
set(SKSE_SUPPORT_XBYAK OFF CACHE BOOL "" FORCE)

add_subdirectory("${COMMONLIBSSE_NG_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/CommonLibSSE-NG")
include("${COMMONLIBSSE_NG_DIR}/cmake/CommonLibSSE.cmake")
find_package(minhook CONFIG REQUIRED)

set(SOURCES
  src/main.cpp
)

add_commonlibsse_plugin(
  ${PROJECT_NAME}
  NAME "WaterReflectionsEngineFix"
  AUTHOR "Rynfri"
  VERSION "${PROJECT_VERSION}"
  SOURCES ${SOURCES}
)

target_compile_definitions(
  ${PROJECT_NAME}
  PRIVATE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    UNICODE
    _UNICODE
)

target_include_directories(
  ${PROJECT_NAME}
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

if(TARGET minhook::minhook)
  set(MINHOOK_TARGET minhook::minhook)
elseif(TARGET minhook)
  set(MINHOOK_TARGET minhook)
else()
  message(FATAL_ERROR "minhook package did not provide a known CMake target")
endif()

target_link_libraries(
  ${PROJECT_NAME}
  PRIVATE
    ${MINHOOK_TARGET}
)

target_link_options(
  ${PROJECT_NAME}
  PRIVATE
    "$<$<CONFIG:Release>:/DEBUG:FULL>"
    "$<$<CONFIG:Release>:/PDBALTPATH:%_PDB%>"
)

target_precompile_headers(
  ${PROJECT_NAME}
  PRIVATE
    src/PCH.h
)

set_target_properties(
  ${PROJECT_NAME}
  PROPERTIES
    OUTPUT_NAME "WaterReflectionsEngineFix"
)

add_custom_command(
  TARGET ${PROJECT_NAME}
  POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_SOURCE_DIR}/dist/SKSE/Plugins"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:${PROJECT_NAME}>" "${CMAKE_CURRENT_SOURCE_DIR}/dist/SKSE/Plugins/"
  COMMAND ${CMAKE_COMMAND} "-DRUNTIME_DLLS=$<TARGET_RUNTIME_DLLS:${PROJECT_NAME}>" "-DDEST_DIR=${CMAKE_CURRENT_SOURCE_DIR}/dist/SKSE/Plugins" -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CopyRuntimeDlls.cmake"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/WaterReflectionsEngineFix.ini" "${CMAKE_CURRENT_SOURCE_DIR}/dist/SKSE/Plugins/"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/README.txt" "${CMAKE_CURRENT_SOURCE_DIR}/dist/README - Skyrim Water Reflections Engine Fix.txt"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/LICENSES_AND_CREDITS.txt" "${CMAKE_CURRENT_SOURCE_DIR}/dist/LICENSES_AND_CREDITS.txt"
)
