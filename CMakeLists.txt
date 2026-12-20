cmake_minimum_required(VERSION 3.20)
project(RtssDesktopOsd LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

add_executable(RtssDesktopOsd WIN32
  src/main.cpp
  src/App.cpp
  src/Common.cpp
  src/OsdDocument.cpp
  src/OsdRenderer.cpp
  src/RtssReader.cpp
  src/Settings.cpp
  res/app.rc
)
set_target_properties(RtssDesktopOsd PROPERTIES OUTPUT_NAME RTSSDesktopOSD)
target_compile_definitions(RtssDesktopOsd PRIVATE
  UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(RtssDesktopOsd PRIVATE d2d1 dwrite user32 gdi32 shell32 comdlg32 advapi32 ole32)

if(MINGW)
  target_compile_options(RtssDesktopOsd PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
  # Static runtime: a single self-contained exe with no MinGW DLLs.
  target_link_options(RtssDesktopOsd PRIVATE -municode -static $<$<CONFIG:Release>:-s>)
elseif(MSVC)
  target_compile_options(RtssDesktopOsd PRIVATE /W4 /utf-8)
  target_link_options(RtssDesktopOsd PRIVATE /MANIFEST:NO)  # the .rc embeds our manifest
  set_property(TARGET RtssDesktopOsd PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
