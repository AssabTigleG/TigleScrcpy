cmake_minimum_required(VERSION 3.20)
project(TigleScrcpy LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(TigleScrcpy WIN32
    src/main.cpp
    src/adb.cpp
    src/decoder.cpp
    src/protocol.cpp
    src/watch.cpp
    src/crt_stubs.cpp
    src/resource.rc
)

target_compile_definitions(TigleScrcpy PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN)
target_compile_options(TigleScrcpy PRIVATE /O1 /Oi /GS- /Gs65536 /GR- /Gy /W4 /permissive- /utf-8)
set_source_files_properties(src/crt_stubs.cpp PROPERTIES COMPILE_FLAGS "/O1 /GS- /GL-")

target_link_options(TigleScrcpy PRIVATE
    /SUBSYSTEM:WINDOWS
    /NODEFAULTLIB
    /ENTRY:wWinMainCRTStartup
    /OPT:REF
    /OPT:ICF
)

target_link_libraries(TigleScrcpy PRIVATE
    kernel32 user32 gdi32 shell32 ws2_32 d3d11 dxgi mfplat ole32 advapi32 dwmapi comctl32 winmm
)

set_target_properties(TigleScrcpy PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_SOURCE_DIR}/bin"
)
