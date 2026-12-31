cmake_minimum_required(VERSION 3.20)
project(TempMountain LANGUAGES CXX)

set(MTN_VERSION "1.0.0" CACHE STRING "Version, major.minor.patch")
string(REPLACE "." "," MTN_VERSION_COMMA "${MTN_VERSION}")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

if(MSVC)
  add_compile_options(/W4 /utf-8 /permissive- /EHsc /Zc:__cplusplus)
else()
  add_compile_options(-Wall -Wextra)
  if(WIN32)
    add_link_options(-static)
  endif()
endif()

enable_testing()
add_executable(core_test tests/core_test.cpp src/core.cpp)
target_include_directories(core_test PRIVATE src)
add_test(NAME core COMMAND core_test)
add_executable(cpu_test tests/cpu_test.cpp)
target_include_directories(cpu_test PRIVATE src)
add_test(NAME cpu_math COMMAND cpu_test)

if(WIN32)
  enable_language(RC)
  configure_file(src/version.h.in generated/version.h @ONLY)
  # The resource script stays next to the files it names.
  configure_file(src/app.rc.in "${CMAKE_CURRENT_SOURCE_DIR}/src/app.generated.rc" @ONLY)
  add_executable(TempMountain WIN32
    src/app.cpp src/core.cpp src/dark.cpp src/painter.cpp src/sampler.cpp src/settings.cpp
    src/sensors.cpp src/sensors_cpu.cpp src/sensors_gpu.cpp
    src/app.generated.rc)
  target_include_directories(TempMountain PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}/generated")
  target_compile_definitions(TempMountain PRIVATE
    UNICODE _UNICODE NOMINMAX _CRT_SECURE_NO_WARNINGS _WIN32_WINNT=0x0A00 WINVER=0x0A00 NTDDI_VERSION=0x0A000006)
  target_link_libraries(TempMountain PRIVATE
    user32 gdi32 gdiplus comctl32 comdlg32 shell32 ole32 advapi32 uxtheme dwmapi pdh uuid)
  if(MSVC)
    target_compile_options(TempMountain PRIVATE $<$<CONFIG:Release>:/O2 /GL /Gy /Gw> /guard:cf)
    target_link_options(TempMountain PRIVATE /MANIFEST:NO /guard:cf $<$<CONFIG:Release>:/LTCG /OPT:REF /OPT:ICF>)
  else()
    target_compile_options(TempMountain PRIVATE -O2 -ffunction-sections -fdata-sections)
    target_link_options(TempMountain PRIVATE -municode -static -s -Wl,--gc-sections)
  endif()
endif()
