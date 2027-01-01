cmake_minimum_required(VERSION 3.28)

project(hyperion VERSION 1.3.0 LANGUAGES C CXX)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

include(CTest)
include(FetchContent)
include(Platform)
include(VulkanSDK)
# compile_slang_shaders() is provided by Harmonia (cmake/CompileShaders.cmake),
# loaded when Harmonia is added via FetchContent below.

enable_testing()

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_compile_definitions(VK_NO_PROTOTYPES)

# ============================================================
# AI-first static analysis (clang-tidy / cppcheck / clang-format)
#
# Canonical setup shared by every repo in the pipeline, ported from the
# Hephaestus cpp/ template. Analysis runs only when the generator emits a
# compile database (Ninja/Makefiles) and the compiler is Clang/GNU-
# compatible; otherwise it is skipped and the project configures/builds
# normally. The analysis *targets* are opt-in; in-build analysis is OFF by
# default so the build is never blocked by findings.
#
# Guarded on PROJECT_IS_TOP_LEVEL so the targets are only defined when this
# project is built standalone: several of these repos are consumed via
# FetchContent by downstream pipeline repos, where redefining the targets
# would clash with the consumer's own.
# ============================================================
if(PROJECT_IS_TOP_LEVEL)
    set(PROJECT_REPORTS_DIR ${CMAKE_BINARY_DIR}/reports)
    file(MAKE_DIRECTORY ${PROJECT_REPORTS_DIR})

    set(PROJECT_ANALYSIS_AVAILABLE FALSE)
    if(CMAKE_EXPORT_COMPILE_COMMANDS
       AND (CMAKE_GENERATOR MATCHES "Ninja" OR CMAKE_GENERATOR MATCHES "Makefiles")
       AND (CMAKE_CXX_COMPILER_ID MATCHES "Clang" OR CMAKE_CXX_COMPILER_ID MATCHES "GNU"))
        set(PROJECT_ANALYSIS_AVAILABLE TRUE)
        message(STATUS "AI-first static analysis enabled (${CMAKE_GENERATOR}, ${CMAKE_CXX_COMPILER_ID})")
    else()
        message(STATUS "AI-first static analysis skipped for this toolchain "
            "(${CMAKE_GENERATOR}, ${CMAKE_CXX_COMPILER_ID}); "
            "use Ninja/Makefiles with a Clang- or GNU-compatible compiler to enable it")
    endif()

    file(GENERATE
        OUTPUT ${PROJECT_REPORTS_DIR}/analysis-status.txt
        CONTENT "analysis=$<BOOL:${PROJECT_ANALYSIS_AVAILABLE}>\ngenerator=${CMAKE_GENERATOR}\ncompiler=${CMAKE_CXX_COMPILER_ID}\n"
    )

    option(ENABLE_CLANG_TIDY "Enable clang-tidy static analysis" ON)
    option(ENABLE_CLANG_TIDY_IN_BUILD "Run clang-tidy during compilation" OFF)
    option(ENABLE_CLANG_FORMAT "Enable clang-format targets" ON)
    option(ENABLE_CPPCHECK "Enable cppcheck static analysis target" ON)
    option(ENABLE_CPPCHECK_IN_BUILD "Run cppcheck alongside the compiler" OFF)

    # Sanitizer lane (Clang/GCC only):
    #   cmake -DHYPERION_SANITIZER=address|undefined|thread ...
    set(HYPERION_SANITIZER "" CACHE STRING "Sanitizer: address, undefined, or thread (Clang/GCC only)")
    if(HYPERION_SANITIZER)
        if(MSVC)
            message(FATAL_ERROR "HYPERION_SANITIZER requires Clang/GCC (use a Ninja+clang or WSL configure)")
        endif()
        add_compile_options("-fsanitize=${HYPERION_SANITIZER}" -fno-omit-frame-pointer)
        add_link_options("-fsanitize=${HYPERION_SANITIZER}")
    endif()
    # Coverage lane (Clang/GCC only):
    #   cmake -DHYPERION_COVERAGE=ON -B build/coverage ...   then: python tools/coverage.py
    set(HYPERION_COVERAGE OFF CACHE BOOL "Instrument for source coverage (Clang/GCC only)")
    if(HYPERION_COVERAGE)
        if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
            message(FATAL_ERROR "HYPERION_COVERAGE requires Clang/GCC (use a Ninja+clang or WSL configure)")
        endif()
        if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
            add_compile_options(-fprofile-instr-generate -fcoverage-mapping)
            if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
                # clang-cl + MSVC linker: the profile runtime only links when
                # lld-link drives the link step
                add_link_options(-fprofile-instr-generate -fuse-ld=lld)
            else()
                add_link_options(-fprofile-instr-generate)
            endif()
        else()
            add_compile_options(--coverage)
            add_link_options(--coverage)
        endif()
    endif()


    # All first-party C/C++ sources (clang-format); compiled translation units
    # only (clang-tidy) — headers are analysed transitively via HeaderFilterRegex.
    file(GLOB_RECURSE PROJECT_CXX_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/include/*.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/include/*.hh"
        "${CMAKE_CURRENT_SOURCE_DIR}/include/*.hpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/include/*.hxx"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cc"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cxx"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.hh"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.hxx"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.cc"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.cxx"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.hh"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.hpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.hxx"
    )
    file(GLOB_RECURSE PROJECT_CXX_TUS CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cc"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cxx"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.cc"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.cxx"
    )

    # ----- clang-tidy -----
    if(ENABLE_CLANG_TIDY AND PROJECT_ANALYSIS_AVAILABLE)
        find_program(CLANG_TIDY_EXE NAMES clang-tidy)
        if(CLANG_TIDY_EXE)
            if(ENABLE_CLANG_TIDY_IN_BUILD)
                set(CMAKE_CXX_CLANG_TIDY "${CLANG_TIDY_EXE}")
                message(STATUS "clang-tidy enabled during build: ${CLANG_TIDY_EXE}")
            else()
                message(STATUS "clang-tidy target enabled: ${CLANG_TIDY_EXE}")
            endif()

            set(CLANG_TIDY_REPORT_DIR ${PROJECT_REPORTS_DIR}/clang-tidy)
            file(MAKE_DIRECTORY ${CLANG_TIDY_REPORT_DIR})

            add_custom_target(tidy
                COMMAND ${CLANG_TIDY_EXE}
                    -p ${CMAKE_BINARY_DIR}
                    --export-fixes=${CLANG_TIDY_REPORT_DIR}/fixes.yaml
                    ${PROJECT_CXX_TUS}
                WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                COMMENT "Running clang-tidy; fixes -> ${CLANG_TIDY_REPORT_DIR}/fixes.yaml"
                VERBATIM
            )
        else()
            message(STATUS "clang-tidy not found")
        endif()
    endif()

    # ----- cppcheck -----
    if(ENABLE_CPPCHECK AND PROJECT_ANALYSIS_AVAILABLE)
        list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
        include(cppcheck)
    endif()

    # ----- clang-format -----
    if(ENABLE_CLANG_FORMAT)
        find_program(CLANG_FORMAT_EXE NAMES clang-format)
        if(CLANG_FORMAT_EXE)
            add_custom_target(format
                COMMAND ${CLANG_FORMAT_EXE}
                    -i
                    --style=file
                    ${PROJECT_CXX_SOURCES}
                WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                COMMENT "Formatting source files with clang-format"
                VERBATIM
            )

            add_custom_target(format-check
                COMMAND ${CLANG_FORMAT_EXE}
                    --dry-run
                    --Werror
                    --style=file
                    ${PROJECT_CXX_SOURCES}
                WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                COMMENT "Checking source formatting with clang-format"
                VERBATIM
            )

            message(STATUS "clang-format enabled: ${CLANG_FORMAT_EXE}")
        else()
            message(STATUS "clang-format not found")
        endif()
    endif()

    # ----- Aggregate verification targets -----
    # verify:      build + test (fast default).
    # verify-full: verify + format-check + tidy + cppcheck (opt-in strict).
    add_custom_target(verify
        COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --config $<CONFIG>
        COMMAND ${CMAKE_CTEST_COMMAND} --output-on-failure --build-config $<CONFIG>
        WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
        COMMENT "Fast verification: build + test"
        VERBATIM
    )

    add_custom_target(verify-full
        COMMENT "Full verification: verify + format-check + tidy + cppcheck"
    )
    add_dependencies(verify-full verify)
    if(TARGET format-check)
        add_dependencies(verify-full format-check)
    endif()
    if(TARGET cppcheck)
        add_dependencies(verify-full cppcheck)
    endif()
    if(TARGET tidy)
        add_dependencies(verify-full tidy)
    endif()
endif()

# ── Shared libraries: Aether (file format) + Harmonia (common Vulkan) ─────────
# Consumed via FetchContent, pinned to published release tags.  For local
# development against working copies, override FETCHCONTENT_SOURCE_DIR_AETHER /
# FETCHCONTENT_SOURCE_DIR_HARMONIA.
# Aether is declared first so Harmonia reuses this same declaration (dedup by
# name). Aether and Harmonia are pinned to the family release v1.0.0.
FetchContent_Declare(
    aether
    GIT_REPOSITORY https://github.com/McNopper/Aether.git
    GIT_TAG v1.3.0-pre-alpha
)
FetchContent_Declare(
    harmonia
    GIT_REPOSITORY https://github.com/McNopper/Harmonia.git
    GIT_TAG v1.3.0-pre-alpha
)

FetchContent_MakeAvailable(aether harmonia)

set(HYPERION_SHADER_OUTPUT_DIR "${CMAKE_BINARY_DIR}/shaders")

set(HYPERION_ENTRY_SHADERS
    raygen.slang
    closesthit.slang
    anyhit.slang
    intersection.slang
    miss.slang
    shadow_miss.slang
    sms_sample.slang
    sms_resolve.slang
    sms_prior_build.slang
    photon_sort.slang
    photon_control.slang
    photon_raygen.slang
    photon_miss.slang
    photon_closesthit.slang
    photon_camera_miss.slang
    photon_camera_raygen.slang
)

# Per-band sources (AR2), bottom-up. Everything common lives in Harmonia, the
# file-format parsers in Aether; the bands below carry the Hyperion-side
# module DAG of ARCHITECTURE.md (hyperion vocabulary + hyperion/scene leaves
# -> hyperion/renderer -> demo).
# The vocabulary band (src/hyperion/ShaderPaths.hpp) is header-only — no
# source list, an INTERFACE target below.
set(HYPERION_scene_SOURCES
    src/hyperion/scene/PhotonSources.cpp
    src/hyperion/scene/PhotonSources.hpp
    src/hyperion/scene/Scene.cpp
    src/hyperion/scene/Scene.hpp
)
set(HYPERION_renderer_SOURCES
    src/hyperion/renderer/PathTracer.cpp
    src/hyperion/renderer/PathTracer.hpp
    src/hyperion/renderer/ShaderBindingTable.cpp
    src/hyperion/renderer/ShaderBindingTable.hpp
)

set(HYPERION_DEMO_SOURCES
    src/demo/Application.cpp
    src/demo/Application.hpp
)

set(HYPERION_APP_SOURCES
    src/demo/main.cpp
)

# Volk is provided by Harmonia (created during FetchContent above); only define
# it ourselves if Harmonia did not (e.g. when building Hyperion in isolation).
if(NOT TARGET volk)
    add_library(volk STATIC "${VULKANSDK_VOLK_SOURCE}")
    target_include_directories(volk SYSTEM PUBLIC "${VULKANSDK_INCLUDE_DIR}")
    set_target_properties(volk PROPERTIES LINKER_LANGUAGE C)
endif()

add_library(hyperion_project_options INTERFACE)
hyperion_configure_target(hyperion_project_options)

add_library(hyperion_vulkan_sdk INTERFACE)
target_include_directories(hyperion_vulkan_sdk SYSTEM INTERFACE "${VULKANSDK_INCLUDE_DIR}")
target_link_libraries(hyperion_vulkan_sdk INTERFACE ${VULKANSDK_LIBRARIES})

if(BUILD_TESTING)
    find_package(GTest QUIET)
    if(NOT GTest_FOUND)
        set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
        FetchContent_Declare(
            googletest
            GIT_REPOSITORY https://github.com/google/googletest.git
            GIT_TAG v1.15.2
            GIT_SHALLOW TRUE
        )
        FetchContent_MakeAvailable(googletest)
    endif()

    # gtest v1.15.2 has an implicit char8_t->char32_t conversion in C++23;
    # suppress it - but only where the compiler actually KNOWS
    # -Wno-character-conversion (clang added that group after the runner
    # images' bundled clang; unknown -Wno-* options are silent until -Werror,
    # where they hard-fail - observed in CI). The check runs with -Werror so
    # it fails exactly like the real build would; a compiler whose check fails
    # also cannot emit the warning, so flag and warning stay coupled.
    include(CheckCXXCompilerFlag)
    set(_hyperion_saved_required_flags "${CMAKE_REQUIRED_FLAGS}")
    set(CMAKE_REQUIRED_FLAGS "${CMAKE_REQUIRED_FLAGS} -Werror")
    check_cxx_compiler_flag("-Wno-character-conversion" HYPERION_HAVE_WNO_CHARACTER_CONVERSION)
    set(CMAKE_REQUIRED_FLAGS "${_hyperion_saved_required_flags}")

    if(TARGET gtest)
        set_property(TARGET gtest PROPERTY SYSTEM ON)
        if(HYPERION_HAVE_WNO_CHARACTER_CONVERSION)
            target_compile_options(gtest PRIVATE -Wno-character-conversion)
        endif()
    endif()
    if(TARGET gtest_main)
        set_property(TARGET gtest_main PROPERTY SYSTEM ON)
        if(HYPERION_HAVE_WNO_CHARACTER_CONVERSION)
            target_compile_options(gtest_main PRIVATE -Wno-character-conversion)
        endif()
    endif()
    if(TARGET gmock)
        if(HYPERION_HAVE_WNO_CHARACTER_CONVERSION)
            target_compile_options(gmock PRIVATE -Wno-character-conversion)
        endif()
    endif()
    if(TARGET gmock_main)
        if(HYPERION_HAVE_WNO_CHARACTER_CONVERSION)
            target_compile_options(gmock_main PRIVATE -Wno-character-conversion)
        endif()
    endif()
    if(NOT TARGET GTest::gtest AND TARGET gtest)
        add_library(GTest::gtest ALIAS gtest)
    endif()
    if(NOT TARGET GTest::gtest_main AND TARGET gtest_main)
        add_library(GTest::gtest_main ALIAS gtest_main)
    endif()
endif()

# Harmonia's shared Slang modules (env_sample, math, bsdf, …) are the source
# of truth; add their directory so slangc resolves imports from there.
set(COMPILE_SLANG_EXTRA_INCLUDE_DIRS "${HARMONIA_SHADER_SOURCE_DIR}")
# Every *.slang of the shader root and of COMPILE_SLANG_EXTRA_INCLUDE_DIRS is already a
# dependency of every entry (compile_slang_shaders globs them).
compile_slang_shaders(hyperion_shaders "${HYPERION_SHADER_OUTPUT_DIR}" ${HYPERION_ENTRY_SHADERS})


# Position-fetch variant of the closest-hit shader for GPUs that support
# VK_KHR_ray_tracing_position_fetch.  closesthit_pf.slang #includes
# closesthit.slang with POSITION_FETCH_ENABLED defined.
set(COMPILE_SLANG_EXTRA_DEFINES "-DPOSITION_FETCH_ENABLED")
compile_slang_shaders(hyperion_shaders_pf "${HYPERION_SHADER_OUTPUT_DIR}" closesthit_pf.slang photon_closesthit_pf.slang)
unset(COMPILE_SLANG_EXTRA_DEFINES)

unset(COMPILE_SLANG_EXTRA_INCLUDE_DIRS)

# ── Layered targets (AR2, Harmonia pattern) ──────────────────────────────────
# The include-DAG of ARCHITECTURE.md expressed as target_link_libraries — an
# upward include of an out-of-band symbol is now a LINK error. Bottom-up;
# the two leaves (vocabulary, scene) publish src/.
#
#   hyperion (vocabulary)   hyperion/scene          (layer leaves)
#              \_______________/
#              hyperion/renderer -> scene
#              hyperion_demo -> renderer, scene, vocabulary
#              hyperion (exe) -> demo
#
# hyperion_vocab is header-only (no .cpp, no symbols of its own): an INTERFACE
# target — no archive, include dirs propagate to its consumers through the
# link interface. hyperion_lib stays the consumer-facing alias of the highest
# Hyperion library band (hyperion_unit_tests links it).
# harmonia::harmonia brings the common Vulkan library plus Aether, Vulkan SDK,
# volk, stb and OpenEXR (incl. HARMONIA_HAS_OPENEXR) transitively.
add_library(hyperion_vocab INTERFACE)
target_include_directories(hyperion_vocab
    INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_link_libraries(hyperion_vocab
    INTERFACE hyperion_project_options hyperion_vulkan_sdk harmonia::harmonia
)

add_library(hyperion_scene STATIC ${HYPERION_scene_SOURCES})
target_include_directories(hyperion_scene
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_link_libraries(hyperion_scene
    PUBLIC hyperion_project_options hyperion_vulkan_sdk harmonia::harmonia
)

add_library(hyperion_renderer STATIC ${HYPERION_renderer_SOURCES})
target_compile_definitions(hyperion_renderer PRIVATE HYPERION_SHADER_DIR="${HYPERION_SHADER_OUTPUT_DIR}")
target_link_libraries(hyperion_renderer
    PUBLIC hyperion_project_options hyperion_vulkan_sdk harmonia::harmonia
           hyperion_scene
)

add_library(hyperion_demo STATIC ${HYPERION_DEMO_SOURCES})
add_dependencies(hyperion_demo hyperion_shaders hyperion_shaders_pf)
target_link_libraries(hyperion_demo
    PUBLIC hyperion_project_options hyperion_vulkan_sdk harmonia::harmonia
           hyperion_renderer hyperion_scene hyperion_vocab
)
target_compile_definitions(hyperion_demo
    PUBLIC HYPERION_SHADER_DIR=\"${HYPERION_SHADER_OUTPUT_DIR}\"
           HYPERION_ASSETS_DIR=\"${AETHER_ASSETS_DIR}\"
)

add_library(hyperion_lib ALIAS hyperion_renderer)

add_executable(hyperion ${HYPERION_APP_SOURCES})
add_dependencies(hyperion hyperion_shaders hyperion_shaders_pf)
target_link_libraries(hyperion PRIVATE hyperion_demo)

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()

# Static-analysis ctest lane: parallel clang-tidy over
# build/compile_commands.json, classified per the .clang-tidy WarningsAsErrors
# contract. Skips (77) when clang-tidy / Python3 / the database is unavailable.
if(PROJECT_IS_TOP_LEVEL)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(NAME test_tidy
                 COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/check_tidy.py)
        set_tests_properties(test_tidy PROPERTIES SKIP_RETURN_CODE 77 LABELS analysis RUN_SERIAL TRUE)
        # The architecture gate: the engine (tools/check_arch.py) and the
        # ARCHITECTURE.md contract are vendored in this repository, so the
        # gate needs no per-user install and runs everywhere, CI included.
        add_test(NAME test_arch
                 COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/check_arch.py
                         --repo "${CMAKE_SOURCE_DIR}" --doc "${CMAKE_SOURCE_DIR}/ARCHITECTURE.md")
        set_tests_properties(test_arch PROPERTIES SKIP_RETURN_CODE 77 LABELS analysis RUN_SERIAL TRUE)
        # The documentation gate: tools/check_docs_refs.py is vendored too.
        # A link that resolves to nothing always fails; --strict promotes a
        # dangling backticked path to a finding as well.
        add_test(NAME test_docs_refs
                 COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/check_docs_refs.py
                         "${CMAKE_SOURCE_DIR}" --strict)
        set_tests_properties(test_docs_refs PROPERTIES SKIP_RETURN_CODE 77 LABELS analysis RUN_SERIAL TRUE)
        # The seam gate: tools/check_seams.py and its contract
        # tools/check_seams.toml are vendored too. It turns the include
        # rules of the family's seams (Harmonia PLAN.md, "Architecture
        # seams") into a per-repository check - here, that a renderer
        # includes no header of the description library (aether/): the
        # description's types reach it through the engine's headers and its
        # files through the engine's reader port (no allow-list entry).
        # test_check_seams.py is the gate's self-test on synthetic trees
        # (CPU only, no build).
        add_test(NAME test_seams
                 COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/check_seams.py
                         --repo "${CMAKE_SOURCE_DIR}")
        set_tests_properties(test_seams PROPERTIES SKIP_RETURN_CODE 77 LABELS analysis RUN_SERIAL TRUE)
        add_test(NAME test_check_seams
                 COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_check_seams.py)
        set_tests_properties(test_check_seams PROPERTIES LABELS analysis RUN_SERIAL TRUE)
        add_test(NAME test_check_dead
                 COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_check_dead.py)
        set_tests_properties(test_check_dead PROPERTIES LABELS analysis RUN_SERIAL TRUE)
        # The diagram gate: tools/mermaid parses and renders every Mermaid block of the
        # tracked Markdown with the pinned Mermaid 13 (the CI lint job runs `npm ci` and
        # the check; locally install once with `npm ci` in tools/mermaid). Registered
        # where Node and that install exist.
        find_program(NODE_EXECUTABLE NAMES node)
        find_package(Git QUIET)
        if(NODE_EXECUTABLE AND Git_FOUND AND EXISTS "${CMAKE_SOURCE_DIR}/tools/mermaid/node_modules/mermaid/package.json")
            add_test(NAME test_mermaid
                     COMMAND ${NODE_EXECUTABLE} "${CMAKE_SOURCE_DIR}/tools/mermaid/check_mermaid.mjs" "${CMAKE_SOURCE_DIR}")
            set_tests_properties(test_mermaid PROPERTIES LABELS analysis RUN_SERIAL TRUE
                                 ENVIRONMENT "GIT=${GIT_EXECUTABLE}")
        endif()
        # The dead-code gate runs the vendored snapshot in family mode: a
        # header that only another repository includes is not dead, so the
        # gate needs the sibling checkouts next to this repository. A
        # checkout without siblings (a CI runner) skips the registration.
        get_filename_component(CHECK_DEAD_FAMILY "${CMAKE_SOURCE_DIR}" DIRECTORY)
        set(CHECK_DEAD_SIBLINGS "")
        file(GLOB _check_dead_entries LIST_DIRECTORIES true "${CHECK_DEAD_FAMILY}/*")
        foreach(_entry IN LISTS _check_dead_entries)
            get_filename_component(_entry_abs "${_entry}" ABSOLUTE)
            if(IS_DIRECTORY "${_entry_abs}" AND NOT _entry_abs STREQUAL CMAKE_SOURCE_DIR)
                list(APPEND CHECK_DEAD_SIBLINGS "${_entry_abs}")
            endif()
        endforeach()
        if(CHECK_DEAD_SIBLINGS)
            add_test(NAME test_dead
                     COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/check_dead.py
                             --repo "${CMAKE_SOURCE_DIR}"
                             --family "${CMAKE_SOURCE_DIR}/..")
            set_tests_properties(test_dead PROPERTIES SKIP_RETURN_CODE 77 LABELS analysis RUN_SERIAL TRUE)
        endif()
    endif()
endif()

# Standalone diagnostic executables — no GTest, no Hyperion libs.
# Only SDL3 + Vulkan + volk. Used to isolate driver/presentation issues.
add_executable(hyperion_diag tests/diag/test_sdl_vulkan_init.cpp)
target_link_libraries(hyperion_diag PRIVATE volk hyperion_vulkan_sdk hyperion_project_options)

