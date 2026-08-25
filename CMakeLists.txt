cmake_minimum_required(VERSION 3.20)
project(TsunamiSimUI VERSION 0.1.0 LANGUAGES CXX)

include(CTest)
include(GNUInstallDirs)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

option(TSUNAMI_REQUIRE_SIGNED_RELEASE
    "Fail packaging unless installed Windows executables can be Authenticode-signed"
    OFF)
option(TSUNAMI_EMIT_RELEASE_SYMBOLS
    "Emit optimized MSVC Release PDBs for production diagnostics"
    ON)
option(TSUNAMI_REQUIRE_BUNDLED_SYMBOLS
    "Reject a bundled toolchain whose matching PDBs are unavailable"
    ON)
option(TSUNAMI_REQUIRE_BUNDLED_WINDOWS_RUNTIME
    "Reject Windows packaging unless MSVC/OpenMP and DXC redistributable DLLs are bundled"
    ON)
option(TSUNAMI_DEPLOY_BUILD_RUNTIME
    "Deploy a runnable app-local Windows runtime beside the build-tree UI executable"
    ON)
set(TSUNAMI_SIGNING_CERT_SHA1 "" CACHE STRING
    "Certificate-store SHA-1 thumbprint used only when signed release is required")
set(TSUNAMI_CONFIG_EXECUTABLE "" CACHE FILEPATH
    "Optional tsunami-config executable to bundle under tools/")
set(TSUNAMI_RUNNER_EXECUTABLE "" CACHE FILEPATH
    "Optional tsunami-run executable to bundle under tools/")
set(TSUNAMI_BACKEND_EXECUTABLE "" CACHE FILEPATH
    "Optional stable solver backend executable to bundle under simulator/")

set(TSUNAMI_WINDOWS_RUNTIME_BUNDLED_JSON false)
set(TSUNAMI_DXC_RUNTIME_BUNDLED_JSON false)
set(TSUNAMI_MSVC_REDIST_VERSION "not-applicable")
if(MSVC AND TSUNAMI_REQUIRE_BUNDLED_WINDOWS_RUNTIME)
    # CMake 4.1's InstallRequiredSystemLibraries does not yet recognize the
    # v144 toolset used here. Resolve the redistributable from the compiler's
    # own Visual Studio root and package the complete x64 CRT plus OpenMP set.
    get_filename_component(_compiler_arch_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
    get_filename_component(_compiler_host_dir "${_compiler_arch_dir}" DIRECTORY)
    get_filename_component(_compiler_bin_dir "${_compiler_host_dir}" DIRECTORY)
    get_filename_component(_compiler_toolset_dir "${_compiler_bin_dir}" DIRECTORY)
    get_filename_component(_compiler_msvc_dir "${_compiler_toolset_dir}" DIRECTORY)
    get_filename_component(_compiler_tools_dir "${_compiler_msvc_dir}" DIRECTORY)
    get_filename_component(_compiler_vc_dir "${_compiler_tools_dir}" DIRECTORY)
    set(_msvc_redist_root "${_compiler_vc_dir}/Redist/MSVC")
    file(GLOB _msvc_redist_candidates LIST_DIRECTORIES true
        "${_msvc_redist_root}/[0-9]*")
    list(SORT _msvc_redist_candidates COMPARE NATURAL ORDER DESCENDING)
    set(_msvc_crt_dir "")
    set(_msvc_openmp_dir "")
    foreach(_candidate IN LISTS _msvc_redist_candidates)
        file(GLOB _candidate_crt LIST_DIRECTORIES true
            "${_candidate}/x64/Microsoft.VC*.CRT")
        file(GLOB _candidate_openmp LIST_DIRECTORIES true
            "${_candidate}/x64/Microsoft.VC*.OpenMP")
        if(_candidate_crt AND _candidate_openmp)
            list(GET _candidate_crt 0 _msvc_crt_dir)
            list(GET _candidate_openmp 0 _msvc_openmp_dir)
            get_filename_component(
                TSUNAMI_MSVC_REDIST_VERSION "${_candidate}" NAME)
            break()
        endif()
    endforeach()
    if(_msvc_crt_dir STREQUAL "" OR _msvc_openmp_dir STREQUAL "")
        message(FATAL_ERROR
            "Matching x64 MSVC CRT/OpenMP redistributable not found under ${_msvc_redist_root}")
    endif()
    file(GLOB _msvc_runtime_dlls "${_msvc_crt_dir}/*.dll")
    set(_vcomp_runtime "${_msvc_openmp_dir}/vcomp140.dll")
    if(NOT _msvc_runtime_dlls OR NOT EXISTS "${_vcomp_runtime}")
        message(FATAL_ERROR "MSVC/OpenMP redistributable payload is incomplete")
    endif()
    # Windows AppLocal lookup starts in the executable's own directory; it
    # does not walk from bin/tools or bin/simulator back to bin. Keep a runtime
    # set beside every shipped executable group so clean machines never depend
    # on a globally installed VC Redist or a caller-provided PATH.
    foreach(_runtime_destination IN ITEMS
            ${CMAKE_INSTALL_BINDIR}
            ${CMAKE_INSTALL_BINDIR}/tools
            ${CMAKE_INSTALL_BINDIR}/simulator)
        install(FILES ${_msvc_runtime_dlls} "${_vcomp_runtime}"
            DESTINATION ${_runtime_destination})
    endforeach()
    set(TSUNAMI_WINDOWS_RUNTIME_BUNDLED_JSON true)

    set(_program_files_x86 "$ENV{ProgramFiles\(x86\)}")
    set(TSUNAMI_WINDOWS_D3D_REDIST_DIR
        "${_program_files_x86}/Windows Kits/10/Redist/D3D/x64"
        CACHE PATH "Windows SDK x64 D3D redistributable directory")
    set(_dxcompiler "${TSUNAMI_WINDOWS_D3D_REDIST_DIR}/dxcompiler.dll")
    set(_dxil "${TSUNAMI_WINDOWS_D3D_REDIST_DIR}/dxil.dll")
    if(NOT EXISTS "${_dxcompiler}" OR NOT EXISTS "${_dxil}")
        message(FATAL_ERROR
            "dxcompiler.dll/dxil.dll not found in ${TSUNAMI_WINDOWS_D3D_REDIST_DIR}")
    endif()
    install(FILES "${_dxcompiler}" "${_dxil}"
        DESTINATION ${CMAKE_INSTALL_BINDIR})
    set(TSUNAMI_DXC_RUNTIME_BUNDLED_JSON true)
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Widgets Network Concurrent)
if(BUILD_TESTING)
    find_package(Qt6 REQUIRED COMPONENTS Test)
endif()

# tsunami-core provides the header-only target NskTSH::tsunami-io (parsers/
# formats/params/coord/sources). It is a SIBLING repo by workspace convention
# (cloned next to tsunami-ui); override with -DTSUNAMI_CORE_DIR=<path>.
set(TSUNAMI_CORE_DIR "${CMAKE_SOURCE_DIR}/../tsunami-core" CACHE PATH
    "Path to the tsunami-core repository (sibling checkout by default)")

if(NOT EXISTS "${TSUNAMI_CORE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR
        "tsunami-core not found at ${TSUNAMI_CORE_DIR}. "
        "Clone tsunami-core next to tsunami-ui, or pass -DTSUNAMI_CORE_DIR=<path>.")
endif()
add_subdirectory(${TSUNAMI_CORE_DIR} ${CMAKE_BINARY_DIR}/tsunami-core)

# The UI/runner protocol is a standalone, Qt-Core-only boundary. Keeping it out
# of the widget executable makes the contract reusable by future queue,
# recovery, CLI and service frontends without linking the visualization stack.
add_library(TsunamiUiRunContract STATIC
    src/model/ApplicationStateRepository.cpp
    src/model/DiagnosticBundle.cpp
    src/model/InstalledToolchainDiscovery.cpp
    src/model/ResultDataset.cpp
    src/model/RunnerProcessControl.cpp
    src/model/RunDispatchClaim.cpp
    src/model/RunLifecycleControl.cpp
    src/model/RunCatalog.cpp
    src/model/RunRequest.cpp
    src/model/RunTelemetry.cpp
    src/model/TerminalResultIndex.cpp
    src/model/TerminalRunManifest.cpp
    src/model/WorkspaceDocument.cpp
)
target_include_directories(TsunamiUiRunContract PUBLIC
    ${CMAKE_SOURCE_DIR}/src
)
target_link_libraries(TsunamiUiRunContract PUBLIC Qt6::Core)
if(MSVC)
    target_compile_options(TsunamiUiRunContract PRIVATE /W4 /WX /permissive-)
else()
    target_compile_options(TsunamiUiRunContract PRIVATE
        -Wall -Wextra -Wpedantic -Werror)
endif()

add_executable(tsunami-ui-package-inspect
    src/tools/RunPackageInspector.cpp
)
target_link_libraries(tsunami-ui-package-inspect PRIVATE TsunamiUiRunContract)
if(MSVC)
    target_compile_options(tsunami-ui-package-inspect PRIVATE
        /W4 /WX /permissive-)
    if(TSUNAMI_EMIT_RELEASE_SYMBOLS)
        target_compile_options(tsunami-ui-package-inspect PRIVATE
            $<$<CONFIG:Release>:/Zi>)
        target_link_options(tsunami-ui-package-inspect PRIVATE
            $<$<CONFIG:Release>:/DEBUG:FULL>
            $<$<CONFIG:Release>:/OPT:REF>
            $<$<CONFIG:Release>:/OPT:ICF>)
    endif()
else()
    target_compile_options(tsunami-ui-package-inspect PRIVATE
        -Wall -Wextra -Wpedantic -Werror)
endif()

add_executable(TsunamiSimUI
    # Entry point
    src/main.cpp

    # Application
    src/app/Application.cpp
    src/app/CrashDumpHandler.cpp

    # Model layer
    src/model/Project.cpp
    src/model/ParameterSet.cpp
    src/model/GridDataset.cpp
    src/model/RunSession.cpp

    # IO layer
    src/io/AsyncGridLoader.cpp
    src/io/AsyncResultLoader.cpp
    src/io/BinaryCache.cpp

    # Geo layer (Reprojection is header-only)
    src/geo/TileProvider.cpp

    # UI layer
    src/ui/MainWindow.cpp
    src/ui/ParameterEditorWidget.cpp
    src/ui/GridViewerWidget.cpp
    src/ui/GridScene.cpp
    src/ui/GradientEditor.cpp
    src/ui/CoastHistogramTool.cpp
    src/ui/ProfileTool.cpp
    src/ui/AnimationPlayer.cpp
    src/ui/SimulationRunnerWidget.cpp
)

target_include_directories(TsunamiSimUI PRIVATE
    ${CMAKE_SOURCE_DIR}/src
)

target_link_libraries(TsunamiSimUI
    TsunamiUiRunContract
    NskTSH::tsunami-io
    Qt6::Widgets
    Qt6::Network
    Qt6::Concurrent
)
target_compile_definitions(TsunamiSimUI PRIVATE
    TSUNAMI_UI_VERSION="${PROJECT_VERSION}")
if(WIN32)
    target_link_libraries(TsunamiSimUI Dbghelp)
endif()

if(MSVC)
    target_compile_options(TsunamiSimUI PRIVATE /W4 /WX /permissive-)
    if(TSUNAMI_EMIT_RELEASE_SYMBOLS)
        target_compile_options(TsunamiSimUI PRIVATE $<$<CONFIG:Release>:/Zi>)
        target_link_options(TsunamiSimUI PRIVATE
            $<$<CONFIG:Release>:/DEBUG:FULL>
            $<$<CONFIG:Release>:/OPT:REF>
            $<$<CONFIG:Release>:/OPT:ICF>)
    endif()
else()
    target_compile_options(TsunamiSimUI PRIVATE
        -Wall -Wextra -Wpedantic -Werror)
endif()

if(WIN32 AND TSUNAMI_DEPLOY_BUILD_RUNTIME)
    # The install/package tree is deployed below by Qt's generated install
    # script. Keep the build-tree executable independently runnable as well:
    # launching a bare MSVC target otherwise produces one modal loader error
    # per missing Qt DLL before main() can enforce --release-smoke.
    find_program(TSUNAMI_WINDEPLOYQT_EXECUTABLE
        NAMES windeployqt windeployqt6
        HINTS "${Qt6_DIR}/../../../bin"
        REQUIRED)
    add_custom_command(TARGET TsunamiSimUI POST_BUILD
        COMMAND "${TSUNAMI_WINDEPLOYQT_EXECUTABLE}"
            --no-translations
            --no-compiler-runtime
            "$<TARGET_FILE:TsunamiSimUI>"
        COMMENT "Deploying app-local Qt runtime for static build-tree closure checks"
        VERBATIM)
    if(MSVC AND TSUNAMI_REQUIRE_BUNDLED_WINDOWS_RUNTIME)
        add_custom_command(TARGET TsunamiSimUI POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${_msvc_runtime_dlls}
                "${_vcomp_runtime}"
                "${_dxcompiler}"
                "${_dxil}"
                "$<TARGET_FILE_DIR:TsunamiSimUI>"
            COMMENT "Deploying app-local MSVC/OpenMP/DXC runtime for static build-tree closure checks"
            COMMAND_EXPAND_LISTS
            VERBATIM)
    endif()
    find_program(TSUNAMI_POWERSHELL_EXECUTABLE powershell.exe REQUIRED)
    add_custom_command(TARGET TsunamiSimUI POST_BUILD
        COMMAND "${TSUNAMI_POWERSHELL_EXECUTABLE}"
            -NoProfile
            -ExecutionPolicy Bypass
            -File "${CMAKE_SOURCE_DIR}/scripts/Verify-AppLocalRuntime.ps1"
            -RootDirectory "$<TARGET_FILE_DIR:TsunamiSimUI>"
            -Profile UiBuildTree
        COMMENT "Auditing app-local PE dependency closure without launching the UI"
        VERBATIM)
endif()

set(_toolchain_bundle_values
    "${TSUNAMI_CONFIG_EXECUTABLE}"
    "${TSUNAMI_RUNNER_EXECUTABLE}"
    "${TSUNAMI_BACKEND_EXECUTABLE}")
set(_toolchain_bundle_count 0)
foreach(_tool IN LISTS _toolchain_bundle_values)
    if(NOT _tool STREQUAL "")
        math(EXPR _toolchain_bundle_count "${_toolchain_bundle_count} + 1")
    endif()
endforeach()
if(NOT _toolchain_bundle_count EQUAL 0 AND NOT _toolchain_bundle_count EQUAL 3)
    message(FATAL_ERROR
        "Bundle either all three production toolchain executables or none")
endif()
if(_toolchain_bundle_count EQUAL 3)
    set(_bundled_symbol_files)
    foreach(_tool IN LISTS _toolchain_bundle_values)
        if(NOT EXISTS "${_tool}")
            message(FATAL_ERROR "Bundled toolchain executable not found: ${_tool}")
        endif()
        get_filename_component(_tool_directory "${_tool}" DIRECTORY)
        get_filename_component(_tool_stem "${_tool}" NAME_WE)
        set(_tool_symbols "${_tool_directory}/${_tool_stem}.pdb")
        if(EXISTS "${_tool_symbols}")
            list(APPEND _bundled_symbol_files "${_tool_symbols}")
        elseif(MSVC AND TSUNAMI_REQUIRE_BUNDLED_SYMBOLS)
            message(FATAL_ERROR
                "Bundled production executable has no matching PDB: ${_tool}")
        endif()
    endforeach()
endif()

install(TARGETS TsunamiSimUI tsunami-ui-package-inspect
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
install(FILES LICENSE NOTICE DESTINATION licenses)
install(PROGRAMS
    scripts/Verify-AppLocalRuntime.ps1
    scripts/Verify-PortableRelease.ps1
    scripts/Verify-WindowsInstaller.ps1
    DESTINATION ${CMAKE_INSTALL_BINDIR}/tools)
if(MSVC AND TSUNAMI_EMIT_RELEASE_SYMBOLS)
    install(FILES
        $<TARGET_PDB_FILE:TsunamiSimUI>
        $<TARGET_PDB_FILE:tsunami-ui-package-inspect>
        DESTINATION symbols)
endif()
if(_toolchain_bundle_count EQUAL 3)
    install(FILES
        "${TSUNAMI_CONFIG_EXECUTABLE}"
        "${TSUNAMI_RUNNER_EXECUTABLE}"
        DESTINATION ${CMAKE_INSTALL_BINDIR}/tools)
    install(FILES "${TSUNAMI_BACKEND_EXECUTABLE}"
        DESTINATION ${CMAKE_INSTALL_BINDIR}/simulator)
    if(_bundled_symbol_files)
        install(FILES ${_bundled_symbol_files} DESTINATION symbols)
    endif()
endif()

qt_generate_deploy_app_script(
    TARGET TsunamiSimUI
    OUTPUT_SCRIPT tsunami_ui_deploy_script
    NO_UNSUPPORTED_PLATFORM_ERROR)
install(SCRIPT ${tsunami_ui_deploy_script})

execute_process(
    COMMAND git rev-parse HEAD
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    OUTPUT_VARIABLE TSUNAMI_SOURCE_REVISION
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET)
if(TSUNAMI_SOURCE_REVISION STREQUAL "")
    set(TSUNAMI_SOURCE_REVISION "unavailable")
endif()
execute_process(
    COMMAND git status --porcelain
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    OUTPUT_VARIABLE _git_status
    ERROR_QUIET)
if(_git_status STREQUAL "")
    set(TSUNAMI_SOURCE_DIRTY false)
else()
    set(TSUNAMI_SOURCE_DIRTY true)
endif()
if(TSUNAMI_REQUIRE_SIGNED_RELEASE)
    set(TSUNAMI_SIGNING_REQUIRED_JSON true)
else()
    set(TSUNAMI_SIGNING_REQUIRED_JSON false)
endif()
configure_file(
    cmake/GenerateReleaseMetadata.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/GenerateReleaseMetadata.cmake
    @ONLY)
if(TSUNAMI_REQUIRE_SIGNED_RELEASE)
    if(NOT WIN32 OR TSUNAMI_SIGNING_CERT_SHA1 STREQUAL "")
        message(FATAL_ERROR
            "Signed release requires Windows and TSUNAMI_SIGNING_CERT_SHA1")
    endif()
    configure_file(
        cmake/SignInstalledBinaries.cmake.in
        ${CMAKE_CURRENT_BINARY_DIR}/SignInstalledBinaries.cmake
        @ONLY)
    install(SCRIPT ${CMAKE_CURRENT_BINARY_DIR}/SignInstalledBinaries.cmake)
endif()
install(SCRIPT ${CMAKE_CURRENT_BINARY_DIR}/GenerateReleaseMetadata.cmake)

set(CPACK_PACKAGE_NAME "NskTSH-TsunamiSimUI")
set(CPACK_PACKAGE_VENDOR "NskTSH")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY
    "Versioned NskTSH tsunami simulation launcher and result viewer")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_FILE_NAME
    "${CPACK_PACKAGE_NAME}-${PROJECT_VERSION}-${CMAKE_SYSTEM_NAME}-${CMAKE_SYSTEM_PROCESSOR}")
set(CPACK_GENERATOR "ZIP")
set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY ON)
configure_file(
    "${CMAKE_SOURCE_DIR}/LICENSE"
    "${CMAKE_CURRENT_BINARY_DIR}/LICENSE.txt"
    COPYONLY)
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_BINARY_DIR}/LICENSE.txt")
if(WIN32)
    set(CPACK_GENERATOR "ZIP;WIX")
    set(CPACK_PACKAGE_INSTALL_DIRECTORY "NskTSH/TsunamiSimUI")
    set(CPACK_PACKAGE_EXECUTABLES
        "TsunamiSimUI" "Tsunami Simulator UI")
    set(CPACK_WIX_VERSION 4)
    set(CPACK_WIX_UPGRADE_GUID "DDF9FBB6-7C39-4FCF-B6D4-FD13CF2184C6")
    set(CPACK_WIX_ARCHITECTURE x64)
    set(CPACK_WIX_INSTALL_SCOPE perMachine)
    set(CPACK_WIX_PROGRAM_MENU_FOLDER "NskTSH")
endif()
configure_file(
    "${CMAKE_SOURCE_DIR}/cmake/CPackProjectConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/CPackProjectConfig.cmake"
    @ONLY)
set(CPACK_PROJECT_CONFIG_FILE
    "${CMAKE_CURRENT_BINARY_DIR}/CPackProjectConfig.cmake")
include(CPack)

if(BUILD_TESTING)
    add_executable(TsunamiUiContractTests
        tests/RunContractTests.cpp
    )
    target_include_directories(TsunamiUiContractTests PRIVATE
        ${CMAKE_SOURCE_DIR}/src
    )
    target_link_libraries(TsunamiUiContractTests
        TsunamiUiRunContract
        Qt6::Test
    )
    if(WIN32)
        # Keep contract tests runnable from a clean developer shell. Relying on
        # an ambient Qt PATH can otherwise surface as a modal loader failure
        # that leaves CTest waiting indefinitely.
        add_custom_command(TARGET TsunamiUiContractTests POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_FILE:Qt6::Core>
                $<TARGET_FILE:Qt6::Test>
                $<TARGET_FILE_DIR:TsunamiUiContractTests>
            VERBATIM)
    endif()
    if(MSVC)
        target_compile_options(TsunamiUiContractTests PRIVATE /W4 /WX /permissive-)
    else()
        target_compile_options(TsunamiUiContractTests PRIVATE
            -Wall -Wextra -Wpedantic -Werror)
    endif()
    add_test(NAME TsunamiUiContractTests COMMAND TsunamiUiContractTests)

    add_executable(TsunamiUiWorkspaceRendererTests
        tests/WorkspaceRendererTests.cpp
        src/model/Project.cpp
        src/model/GridDataset.cpp
        src/model/ParameterSet.cpp
        src/model/RunSession.cpp
        src/io/AsyncGridLoader.cpp
        src/io/AsyncResultLoader.cpp
        src/io/BinaryCache.cpp
        src/geo/TileProvider.cpp
        src/ui/MainWindow.cpp
        src/ui/ParameterEditorWidget.cpp
        src/ui/GridViewerWidget.cpp
        src/ui/GridScene.cpp
        src/ui/GradientEditor.cpp
        src/ui/CoastHistogramTool.cpp
        src/ui/ProfileTool.cpp
        src/ui/AnimationPlayer.cpp
        src/ui/SimulationRunnerWidget.cpp
    )
    target_include_directories(TsunamiUiWorkspaceRendererTests PRIVATE
        ${CMAKE_SOURCE_DIR}/src
    )
    target_link_libraries(TsunamiUiWorkspaceRendererTests PRIVATE
        TsunamiUiRunContract
        NskTSH::tsunami-io
        Qt6::Widgets
        Qt6::Network
        Qt6::Concurrent
        Qt6::Test
    )
    if(WIN32)
        target_link_libraries(TsunamiUiWorkspaceRendererTests PRIVATE Dbghelp)
    endif()
    if(WIN32)
        add_custom_command(TARGET TsunamiUiWorkspaceRendererTests POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_FILE:Qt6::Core>
                $<TARGET_FILE:Qt6::Gui>
                $<TARGET_FILE:Qt6::Widgets>
                $<TARGET_FILE:Qt6::Network>
                $<TARGET_FILE:Qt6::Test>
                $<TARGET_FILE_DIR:TsunamiUiWorkspaceRendererTests>
            VERBATIM)
    endif()
    if(MSVC)
        target_compile_options(TsunamiUiWorkspaceRendererTests PRIVATE
            /W4 /WX /permissive-)
    else()
        target_compile_options(TsunamiUiWorkspaceRendererTests PRIVATE
            -Wall -Wextra -Wpedantic -Werror)
    endif()
    add_test(NAME TsunamiUiWorkspaceRendererTests
        COMMAND TsunamiUiWorkspaceRendererTests)
    if(WIN32)
        set(_workspace_test_platform windows)
    else()
        set(_workspace_test_platform offscreen)
    endif()
    set_tests_properties(TsunamiUiWorkspaceRendererTests PROPERTIES
        LABELS "ui;workspace;renderer"
        ENVIRONMENT "QT_QPA_PLATFORM=${_workspace_test_platform}"
        TIMEOUT 60)
    if(WIN32)
        find_program(POWERSHELL_EXECUTABLE powershell.exe REQUIRED)
        add_test(NAME PortableReleaseVerifierTests
            COMMAND ${POWERSHELL_EXECUTABLE}
                -NoProfile -ExecutionPolicy Bypass
                -File ${CMAKE_SOURCE_DIR}/tests/PortableReleaseVerifierTests.ps1
                -Verifier ${CMAKE_SOURCE_DIR}/scripts/Verify-PortableRelease.ps1)
        set_tests_properties(PortableReleaseVerifierTests PROPERTIES
            LABELS "package;release;security")
        add_test(NAME AppLocalRuntimeAuditTests
            COMMAND ${POWERSHELL_EXECUTABLE}
                -NoProfile -ExecutionPolicy Bypass
                -File ${CMAKE_SOURCE_DIR}/tests/AppLocalRuntimeAuditTests.ps1
                -Auditor ${CMAKE_SOURCE_DIR}/scripts/Verify-AppLocalRuntime.ps1
                -RuntimeRoot $<TARGET_FILE_DIR:TsunamiSimUI>)
        set_tests_properties(AppLocalRuntimeAuditTests PROPERTIES
            LABELS "package;release;runtime;security"
            TIMEOUT 60)
        # The verifier requires bin/tools and bin/simulator to be populated, and
        # only a three-way bundle configuration installs them. Registering this
        # test without that condition makes it unsatisfiable in the default
        # build, which reports a red suite for a package nobody asked for.
        if(_toolchain_bundle_count EQUAL 3)
            add_test(NAME PortableReleaseRuntimeSmoke
                COMMAND ${POWERSHELL_EXECUTABLE}
                    -NoProfile -ExecutionPolicy Bypass
                    -File ${CMAKE_SOURCE_DIR}/tests/PortableReleaseRuntimeSmoke.ps1
                    -Cpack ${CMAKE_CPACK_COMMAND}
                    -CpackConfig ${CMAKE_BINARY_DIR}/CPackConfig.cmake
                    -Verifier ${CMAKE_SOURCE_DIR}/scripts/Verify-PortableRelease.ps1
                    -Configuration Release)
            set_tests_properties(PortableReleaseRuntimeSmoke PROPERTIES
                LABELS "package;release;runtime"
                TIMEOUT 180)
        endif()
    endif()
endif()
