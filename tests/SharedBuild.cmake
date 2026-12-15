# One build folder for everybody working on this checkout (Claude, Codex
# sessions): builds and test runs take turns under one lock, because two
# MSBuild or CTest runs in the same folder break each other.
#
#   cmake -DTARGETS="TsunamiUiFooTests;TsunamiUiBarTests" -DTESTS="Foo|Bar" -P tests/SharedBuild.cmake
#
# TARGETS: targets to build (incremental). TESTS: a ctest -R regex to run
# after the build. Either may be omitted. The environment is passed on
# (QT_ROOT_DIR for a configure, QT_QPA_PLATFORM/QT_QPA_FONTDIR for widget tests).
cmake_minimum_required(VERSION 3.21)
get_filename_component(_root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(_preset windows-msvc-x64-release)  # build and test preset
set(_configure_preset windows-msvc-x64)
set(_folder "${_root}/out/build/windows-msvc-x64")
file(MAKE_DIRECTORY "${_folder}")

message("Waiting for the shared build folder ${_folder} ...")
file(LOCK "${_folder}/shared-build.lock" GUARD PROCESS TIMEOUT 7200 RESULT_VARIABLE _locked)
if(NOT _locked STREQUAL "0")
    message(FATAL_ERROR "The shared build folder stayed busy: ${_locked}")
endif()
string(TIMESTAMP _now "%H:%M:%S")
message("${_now} shared build folder taken")

if(NOT EXISTS "${_folder}/CMakeCache.txt")
    execute_process(COMMAND "${CMAKE_COMMAND}" --preset ${_configure_preset}
        WORKING_DIRECTORY "${_root}" RESULT_VARIABLE _configured)
    if(NOT _configured EQUAL 0)
        message(FATAL_ERROR "Configure failed (${_configured})")
    endif()
endif()

if(DEFINED TARGETS AND NOT TARGETS STREQUAL "")
    set(_targets)
    foreach(_target IN LISTS TARGETS)
        list(APPEND _targets --target "${_target}")
    endforeach()
    execute_process(COMMAND "${CMAKE_COMMAND}" --build --preset ${_preset} ${_targets} -- -m:2
        WORKING_DIRECTORY "${_root}" RESULT_VARIABLE _built)
    if(NOT _built EQUAL 0)
        message(FATAL_ERROR "Build failed (${_built})")
    endif()
endif()

if(DEFINED TESTS AND NOT TESTS STREQUAL "")
    # EXCLUDE_LABEL (e.g. manual) leaves out the long manual suites.
    set(_exclude)
    if(DEFINED EXCLUDE_LABEL AND NOT EXCLUDE_LABEL STREQUAL "")
        set(_exclude -LE "${EXCLUDE_LABEL}")
    endif()
    execute_process(COMMAND "${CMAKE_CTEST_COMMAND}" --preset ${_preset} -R "${TESTS}" ${_exclude} -j 2 --output-on-failure
        WORKING_DIRECTORY "${_root}" RESULT_VARIABLE _tested)
    if(NOT _tested EQUAL 0)
        message(FATAL_ERROR "Tests failed (${_tested})")
    endif()
endif()
string(TIMESTAMP _now "%H:%M:%S")
message("${_now} shared build folder released")
