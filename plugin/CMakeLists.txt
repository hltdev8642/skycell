cmake_minimum_required(VERSION 3.26)

# ── Project ────────────────────────────────────────────────────────────────────
project(
    SkyCell
    VERSION 1.0.0
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)    # LTO in Release

# ── Output layout ──────────────────────────────────────────────────────────────
# Always drop the DLL into the mod's Data/SKSE/Plugins folder so you can
# directly symlink the build directory into your MO2 mod list.
set(OUTPUT_DIR "${CMAKE_SOURCE_DIR}/../Data/SKSE/Plugins")

# ── Dependencies (via vcpkg) ───────────────────────────────────────────────────
find_package(CommonLibSSE CONFIG REQUIRED)   # CommonLibSSE-NG
find_package(spdlog CONFIG REQUIRED)

# ── Source files ───────────────────────────────────────────────────────────────
set(SOURCES
    src/main.cpp
    src/CellPreloadManager.cpp
    src/Hooks.cpp
    src/PapyrusFunctions.cpp
)

set(HEADERS
    src/PCH.h
    src/CellPreloadManager.h
    src/Hooks.h
    src/PapyrusFunctions.h
)

# ── Target ─────────────────────────────────────────────────────────────────────
add_commonlibsse_plugin(${PROJECT_NAME}
    SOURCES ${SOURCES} ${HEADERS}
    # Tell CommonLibSSE-NG which SKSE versions we support
    MINIMUM_SKSE_VERSION 2.2.3
)

# Use a pre-compiled header to keep build times sane.
target_precompile_headers(${PROJECT_NAME} PRIVATE src/PCH.h)

target_include_directories(${PROJECT_NAME} PRIVATE src)

target_link_libraries(${PROJECT_NAME}
    PRIVATE
        CommonLibSSE::CommonLibSSE
        spdlog::spdlog
)

# ── Compiler options ───────────────────────────────────────────────────────────
target_compile_options(${PROJECT_NAME} PRIVATE
    /W4         # High warning level
    /WX         # Warnings as errors
    /permissive-
    /Zc:preprocessor
    /EHsc
    # Suppress unhelpful MSVC warnings common in SKSE plugin code:
    /wd4100     # unreferenced formal parameter  (CommonLibSSE headers)
    /wd4200     # nonstandard extension: flexible array in struct
)

target_compile_definitions(${PROJECT_NAME} PRIVATE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    UNICODE
    # Pass plugin version info for logging
    SKYCELL_VERSION="${PROJECT_VERSION}"
)

# ── Post-build: copy to mod directory ─────────────────────────────────────────
add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${OUTPUT_DIR}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "$<TARGET_FILE:${PROJECT_NAME}>"
        "${OUTPUT_DIR}/${PROJECT_NAME}.dll"
    COMMENT "Deploying ${PROJECT_NAME}.dll to mod directory"
)

# Also copy the PDB for easier crash-dump debugging.
add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "$<TARGET_PDB_FILE:${PROJECT_NAME}>"
        "${OUTPUT_DIR}/${PROJECT_NAME}.pdb"
    COMMENT "Deploying ${PROJECT_NAME}.pdb"
    VERBATIM
)
