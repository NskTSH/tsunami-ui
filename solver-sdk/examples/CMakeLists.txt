cmake_minimum_required(VERSION 3.20)
project(NskTshSolverSdkExample VERSION 1.0.0 LANGUAGES C)

add_library(SolverSdkExample SHARED sdk_example_solver.c)
add_library(SolverSdkExampleV2 SHARED sdk_example_solver_v2.c)
add_library(SolverSdkExampleV3 SHARED sdk_example_solver_v3.c)
set_target_properties(SolverSdkExample PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON
    C_VISIBILITY_PRESET hidden OUTPUT_NAME nsktsh-sdk-example)
set_target_properties(SolverSdkExampleV2 PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON
    C_VISIBILITY_PRESET hidden OUTPUT_NAME nsktsh-sdk-example-v2)
set_target_properties(SolverSdkExampleV3 PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON
    C_VISIBILITY_PRESET hidden OUTPUT_NAME nsktsh-sdk-example-v3)
foreach(_example IN ITEMS SolverSdkExample SolverSdkExampleV2 SolverSdkExampleV3)
    target_include_directories(${_example} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../include")
    if(MSVC)
        target_compile_options(${_example} PRIVATE /W4 /WX)
    else()
        target_compile_options(${_example} PRIVATE -Wall -Wextra -Wpedantic -Werror)
        target_link_libraries(${_example} PRIVATE m)
    endif()
endforeach()
install(TARGETS SolverSdkExample SolverSdkExampleV2 SolverSdkExampleV3 RUNTIME DESTINATION solvers LIBRARY DESTINATION solvers)
