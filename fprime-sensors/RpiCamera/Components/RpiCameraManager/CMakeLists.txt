####
# RpiCamera::RpiCameraManager
#
# The camera interface is built on libcamera and libjpeg (Raspberry Pi OS
# packages libcamera-dev and libjpeg62-turbo-dev), found on the host or in the
# sysroot of the toolchain. RPICAMERA_SYSROOT names a directory that holds the
# unpacked packages when they are in neither; it is then the only place searched.
#
# RPICAMERA_BACKEND selects the interface:
#   AUTO       libcamera when the libraries are found, else NONE (default)
#   LIBCAMERA  libcamera; the build fails when the libraries are not found
#   NONE       an interface that lists no camera: every capture fails with NO_CAMERA
####
set(RPICAMERA_BACKEND "AUTO" CACHE STRING "Camera interface of RpiCameraManager: AUTO, LIBCAMERA or NONE")
set_property(CACHE RPICAMERA_BACKEND PROPERTY STRINGS AUTO LIBCAMERA NONE)
set(RPICAMERA_SYSROOT "" CACHE PATH "Directory holding unpacked libcamera-dev and libjpeg62-turbo-dev packages")
if (NOT RPICAMERA_BACKEND MATCHES "^(AUTO|LIBCAMERA|NONE)$")
    message(FATAL_ERROR "RPICAMERA_BACKEND is '${RPICAMERA_BACKEND}': AUTO, LIBCAMERA or NONE")
endif()

set(RPICAMERA_USE_LIBCAMERA OFF)
if (NOT RPICAMERA_BACKEND STREQUAL "NONE")
    if (RPICAMERA_SYSROOT)
        # Search the named directory only: neither the host nor the toolchain's
        # sysroot (a toolchain may re-root every other search path into it)
        file(GLOB RPICAMERA_ARCH_INCLUDES "${RPICAMERA_SYSROOT}/usr/include/*-linux-gnu")
        file(GLOB RPICAMERA_ARCH_LIBS "${RPICAMERA_SYSROOT}/usr/lib/*-linux-gnu")
        set(RPICAMERA_FIND_INCLUDE PATHS "${RPICAMERA_SYSROOT}/usr/include" ${RPICAMERA_ARCH_INCLUDES}
            NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
        set(RPICAMERA_FIND_LIBRARY PATHS ${RPICAMERA_ARCH_LIBS} "${RPICAMERA_SYSROOT}/usr/lib"
            NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
    else()
        # Default search: the host, or the sysroot of the toolchain when cross-compiling
        set(RPICAMERA_FIND_INCLUDE "")
        set(RPICAMERA_FIND_LIBRARY "")
    endif()
    find_path(RPICAMERA_LIBCAMERA_INCLUDE libcamera/libcamera.h PATH_SUFFIXES libcamera ${RPICAMERA_FIND_INCLUDE})
    find_path(RPICAMERA_JPEG_INCLUDE jpeglib.h ${RPICAMERA_FIND_INCLUDE})
    find_path(RPICAMERA_JCONFIG_INCLUDE jconfig.h ${RPICAMERA_FIND_INCLUDE})
    find_library(RPICAMERA_LIBCAMERA_LIBRARY camera ${RPICAMERA_FIND_LIBRARY})
    find_library(RPICAMERA_LIBCAMERA_BASE_LIBRARY camera-base ${RPICAMERA_FIND_LIBRARY})
    find_library(RPICAMERA_JPEG_LIBRARY jpeg ${RPICAMERA_FIND_LIBRARY})
    set(RPICAMERA_USE_LIBCAMERA ON)
    foreach (RPICAMERA_NEEDED IN ITEMS RPICAMERA_LIBCAMERA_INCLUDE RPICAMERA_JPEG_INCLUDE RPICAMERA_JCONFIG_INCLUDE
             RPICAMERA_LIBCAMERA_LIBRARY RPICAMERA_LIBCAMERA_BASE_LIBRARY RPICAMERA_JPEG_LIBRARY)
        if (NOT ${RPICAMERA_NEEDED})
            set(RPICAMERA_USE_LIBCAMERA OFF)
            if (RPICAMERA_BACKEND STREQUAL "LIBCAMERA")
                message(FATAL_ERROR "RpiCameraManager: ${RPICAMERA_NEEDED} not found. Install libcamera-dev and "
                                    "libjpeg62-turbo-dev or set RPICAMERA_SYSROOT")
            endif()
        endif()
    endforeach()
    if (NOT RPICAMERA_USE_LIBCAMERA)
        # A cross-compiled build is meant for the camera: say so loudly
        if (CMAKE_CROSSCOMPILING)
            message(WARNING "RpiCameraManager: libcamera or libjpeg not found; built without a camera "
                            "(every capture fails with NO_CAMERA). Set RPICAMERA_SYSROOT, or RPICAMERA_BACKEND "
                            "to LIBCAMERA to make this an error")
        else()
            message(STATUS "RpiCameraManager: libcamera or libjpeg not found; built without a camera (NO_CAMERA)")
        endif()
    endif()
endif()

if (RPICAMERA_USE_LIBCAMERA)
    set(RPICAMERA_CAMERA_SOURCE "${CMAKE_CURRENT_LIST_DIR}/LibcameraCamera.cpp")
else()
    set(RPICAMERA_CAMERA_SOURCE "${CMAKE_CURRENT_LIST_DIR}/NoCamera.cpp")
endif()

register_fprime_module(
    AUTOCODER_INPUTS
        "${CMAKE_CURRENT_LIST_DIR}/RpiCameraManager.fpp"
    SOURCES
        "${CMAKE_CURRENT_LIST_DIR}/RpiCameraManager.cpp"
        "${RPICAMERA_CAMERA_SOURCE}"
    DEPENDS
        Os
)

if (RPICAMERA_USE_LIBCAMERA)
    # libcamera needs C++17; its headers are not held to the project's warnings
    set_source_files_properties("${RPICAMERA_CAMERA_SOURCE}" PROPERTIES COMPILE_OPTIONS "-std=c++17")
    target_include_directories(fprime-sensors_RpiCamera_Components_RpiCameraManager SYSTEM PRIVATE
        "${RPICAMERA_LIBCAMERA_INCLUDE}" "${RPICAMERA_JPEG_INCLUDE}" "${RPICAMERA_JCONFIG_INCLUDE}")
    target_link_libraries(fprime-sensors_RpiCamera_Components_RpiCameraManager PUBLIC
        "${RPICAMERA_LIBCAMERA_LIBRARY}" "${RPICAMERA_LIBCAMERA_BASE_LIBRARY}" "${RPICAMERA_JPEG_LIBRARY}")
    if (RPICAMERA_SYSROOT)
        # RPICAMERA_SYSROOT holds libcamera but not the libraries libcamera itself needs: those are on the
        # target only. GNU ld otherwise fails the link on them; lld does not check them in the first place
        target_link_options(fprime-sensors_RpiCamera_Components_RpiCameraManager INTERFACE
            "LINKER:--allow-shlib-undefined")
    endif()
endif()

register_fprime_ut(
    AUTOCODER_INPUTS
        "${CMAKE_CURRENT_LIST_DIR}/RpiCameraManager.fpp"
    SOURCES
        "${CMAKE_CURRENT_LIST_DIR}/test/ut/RpiCameraManagerTestMain.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/test/ut/RpiCameraManagerTester.cpp"
    DEPENDS
        STest
    UT_AUTO_HELPERS
)
