cmake_minimum_required(VERSION 3.20)

foreach(_argument TOOL_EXECUTABLE INSPECTOR_EXECUTABLE TEST_OUTPUT_DIR)
    if(NOT DEFINED ${_argument} OR "${${_argument}}" STREQUAL "")
        message(FATAL_ERROR "${_argument} is required")
    endif()
    cmake_path(IS_ABSOLUTE ${_argument} _absolute)
    if(NOT _absolute)
        message(FATAL_ERROR "${_argument} must be absolute")
    endif()
    string(REPLACE "\\" "/" _normalized "${${_argument}}")
    if(_normalized MATCHES "(^|/)[Ww]:/")
        message(FATAL_ERROR "Read-only W: paths are outside this fixture test")
    endif()
    string(REPLACE "/" ";" _components "${_normalized}")
    foreach(_component IN LISTS _components)
        string(TOLOWER "${_component}" _lower)
        if(_lower STREQUAL "secrets" OR _lower MATCHES "^\\.env" OR _lower MATCHES "\\.(pfx|key|pem)$")
            message(FATAL_ERROR "Restricted path supplied for ${_argument}")
        endif()
    endforeach()
endforeach()
if(NOT EXISTS "${TOOL_EXECUTABLE}" OR IS_DIRECTORY "${TOOL_EXECUTABLE}" OR
   NOT EXISTS "${INSPECTOR_EXECUTABLE}" OR IS_DIRECTORY "${INSPECTOR_EXECUTABLE}" OR
   NOT IS_DIRECTORY "${TEST_OUTPUT_DIR}")
    message(FATAL_ERROR "Fixture executables and the existing output directory are required")
endif()

file(REAL_PATH "${TEST_OUTPUT_DIR}" _output_base)
string(TOLOWER "${_output_base}" _resolved_lower)
if(_resolved_lower MATCHES "(^|/)w:/" OR
   _resolved_lower MATCHES "(^|/)(secrets|\\.env[^/]*)(/|$)" OR
   _resolved_lower MATCHES "\\.(pfx|key|pem)(/|$)")
    message(FATAL_ERROR "Resolved output directory is outside the permitted fixture workspace")
endif()
string(RANDOM LENGTH 20 ALPHABET 0123456789abcdef _nonce)
set(_work_root "${_output_base}/installer-fixture-${_nonce}")
set(_data_root "${_work_root}/userdata")
set(_run_id "installer-lifecycle-fixture")
if(EXISTS "${_work_root}")
    message(FATAL_ERROR "Refusing an existing fixture work directory")
endif()
file(MAKE_DIRECTORY "${_work_root}/profile/roaming" "${_work_root}/profile/local" "${_work_root}/profile/temp")
set(_ownership "${_work_root}\n${_nonce}\n")
file(WRITE "${_work_root}/owner.txt" "${_ownership}")

function(_run_fixture _mode _expected_success)
    execute_process(COMMAND "${CMAKE_COMMAND}" -E env
        "APPDATA=${_work_root}/profile/roaming" "LOCALAPPDATA=${_work_root}/profile/local"
        "TEMP=${_work_root}/profile/temp" "TMP=${_work_root}/profile/temp" "PATH="
        -- "${TOOL_EXECUTABLE}" "--${_mode}" "${_data_root}"
        RESULT_VARIABLE _result OUTPUT_VARIABLE _output ERROR_VARIABLE _error TIMEOUT 60)
    if(_expected_success)
        if(NOT _result STREQUAL "0" OR NOT _output MATCHES "INSTALLER_LIFECYCLE_FIXTURE status=PASS mode=${_mode}")
            message(FATAL_ERROR "Fixture ${_mode} failed (${_result}). Retained ${_work_root}\n${_output}\n${_error}")
        endif()
    elseif(_result STREQUAL "0" OR NOT _error MATCHES "Preserved user data changed")
        message(FATAL_ERROR "Fixture did not detect the modified data (${_result}). Retained ${_work_root}\n${_output}\n${_error}")
    endif()
    message(STATUS "Fixture ${_mode} expected_success=${_expected_success} exit=${_result}")
endfunction()

function(_inspect _name _kind _relative _expected_success)
    set(_arguments "${_data_root}/${_relative}" "${_run_id}")
    if(_kind STREQUAL "project")
        list(PREPEND _arguments --project)
    endif()
    execute_process(COMMAND "${CMAKE_COMMAND}" -E env
        "APPDATA=${_work_root}/profile/roaming" "LOCALAPPDATA=${_work_root}/profile/local"
        "TEMP=${_work_root}/profile/temp" "TMP=${_work_root}/profile/temp" "PATH="
        -- "${INSPECTOR_EXECUTABLE}" ${_arguments}
        RESULT_VARIABLE _result OUTPUT_VARIABLE _output ERROR_VARIABLE _error TIMEOUT 60)
    if(_expected_success)
        if(NOT _result STREQUAL "0" OR NOT _output MATCHES "result_index=v1" OR
           (_kind STREQUAL "project" AND NOT _output MATCHES "project_read=PASS"))
            message(FATAL_ERROR "Inspector ${_name} failed (${_result}). Retained ${_work_root}\n${_output}\n${_error}")
        endif()
    elseif(_result STREQUAL "0" OR NOT _error MATCHES "terminal manifest rejected")
        message(FATAL_ERROR "Inspector ${_name} did not reject the mutated result (${_result}). Retained ${_work_root}\n${_output}\n${_error}")
    endif()
    message(STATUS "Inspector ${_name} expected_success=${_expected_success} exit=${_result}")
endfunction()

function(_set_numeric_first_byte _expected _replacement)
    set(_powershell "$ENV{SystemRoot}/System32/WindowsPowerShell/v1.0/powershell.exe")
    if(NOT EXISTS "${_powershell}")
        message(FATAL_ERROR "Windows PowerShell is required for the byte mutation. Retained ${_work_root}")
    endif()
    set(_script [=[
$ErrorActionPreference = 'Stop'
$path = $env:NSKTSH_INSTALLER_NUMERIC_PATH
$bytes = [IO.File]::ReadAllBytes($path)
$expected = [Convert]::ToByte($env:NSKTSH_INSTALLER_EXPECTED_BYTE, 16)
if ($bytes.Length -eq 0 -or $bytes[0] -ne $expected) { throw 'Unexpected numerical fixture byte.' }
$bytes[0] = [Convert]::ToByte($env:NSKTSH_INSTALLER_REPLACEMENT_BYTE, 16)
[IO.File]::WriteAllBytes($path, $bytes)
]=])
    execute_process(COMMAND "${CMAKE_COMMAND}" -E env
        "NSKTSH_INSTALLER_NUMERIC_PATH=${_numeric}"
        "NSKTSH_INSTALLER_EXPECTED_BYTE=${_expected}"
        "NSKTSH_INSTALLER_REPLACEMENT_BYTE=${_replacement}"
        -- "${_powershell}" -NoProfile -NonInteractive -Command "${_script}"
        RESULT_VARIABLE _result OUTPUT_VARIABLE _output ERROR_VARIABLE _error TIMEOUT 30)
    if(NOT _result STREQUAL "0")
        message(FATAL_ERROR "Numerical byte mutation failed (${_result}). Retained ${_work_root}\n${_output}\n${_error}")
    endif()
endfunction()

_run_fixture(create TRUE)
_run_fixture(verify TRUE)
_inspect(external project documents/external.tsunamiproj TRUE)
_inspect(portable project documents/portable.tsunamiproj TRUE)
_inspect(package-legacy-cli package documents/results TRUE)

set(_numeric "${_data_root}/documents/results/results/eta.txt")
file(READ "${_numeric}" _original_prefix LIMIT 5 HEX)
file(SIZE "${_numeric}" _original_size)
file(SHA256 "${_numeric}" _original_sha256)
if(NOT _original_prefix STREQUAL "3131203134")
    message(FATAL_ERROR "Unexpected numerical fixture. Retained ${_work_root}")
endif()
_set_numeric_first_byte(31 39)
file(SIZE "${_numeric}" _modified_size)
file(SHA256 "${_numeric}" _modified_sha256)
if(NOT _modified_size EQUAL _original_size OR _modified_sha256 STREQUAL _original_sha256)
    message(FATAL_ERROR "The mutation must preserve the result byte count. Retained ${_work_root}")
endif()
_inspect(external-mutated project documents/external.tsunamiproj FALSE)
_inspect(portable-source-mutated project documents/portable.tsunamiproj TRUE)
_run_fixture(verify FALSE)
_set_numeric_first_byte(39 31)
file(SIZE "${_numeric}" _restored_size)
file(SHA256 "${_numeric}" _restored_sha256)
if(NOT _restored_size EQUAL _original_size OR NOT _restored_sha256 STREQUAL _original_sha256)
    message(FATAL_ERROR "Numerical fixture restoration changed its original bytes. Retained ${_work_root}")
endif()
_run_fixture(verify TRUE)
_inspect(package-restored package documents/results TRUE)

# Every child has exited. Remove only this invocation's marked directory after
# checking its resolved location and every descendant for path redirection.
file(REAL_PATH "${_work_root}" _resolved_root)
cmake_path(IS_PREFIX _output_base "${_resolved_root}" NORMALIZE _inside_output)
if(NOT _inside_output OR NOT _resolved_root STREQUAL _work_root OR IS_SYMLINK "${_work_root}")
    message(FATAL_ERROR "Fixture cleanup ownership is ambiguous. Retained ${_work_root}")
endif()
file(READ "${_work_root}/owner.txt" _actual_ownership)
if(NOT _actual_ownership STREQUAL _ownership)
    message(FATAL_ERROR "Fixture ownership marker changed. Retained ${_work_root}")
endif()
file(GLOB_RECURSE _owned_entries LIST_DIRECTORIES TRUE "${_work_root}/*")
foreach(_entry IN LISTS _owned_entries)
    file(REAL_PATH "${_entry}" _resolved_entry)
    cmake_path(IS_PREFIX _work_root "${_resolved_entry}" NORMALIZE _inside_work)
    if(NOT _inside_work OR IS_SYMLINK "${_entry}")
        message(FATAL_ERROR "Fixture cleanup found redirected data. Retained ${_work_root}")
    endif()
endforeach()
file(REMOVE_RECURSE "${_work_root}")
if(EXISTS "${_work_root}")
    message(FATAL_ERROR "Fixture cleanup did not finish: ${_work_root}")
endif()
message(STATUS "Installer fixture locality and CLI regression passed")
