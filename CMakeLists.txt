# CMakeLists.txt - Cross-platform shared memory library build configuration
cmake_minimum_required(VERSION 3.10)
project(XPlatformSHM VERSION 1.0.0 LANGUAGES C)

# Set C standard
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

# Add compile options
if(MSVC)
    add_compile_options(/W4)
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()

# Platform detection
if(WIN32)
    add_definitions(-DSPM_XP_WINDOWS)
    message(STATUS "Building for Windows")
    
    if(CYGWIN)
        add_definitions(-DSPM_XP_CYGWIN)
        message(STATUS "  Using Cygwin")
    elseif(MINGW)
        add_definitions(-DSPM_XP_MINGW)
        message(STATUS "  Using MinGW")
    else()
        message(STATUS "  Using MSVC or native Windows")
        add_definitions(-DSPM_XP_SHM_EXPORTS)
    endif()
elseif(UNIX AND NOT APPLE)
    add_definitions(-DSPM_XP_LINUX)
    message(STATUS "Building for Linux")
    if(CYGWIN)
        add_definitions(-DSPM_XP_CYGWIN)
        message(STATUS "  Using Cygwin")
    elseif(MINGW)
        add_definitions(-DSPM_XP_MINGW)
        message(STATUS "  Using MinGW")
    else()
        message(STATUS "  Using native Linux")
    endif()
elseif(APPLE)
    add_definitions(-DSPM_XP_MACOS)
    message(STATUS "Building for macOS")
else()
    message(FATAL_ERROR "Unsupported platform")
endif()

# Source files
set(LIB_HEADERS
    ${CMAKE_CURRENT_SOURCE_DIR}/include/spm_xp_shm.h
)

set(LIB_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/src/spm_xp_shm_common.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/spm_xp_memory_manager.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/spm_xp_serialization.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/spm_xp_sync_manager.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/spm_xp_complex_data.c
)

# Platform-specific sources
if(WIN32)
    list(APPEND LIB_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/spm_xp_shm_windows.c)
else()
    list(APPEND LIB_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/spm_xp_shm_posix.c)
endif()

# Create static library
add_library(spm_xp_shm_static STATIC ${LIB_SOURCES})
set_target_properties(spm_xp_shm_static PROPERTIES OUTPUT_NAME spm_xp_shm)

# Create shared library
add_library(spm_xp_shm_shared SHARED ${LIB_SOURCES})
set_target_properties(spm_xp_shm_shared PROPERTIES OUTPUT_NAME spm_xp_shm)

# Platform-specific libraries
if(WIN32)
    target_link_libraries(spm_xp_shm_static PUBLIC kernel32)
    target_link_libraries(spm_xp_shm_shared PUBLIC kernel32)
else()
    target_link_libraries(spm_xp_shm_static PUBLIC rt pthread)
    target_link_libraries(spm_xp_shm_shared PUBLIC rt pthread)
    
    # Add math library if needed
    find_library(M_LIB m)
    if(M_LIB)
        target_link_libraries(spm_xp_shm_static PUBLIC ${M_LIB})
        target_link_libraries(spm_xp_shm_shared PUBLIC ${M_LIB})
    endif()
endif()

# Include directories
target_include_directories(spm_xp_shm_static PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

target_include_directories(spm_xp_shm_shared PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

# Export compile definitions for DLL
if(WIN32)
    target_compile_definitions(spm_xp_shm_shared PRIVATE SPM_XP_SHM_EXPORTS)
endif()

# Build executables
add_executable(spm_xp_producer ${CMAKE_CURRENT_SOURCE_DIR}/examples/spm_xp_producer.c)
target_link_libraries(spm_xp_producer spm_xp_shm_static)

add_executable(spm_xp_consumer ${CMAKE_CURRENT_SOURCE_DIR}/examples/spm_xp_consumer.c)
target_link_libraries(spm_xp_consumer spm_xp_shm_static)

# Optional: Build test programs
option(BUILD_TESTS "Build test programs" ON)
if(BUILD_TESTS)
    enable_testing()
    
    # Add test executable if test file exists
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_build.c")
        add_executable(spm_xp_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_build.c)
        target_link_libraries(spm_xp_test spm_xp_shm_static)
        add_test(NAME BasicTest COMMAND spm_xp_test)
    endif()
    
    # Add comprehensive test suite
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_spm_xp_shm.c")
        add_executable(spm_xp_test_suite ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_spm_xp_shm.c)
        target_link_libraries(spm_xp_test_suite spm_xp_shm_static)
        add_test(NAME FullTestSuite COMMAND spm_xp_test_suite)
    endif()
    
    # Add memory manager unit tests
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_memory_manager.c")
        add_executable(spm_xp_test_memory ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_memory_manager.c)
        target_link_libraries(spm_xp_test_memory spm_xp_shm_static)
        add_test(NAME MemoryManagerTests COMMAND spm_xp_test_memory)
    endif()
    
    # Add producer-consumer test
    add_test(NAME ProducerConsumerTest
             COMMAND ${CMAKE_COMMAND} -E env
             $<TARGET_FILE:spm_xp_producer> --count 10 &
             $<TARGET_FILE:spm_xp_consumer> --count 10)
endif()

# Optional: Build examples
option(BUILD_EXAMPLES "Build example programs" ON)
if(BUILD_EXAMPLES)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/examples/example_simple.c")
        add_executable(example_simple ${CMAKE_CURRENT_SOURCE_DIR}/examples/example_simple.c)
        target_link_libraries(example_simple spm_xp_shm_static)
    endif()
    
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/examples/example_advanced.c")
        add_executable(example_advanced ${CMAKE_CURRENT_SOURCE_DIR}/examples/example_advanced.c)
        target_link_libraries(example_advanced spm_xp_shm_static)
    endif()
    
    # Add specific example executables
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/examples/example_memory_rw.c")
        add_executable(example_memory_rw ${CMAKE_CURRENT_SOURCE_DIR}/examples/example_memory_rw.c)
        target_link_libraries(example_memory_rw spm_xp_shm_static)
    endif()
    
    # Add any other example files found in examples directory
    file(GLOB EXAMPLE_FILES "${CMAKE_CURRENT_SOURCE_DIR}/examples/example_*.c")
    foreach(EXAMPLE_FILE ${EXAMPLE_FILES})
        get_filename_component(EXAMPLE_NAME ${EXAMPLE_FILE} NAME_WE)
        if(NOT TARGET ${EXAMPLE_NAME})
            add_executable(${EXAMPLE_NAME} ${EXAMPLE_FILE})
            target_link_libraries(${EXAMPLE_NAME} spm_xp_shm_static)
        endif()
    endforeach()
endif()

# Installation rules
install(TARGETS spm_xp_shm_static spm_xp_shm_shared
        spm_xp_producer spm_xp_consumer
        EXPORT XPlatformSHMTargets
        RUNTIME DESTINATION bin
        LIBRARY DESTINATION lib
        ARCHIVE DESTINATION lib)

# Install additional test executables if they exist
if(TARGET spm_xp_test)
    install(TARGETS spm_xp_test
            RUNTIME DESTINATION bin/tests)
endif()

if(TARGET spm_xp_test_suite)
    install(TARGETS spm_xp_test_suite
            RUNTIME DESTINATION bin/tests)
endif()

install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/include/spm_xp_shm.h
        DESTINATION include)

# Package configuration
include(CMakePackageConfigHelpers)
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/XPlatformSHMConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY AnyNewerVersion
)

# Export targets
install(EXPORT XPlatformSHMTargets
        FILE XPlatformSHMTargets.cmake
        NAMESPACE XPlatformSHM::
        DESTINATION lib/cmake/XPlatformSHM)

# Create config file (check if template exists)
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/XPlatformSHMConfig.cmake.in")
    configure_file(${CMAKE_CURRENT_SOURCE_DIR}/XPlatformSHMConfig.cmake.in
                   "${CMAKE_CURRENT_BINARY_DIR}/XPlatformSHMConfig.cmake"
                   @ONLY)
else()
    # Create a simple config file if template doesn't exist
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/XPlatformSHMConfig.cmake"
"# XPlatformSHM Config
include(\"\${CMAKE_CURRENT_LIST_DIR}/XPlatformSHMTargets.cmake\")
")
endif()

install(FILES
        "${CMAKE_CURRENT_BINARY_DIR}/XPlatformSHMConfig.cmake"
        "${CMAKE_CURRENT_BINARY_DIR}/XPlatformSHMConfigVersion.cmake"
        DESTINATION lib/cmake/XPlatformSHM)

# CPack configuration for creating packages
set(CPACK_PACKAGE_NAME "XPlatformSHM")
set(CPACK_PACKAGE_VERSION ${PROJECT_VERSION})
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Cross-platform shared memory library")
set(CPACK_PACKAGE_VENDOR "Kilo Code")
set(CPACK_PACKAGE_CONTACT "kilocode@example.com")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
set(CPACK_RESOURCE_FILE_README "${CMAKE_CURRENT_SOURCE_DIR}/docs/README.md")

# Platform-specific packaging
if(WIN32)
    set(CPACK_GENERATOR "ZIP;NSIS")
elseif(APPLE)
    set(CPACK_GENERATOR "TGZ;DragNDrop")
else()
    set(CPACK_GENERATOR "TGZ;DEB;RPM")
endif()

include(CPack)

# Print configuration summary
message(STATUS "")
message(STATUS "Configuration Summary:")
message(STATUS "  Version: ${PROJECT_VERSION}")
message(STATUS "  Build type: ${CMAKE_BUILD_TYPE}")
message(STATUS "  Install prefix: ${CMAKE_INSTALL_PREFIX}")
message(STATUS "  Build tests: ${BUILD_TESTS}")
message(STATUS "  Build examples: ${BUILD_EXAMPLES}")
message(STATUS "")