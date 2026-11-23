cmake_minimum_required(VERSION 3.28 FATAL_ERROR)

project(carton
    VERSION     0.1.0
    LANGUAGES   C CXX
)

if(APPLE AND CMAKE_VERSION VERSION_LESS 3.31)
    message(FATAL_ERROR "macOS builds require CMake 3.31 or newer (found ${CMAKE_VERSION})")
endif()

option(CARTON_BUILD_TESTS  "Build tests" OFF)
option(CARTON_REQUIREMENTS "Only populate requirements" OFF)
option(CARTON_GITHUB_ACTION "Only populate requirements" OFF)

if (CARTON_REQUIREMENTS)
    message(STATUS "Setting up requirements...")
else()
    message(STATUS "CARTON_BUILD_TESTS  : ${CARTON_BUILD_TESTS}")
endif()

if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    add_compile_options("-fmodules-reduced-bmi")
    if (APPLE AND CARTON_GITHUB_ACTION)
        add_compile_options("--config-system-dir=/opt/homebrew/etc/clang")
    endif()
endif()

include(cmake/CPM.cmake)

CPMAddPackage(
    NAME            fmt
    GIT_REPOSITORY  "https://github.com/fmtlib/fmt"
    GIT_TAG         12.1.0
    OPTIONS         "FMT_MODULE ON"
)
target_compile_definitions(fmt PRIVATE FMT_ATTACH_TO_GLOBAL_MODULE=1)

CPMAddPackage(
    NAME            spdlog
    GIT_REPOSITORY  "https://github.com/gabime/spdlog"
    GIT_TAG         v1.15.3
    OPTIONS         "SPDLOG_FMT_EXTERNAL ON"
)

CPMAddPackage(
    NAME            yyjson
    GIT_REPOSITORY  "https://github.com/ibireme/yyjson"
    GIT_TAG         0.12.0
    OPTIONS         "YYJSON_INSTALL OFF"
)

CPMAddPackage(
    NAME            toml11
    GIT_REPOSITORY  "https://github.com/ToruNiina/toml11"
    GIT_TAG         v4.4.0
    OPTIONS         "TOML11_INSTALL OFF" "TOML11_PRECOMPILE ON"
)
target_compile_options(toml11 PUBLIC "-Wno-deprecated-literal-operator")

CPMAddPackage(
    NAME            magic_enum
    GIT_REPOSITORY  "https://github.com/Neargye/magic_enum"
    GIT_TAG         v0.9.7
)

CPMAddPackage(
    NAME            CLI11
    GIT_REPOSITORY  "https://github.com/CLIUtils/CLI11"
    GIT_TAG         v2.6.1
    OPTIONS         "CLI11_PRECOMPILED ON"
)

CPMAddPackage(
    NAME            xxhash
    GIT_REPOSITORY  "https://github.com/Cyan4973/xxHash"
    GIT_TAG         v0.8.3
    DOWNLOAD_ONLY   YES
)
add_library(xxhash STATIC ${xxhash_SOURCE_DIR}/xxhash.c)
target_include_directories(xxhash PUBLIC ${xxhash_SOURCE_DIR})

CPMAddPackage(
    NAME            reproc
    GIT_REPOSITORY  "https://github.com/daandemeyer/reproc"
    GIT_TAG         v14.2.7
    OPTIONS         "REPROC++ ON" "REPROC_INSTALL OFF" "REPROC_INSTALL_PKGCONFIG OFF"
)

CPMAddPackage(
    NAME            dotenv
    GIT_REPOSITORY  "https://github.com/laserpants/dotenv-cpp"
    GIT_TAG         9275210
    DOWNLOAD_ONLY   YES
)
add_library(dotenv INTERFACE)
target_include_directories(dotenv INTERFACE ${dotenv_SOURCE_DIR}/include)

CPMAddPackage(
    NAME            cpx
    GIT_REPOSITORY  "https://github.com/aufam/cpx"
    GIT_TAG         v0.1.0
    OPTIONS         "CPX_MODULES ON"
)

if (CARTON_BUILD_TESTS)
    CPMAddPackage(
        NAME            googletest
        GIT_REPOSITORY  "https://github.com/google/googletest"
        GIT_TAG         v1.15.2
        OPTIONS         "INSTALL_GTEST OFF"
    )
    target_compile_options(gtest_main PUBLIC -Wno-character-conversion)
endif()

# only setup the exeternal libraries
if (CARTON_REQUIREMENTS)
    return()
endif()


file(GLOB_RECURSE MODULE_FILES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cppm"
)

file(GLOB_RECURSE MODULE_IMPL_FILES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
)

list(FILTER MODULE_IMPL_FILES EXCLUDE REGEX
    "^${CMAKE_CURRENT_SOURCE_DIR}/src/(main\\.cpp|build/build\\.cpp)$"
)

# lib target
add_library(carton)
target_sources(carton PUBLIC
    FILE_SET cxx_modules TYPE CXX_MODULES FILES
        ${MODULE_FILES}
    PRIVATE
        ${MODULE_IMPL_FILES}
)

# git
find_package(Git QUIET)

if(GIT_FOUND)
    execute_process(
        COMMAND ${GIT_EXECUTABLE} rev-parse --short HEAD
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        OUTPUT_VARIABLE CARTON_COMMIT
        OUTPUT_STRIP_TRAILING_WHITESPACE
    )
    execute_process(
        COMMAND ${GIT_EXECUTABLE} show -s --format=%cd --date=format:%Y-%m-%d HEAD
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        OUTPUT_VARIABLE CARTON_COMMIT_DATE
        OUTPUT_STRIP_TRAILING_WHITESPACE
    )
else()
    message(WARNING "Git executable not found. CARTON_COMMIT and CARTON_COMMIT_DATE will be empty.")
    set(GIT_COMMIT_SHORT "")
    set(GIT_COMMIT_DATE "")
endif()

# build info target
add_library(carton_build src/build/build.cpp)
target_compile_options(carton_build PRIVATE -DCARTON_VERSION="${PROJECT_VERSION}" -DCARTON_COMMIT="${CARTON_COMMIT}" -DCARTON_COMMIT_DATE="${CARTON_COMMIT_DATE}")

# exe target
add_executable(carton_exe src/main.cpp)
set_target_properties(carton_exe PROPERTIES OUTPUT_NAME "carton")

# private target
add_library(carton_private INTERFACE)


target_link_libraries(carton PRIVATE
    carton_private
    carton_build
)

target_link_libraries(carton_exe PRIVATE
    carton
    carton_private
)

target_link_libraries(carton_private INTERFACE
    cpx_mod
    fmt
    spdlog
    yyjson
    toml11::toml11
    magic_enum
    CLI11
    xxhash
    reproc++
    dotenv
)

target_compile_options(carton_private INTERFACE
    -Wall
    -Wextra
    -fmacro-prefix-map=${CMAKE_CURRENT_SOURCE_DIR}=carton
    $<$<COMPILE_LANGUAGE:CXX>:-Wno-redundant-move>
    $<$<CONFIG:Debug>:-fsanitize=address,undefined>
)

target_link_options(carton_private INTERFACE
    $<$<CONFIG:Debug>:-fsanitize=address,undefined>
    $<$<AND:$<CONFIG:Release>,$<PLATFORM_ID:Linux>>:-static>
)

if (CARTON_BUILD_TESTS)
    file(GLOB_RECURSE TESTS_SOURCES tests/*)
    add_executable(carton_test ${TESTS_SOURCES})

    target_link_libraries(carton_test PRIVATE
        gtest_main
        carton
        carton_private
    )
endif()
