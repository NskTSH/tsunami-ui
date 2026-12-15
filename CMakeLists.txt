cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/ReleaseVersion.cmake")
project(TsunamiSimUI VERSION "${TSUNAMI_UI_RELEASE_VERSION}" LANGUAGES C CXX)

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
set(TSUNAMI_CPU_EXECUTABLE "" CACHE FILEPATH
    "Optional consolidated tsunami-cpu executable; exclusive with the legacy three-tool bundle")
set(TSUNAMI_SIMULATOR_SOURCE_DIR "${CMAKE_SOURCE_DIR}/../tsunami-simulator" CACHE PATH
    "Simulator checkout whose package-time source identity accompanies bundled tools")
option(TSUNAMI_BUILD_COASTAL_STRUCTURES_REFERENCE
    "Build the optional experimental CPU FV structures provider from the simulator checkout"
    OFF)
option(TSUNAMI_BUNDLE_COASTAL_STRUCTURES_REFERENCE
    "Include the separately licensed reference provider in a local install/package"
    OFF)
if(TSUNAMI_BUNDLE_COASTAL_STRUCTURES_REFERENCE AND NOT TSUNAMI_BUILD_COASTAL_STRUCTURES_REFERENCE)
    message(FATAL_ERROR "Bundling the reference structures provider requires TSUNAMI_BUILD_COASTAL_STRUCTURES_REFERENCE")
endif()
if(WIN32)
    find_program(TSUNAMI_POWERSHELL_EXECUTABLE powershell.exe REQUIRED)
    get_filename_component(_windows_powershell_directory
        "${TSUNAMI_POWERSHELL_EXECUTABLE}" DIRECTORY)
    set(_windows_powershell_modules "${_windows_powershell_directory}/Modules")
endif()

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
    # Only directories containing shipped executables need a CRT set. The
    # standalone UI has scripts under tools/ but no simulator executable.
    # Strict complete/exclusive CLI-layout validation follows below.
    set(_runtime_destinations ${CMAKE_INSTALL_BINDIR})
    if(NOT TSUNAMI_CONFIG_EXECUTABLE STREQUAL "" OR
       NOT TSUNAMI_RUNNER_EXECUTABLE STREQUAL "")
        list(APPEND _runtime_destinations ${CMAKE_INSTALL_BINDIR}/tools)
    endif()
    if(NOT TSUNAMI_CPU_EXECUTABLE STREQUAL "" OR
       NOT TSUNAMI_BACKEND_EXECUTABLE STREQUAL "")
        list(APPEND _runtime_destinations ${CMAKE_INSTALL_BINDIR}/simulator)
    endif()
    foreach(_runtime_destination IN LISTS _runtime_destinations)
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

find_package(Qt6 REQUIRED COMPONENTS Core Widgets Network Concurrent Svg
    OPTIONAL_COMPONENTS LinguistTools)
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
if(TSUNAMI_BUILD_COASTAL_STRUCTURES_REFERENCE)
    set(NSKTSH_SOLVER_SDK_INCLUDE_DIR "${CMAKE_SOURCE_DIR}/solver-sdk/include")
    if(NOT EXISTS "${TSUNAMI_SIMULATOR_SOURCE_DIR}/solver-plugins/coastal-structures-reference/CMakeLists.txt")
        message(FATAL_ERROR "The requested reference structures provider is missing from TSUNAMI_SIMULATOR_SOURCE_DIR")
    endif()
    add_subdirectory("${TSUNAMI_SIMULATOR_SOURCE_DIR}/solver-plugins/coastal-structures-reference"
        "${CMAKE_BINARY_DIR}/coastal-structures-reference")
    if(TSUNAMI_BUNDLE_COASTAL_STRUCTURES_REFERENCE)
        install(TARGETS NskTshCoastalStructuresReference RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}/solvers
            LIBRARY DESTINATION ${CMAKE_INSTALL_BINDIR}/solvers)
        install(FILES "${TSUNAMI_SIMULATOR_SOURCE_DIR}/LICENSE" "${TSUNAMI_SIMULATOR_SOURCE_DIR}/NOTICE"
            DESTINATION licenses/solvers/coastal-structures-reference)
        install(FILES "${TSUNAMI_SIMULATOR_SOURCE_DIR}/solver-plugins/coastal-structures-reference/README.md"
            DESTINATION docs/solvers/coastal-structures-reference)
    endif()
endif()

# Pinned source dependency; custom QFile callbacks keep ZIP I/O Unicode-safe.
add_library(NskTshProjectZip STATIC
    third_party/miniz/miniz.c
    third_party/miniz/miniz_tdef.c
    third_party/miniz/miniz_tinfl.c
    third_party/miniz/miniz_zip.c)
set_target_properties(NskTshProjectZip PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
target_include_directories(NskTshProjectZip PUBLIC ${CMAKE_SOURCE_DIR}/third_party/miniz)
target_compile_definitions(NskTshProjectZip PUBLIC
    MINIZ_NO_STDIO MINIZ_NO_TIME MINIZ_NO_ZLIB_COMPATIBLE_NAMES)
install(FILES third_party/miniz/LICENSE DESTINATION licenses/third-party/miniz)

include(cmake/Hdf5Dependency.cmake)

# The UI/runner protocol is a standalone, Qt-Core-only boundary. Keeping it out
# of the widget executable makes the contract reusable by future queue,
# recovery, CLI and service frontends without linking the visualization stack.
add_library(TsunamiUiRunContract STATIC
    src/solver/SolverLibrary.cpp
    src/solver/SolverGaugeOutput.cpp
    src/solver/SolverNativeOutput.cpp
    src/solver/PreparedSolverInput.cpp
    src/solver/PreparedSolverPorts.cpp
    src/solver/PreparedBuildingGeometry.cpp
    src/solver/SolverBuildingLoadOutput.cpp
    src/model/BuildingLoadSeries.cpp
    src/model/CartesianCrsDeclaration.h
    src/model/NativeResultIndex.cpp
    src/model/NativeResultAnalysis.cpp
    src/model/SolverRunQueueIndex.cpp
    src/model/SolverDispatcherIndex.cpp
    src/model/SolverGridProvenance.cpp
    src/model/ApplicationStateRepository.cpp
    src/model/DiagnosticBundle.cpp
    src/model/InstalledToolchainDiscovery.cpp
    src/model/ParameterSnapshot.cpp
    src/model/GaugeDefinition.cpp
    src/model/GaugeSeries.cpp
    src/model/RunProfile.cpp
    src/model/ScenarioDocument.cpp
    src/model/PreparedDomain.cpp
    src/model/DomainPreparationSpec.cpp
    src/model/LocalDomainPreparation.cpp
    src/model/LocalPreparedMesh.cpp
    src/io/AsyncDomainPreparation.cpp
    src/model/PreparedMeshValidation.cpp
    src/model/PreparedResultGeometry.cpp
    src/model/ResultComparison.cpp
    src/model/ResultDataset.cpp
    src/model/MarigramSeries.cpp
    src/model/RunDiagnostics.cpp
    src/model/ProjectArchive.cpp
    src/model/Hdf5ProjectArchive.cpp
    src/model/ProjectStorage.cpp
    src/model/ProjectMountLease.cpp
    src/model/ProjectAssetPromotion.cpp
    src/io/Hdf5BoundedRead.cpp
    src/io/Hdf5Raster.cpp
    src/io/AsyncProjectStorage.cpp
    src/model/RunnerProcessControl.cpp
    src/model/RunDispatchClaim.cpp
    src/model/RunLifecycleControl.cpp
    src/model/RunCatalog.cpp
    src/model/SolverRunStore.cpp
    src/model/SolverInputSnapshot.cpp
    src/model/RunRequest.cpp
    src/model/RunTelemetry.cpp
    src/model/TerminalResultIndex.cpp
    src/model/TerminalRunManifest.cpp
    src/model/WorkspaceSourceBinding.cpp
    src/model/WorkspaceScenarioDraft.cpp
    src/model/ScenarioDraftMerge.cpp
    src/model/ProjectScenarioAdmission.cpp
    src/model/StrictEngineeringJson.cpp
    src/model/EngineeringAuthoring.cpp
    src/model/EngineeringInterchange.cpp
    src/model/EngineeringDirectoryPackage.cpp
    src/model/RasterSourceSession.cpp
    src/model/RasterWorkspaceSourceAdapter.cpp
    src/model/ScenarioConfigurationView.cpp
    src/model/ApplicationRetirementCoordinator.cpp
    src/model/ProjectRasterRuntime.cpp
    src/model/QtThreadRetirementGroup.cpp
    src/io/EngineeringAssetIo.cpp
    src/model/CanonicalEnvelopeBudget.cpp
    src/model/PreparedDomainRelation.cpp
    src/model/WorkspaceDocument.cpp
    src/model/PaletteReference.cpp
    src/model/ModelDraft.cpp
    src/model/RasterSource.cpp
    src/model/BuildingModel.cpp
    src/model/RfDesignProfile.cpp
)
target_include_directories(TsunamiUiRunContract PUBLIC
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/solver-sdk/include
)
target_link_libraries(TsunamiUiRunContract PUBLIC Qt6::Core NskTSH::tsunami-io)
target_link_libraries(TsunamiUiRunContract PRIVATE NskTshProjectZip NskTshHdf5)
if(MSVC)
    target_compile_options(TsunamiUiRunContract PRIVATE /W4 /WX /permissive-)
else()
    target_compile_options(TsunamiUiRunContract PRIVATE
        -Wall -Wextra -Wpedantic -Werror)
endif()

add_executable(tsunami-ui-package-inspect
    src/tools/RunPackageInspector.cpp
    src/model/GridDataset.cpp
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

add_library(TsunamiUiSolverExecution STATIC
    src/model/SolverRunQueue.cpp
    src/solver/SolverDispatcher.cpp
    src/solver/SolverRunJob.cpp
    src/solver/SolverResultPackage.cpp
    src/solver/SolverHostProtocol.cpp
    src/solver/SolverModelPreflight.cpp
)
target_link_libraries(TsunamiUiSolverExecution PUBLIC TsunamiUiRunContract Qt6::Core)
target_include_directories(TsunamiUiSolverExecution PUBLIC ${CMAKE_SOURCE_DIR}/src)
if(MSVC)
    target_compile_options(TsunamiUiSolverExecution PRIVATE /W4 /WX /permissive-)
else()
    target_compile_options(TsunamiUiSolverExecution PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_executable(NskTshSolverHost src/tools/SolverHostMain.cpp)
target_link_libraries(NskTshSolverHost PRIVATE TsunamiUiSolverExecution Qt6::Core)
if(MSVC)
    target_compile_options(NskTshSolverHost PRIVATE /W4 /WX /permissive-)
    if(TSUNAMI_EMIT_RELEASE_SYMBOLS)
        target_compile_options(NskTshSolverHost PRIVATE $<$<CONFIG:Release>:/Zi>)
        target_link_options(NskTshSolverHost PRIVATE $<$<CONFIG:Release>:/DEBUG:FULL>
            $<$<CONFIG:Release>:/OPT:REF> $<$<CONFIG:Release>:/OPT:ICF>)
    endif()
else()
    target_compile_options(NskTshSolverHost PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
if(WIN32)
    add_custom_command(TARGET NskTshSolverHost POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_FILE:Qt6::Core> $<TARGET_FILE_DIR:NskTshSolverHost> VERBATIM)
endif()

add_library(TsunamiUiAssistantCore STATIC
    src/assistant/AssistantBackend.h
    src/assistant/AssistantSession.cpp
    src/assistant/AssistantStores.cpp
    src/assistant/AssistantToolRegistry.cpp
    src/assistant/CommandLineAgents.cpp
    src/assistant/McpToolServer.cpp
    src/assistant/OpenAiChatBackend.cpp
)
target_include_directories(TsunamiUiAssistantCore PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(TsunamiUiAssistantCore PUBLIC Qt6::Core Qt6::Network)
if(WIN32)
    target_link_libraries(TsunamiUiAssistantCore PRIVATE Advapi32)
endif()
if(MSVC)
    target_compile_options(TsunamiUiAssistantCore PRIVATE /W4 /WX /permissive-)
else()
    target_compile_options(TsunamiUiAssistantCore PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

add_library(TsunamiUiWorkspace STATIC
    src/model/ProjectIoRuntimeBinding.cpp
    src/ui/ScenarioAuthoringCoordinator.cpp
    src/ui/EngineeringPanel.cpp
    src/ui/EngineeringWorkflowController.cpp
    src/ui/EngineeringUiAdapters.cpp
    src/model/CanonicalScenarioCapture.cpp
    src/model/ScenarioRevisionLedger.cpp
    src/model/CanonicalScenarioExport.cpp
    # Model layer
    src/model/Project.cpp
    src/model/ProjectNode.cpp
    src/model/ParameterSet.cpp
    src/model/GridDataset.cpp
    src/model/RunSession.cpp

    # IO layer
    src/io/AsyncGridLoader.cpp
    src/io/AsyncPackageLoader.cpp
    src/io/AsyncResultLoader.cpp
    src/io/BinaryCache.cpp

    # Geo layer (Reprojection is header-only)
    src/geo/TileProvider.cpp

    # UI layer
    src/ui/MainWindow.cpp
    src/ui/BuildingEditor.cpp
    src/ui/ParameterEditorWidget.cpp
    src/ui/GridViewerWidget.cpp
    src/ui/MapToolBox.cpp
    src/ui/map_tool_icons.qrc
    src/ui/object_tree_icons.qrc
    src/ui/GridScene.cpp
    src/ui/GradientEditor.cpp
    src/ui/MapLegend.cpp
    src/ui/ColorScheme.cpp
    src/ui/ColorSchemeCatalog.cpp
    src/ui/ColorScaleWidget.cpp
    src/ui/ColorSchemeEditor.cpp
    src/ui/HybridOverlay.cpp
    src/ui/PropertyGrid.cpp
    src/ui/LayerPropertiesWidget.cpp
    src/ui/ObjectTreeWidget.cpp
    src/ui/LayerListWidget.cpp
    src/ui/Localization.cpp
    src/assistant/AssistantDock.cpp
    src/assistant/WorkspaceAssistantHost.cpp
    src/ui/CoastHistogramTool.cpp
    src/ui/ProfileTool.cpp
    src/ui/AnimationPlayer.cpp
    src/ui/SimulationRunnerWidget.cpp
    src/ui/RunProfileEditor.cpp
    src/ui/GaugePanel.cpp
    src/ui/MarigramTool.cpp
    src/ui/AsyncScenarioSave.cpp
    src/ui/ScenarioEditor.cpp
    src/ui/DomainBuilderWidget.cpp
    src/ui/DomainHierarchyEditor.cpp
    src/ui/AnalysisExport.cpp
    src/ui/AnalysisPanel.cpp
    src/ui/NativeAnalysisPanel.cpp
    src/ui/BuildingLoadPanel.cpp
    src/ui/BuildingResultMap.cpp
    src/ui/ProjectStorageDialog.cpp
    src/ui/WorkspaceMapTools.cpp
    src/ui/BuildingMapTools.cpp
    src/ui/BuildingMapController.cpp
    src/ui/DataSourceInspector.cpp
    src/ui/PreparedDomainInspector.cpp
    src/ui/DomainMapTools.cpp
    src/ui/DomainMapController.cpp
)
target_include_directories(TsunamiUiWorkspace PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(TsunamiUiWorkspace PUBLIC TsunamiUiRunContract TsunamiUiSolverExecution
    NskTSH::tsunami-io Qt6::Widgets Qt6::Network Qt6::Concurrent Qt6::Svg)
target_link_libraries(TsunamiUiWorkspace PUBLIC TsunamiUiAssistantCore)
add_dependencies(TsunamiUiWorkspace NskTshSolverHost)
if(MSVC)
    target_compile_options(TsunamiUiWorkspace PRIVATE /W4 /WX /permissive-)
    if(TSUNAMI_EMIT_RELEASE_SYMBOLS)
        target_compile_options(TsunamiUiWorkspace PRIVATE $<$<CONFIG:Release>:/Zi>)
    endif()
else()
    target_compile_options(TsunamiUiWorkspace PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_executable(TsunamiSimUI src/main.cpp src/app/Application.cpp src/app/CrashDumpHandler.cpp)
add_dependencies(TsunamiSimUI NskTshSolverHost)
target_link_libraries(TsunamiSimUI TsunamiUiWorkspace)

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
        COMMAND "${CMAKE_COMMAND}" -E env
            "PSModulePath=${_windows_powershell_modules}"
            "${TSUNAMI_POWERSHELL_EXECUTABLE}"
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
# "viewer" is the standalone preparation/application host with optional DLL
# providers. It does not require an installed numerical solver or CLI toolchain.
set(TSUNAMI_TOOLCHAIN_LAYOUT "viewer")
set(_toolchain_bundle_enabled OFF)
if(NOT TSUNAMI_CPU_EXECUTABLE STREQUAL "")
    if(NOT _toolchain_bundle_count EQUAL 0)
        message(FATAL_ERROR "Choose consolidated tsunami-cpu or the legacy three-tool bundle, not both")
    endif()
    get_filename_component(_cpu_name "${TSUNAMI_CPU_EXECUTABLE}" NAME)
    if(WIN32 AND NOT _cpu_name STREQUAL "tsunami-cpu.exe")
        message(FATAL_ERROR "The consolidated Windows executable must be named tsunami-cpu.exe")
    endif()
    set(_toolchain_bundle_values "${TSUNAMI_CPU_EXECUTABLE}")
    set(TSUNAMI_TOOLCHAIN_LAYOUT "consolidated-cpu")
    set(_toolchain_bundle_enabled ON)
elseif(_toolchain_bundle_count EQUAL 3)
    set(TSUNAMI_TOOLCHAIN_LAYOUT "legacy-three-tool")
    set(_toolchain_bundle_enabled ON)
endif()
if(_toolchain_bundle_enabled)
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

install(TARGETS TsunamiSimUI tsunami-ui-package-inspect NskTshSolverHost
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
install(FILES LICENSE NOTICE DESTINATION licenses)
install(FILES solver-sdk/include/nsktsh_solver_api.h solver-sdk/include/nsktsh_solver_api_v2.h solver-sdk/include/nsktsh_solver_api_v3.h
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/nsktsh-solver)
# Install only the public SDK sources, never a local example build directory or
# a conformance DLL which could be mistaken for an admitted numerical provider.
set(_solver_sdk_destination ${CMAKE_INSTALL_DATADIR}/TsunamiSimUI/solver-sdk)
install(FILES solver-sdk/README.md LICENSE DESTINATION ${_solver_sdk_destination})
install(FILES solver-sdk/include/nsktsh_solver_api.h solver-sdk/include/nsktsh_solver_api_v2.h solver-sdk/include/nsktsh_solver_api_v3.h DESTINATION ${_solver_sdk_destination}/include)
install(FILES solver-sdk/examples/CMakeLists.txt solver-sdk/examples/sdk_example_solver.c solver-sdk/examples/sdk_example_solver_v2.c solver-sdk/examples/sdk_example_solver_v3.c
    DESTINATION ${_solver_sdk_destination}/examples)
configure_file(README.md "${CMAKE_CURRENT_BINARY_DIR}/install-docs/README.md" COPYONLY)
file(READ "${CMAKE_CURRENT_BINARY_DIR}/install-docs/README.md" _installed_readme)
string(REPLACE "solver-sdk/" "${_solver_sdk_destination}/" _installed_readme "${_installed_readme}")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/install-docs/README.md" "${_installed_readme}")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/install-docs/README.md" DESTINATION .)
# Keep the linked documentation together. Engineering source anchors refer to
# a source checkout; local guide/roadmap links and the public SDK work directly
# in the installed distribution as well.
foreach(_ui_document IN ITEMS RELEASE_ACCEPTANCE UPDATE_POLICY PROJECT_STORAGE
    HDF5_STORAGE PRODUCTION_READINESS BUILDING_WORKFLOW SOLVER_PLUGIN_ARCHITECTURE
    UI_ROADMAP UI_CODE_MAP UI_BUILDINGS_RF QT_DEVELOPMENT_PLAN_2026-09-22
    DYNAMIC_MESH_LTS_DG)
    configure_file("docs/${_ui_document}.md"
        "${CMAKE_CURRENT_BINARY_DIR}/install-docs/${_ui_document}.md" COPYONLY)
    file(READ "${CMAKE_CURRENT_BINARY_DIR}/install-docs/${_ui_document}.md" _installed_ui_document)
    string(REPLACE "../solver-sdk/" "../${_solver_sdk_destination}/"
        _installed_ui_document "${_installed_ui_document}")
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/install-docs/${_ui_document}.md" "${_installed_ui_document}")
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/install-docs/${_ui_document}.md" DESTINATION docs)
endforeach()
configure_file(cmake/InstallReleaseNotices.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/InstallReleaseNotices.cmake @ONLY)
install(PROGRAMS
    scripts/Verify-AppLocalRuntime.ps1
    scripts/Verify-PortableRelease.ps1
    scripts/Verify-WindowsInstaller.ps1
    DESTINATION ${CMAKE_INSTALL_BINDIR}/tools)
if(MSVC AND TSUNAMI_EMIT_RELEASE_SYMBOLS)
    install(FILES
        $<TARGET_PDB_FILE:TsunamiSimUI>
        $<TARGET_PDB_FILE:tsunami-ui-package-inspect>
        $<TARGET_PDB_FILE:NskTshSolverHost>
        DESTINATION symbols)
endif()
if(_toolchain_bundle_count EQUAL 3)
    install(FILES
        "${TSUNAMI_CONFIG_EXECUTABLE}"
        "${TSUNAMI_RUNNER_EXECUTABLE}"
        DESTINATION ${CMAKE_INSTALL_BINDIR}/tools)
    install(FILES "${TSUNAMI_BACKEND_EXECUTABLE}"
        DESTINATION ${CMAKE_INSTALL_BINDIR}/simulator)
endif()
if(NOT TSUNAMI_CPU_EXECUTABLE STREQUAL "")
    install(FILES "${TSUNAMI_CPU_EXECUTABLE}"
        DESTINATION ${CMAKE_INSTALL_BINDIR}/simulator)
endif()
if(_bundled_symbol_files)
    install(FILES ${_bundled_symbol_files} DESTINATION symbols)
endif()

qt_generate_deploy_app_script(
    TARGET TsunamiSimUI
    OUTPUT_SCRIPT tsunami_ui_deploy_script
    NO_TRANSLATIONS
    NO_UNSUPPORTED_PLATFORM_ERROR)
install(SCRIPT ${tsunami_ui_deploy_script})
install(SCRIPT ${CMAKE_CURRENT_BINARY_DIR}/InstallReleaseNotices.cmake)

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
    "NskTSH data preparation, optional solver-library host and result visualization")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_FILE_NAME
    "${CPACK_PACKAGE_NAME}-${PROJECT_VERSION}-${CMAKE_SYSTEM_NAME}-${CMAKE_SYSTEM_PROCESSOR}")
set(CPACK_GENERATOR "ZIP")
# Ship one application payload. Empty components registered by dependencies
# otherwise generate duplicate INSTALL_ROOT components in the WiX backend.
set(CPACK_MONOLITHIC_INSTALL ON)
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
    add_test(NAME ReleaseVersionTests
        COMMAND "${CMAKE_COMMAND}"
            "-DVERSION_MODULE:FILEPATH=${CMAKE_CURRENT_SOURCE_DIR}/cmake/ReleaseVersion.cmake"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/ReleaseVersionTests.cmake")
    set_tests_properties(ReleaseVersionTests PROPERTIES
        LABELS "package;release;version" TIMEOUT 60)

    # Real independent C modules prove the public ABI without Qt/HDF5 linkage.
    # The SDK example is a contract fixture, never installed as a physical solver.
    add_library(SolverSdkExample SHARED solver-sdk/examples/sdk_example_solver.c)
    add_library(SolverSdkExampleV2 SHARED solver-sdk/examples/sdk_example_solver_v2.c)
    add_library(SolverSdkExampleV3 SHARED solver-sdk/examples/sdk_example_solver_v3.c)
    add_library(SolverSdkV2Only SHARED solver-sdk/examples/sdk_example_solver_v2.c)
    target_compile_definitions(SolverSdkV2Only PRIVATE NSKTSH_SOLVER_V2_ONLY)
    add_library(SolverAbiMismatch SHARED tests/solver-plugins/abi_mismatch.c)
    add_library(SolverMissingExport SHARED tests/solver-plugins/missing_export.c)
    add_library(SolverMalformed SHARED tests/solver-plugins/malformed_descriptor.c)
    add_library(SolverMalformedV3 SHARED tests/solver-plugins/malformed_v3.c)
    add_library(SolverInvalidFrame SHARED tests/solver-plugins/invalid_frame.c)
    add_library(SolverWrongThread SHARED tests/solver-plugins/wrong_thread.cpp)
    add_library(SolverCrashQuery SHARED tests/solver-plugins/crash_query.c)
    add_library(SolverHangQuery SHARED tests/solver-plugins/hang_query.c)
    add_library(SolverCrashSolve SHARED tests/solver-plugins/crash_solve.c)
    add_library(SolverHangSolve SHARED tests/solver-plugins/hang_solve.c)
    find_package(Threads REQUIRED)
    target_link_libraries(SolverWrongThread PRIVATE Threads::Threads)
    foreach(_solver_fixture IN ITEMS SolverSdkExample SolverSdkExampleV2 SolverSdkExampleV3 SolverSdkV2Only SolverAbiMismatch SolverMissingExport SolverMalformed SolverMalformedV3 SolverInvalidFrame SolverWrongThread SolverCrashQuery SolverHangQuery SolverCrashSolve SolverHangSolve)
        target_include_directories(${_solver_fixture} PRIVATE ${CMAKE_SOURCE_DIR}/solver-sdk/include)
        set_target_properties(${_solver_fixture} PROPERTIES
            AUTOMOC OFF AUTOUIC OFF AUTORCC OFF C_STANDARD 11 C_STANDARD_REQUIRED ON)
        if(MSVC)
            target_compile_options(${_solver_fixture} PRIVATE /W4 /WX)
        else()
            target_compile_options(${_solver_fixture} PRIVATE -Wall -Wextra -Wpedantic -Werror)
            target_link_libraries(${_solver_fixture} PRIVATE m)
        endif()
    endforeach()
    function(configure_solver_fixture_paths _target)
        target_compile_definitions(${_target} PRIVATE
            NSKTSH_TEST_SOLVER_VALID="$<TARGET_FILE:SolverSdkExample>"
            NSKTSH_TEST_SOLVER_V2="$<TARGET_FILE:SolverSdkExampleV2>"
            NSKTSH_TEST_SOLVER_V3="$<TARGET_FILE:SolverSdkExampleV3>"
            NSKTSH_TEST_SOLVER_V2_ONLY="$<TARGET_FILE:SolverSdkV2Only>"
            NSKTSH_TEST_SOLVER_ABI_MISMATCH="$<TARGET_FILE:SolverAbiMismatch>"
            NSKTSH_TEST_SOLVER_MISSING_EXPORT="$<TARGET_FILE:SolverMissingExport>"
            NSKTSH_TEST_SOLVER_MALFORMED="$<TARGET_FILE:SolverMalformed>"
            NSKTSH_TEST_SOLVER_MALFORMED_V3="$<TARGET_FILE:SolverMalformedV3>"
            NSKTSH_TEST_SOLVER_INVALID_FRAME="$<TARGET_FILE:SolverInvalidFrame>"
            NSKTSH_TEST_SOLVER_WRONG_THREAD="$<TARGET_FILE:SolverWrongThread>")
        target_compile_definitions(${_target} PRIVATE
            NSKTSH_TEST_SOLVER_HOST="$<TARGET_FILE:NskTshSolverHost>"
            NSKTSH_TEST_SOLVER_CRASH_QUERY="$<TARGET_FILE:SolverCrashQuery>"
            NSKTSH_TEST_SOLVER_HANG_QUERY="$<TARGET_FILE:SolverHangQuery>"
            NSKTSH_TEST_SOLVER_CRASH_SOLVE="$<TARGET_FILE:SolverCrashSolve>"
            NSKTSH_TEST_SOLVER_HANG_SOLVE="$<TARGET_FILE:SolverHangSolve>")
        add_dependencies(${_target} NskTshSolverHost SolverSdkExample SolverSdkExampleV2 SolverSdkExampleV3 SolverSdkV2Only SolverAbiMismatch SolverMissingExport SolverMalformed SolverMalformedV3 SolverInvalidFrame SolverWrongThread SolverCrashQuery SolverHangQuery SolverCrashSolve SolverHangSolve)
        if(TSUNAMI_BUILD_COASTAL_STRUCTURES_REFERENCE)
            target_compile_definitions(${_target} PRIVATE
                NSKTSH_TEST_STRUCTURES_SOLVER="$<TARGET_FILE:NskTshCoastalStructuresReference>")
            add_dependencies(${_target} NskTshCoastalStructuresReference)
        endif()
    endfunction()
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
    function(add_ui_qt_test _target)
        add_test(NAME ${_target} COMMAND "${CMAKE_COMMAND}"
            "-DTEST_EXECUTABLE=$<TARGET_FILE:${_target}>"
            "-DREPORT_PATH=${CMAKE_BINARY_DIR}/test-reports/${_target}.txt"
            ${ARGN} -P "${CMAKE_SOURCE_DIR}/tests/RunQtTest.cmake")
    endfunction()
    add_ui_qt_test(TsunamiUiContractTests)

    add_executable(TsunamiUiAssistantCoreTests tests/AssistantCoreTests.cpp)
    target_link_libraries(TsunamiUiAssistantCoreTests PRIVATE TsunamiUiAssistantCore Qt6::Test)
    if(MSVC)
        target_compile_options(TsunamiUiAssistantCoreTests PRIVATE /W4 /WX /permissive-)
    else()
        target_compile_options(TsunamiUiAssistantCoreTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
    if(WIN32)
        add_custom_command(TARGET TsunamiUiAssistantCoreTests POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_FILE:Qt6::Core> $<TARGET_FILE:Qt6::Network> $<TARGET_FILE:Qt6::Test>
                $<TARGET_FILE_DIR:TsunamiUiAssistantCoreTests> VERBATIM)
    endif()
    add_ui_qt_test(TsunamiUiAssistantCoreTests)
    set_tests_properties(TsunamiUiAssistantCoreTests PROPERTIES TIMEOUT 60 LABELS "assistant")

    # Claude Code / Codex stand-in: same arguments and JSON lines, real MCP calls.
    add_executable(TsunamiUiFakeAgentCli tests/FakeAgentCli.cpp)
    target_link_libraries(TsunamiUiFakeAgentCli PRIVATE Qt6::Core Qt6::Network)
    add_executable(TsunamiUiAssistantAgentTests tests/AssistantAgentTests.cpp)
    target_link_libraries(TsunamiUiAssistantAgentTests PRIVATE TsunamiUiAssistantCore Qt6::Test)
    target_compile_definitions(TsunamiUiAssistantAgentTests PRIVATE
        "FAKE_AGENT_CLI=\"$<TARGET_FILE:TsunamiUiFakeAgentCli>\"")
    add_dependencies(TsunamiUiAssistantAgentTests TsunamiUiFakeAgentCli)
    foreach(_agent_target IN ITEMS TsunamiUiFakeAgentCli TsunamiUiAssistantAgentTests)
        if(MSVC)
            target_compile_options(${_agent_target} PRIVATE /W4 /WX /permissive-)
        else()
            target_compile_options(${_agent_target} PRIVATE -Wall -Wextra -Wpedantic -Werror)
        endif()
        if(WIN32)
            add_custom_command(TARGET ${_agent_target} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    $<TARGET_FILE:Qt6::Core> $<TARGET_FILE:Qt6::Network> $<TARGET_FILE:Qt6::Test>
                    $<TARGET_FILE_DIR:${_agent_target}> VERBATIM)
        endif()
    endforeach()
    add_ui_qt_test(TsunamiUiAssistantAgentTests)
    set_tests_properties(TsunamiUiAssistantAgentTests PROPERTIES TIMEOUT 180 LABELS "assistant")

    foreach(_solver_model IN ITEMS SolverLibrary PreparedSolverInput SolverRunJob PreparedSolverPorts SolverResultPackageV2 SolverRunJobV2 SolverProcessIsolation SolverModelPreflight)
        set(_solver_test_target "TsunamiUi${_solver_model}Tests")
        add_executable(${_solver_test_target} tests/${_solver_model}Tests.cpp)
        if(_solver_model STREQUAL "SolverLibrary")
            target_link_libraries(${_solver_test_target} PRIVATE TsunamiUiRunContract Qt6::Test)
        else()
            target_link_libraries(${_solver_test_target} PRIVATE TsunamiUiWorkspace Qt6::Test)
        endif()
        configure_solver_fixture_paths(${_solver_test_target})
        if(MSVC)
            target_compile_options(${_solver_test_target} PRIVATE /W4 /WX /permissive-)
        else()
            target_compile_options(${_solver_test_target} PRIVATE -Wall -Wextra -Wpedantic -Werror)
        endif()
        if(WIN32)
            add_custom_command(TARGET ${_solver_test_target} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    $<TARGET_FILE:Qt6::Core> $<TARGET_FILE:Qt6::Test>
                    $<TARGET_FILE_DIR:${_solver_test_target}> VERBATIM)
        endif()
        add_ui_qt_test(${_solver_test_target})
        set_tests_properties(${_solver_test_target} PROPERTIES TIMEOUT 90 LABELS "solver;plugin;api")
        if(_solver_model STREQUAL "SolverRunJobV2")
            # The V2 protocol matrix starts a separate owned job for every
            # negative-control row; each operation retains its 20 s assertion.
            set_tests_properties(${_solver_test_target} PROPERTIES TIMEOUT 180)
        endif()
    endforeach()

    foreach(_structures_model IN ITEMS PreparedBuildingGeometry SolverBuildingLoadOutput)
        set(_structures_test "TsunamiUi${_structures_model}Tests")
        add_executable(${_structures_test} tests/Test${_structures_model}.cpp)
        target_link_libraries(${_structures_test} PRIVATE TsunamiUiRunContract Qt6::Test)
        if(_structures_model STREQUAL "SolverBuildingLoadOutput")
            target_link_libraries(${_structures_test} PRIVATE TsunamiUiWorkspace)
        endif()
        if(MSVC)
            target_compile_options(${_structures_test} PRIVATE /W4 /WX /permissive-)
        else()
            target_compile_options(${_structures_test} PRIVATE -Wall -Wextra -Wpedantic -Werror)
        endif()
        if(WIN32)
            add_custom_command(TARGET ${_structures_test} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:Qt6::Core> $<TARGET_FILE:Qt6::Test>
                    $<TARGET_FILE_DIR:${_structures_test}> VERBATIM)
        endif()
        add_ui_qt_test(${_structures_test})
        set_tests_properties(${_structures_test} PROPERTIES TIMEOUT 90 LABELS "solver;structures;api")
    endforeach()

    add_executable(TsunamiUiProjectPersistenceTests
        tests/ProjectPersistenceTests.cpp
        src/model/Project.cpp
        src/model/ProjectNode.cpp
        src/model/ProjectIoRuntimeBinding.cpp
        src/model/GridDataset.cpp
        src/model/ParameterSet.cpp
        src/io/AsyncPackageLoader.cpp
    )
    target_include_directories(TsunamiUiProjectPersistenceTests PRIVATE
        ${CMAKE_SOURCE_DIR}/src)
    target_link_libraries(TsunamiUiProjectPersistenceTests PRIVATE
        TsunamiUiRunContract NskTSH::tsunami-io Qt6::Test)
    if(MSVC)
        target_compile_options(TsunamiUiProjectPersistenceTests PRIVATE /W4 /WX /permissive-)
    else()
        target_compile_options(TsunamiUiProjectPersistenceTests PRIVATE
            -Wall -Wextra -Wpedantic -Werror)
    endif()
    if(WIN32)
        add_custom_command(TARGET TsunamiUiProjectPersistenceTests POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_FILE:Qt6::Core> $<TARGET_FILE:Qt6::Test>
                $<TARGET_FILE_DIR:TsunamiUiProjectPersistenceTests>
            VERBATIM)
    endif()
    add_ui_qt_test(TsunamiUiProjectPersistenceTests)
    set_tests_properties(TsunamiUiProjectPersistenceTests PROPERTIES TIMEOUT 60)

    foreach(_model IN ITEMS RasterSource ModelDraft ParameterSet GridDataset ResultDataset RunProfile Gauge ScenarioDocument PreparedDomain PreparedMeshValidation AsyncPackageLoader WorkspaceEditing ProjectArchive ProjectStorage ProjectMountLease ProjectAssetPromotion Hdf5ProjectArchive Hdf5Raster Hdf5BoundedRead Hdf5Guard LocalDomainPreparation SolverInputSnapshot SolverRunStore NativeResultIndex NativeResultAnalysis SolverGridProvenance SolverGaugeOutput SolverNativeOutput ApplicationRetirement QtThreadRetirement CanonicalEnvelopeBudget PreparedCanonicalObject)
        set(_test_target "TsunamiUi${_model}Tests")
        add_executable(${_test_target} tests/${_model}Tests.cpp)
        if(_model STREQUAL "ParameterSet" OR _model STREQUAL "GridDataset")
            target_sources(${_test_target} PRIVATE src/model/${_model}.cpp)
        endif()
        if(_model STREQUAL "GridDataset")
            target_sources(${_test_target} PRIVATE src/io/AsyncGridLoader.cpp)
        endif()
        if(_model STREQUAL "AsyncPackageLoader" OR _model STREQUAL "WorkspaceEditing")
            target_sources(${_test_target} PRIVATE src/io/AsyncPackageLoader.cpp
                src/model/Project.cpp src/model/ProjectNode.cpp src/model/ProjectIoRuntimeBinding.cpp
                src/model/ParameterSet.cpp src/model/GridDataset.cpp)
        endif()
        target_include_directories(${_test_target} PRIVATE ${CMAKE_SOURCE_DIR}/src)
        target_link_libraries(${_test_target} PRIVATE
            TsunamiUiRunContract NskTSH::tsunami-io Qt6::Test)
        if(_model STREQUAL "ProjectArchive")
            target_link_libraries(${_test_target} PRIVATE NskTshProjectZip)
        endif()
        if(_model MATCHES "^Hdf5")
            target_link_libraries(${_test_target} PRIVATE NskTshHdf5)
        endif()
        if(MSVC)
            target_compile_options(${_test_target} PRIVATE /W4 /WX /permissive-)
        else()
            target_compile_options(${_test_target} PRIVATE -Wall -Wextra -Wpedantic -Werror)
        endif()
        if(WIN32)
            add_custom_command(TARGET ${_test_target} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    $<TARGET_FILE:Qt6::Core> $<TARGET_FILE:Qt6::Test>
                    $<TARGET_FILE_DIR:${_test_target}>
                VERBATIM)
        endif()
        add_ui_qt_test(${_test_target})
        set_tests_properties(${_test_target} PROPERTIES TIMEOUT 60)
        if(_model STREQUAL "ProjectAssetPromotion")
            # Exercise the actual 20000-entry boundary on the filesystem,
            # including ownership checks and cleanup of the complete fixture.
            set_tests_properties(${_test_target} PROPERTIES TIMEOUT 300 LABELS "storage;limits")
        endif()
    endforeach()

    # Inside BUILD_TESTING after add_ui_qt_test exists; no physical provider fixture needed.
    add_executable(TsunamiUiWorkspaceSourceBindingTests tests/WorkspaceSourceBindingTests.cpp)
    target_link_libraries(TsunamiUiWorkspaceSourceBindingTests PRIVATE TsunamiUiRunContract Qt6::Test)
    target_include_directories(TsunamiUiWorkspaceSourceBindingTests PRIVATE ${CMAKE_SOURCE_DIR}/src)
    if(MSVC)
        target_compile_options(TsunamiUiWorkspaceSourceBindingTests PRIVATE /W4 /WX /permissive-)
    else()
        target_compile_options(TsunamiUiWorkspaceSourceBindingTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
    if(WIN32)
        add_custom_command(TARGET TsunamiUiWorkspaceSourceBindingTests POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:Qt6::Core> $<TARGET_FILE:Qt6::Test>
                $<TARGET_FILE_DIR:TsunamiUiWorkspaceSourceBindingTests> VERBATIM)
    endif()
    add_ui_qt_test(TsunamiUiWorkspaceSourceBindingTests)
    set_tests_properties(TsunamiUiWorkspaceSourceBindingTests PROPERTIES TIMEOUT 60 LABELS "pure;schema;source")

    add_executable(TsunamiUiWorkspaceScenarioDraftTests tests/WorkspaceScenarioDraftTests.cpp)
    target_link_libraries(TsunamiUiWorkspaceScenarioDraftTests PRIVATE TsunamiUiRunContract Qt6::Test)
    target_include_directories(TsunamiUiWorkspaceScenarioDraftTests PRIVATE ${CMAKE_SOURCE_DIR}/src)
    if(MSVC)
        target_compile_options(TsunamiUiWorkspaceScenarioDraftTests PRIVATE /W4 /WX /permissive-)
    else()
        target_compile_options(TsunamiUiWorkspaceScenarioDraftTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
    if(WIN32)
        add_custom_command(TARGET TsunamiUiWorkspaceScenarioDraftTests POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:Qt6::Core> $<TARGET_FILE:Qt6::Test>
                $<TARGET_FILE_DIR:TsunamiUiWorkspaceScenarioDraftTests> VERBATIM)
    endif()
    add_ui_qt_test(TsunamiUiWorkspaceScenarioDraftTests)
    set_tests_properties(TsunamiUiWorkspaceScenarioDraftTests PROPERTIES TIMEOUT 60 LABELS "pure;schema;scenario")

    add_executable(TsunamiUiScenarioShapeContractTests tests/ScenarioShapeContractTests.cpp)
    target_link_libraries(TsunamiUiScenarioShapeContractTests PRIVATE TsunamiUiRunContract Qt6::Test)
    target_include_directories(TsunamiUiScenarioShapeContractTests PRIVATE ${CMAKE_SOURCE_DIR}/src)
    if(MSVC)
        target_compile_options(TsunamiUiScenarioShapeContractTests PRIVATE /W4 /WX /permissive-)
    else()
        target_compile_options(TsunamiUiScenarioShapeContractTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
    if(WIN32)
        add_custom_command(TARGET TsunamiUiScenarioShapeContractTests POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:Qt6::Core> $<TARGET_FILE:Qt6::Test>
                $<TARGET_FILE_DIR:TsunamiUiScenarioShapeContractTests> VERBATIM)
    endif()
    add_ui_qt_test(TsunamiUiScenarioShapeContractTests)
    set_tests_properties(TsunamiUiScenarioShapeContractTests PROPERTIES TIMEOUT 60 LABELS "scenario;shape;io")

    add_executable(TsunamiUiScenarioDraftMergeTests tests/ScenarioDraftMergeTests.cpp)
    target_link_libraries(TsunamiUiScenarioDraftMergeTests PRIVATE TsunamiUiRunContract Qt6::Test)
    target_include_directories(TsunamiUiScenarioDraftMergeTests PRIVATE ${CMAKE_SOURCE_DIR}/src)
    if(MSVC)
        target_compile_options(TsunamiUiScenarioDraftMergeTests PRIVATE /W4 /WX /permissive-)
    else()
        target_compile_options(TsunamiUiScenarioDraftMergeTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
    if(WIN32)
        add_custom_command(TARGET TsunamiUiScenarioDraftMergeTests POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:Qt6::Core> $<TARGET_FILE:Qt6::Test>
                $<TARGET_FILE_DIR:TsunamiUiScenarioDraftMergeTests> VERBATIM)
    endif()
    add_ui_qt_test(TsunamiUiScenarioDraftMergeTests)
    set_tests_properties(TsunamiUiScenarioDraftMergeTests PROPERTIES TIMEOUT 60 LABELS "scenario;merge")

    add_executable(TsunamiUiProjectScenarioTransactionTests tests/ProjectScenarioTransactionTests.cpp)
    target_link_libraries(TsunamiUiProjectScenarioTransactionTests PRIVATE TsunamiUiWorkspace Qt6::Test)
    target_include_directories(TsunamiUiProjectScenarioTransactionTests PRIVATE ${CMAKE_SOURCE_DIR}/src)
    if(MSVC)
        target_compile_options(TsunamiUiProjectScenarioTransactionTests PRIVATE /W4 /WX /permissive-)
    else()
        target_compile_options(TsunamiUiProjectScenarioTransactionTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
    if(WIN32)
        add_custom_command(TARGET TsunamiUiProjectScenarioTransactionTests POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:Qt6::Core> $<TARGET_FILE:Qt6::Test> $<TARGET_FILE:Qt6::Gui> $<TARGET_FILE:Qt6::Widgets> $<TARGET_FILE:Qt6::Svg> $<TARGET_FILE:Qt6::Concurrent>
                $<TARGET_FILE_DIR:TsunamiUiProjectScenarioTransactionTests> VERBATIM)
    endif()
    add_ui_qt_test(TsunamiUiProjectScenarioTransactionTests)
    set_tests_properties(TsunamiUiProjectScenarioTransactionTests PROPERTIES TIMEOUT 90 LABELS "scenario;project;retention")

    add_executable(TsunamiUiSharedScenarioStorageTests tests/SharedScenarioStorageTests.cpp)
    target_link_libraries(TsunamiUiSharedScenarioStorageTests PRIVATE TsunamiUiRunContract NskTshProjectZip NskTshHdf5 Qt6::Test)
    target_include_directories(TsunamiUiSharedScenarioStorageTests PRIVATE ${CMAKE_SOURCE_DIR}/src)
    if(MSVC)
        target_compile_options(TsunamiUiSharedScenarioStorageTests PRIVATE /W4 /WX /permissive-)
    else()
        target_compile_options(TsunamiUiSharedScenarioStorageTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
    if(WIN32)
        add_custom_command(TARGET TsunamiUiSharedScenarioStorageTests POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:Qt6::Core> $<TARGET_FILE:Qt6::Test>
                $<TARGET_FILE_DIR:TsunamiUiSharedScenarioStorageTests> VERBATIM)
    endif()
    add_ui_qt_test(TsunamiUiSharedScenarioStorageTests)
    set_tests_properties(TsunamiUiSharedScenarioStorageTests PROPERTIES TIMEOUT 180 LABELS "scenario;storage;archive")

    add_executable(TsunamiUiSharedScenarioStorageProjectWorkflowTests tests/SharedScenarioStorageProjectWorkflowTests.cpp)
    target_link_libraries(TsunamiUiSharedScenarioStorageProjectWorkflowTests PRIVATE TsunamiUiWorkspace Qt6::Concurrent Qt6::Test)
    target_include_directories(TsunamiUiSharedScenarioStorageProjectWorkflowTests PRIVATE ${CMAKE_SOURCE_DIR}/src)
    if(MSVC)
        target_compile_options(TsunamiUiSharedScenarioStorageProjectWorkflowTests PRIVATE /W4 /WX /permissive-)
    else()
        target_compile_options(TsunamiUiSharedScenarioStorageProjectWorkflowTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
    if(WIN32)
        add_custom_command(TARGET TsunamiUiSharedScenarioStorageProjectWorkflowTests POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:Qt6::Core> $<TARGET_FILE:Qt6::Test> $<TARGET_FILE:Qt6::Gui> $<TARGET_FILE:Qt6::Widgets> $<TARGET_FILE:Qt6::Svg> $<TARGET_FILE:Qt6::Concurrent>
                $<TARGET_FILE_DIR:TsunamiUiSharedScenarioStorageProjectWorkflowTests> VERBATIM)
    endif()
    add_ui_qt_test(TsunamiUiSharedScenarioStorageProjectWorkflowTests)
    set_tests_properties(TsunamiUiSharedScenarioStorageProjectWorkflowTests PROPERTIES TIMEOUT 90 LABELS "scenario;storage;project;workflow")

    add_executable(TsunamiUiEngineeringAuthoringTests tests/EngineeringAuthoringTests.cpp)
    target_link_libraries(TsunamiUiEngineeringAuthoringTests PRIVATE TsunamiUiSolverExecution Qt6::Test)
    target_include_directories(TsunamiUiEngineeringAuthoringTests PRIVATE ${CMAKE_SOURCE_DIR}/src)
    if(MSVC)
        target_compile_options(TsunamiUiEngineeringAuthoringTests PRIVATE /W4 /WX /permissive-)
    else()
        target_compile_options(TsunamiUiEngineeringAuthoringTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
    if(WIN32)
        add_custom_command(TARGET TsunamiUiEngineeringAuthoringTests POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:Qt6::Core> $<TARGET_FILE:Qt6::Test>
                $<TARGET_FILE_DIR:TsunamiUiEngineeringAuthoringTests> VERBATIM)
    endif()
    add_ui_qt_test(TsunamiUiEngineeringAuthoringTests)
    set_tests_properties(TsunamiUiEngineeringAuthoringTests PROPERTIES TIMEOUT 90 LABELS "engineering;authoring;contract")

    add_executable(TsunamiUiEngineeringInterchangeTests tests/EngineeringInterchangeTests.cpp)
    target_link_libraries(TsunamiUiEngineeringInterchangeTests PRIVATE TsunamiUiRunContract Qt6::Test)
    target_include_directories(TsunamiUiEngineeringInterchangeTests PRIVATE ${CMAKE_SOURCE_DIR}/src)
    if(MSVC)
        target_compile_options(TsunamiUiEngineeringInterchangeTests PRIVATE /W4 /WX /permissive-)
    else()
        target_compile_options(TsunamiUiEngineeringInterchangeTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
    if(WIN32)
        add_custom_command(TARGET TsunamiUiEngineeringInterchangeTests POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:Qt6::Core> $<TARGET_FILE:Qt6::Test>
                $<TARGET_FILE_DIR:TsunamiUiEngineeringInterchangeTests> VERBATIM)
    endif()
    add_ui_qt_test(TsunamiUiEngineeringInterchangeTests)
    set_tests_properties(TsunamiUiEngineeringInterchangeTests PROPERTIES TIMEOUT 90 LABELS "engineering;interchange;nativeio")

    add_executable(TsunamiUiRasterSourceSessionTests tests/RasterSourceSessionTests.cpp)
    target_link_libraries(TsunamiUiRasterSourceSessionTests PRIVATE TsunamiUiRunContract NskTshHdf5 Qt6::Test)
    target_include_directories(TsunamiUiRasterSourceSessionTests PRIVATE ${CMAKE_SOURCE_DIR}/src)
    if(MSVC)
        target_compile_options(TsunamiUiRasterSourceSessionTests PRIVATE /W4 /WX /permissive-)
    else()
        target_compile_options(TsunamiUiRasterSourceSessionTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
    if(WIN32)
        add_custom_command(TARGET TsunamiUiRasterSourceSessionTests POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:Qt6::Core> $<TARGET_FILE:Qt6::Test>
                $<TARGET_FILE_DIR:TsunamiUiRasterSourceSessionTests> VERBATIM)
    endif()
    add_ui_qt_test(TsunamiUiRasterSourceSessionTests)
    set_tests_properties(TsunamiUiRasterSourceSessionTests PROPERTIES TIMEOUT 120 LABELS "raster;session;retention")

    add_executable(TsunamiUiEngineeringProjectIntegrationTests tests/EngineeringProjectIntegrationTests.cpp)
    target_link_libraries(TsunamiUiEngineeringProjectIntegrationTests PRIVATE TsunamiUiWorkspace Qt6::Concurrent NskTshHdf5 NskTshProjectZip Qt6::Test)
    target_include_directories(TsunamiUiEngineeringProjectIntegrationTests PRIVATE ${CMAKE_SOURCE_DIR}/src)
    if(MSVC)
        target_compile_options(TsunamiUiEngineeringProjectIntegrationTests PRIVATE /W4 /WX /permissive-)
    else()
        target_compile_options(TsunamiUiEngineeringProjectIntegrationTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
    if(WIN32)
        add_custom_command(TARGET TsunamiUiEngineeringProjectIntegrationTests POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:Qt6::Core> $<TARGET_FILE:Qt6::Test> $<TARGET_FILE:Qt6::Gui> $<TARGET_FILE:Qt6::Widgets> $<TARGET_FILE:Qt6::Svg> $<TARGET_FILE:Qt6::Concurrent>
                $<TARGET_FILE_DIR:TsunamiUiEngineeringProjectIntegrationTests> VERBATIM)
    endif()
    add_ui_qt_test(TsunamiUiEngineeringProjectIntegrationTests)
    set_tests_properties(TsunamiUiEngineeringProjectIntegrationTests PROPERTIES TIMEOUT 180 LABELS "engineering;project;storage;integration")


    # 17A native retirement child is a test executable, never a separate CTest.
    if(WIN32)
        add_executable(TsunamiUiRasterRetirementChild tests/RasterRetirementChild.cpp
            tests/RasterSourceSession.close-test.cpp)
        target_include_directories(TsunamiUiRasterRetirementChild PRIVATE
            ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/model ${CMAKE_SOURCE_DIR}/tests)
        target_compile_definitions(TsunamiUiRasterRetirementChild PRIVATE TSUNAMI_UI_RASTER_CLOSE_TEST_HOOKS)
        target_link_libraries(TsunamiUiRasterRetirementChild PRIVATE TsunamiUiWorkspace NskTshHdf5)
        if(MSVC)
            target_compile_options(TsunamiUiRasterRetirementChild PRIVATE /W4 /WX /permissive-)
            target_link_options(TsunamiUiRasterRetirementChild PRIVATE
                "/MAP:${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/TsunamiUiRasterRetirementChild.map")
        endif()
        add_custom_command(TARGET TsunamiUiRasterRetirementChild POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:Qt6::Core>
                $<TARGET_FILE:Qt6::Gui> $<TARGET_FILE:Qt6::Widgets> $<TARGET_FILE:Qt6::Network>
                $<TARGET_FILE:Qt6::Concurrent> $<TARGET_FILE:Qt6::Svg>
                $<TARGET_FILE_DIR:TsunamiUiRasterRetirementChild>
            COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:TsunamiUiRasterRetirementChild>/platforms"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:Qt6::QOffscreenIntegrationPlugin>
                "$<TARGET_FILE_DIR:TsunamiUiRasterRetirementChild>/platforms" VERBATIM)
        add_executable(TsunamiUiRasterApplicationCloseTests tests/RasterApplicationCloseTests.cpp)
        target_include_directories(TsunamiUiRasterApplicationCloseTests PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/tests)
        target_link_libraries(TsunamiUiRasterApplicationCloseTests PRIVATE TsunamiUiRunContract Qt6::Test)
        target_compile_definitions(TsunamiUiRasterApplicationCloseTests PRIVATE
            NSKTSH_TEST_RASTER_CLOSE_CHILD="$<TARGET_FILE:TsunamiUiRasterRetirementChild>")
        add_dependencies(TsunamiUiRasterApplicationCloseTests TsunamiUiRasterRetirementChild)
        if(MSVC)
            target_compile_options(TsunamiUiRasterApplicationCloseTests PRIVATE /W4 /WX /permissive-)
        endif()
        add_custom_command(TARGET TsunamiUiRasterApplicationCloseTests POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:Qt6::Core>
                $<TARGET_FILE:Qt6::Test> $<TARGET_FILE_DIR:TsunamiUiRasterApplicationCloseTests> VERBATIM)
        add_ui_qt_test(TsunamiUiRasterApplicationCloseTests)
        set_tests_properties(TsunamiUiRasterApplicationCloseTests PROPERTIES TIMEOUT 40
            LABELS "native;retirement;hdf5;integration" ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    endif()


    add_executable(TsunamiUiLargeResultMemoryProbe tests/LargeResultMemoryProbe.cpp)
    target_link_libraries(TsunamiUiLargeResultMemoryProbe PRIVATE TsunamiUiRunContract)
    if(WIN32)
        target_link_libraries(TsunamiUiLargeResultMemoryProbe PRIVATE Psapi)
        add_custom_command(TARGET TsunamiUiLargeResultMemoryProbe POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:Qt6::Core>
                $<TARGET_FILE_DIR:TsunamiUiLargeResultMemoryProbe> VERBATIM)
    endif()
    if(MSVC)
        target_compile_options(TsunamiUiLargeResultMemoryProbe PRIVATE /W4 /WX /permissive-)
    else()
        target_compile_options(TsunamiUiLargeResultMemoryProbe PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()

    # Resource probes are explicitly invoked on isolated fixtures. The disk
    # probe requires a dedicated Windows volume, and the large profile is not
    # part of the default regression run.
    if(WIN32)
        foreach(_probe IN ITEMS ProjectStorageResource ProjectStorageDiskFailure)
            set(_probe_target "TsunamiUi${_probe}Probe")
            add_executable(${_probe_target} tests/${_probe}Probe.cpp)
            target_link_libraries(${_probe_target} PRIVATE TsunamiUiRunContract)
            if(_probe STREQUAL "ProjectStorageResource")
                target_link_libraries(${_probe_target} PRIVATE Psapi Advapi32)
            endif()
            if(MSVC)
                target_compile_options(${_probe_target} PRIVATE /W4 /WX /permissive-)
            else()
                target_compile_options(${_probe_target} PRIVATE -Wall -Wextra -Wpedantic -Werror)
            endif()
            add_custom_command(TARGET ${_probe_target} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:Qt6::Core>
                    $<TARGET_FILE_DIR:${_probe_target}> VERBATIM)
        endforeach()
        add_test(NAME ProjectStorageDiskSamplerTests
            COMMAND $<TARGET_FILE:TsunamiUiProjectStorageResourceProbe> --verify-disk-sampler)
        set_tests_properties(ProjectStorageDiskSamplerTests PROPERTIES
            TIMEOUT 60 LABELS "storage;resource;security")
        add_executable(TsunamiUiInstallerLifecycleFixture
            tests/InstallerLifecycleFixture.cpp src/model/GridDataset.cpp)
        target_link_libraries(TsunamiUiInstallerLifecycleFixture PRIVATE TsunamiUiRunContract)
        if(MSVC)
            target_compile_options(TsunamiUiInstallerLifecycleFixture PRIVATE /W4 /WX /permissive-)
        endif()
        add_custom_command(TARGET TsunamiUiInstallerLifecycleFixture POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:Qt6::Core>
                $<TARGET_FILE_DIR:TsunamiUiInstallerLifecycleFixture> VERBATIM)
        file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/installer-fixture-tests")
        add_test(NAME InstallerLifecycleFixtureTests
            COMMAND ${CMAKE_COMMAND}
                "-DTOOL_EXECUTABLE=$<TARGET_FILE:TsunamiUiInstallerLifecycleFixture>"
                "-DINSPECTOR_EXECUTABLE=$<TARGET_FILE:tsunami-ui-package-inspect>"
                "-DTEST_OUTPUT_DIR=${CMAKE_BINARY_DIR}/installer-fixture-tests"
                -P "${CMAKE_SOURCE_DIR}/tests/RunInstallerLifecycleFixture.cmake")
        set_tests_properties(InstallerLifecycleFixtureTests PROPERTIES
            TIMEOUT 60 LABELS "installer;project;integration")
    endif()

    if(NOT TSUNAMI_CPU_EXECUTABLE STREQUAL "")
        add_executable(TsunamiUiProducerConsumerTests tests/ProducerConsumerTests.cpp)
        target_link_libraries(TsunamiUiProducerConsumerTests PRIVATE TsunamiUiRunContract Qt6::Test)
        if(MSVC)
            target_compile_options(TsunamiUiProducerConsumerTests PRIVATE /W4 /WX /permissive-)
        endif()
        if(WIN32)
            add_custom_command(TARGET TsunamiUiProducerConsumerTests POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    $<TARGET_FILE:Qt6::Core> $<TARGET_FILE:Qt6::Test>
                    $<TARGET_FILE_DIR:TsunamiUiProducerConsumerTests> VERBATIM)
        endif()
        add_ui_qt_test(TsunamiUiProducerConsumerTests
            "-DTEST_SIMULATOR=${TSUNAMI_CPU_EXECUTABLE}")
        set_tests_properties(TsunamiUiProducerConsumerTests PROPERTIES TIMEOUT 120 LABELS "integration;producer;consumer")
        add_executable(TsunamiUiRunupWorkflowTests tests/RunupWorkflowTests.cpp)
        target_link_libraries(TsunamiUiRunupWorkflowTests PRIVATE TsunamiUiRunContract Qt6::Test)
        if(MSVC)
            target_compile_options(TsunamiUiRunupWorkflowTests PRIVATE /W4 /WX /permissive-)
        endif()
        if(WIN32)
            add_custom_command(TARGET TsunamiUiRunupWorkflowTests POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    $<TARGET_FILE:Qt6::Core> $<TARGET_FILE:Qt6::Test>
                    $<TARGET_FILE_DIR:TsunamiUiRunupWorkflowTests> VERBATIM)
        endif()
        add_ui_qt_test(TsunamiUiRunupWorkflowTests
            "-DTEST_SIMULATOR=${TSUNAMI_CPU_EXECUTABLE}")
        set_tests_properties(TsunamiUiRunupWorkflowTests PROPERTIES TIMEOUT 180 LABELS "integration;runup;mesh")
        add_executable(TsunamiUiHierarchyDgWorkflowTests tests/HierarchyDgWorkflowTests.cpp)
        target_link_libraries(TsunamiUiHierarchyDgWorkflowTests PRIVATE TsunamiUiRunContract Qt6::Test)
        if(MSVC)
            target_compile_options(TsunamiUiHierarchyDgWorkflowTests PRIVATE /W4 /WX /permissive-)
        endif()
        if(WIN32)
            add_custom_command(TARGET TsunamiUiHierarchyDgWorkflowTests POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    $<TARGET_FILE:Qt6::Core> $<TARGET_FILE:Qt6::Test>
                    $<TARGET_FILE_DIR:TsunamiUiHierarchyDgWorkflowTests> VERBATIM)
        endif()
        add_ui_qt_test(TsunamiUiHierarchyDgWorkflowTests
            "-DTEST_SIMULATOR=${TSUNAMI_CPU_EXECUTABLE}")
        set_tests_properties(TsunamiUiHierarchyDgWorkflowTests PROPERTIES
            TIMEOUT 240 LABELS "integration;hierarchy;mesh;dg")
        add_executable(TsunamiUiDynamicRunupWorkflowTests tests/DynamicRunupWorkflowTests.cpp)
        target_link_libraries(TsunamiUiDynamicRunupWorkflowTests PRIVATE TsunamiUiRunContract Qt6::Test)
        if(MSVC)
            target_compile_options(TsunamiUiDynamicRunupWorkflowTests PRIVATE /W4 /WX /permissive-)
        endif()
        if(WIN32)
            add_custom_command(TARGET TsunamiUiDynamicRunupWorkflowTests POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    $<TARGET_FILE:Qt6::Core> $<TARGET_FILE:Qt6::Test>
                    $<TARGET_FILE_DIR:TsunamiUiDynamicRunupWorkflowTests> VERBATIM)
        endif()
        add_ui_qt_test(TsunamiUiDynamicRunupWorkflowTests
            "-DTEST_SIMULATOR=${TSUNAMI_CPU_EXECUTABLE}")
        set_tests_properties(TsunamiUiDynamicRunupWorkflowTests PROPERTIES
            TIMEOUT 300 LABELS "integration;hierarchy;mesh;dg;runup;dynamic")
    endif()

    set(_structures_workflow_tests)
    if(TSUNAMI_BUILD_COASTAL_STRUCTURES_REFERENCE)
        list(APPEND _structures_workflow_tests BuildingWorkflow)
    endif()
    foreach(_widget_test IN ITEMS ${_structures_workflow_tests} MapTileLevel TileProviderRetry Localization MapToolBox Marigram
        RasterImportWorkflow RasterSolverInput RasterPipelineWorkflow BuildingEditor BuildingMapTools BuildingMapWorkflow DataSourceInspector DomainInspectionWorkflow DomainMapWorkflow UiProductionWorkflow UiCloseDraftWorkflow DomainDraftWorkflow ModelDraftProjectWorkflow WorkspaceRenderer ResultSelection AnimationPlayback BuildingResultMap RunWorkflow ResultComparison AnalysisPanel NativeAnalysisPanel WorkspaceMapTools VisibleGraphExport WorkspaceWorkflow ScenarioEditor ScenarioSaveWorkflow DomainBuilder DomainHierarchyEditor PreparedResultGeometry VideoExport ProjectStorageWorkflow ProjectMountConsumer Hdf5Workflow SolverPluginWorkflow SolverV2Workflow SolverV3Workflow SolverRunQueue SolverDispatcher SolverDispatcherCapacity LocalDomainBuilderWorkflow SharedScenarioWorkflow GridPublication EngineeringPanel ScenarioRevisionLedger PreparedScenarioCoherence ColorScheme MapLegend RealDataView AssistantDock MapWindowsWorkflow)
    set(_widget_test_target "TsunamiUi${_widget_test}Tests")
    if(_widget_test MATCHES "^SolverDispatcher(Capacity)?$")
        add_executable(${_widget_test_target} tests/SolverDispatcherTests.cpp)
        if(_widget_test STREQUAL "SolverDispatcherCapacity")
            target_compile_definitions(${_widget_test_target} PRIVATE NSKTSH_TEST_DISPATCHER_CAPACITY_ONLY)
        else()
            target_compile_definitions(${_widget_test_target} PRIVATE NSKTSH_TEST_DISPATCHER_LIFECYCLE_ONLY)
        endif()
    else()
        add_executable(${_widget_test_target} tests/${_widget_test}Tests.cpp)
    endif()
    if(_widget_test MATCHES "^Solver(Plugin|V2|V3)Workflow$" OR _widget_test STREQUAL "SolverRunQueue" OR _widget_test MATCHES "^SolverDispatcher(Capacity)?$" OR _widget_test STREQUAL "RasterSolverInput" OR _widget_test STREQUAL "BuildingWorkflow" OR _widget_test STREQUAL "UiProductionWorkflow")
        configure_solver_fixture_paths(${_widget_test_target})
    endif()
    target_include_directories(${_widget_test_target} PRIVATE
        ${CMAKE_SOURCE_DIR}/src
    )
    target_link_libraries(${_widget_test_target} PRIVATE
        TsunamiUiWorkspace
        TsunamiUiRunContract
        NskTSH::tsunami-io
        Qt6::Widgets
        Qt6::Network
        Qt6::Concurrent
        Qt6::Test
    )
    if(WIN32)
        target_link_libraries(${_widget_test_target} PRIVATE Dbghelp)
        if(_widget_test MATCHES "^SolverDispatcher(Capacity)?$")
            target_link_libraries(${_widget_test_target} PRIVATE Advapi32)
        endif()
    endif()
    if(WIN32)
        add_custom_command(TARGET ${_widget_test_target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_FILE:Qt6::Core>
                $<TARGET_FILE:Qt6::Gui>
                $<TARGET_FILE:Qt6::Widgets>
                $<TARGET_FILE:Qt6::Network>
                $<TARGET_FILE:Qt6::Svg>
                $<TARGET_FILE:Qt6::Concurrent>
                $<TARGET_FILE:Qt6::Test>
                $<TARGET_FILE_DIR:${_widget_test_target}>
            VERBATIM)
        add_custom_command(TARGET ${_widget_test_target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory
                "$<TARGET_FILE_DIR:${_widget_test_target}>/platforms"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_FILE:Qt6::QOffscreenIntegrationPlugin>
                "$<TARGET_FILE_DIR:${_widget_test_target}>/platforms"
            VERBATIM)
    endif()
    if(MSVC)
        target_compile_options(${_widget_test_target} PRIVATE
            /W4 /WX /permissive-)
    else()
        target_compile_options(${_widget_test_target} PRIVATE
            -Wall -Wextra -Wpedantic -Werror)
    endif()
    add_ui_qt_test(${_widget_test_target})
    set(_ui_test_environment "QT_QPA_PLATFORM=offscreen")
    if(WIN32 AND IS_DIRECTORY "$ENV{SystemRoot}/Fonts")
        # Offscreen has no native Windows font discovery. Use installed OS fonts
        # so text/layout verification measures real glyphs rather than tofu.
        file(TO_CMAKE_PATH "$ENV{SystemRoot}/Fonts" _ui_test_font_directory)
        list(APPEND _ui_test_environment "QT_QPA_FONTDIR=${_ui_test_font_directory}")
    endif()
    set_tests_properties(${_widget_test_target} PROPERTIES
        LABELS "ui;workspace;renderer"
        ENVIRONMENT "${_ui_test_environment}"
        TIMEOUT 60)
    if(_widget_test STREQUAL "MapLegend")
        set_property(TEST ${_widget_test_target} APPEND PROPERTY ENVIRONMENT "QT_SCALE_FACTOR=1")
        add_test(NAME TsunamiUiMapLegendHighDpiTests COMMAND "${CMAKE_COMMAND}"
            "-DTEST_EXECUTABLE=$<TARGET_FILE:${_widget_test_target}>"
            "-DREPORT_PATH=${CMAKE_BINARY_DIR}/test-reports/TsunamiUiMapLegendHighDpiTests.txt"
            -P "${CMAKE_SOURCE_DIR}/tests/RunQtTest.cmake")
        set_tests_properties(TsunamiUiMapLegendHighDpiTests PROPERTIES
            LABELS "ui;workspace;renderer"
            ENVIRONMENT "${_ui_test_environment};QT_SCALE_FACTOR=1.5"
            TIMEOUT 60)
    endif()
    if(_widget_test STREQUAL "Localization")
        target_link_libraries(${_widget_test_target} PRIVATE NskTshProjectZip NskTshHdf5)
        set_property(TEST ${_widget_test_target} APPEND PROPERTY ENVIRONMENT "QT_SCALE_FACTOR=1")
        add_test(NAME TsunamiUiLocalizationHighDpiTests COMMAND "${CMAKE_COMMAND}"
            "-DTEST_EXECUTABLE=$<TARGET_FILE:${_widget_test_target}>"
            "-DREPORT_PATH=${CMAKE_BINARY_DIR}/test-reports/TsunamiUiLocalizationHighDpiTests.txt"
            -P "${CMAKE_SOURCE_DIR}/tests/RunQtTest.cmake")
        set_tests_properties(TsunamiUiLocalizationHighDpiTests PROPERTIES
            LABELS "ui;workspace;renderer"
            ENVIRONMENT "${_ui_test_environment};QT_SCALE_FACTOR=1.5"
            TIMEOUT 60)
    endif()
    if(_widget_test MATCHES "^Solver(Plugin|V2|V3)Workflow$")
        # Both suites exercise many independent asynchronous DLL/history cycles.
        # Keep their per-operation assertions bounded, while allowing the whole
        # integration suite the same budget on a loaded Windows host.
        set_tests_properties(${_widget_test_target} PROPERTIES TIMEOUT 180)
    endif()
    if(_widget_test STREQUAL "SolverRunQueue")
        set_tests_properties(${_widget_test_target} PROPERTIES TIMEOUT 180 LABELS "integration;solver;queue;ui")
    endif()
    if(_widget_test MATCHES "^SolverDispatcher(Capacity)?$")
        set_tests_properties(${_widget_test_target} PROPERTIES TIMEOUT 180 LABELS "ui;solver;integration;dispatcher")
        set_property(TEST ${_widget_test_target} PROPERTY RESOURCE_LOCK tsunami_dispatcher_stress)
        if(_widget_test STREQUAL "SolverDispatcherCapacity")
            set_property(TEST ${_widget_test_target} APPEND PROPERTY LABELS capacity)
        else()
            # The 4096-record UI fixture has a separate budget from the lifecycle cases.
            add_test(NAME TsunamiUiSolverDispatcherHistoryTests COMMAND "${CMAKE_COMMAND}"
                "-DTEST_EXECUTABLE=$<TARGET_FILE:${_widget_test_target}>"
                "-DREPORT_PATH=${CMAKE_BINARY_DIR}/test-reports/TsunamiUiSolverDispatcherHistoryTests.txt"
                -P "${CMAKE_SOURCE_DIR}/tests/RunQtTest.cmake")
            set_tests_properties(TsunamiUiSolverDispatcherHistoryTests PROPERTIES
                LABELS "ui;solver;integration;dispatcher"
                ENVIRONMENT "${_ui_test_environment};NSKTSH_DISPATCHER_HISTORY_ONLY=1"
                RESOURCE_LOCK tsunami_dispatcher_stress
                TIMEOUT 180)
        endif()
    endif()
    if(_widget_test STREQUAL "RasterSolverInput")
        set_tests_properties(${_widget_test_target} PROPERTIES TIMEOUT 180)
    endif()
    if(_widget_test STREQUAL "BuildingWorkflow")
        set_tests_properties(${_widget_test_target} PROPERTIES TIMEOUT 180 LABELS "integration;solver;structures;ui")
    endif()
    if(_widget_test STREQUAL "BuildingMapWorkflow")
        set_tests_properties(${_widget_test_target} PROPERTIES TIMEOUT 180 LABELS "integration;structures;ui;map")
    endif()
    if(_widget_test STREQUAL "DomainInspectionWorkflow" OR _widget_test STREQUAL "DomainMapWorkflow" OR _widget_test STREQUAL "UiProductionWorkflow" OR _widget_test STREQUAL "UiCloseDraftWorkflow")
        set_tests_properties(${_widget_test_target} PROPERTIES TIMEOUT 180 LABELS "integration;domain;inspection;ui")
    endif()
    endforeach()
    set_tests_properties(TsunamiUiSharedScenarioWorkflowTests PROPERTIES TIMEOUT 180 LABELS "ui;authoring;integration")
    set_tests_properties(TsunamiUiGridPublicationTests PROPERTIES TIMEOUT 60 LABELS "ui;retirement;publication")
    set_tests_properties(TsunamiUiEngineeringPanelTests PROPERTIES TIMEOUT 90 LABELS "ui;engineering;integration")
    set_tests_properties(TsunamiUiScenarioRevisionLedgerTests PROPERTIES TIMEOUT 60 LABELS "scenario;export;ledger")
    # Skipped unless NSKTSH_VIEW_BATHYMETRY names real data (S7 Japan Sea);
    # then it loads 17 million cells and three result packages.
    set_tests_properties(TsunamiUiRealDataViewTests PROPERTIES TIMEOUT 900 LABELS "ui;manual")
    set_tests_properties(TsunamiUiPreparedScenarioCoherenceTests PROPERTIES TIMEOUT 180 LABELS "scenario;prepared;integration")
    if(WIN32)
        find_program(POWERSHELL_EXECUTABLE powershell.exe REQUIRED)
        add_test(NAME WindowsCiDriverTests
            COMMAND "${CMAKE_COMMAND}" -E env
                "PSModulePath=${_windows_powershell_modules}" ${POWERSHELL_EXECUTABLE}
                -NoProfile -ExecutionPolicy Bypass
                -File ${CMAKE_SOURCE_DIR}/tests/WindowsCiDriverTests.ps1
                -Driver ${CMAKE_SOURCE_DIR}/scripts/Invoke-WindowsCi.ps1)
        set_tests_properties(WindowsCiDriverTests PROPERTIES
            LABELS "ci;contract;security" TIMEOUT 60)
        foreach(_installer_contract IN ITEMS WindowsInstallerLifecycle InstallerLifecycleInputs InstallerTestVm InstallerVmImageReset InstallerIsoVm)
            add_test(NAME ${_installer_contract}Tests
                COMMAND "${CMAKE_COMMAND}" -E env
                    "PSModulePath=${_windows_powershell_modules}" ${POWERSHELL_EXECUTABLE}
                    -NoProfile -ExecutionPolicy Bypass
                    -File ${CMAKE_SOURCE_DIR}/tests/${_installer_contract}Tests.ps1)
            set_tests_properties(${_installer_contract}Tests PROPERTIES
                LABELS "installer;contract;security" TIMEOUT 60)
        endforeach()
        add_test(NAME PortableReleaseVerifierTests
            COMMAND "${CMAKE_COMMAND}" -E env
                "PSModulePath=${_windows_powershell_modules}" ${POWERSHELL_EXECUTABLE}
                -NoProfile -ExecutionPolicy Bypass
                -File ${CMAKE_SOURCE_DIR}/tests/PortableReleaseVerifierTests.ps1
                -Verifier ${CMAKE_SOURCE_DIR}/scripts/Verify-PortableRelease.ps1)
        set_tests_properties(PortableReleaseVerifierTests PROPERTIES
            LABELS "package;release;security")
        add_test(NAME ReleaseMetadataTests
            COMMAND "${CMAKE_COMMAND}"
                "-DUI_SOURCE_DIR=${CMAKE_SOURCE_DIR}"
                "-DTEST_OUTPUT_DIR=${CMAKE_BINARY_DIR}/release-metadata-tests"
                -P "${CMAKE_SOURCE_DIR}/tests/ReleaseMetadataTests.cmake")
        set_tests_properties(ReleaseMetadataTests PROPERTIES
            LABELS "package;release;metadata" TIMEOUT 60)
        add_test(NAME AppLocalRuntimeAuditTests
            COMMAND "${CMAKE_COMMAND}" -E env
                "PSModulePath=${_windows_powershell_modules}" ${POWERSHELL_EXECUTABLE}
                -NoProfile -ExecutionPolicy Bypass
                -File ${CMAKE_SOURCE_DIR}/tests/AppLocalRuntimeAuditTests.ps1
                -Auditor ${CMAKE_SOURCE_DIR}/scripts/Verify-AppLocalRuntime.ps1
                -RuntimeRoot $<TARGET_FILE_DIR:TsunamiSimUI>)
        set_tests_properties(AppLocalRuntimeAuditTests PROPERTIES
            LABELS "package;release;runtime;security"
            TIMEOUT 60)
        # Standalone UI delivery is a complete package. It runs the two UI
        # smokes; an explicitly bundled CLI layout also runs its three help checks.
        add_test(NAME PortableReleaseRuntimeSmoke
            COMMAND "${CMAKE_COMMAND}" -E env
                "PSModulePath=${_windows_powershell_modules}" ${POWERSHELL_EXECUTABLE}
                -NoProfile -ExecutionPolicy Bypass
                -File ${CMAKE_SOURCE_DIR}/tests/PortableReleaseRuntimeSmoke.ps1
                -Cpack ${CMAKE_CPACK_COMMAND}
                -CpackConfig ${CMAKE_BINARY_DIR}/CPackConfig.cmake
                -Verifier ${CMAKE_SOURCE_DIR}/scripts/Verify-PortableRelease.ps1
                -ExpectedToolchainLayout ${TSUNAMI_TOOLCHAIN_LAYOUT}
                -EvidenceDirectory "${CMAKE_BINARY_DIR}/package-evidence"
                -Configuration Release)
        set_tests_properties(PortableReleaseRuntimeSmoke PROPERTIES
            LABELS "package;release;runtime"
            TIMEOUT 180)
    endif()
endif()

set(_localization_targets TsunamiSimUI)
if(TARGET TsunamiUiMarigramTests)
    list(APPEND _localization_targets TsunamiUiMarigramTests)
endif()
if(TARGET TsunamiUiMapToolBoxTests)
    list(APPEND _localization_targets TsunamiUiMapToolBoxTests)
endif()
if(TARGET TsunamiUiLocalizationTests)
    list(APPEND _localization_targets TsunamiUiLocalizationTests)
endif()
if(TARGET TsunamiUiRealDataViewTests)
    list(APPEND _localization_targets TsunamiUiRealDataViewTests)
endif()

set(_russian_catalog "${CMAKE_CURRENT_SOURCE_DIR}/translations/tsunamiui_ru.ts")
if(TARGET Qt6::lupdate AND TARGET Qt6::lrelease AND EXISTS "${_russian_catalog}")
    # Scan all application sources. lupdate follows the private .inc includes.
    file(GLOB_RECURSE _localization_sources CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.ui")
    qt_add_translations(TARGETS ${_localization_targets}
        SOURCE_TARGETS TsunamiSimUI
        SOURCES ${_localization_sources}
        INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/src"
        TS_FILES "${_russian_catalog}"
        NO_GENERATE_PLURALS_TS_FILE
        LUPDATE_OPTIONS -locations relative -no-obsolete
        RESOURCE_PREFIX /i18n)
    if(TARGET TsunamiUiLocalizationTests)
        add_dependencies(TsunamiUiLocalizationTests TsunamiSimUI)
        target_compile_definitions(TsunamiUiLocalizationTests PRIVATE TSUNAMI_TEST_RUSSIAN_CATALOG)
    endif()
endif()

# App-local installations can use the embedded Qt widget catalog as well.
set(_qt_translation_directory "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_TRANSLATIONS}")
if(EXISTS "${_qt_translation_directory}/qtbase_ru.qm")
    foreach(_target IN LISTS _localization_targets)
        qt_add_resources(${_target} "${_target}_qtbase_russian"
            PREFIX /i18n
            BASE "${_qt_translation_directory}"
            FILES "${_qt_translation_directory}/qtbase_ru.qm")
    endforeach()
    if(TARGET TsunamiUiLocalizationTests)
        target_compile_definitions(TsunamiUiLocalizationTests PRIVATE TSUNAMI_TEST_QTBASE_CATALOG)
    endif()
endif()

# Test runs leave nothing in the user's profile: a snapshot before all tests,
# a cleanup after all of them (removes only what the tests created).
if(BUILD_TESTING)
    get_property(_all_tests DIRECTORY PROPERTY TESTS)
    set(_test_data_state "${CMAKE_BINARY_DIR}/test-scratch-state.txt")
    set(_test_data_scratch "${CMAKE_BINARY_DIR}/test-scratch")
    # Shared by all build folders of this checkout, so concurrent runs coordinate.
    set(_test_data_shared "${CMAKE_CURRENT_SOURCE_DIR}/out/.test-data")
    add_test(NAME TsunamiUiTestDataSnapshot COMMAND "${CMAKE_COMMAND}" -DMODE=snapshot
        "-DSTATE=${_test_data_state}" "-DSCRATCH=${_test_data_scratch}" "-DSHARED=${_test_data_shared}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/CleanTestData.cmake")
    add_test(NAME TsunamiUiTestDataCleanup COMMAND "${CMAKE_COMMAND}" -DMODE=clean
        "-DSTATE=${_test_data_state}" "-DSCRATCH=${_test_data_scratch}" "-DSHARED=${_test_data_shared}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/CleanTestData.cmake")
    set_tests_properties(TsunamiUiTestDataSnapshot PROPERTIES FIXTURES_SETUP tsunami_test_data LABELS "housekeeping")
    set_tests_properties(TsunamiUiTestDataCleanup PROPERTIES FIXTURES_CLEANUP tsunami_test_data LABELS "housekeeping")
    foreach(_test IN LISTS _all_tests)
        set_property(TEST "${_test}" APPEND PROPERTY FIXTURES_REQUIRED tsunami_test_data)
    endforeach()
    # Long suites (40 s to 3 min each: real solver host processes, run queues,
    # release packaging) carry the label "slow". The everyday full run leaves
    # them out (ctest -LE "manual|slow"); they run before a release.
    set(_slow_tests
        TsunamiUiSolverDispatcherTests TsunamiUiSolverDispatcherHistoryTests
        TsunamiUiSolverDispatcherCapacityTests TsunamiUiSolverRunQueueTests
        TsunamiUiSolverPluginWorkflowTests TsunamiUiSolverV2WorkflowTests
        TsunamiUiSolverRunJobV2Tests TsunamiUiSolverRunJobTests
        TsunamiUiProjectAssetPromotionTests
        PortableReleaseVerifierTests PortableReleaseRuntimeSmoke WindowsCiDriverTests)
    foreach(_test IN LISTS _slow_tests)
        if(TEST "${_test}")
            set_property(TEST "${_test}" APPEND PROPERTY LABELS slow)
        endif()
    endforeach()
endif()
