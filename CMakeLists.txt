cmake_minimum_required(VERSION 3.24)
project(Hearthshop VERSION 0.35.57 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ---- CommonLibSSE-NG (git submodule, the same commit as Hearthcooking): one DLL for SE 1.5.97, AE 1.6.x and 1.7.x
set(ENABLE_SKYRIM_SE ON CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_AE ON CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_VR OFF CACHE BOOL "" FORCE)
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory(extern/CommonLibSSE-NG EXCLUDE_FROM_ALL)
include(extern/CommonLibSSE-NG/cmake/CommonLibSSE.cmake)

find_package(imgui CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)

add_commonlibsse_plugin(${PROJECT_NAME}
    AUTHOR "evodube"
    USE_ADDRESS_LIBRARY
    SOURCES src/plugin/main.cpp src/plugin/Config.cpp src/plugin/World.cpp src/plugin/Shops.cpp src/plugin/Display.cpp
            src/plugin/Placement.cpp src/plugin/Customers.cpp src/plugin/Ledger.cpp src/plugin/Menu.cpp src/plugin/Overlay.cpp
            src/plugin/Theme.cpp src/plugin/Terrain.cpp src/plugin/Staff.cpp src/plugin/Workshop.cpp src/plugin/Icons.cpp src/plugin/Goods.cpp src/plugin/Lang.cpp src/plugin/WebUi.cpp src/plugin/Pictures.cpp src/plugin/Flyers.cpp src/plugin/Chatter.cpp src/plugin/Talk.cpp src/plugin/Bard.cpp src/plugin/Cook.cpp src/plugin/Materials.cpp src/plugin/Hub.cpp src/plugin/GameCursor.cpp
            src/sim/Economy.cpp src/sim/WalkGrid.cpp src/sim/NavCut.cpp src/sim/NavFill.cpp)

# (after add_commonlibsse_plugin: FindZLIB's regexes leave CMAKE_MATCH_* behind, which CommonLib's version parsing
# would read as the plugin version's fourth number) - zlib: the game's cursor read from its SWF (GameCursor.cpp)
find_package(ZLIB REQUIRED)

target_include_directories(${PROJECT_NAME} PRIVATE src/plugin src extern/SKSEMenuFramework extern/hearthhub)
target_precompile_headers(${PROJECT_NAME} PRIVATE src/plugin/PCH.h)
target_compile_definitions(${PROJECT_NAME} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(${PROJECT_NAME} PRIVATE imgui::imgui nlohmann_json::nlohmann_json d3d11 dxgi ole32 d3dcompiler windowscodecs ZLIB::ZLIB)

if (MSVC)
    target_compile_options(${PROJECT_NAME} PRIVATE /utf-8 /permissive- /Zc:preprocessor)
    target_link_options(${PROJECT_NAME} PRIVATE "$<$<CONFIG:Release>:/DEBUG:FULL;/OPT:REF;/OPT:ICF>")
    # the economy and the walk grid are plain C++ with no PCH of their own (they're tested without the game)
    set_source_files_properties(src/sim/Economy.cpp src/sim/WalkGrid.cpp src/sim/NavCut.cpp src/sim/NavFill.cpp PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
endif()
