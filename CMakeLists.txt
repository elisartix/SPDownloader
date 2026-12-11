cmake_minimum_required(VERSION 3.20)
project(SPDownloader LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
  add_compile_options(/utf-8 /W3 /EHsc /MP)
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS UNICODE _UNICODE NOMINMAX)
endif()

add_library(spdl_core STATIC
  src/util.cpp
  src/json.cpp
  src/crypto.cpp
  src/http.cpp
  src/lys.cpp
  src/manifest.cpp
  src/downloader.cpp
)

target_include_directories(spdl_core PUBLIC src)
target_link_libraries(spdl_core PUBLIC winhttp bcrypt ole32 shell32)

add_library(spdl_terminal OBJECT src/main.cpp src/tui.cpp src/tui_catalog.cpp src/tui_console.cpp)
target_link_libraries(spdl_terminal PRIVATE spdl_core)

foreach(app SPDownloader SPDownloader-cli)
  add_executable(${app} $<TARGET_OBJECTS:spdl_terminal>)
  target_link_libraries(${app} PRIVATE spdl_core user32)
endforeach()

if(MSVC)
  target_compile_options(spdl_terminal PRIVATE /W4)
  target_compile_options(spdl_core PRIVATE /W4)
endif()
