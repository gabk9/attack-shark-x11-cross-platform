if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin" OR CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    cmake_minimum_required(VERSION 3.21.1)
else()
    cmake_minimum_required(VERSION 3.16)
endif()

if((CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin" OR CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    AND NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "13.0" CACHE STRING "Minimum macOS deployment target")
endif()

project(attack-shark-x11-cross-platform
    VERSION 1.1.0
    LANGUAGES CXX
)

# ---------------------------------------------------------------------------
# Build parallelism (Ninja)
# ---------------------------------------------------------------------------

include(ProcessorCount)
ProcessorCount(PROJECT_BUILD_PROCESSOR_COUNT)
if(PROJECT_BUILD_PROCESSOR_COUNT GREATER 0)
    set_property(GLOBAL APPEND PROPERTY JOB_POOLS
        compile_pool=${PROJECT_BUILD_PROCESSOR_COUNT}
    )
endif()

# ---------------------------------------------------------------------------
# Build configuration
# ---------------------------------------------------------------------------

set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ---------------------------------------------------------------------------
# Qt dependencies
# ---------------------------------------------------------------------------

set(QT_REQUIRED_COMPONENTS Widgets)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    list(APPEND QT_REQUIRED_COMPONENTS DBus)
endif()

find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS ${QT_REQUIRED_COMPONENTS})
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS ${QT_REQUIRED_COMPONENTS})

# ---------------------------------------------------------------------------
# Source files
# ---------------------------------------------------------------------------

set(PROJECT_SOURCES
    # Entry point
    src/main.cpp

    # Core
    src/core/types.h
    src/core/profile_store.h
    src/core/profile_store.cpp

    # Device
    src/device/attackshark_device.h
    src/device/attackshark_device.cpp

    # UI
    src/ui/atsx11.h
    src/ui/atsx11.cpp
    src/ui/atsx11.ui

    src/ui/settings.h
    src/ui/settings.cpp
    src/ui/settings.ui

    # Resources
    src/resources/mouse_model_display.qrc
)

# ---------------------------------------------------------------------------
# Executable
# ---------------------------------------------------------------------------

if(QT_VERSION_MAJOR GREATER_EQUAL 6)
    qt_add_executable(attackshark-x11
        MANUAL_FINALIZATION
        ${PROJECT_SOURCES}
    )
else()
    add_executable(attackshark-x11
        ${PROJECT_SOURCES}
    )
endif()

set_target_properties(attackshark-x11 PROPERTIES
    OUTPUT_NAME "attack-shark-x11"
)

if(WIN32)
    set_target_properties(attackshark-x11 PROPERTIES
        WIN32_EXECUTABLE TRUE
    )
    configure_file(
        packaging/windows/attack-shark-x11.rc.in
        "${CMAKE_CURRENT_BINARY_DIR}/attack-shark-x11.rc"
        @ONLY
    )
    target_sources(attackshark-x11 PRIVATE
        "${CMAKE_CURRENT_BINARY_DIR}/attack-shark-x11.rc"
    )
endif()

# ---------------------------------------------------------------------------
# Include directories
# ---------------------------------------------------------------------------

target_include_directories(attackshark-x11 PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if(PROJECT_BUILD_PROCESSOR_COUNT GREATER 0)
    set_property(TARGET attackshark-x11 PROPERTY JOB_POOL_COMPILE compile_pool)
endif()

# ---------------------------------------------------------------------------
# Compiler options
# ---------------------------------------------------------------------------

if(MSVC)
    target_compile_options(attackshark-x11 PRIVATE /W4 /permissive-)
else()
    target_compile_options(attackshark-x11 PRIVATE
        -Wall
        -Wextra
        -Wpedantic
    )
endif()

# ---------------------------------------------------------------------------
# Qt libraries
# ---------------------------------------------------------------------------

target_link_libraries(attackshark-x11 PRIVATE
    Qt${QT_VERSION_MAJOR}::Widgets
)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_libraries(attackshark-x11 PRIVATE Qt${QT_VERSION_MAJOR}::DBus)
endif()

if(WIN32)
    target_link_libraries(attackshark-x11 PRIVATE setupapi hid cfgmgr32)
endif()

if(APPLE)
    find_library(IOKIT_FRAMEWORK IOKit REQUIRED)
    find_library(COREFOUNDATION_FRAMEWORK CoreFoundation REQUIRED)
    target_link_libraries(attackshark-x11 PRIVATE
        ${IOKIT_FRAMEWORK}
        ${COREFOUNDATION_FRAMEWORK}
    )
endif()

# ---------------------------------------------------------------------------
# Installation
# ---------------------------------------------------------------------------

include(GNUInstallDirs)

install(TARGETS attackshark-x11
    BUNDLE DESTINATION .
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

# ---------------------------------------------------------------------------
# Linux-specific installation and packaging
# ---------------------------------------------------------------------------

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")

    install(FILES packaging/linux/attackshark-x11.desktop
        DESTINATION ${CMAKE_INSTALL_DATADIR}/applications
    )

    install(FILES packaging/linux/icons/attack-shark-x11.png
        DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/256x256/apps
    )

    install(FILES packaging/linux/70-attackshark.rules
        DESTINATION lib/udev/rules.d
    )

    # -----------------------------------------------------------------------
    # Debian packaging (CPack)
    # -----------------------------------------------------------------------

    set(CPACK_PACKAGE_NAME "attack-shark-x11-cross-platform")
    set(CPACK_PACKAGE_VENDOR "Attack Shark X11 Cross-Platform contributors")
    set(CPACK_PACKAGE_CONTACT "gabk9")

    set(CPACK_PACKAGE_DESCRIPTION_SUMMARY
        "Unofficial Cross-Platform configuration utility for the Attack Shark X11 mouse"
    )

    set(CPACK_PACKAGE_HOMEPAGE_URL
        "https://github.com/gabk9/attack-shark-x11-cross-platform"
    )

    set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")

    set(CPACK_DEBIAN_PACKAGE_MAINTAINER
        "Attack Shark X11 Cross-Platform contributors"
    )

    set(CPACK_DEBIAN_PACKAGE_SECTION "utils")

    # Map the build machine's architecture.
    if(NOT CPACK_DEBIAN_PACKAGE_ARCHITECTURE)
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64)$")
            set(CPACK_DEBIAN_PACKAGE_ARCHITECTURE "amd64")
        elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$")
            set(CPACK_DEBIAN_PACKAGE_ARCHITECTURE "arm64")
        elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(armv7l|armhf)$")
            set(CPACK_DEBIAN_PACKAGE_ARCHITECTURE "armhf")
        elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(i[3-6]86|x86)$")
            set(CPACK_DEBIAN_PACKAGE_ARCHITECTURE "i386")
        elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^riscv64$")
            set(CPACK_DEBIAN_PACKAGE_ARCHITECTURE "riscv64")
        else()
            set(CPACK_DEBIAN_PACKAGE_ARCHITECTURE
                "${CMAKE_SYSTEM_PROCESSOR}"
            )
        endif()
    endif()

    set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS OFF)
    set(CPACK_DEBIAN_PACKAGE_DEPENDS
        "libc6, libqt${QT_VERSION_MAJOR}widgets${QT_VERSION_MAJOR}, libqt${QT_VERSION_MAJOR}dbus${QT_VERSION_MAJOR}"
    )

    set(CPACK_DEBIAN_FILE_NAME
        "attack-shark-x11-${CMAKE_SYSTEM_PROCESSOR}.deb"
    )
    set(CPACK_PACKAGING_INSTALL_PREFIX "/usr")
    set(CPACK_GENERATOR "DEB")
    set(CPACK_PACKAGE_DIRECTORY "${PROJECT_SOURCE_DIR}/dist/linux")

    include(CPack)

endif()

# ---------------------------------------------------------------------------
# Qt finalization
# ---------------------------------------------------------------------------

if(QT_VERSION_MAJOR EQUAL 6)
    qt_finalize_executable(attackshark-x11)
endif()
