# Reproducible source-only dependencies. No Git checkout, system HDF5, ambient
# plugin collection or new runtime DLL is needed. FetchContent source overrides
# remain available for offline builds of the same pinned source archives.
include(FetchContent)

function(nsktsh_add_hdf5)
    set(CMAKE_AUTOMOC OFF)
    set(CMAKE_AUTOUIC OFF)
    set(CMAKE_AUTORCC OFF)
    set(BUILD_TESTING OFF)
    set(BUILD_SHARED_LIBS OFF)
    set(BUILD_STATIC_LIBS ON)
    set(ZLIB_BUILD_SHARED OFF)
    set(ZLIB_BUILD_STATIC ON)
    set(ZLIB_BUILD_TESTING OFF)
    set(ZLIB_INSTALL OFF)
    FetchContent_Declare(nsktsh_zlib
        URL https://codeload.github.com/madler/zlib/tar.gz/refs/tags/v1.3.2
        URL_HASH SHA256=b99a0b86c0ba9360ec7e78c4f1e43b1cbdf1e6936c8fa0f6835c0cd694a495a1
        DOWNLOAD_EXTRACT_TIMESTAMP FALSE
        SOURCE_SUBDIR nsktsh-populate-only)
    FetchContent_MakeAvailable(nsktsh_zlib)
    add_subdirectory("${nsktsh_zlib_SOURCE_DIR}" "${nsktsh_zlib_BINARY_DIR}" EXCLUDE_FROM_ALL)

    set(HDF5_EXTERNALLY_CONFIGURED ON)
    set(HDF5_NO_PACKAGES ON)
    # Upstream rejects its internal thread-safe static library on Windows.
    # Every application call is serialized by Hdf5Support::Guard instead.
    set(HDF5_ENABLE_THREADSAFE OFF)
    set(HDF5_ENABLE_CONCURRENCY OFF)
    set(HDF5_ENABLE_PARALLEL OFF)
    set(HDF5_ENABLE_ZLIB_SUPPORT ON)
    set(HDF5_ENABLE_SZIP_SUPPORT OFF)
    set(HDF5_ENABLE_PLUGIN_SUPPORT OFF)
    set(HDF5_BUILD_HL_LIB OFF)
    set(HDF5_BUILD_CPP_LIB OFF)
    set(HDF5_BUILD_FORTRAN OFF)
    set(HDF5_BUILD_JAVA OFF)
    set(HDF5_BUILD_TOOLS OFF)
    set(HDF5_BUILD_EXAMPLES OFF)
    set(HDF5_BUILD_DOC OFF)
    set(HDF5_ENABLE_ROS3_VFD OFF)
    set(HDF5_ENABLE_HDFS OFF)
    set(H5_ZLIB_HEADER zlib.h)
    set(H5_ZLIB_INCLUDE_DIRS "${nsktsh_zlib_SOURCE_DIR};${nsktsh_zlib_BINARY_DIR}")
    set(LINK_COMP_LIBS zlibstatic)
    FetchContent_Declare(nsktsh_hdf5
        URL https://codeload.github.com/HDFGroup/hdf5/tar.gz/refs/tags/2.2.0
        URL_HASH SHA256=5b8d75125ae7b4fef55d3b39e8d3dbfd238cdf63b6518afd67fa69ac80f06542
        DOWNLOAD_EXTRACT_TIMESTAMP FALSE
        SOURCE_SUBDIR nsktsh-populate-only)
    FetchContent_MakeAvailable(nsktsh_hdf5)
    add_subdirectory("${nsktsh_hdf5_SOURCE_DIR}" "${nsktsh_hdf5_BINARY_DIR}" EXCLUDE_FROM_ALL)
    if(NOT TARGET hdf5-static OR NOT TARGET zlibstatic)
        message(FATAL_ERROR "Pinned static HDF5/zlib targets were not generated")
    endif()
    add_library(NskTshHdf5 INTERFACE)
    target_link_libraries(NskTshHdf5 INTERFACE hdf5-static zlibstatic)
    target_include_directories(NskTshHdf5 INTERFACE
        "${nsktsh_hdf5_SOURCE_DIR}/src" "${nsktsh_hdf5_BINARY_DIR}/src")
    target_compile_definitions(NskTshHdf5 INTERFACE H5_BUILT_AS_STATIC_LIB)
    install(FILES "${nsktsh_hdf5_SOURCE_DIR}/LICENSE"
        DESTINATION licenses/third-party/hdf5)
    install(FILES "${nsktsh_zlib_SOURCE_DIR}/LICENSE"
        DESTINATION licenses/third-party/zlib)
endfunction()

nsktsh_add_hdf5()
