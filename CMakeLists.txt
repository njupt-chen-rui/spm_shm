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

find_package(Threads REQUIRED)

# Source files
set(LIB_HEADERS
    ${CMAKE_CURRENT_SOURCE_DIR}/include/spm_xp_shm.h
    ${CMAKE_CURRENT_SOURCE_DIR}/include/spm_ip_shm.h
)

# Collect C sources under src/ to avoid hard-failing when some example/common files are absent.
file(GLOB LIB_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/*.c")
list(REMOVE_DUPLICATES LIB_SOURCES)
 
# Ensure required IP shim implementation exists.
if (NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/spm_ip_shm.c")
    message(FATAL_ERROR "Required source ${CMAKE_CURRENT_SOURCE_DIR}/src/spm_ip_shm.c not found")
endif()
 
# Build source list with conditional platform implementation:
# - always include the common implementation src/spm_ip_shm.c
# - append platform-specific implementation (win vs posix) below
# This keeps other src/*.c files included while ensuring we only compile
# one platform backend. To add support for a new platform implementation,
# add a new conditional branch here and provide the corresponding source file.
set(SPM_IP_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/src/spm_ip_shm.c
)
 
# Remove explicit platform files from the generic list (we'll add the correct one below)
list(REMOVE_ITEM LIB_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/src/spm_ip_shm.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/spm_ip_shm_posix.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/spm_ip_shm_win.c
)
# Append remaining common sources discovered by the glob
list(APPEND SPM_IP_SOURCES ${LIB_SOURCES})
 
# Platform-specific implementation selection: append the appropriate platform file
if (WIN32)
    # Windows-specific implementation
    list(APPEND SPM_IP_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/spm_ip_shm_win.c)
else()
    # POSIX / non-Windows implementation
    list(APPEND SPM_IP_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/spm_ip_shm_posix.c)
endif()
 
# Create static library
add_library(spm_xp_shm_static STATIC ${SPM_IP_SOURCES})
set_target_properties(spm_xp_shm_static PROPERTIES OUTPUT_NAME spm_xp_shm)
 
# Create shared library
add_library(spm_xp_shm_shared SHARED ${SPM_IP_SOURCES})
set_target_properties(spm_xp_shm_shared PROPERTIES OUTPUT_NAME spm_xp_shm)

# Platform-specific libraries
if(WIN32)
    target_link_libraries(spm_xp_shm_static PUBLIC kernel32)
    target_link_libraries(spm_xp_shm_shared PUBLIC kernel32)
else()
    # Prefer modern CMake Threads wrapper instead of linking pthread directly.
    # Threads::Threads will resolve to pthread on POSIX platforms when available.
    find_package(Threads REQUIRED)
    target_link_libraries(spm_xp_shm_static PUBLIC rt Threads::Threads)
    target_link_libraries(spm_xp_shm_shared PUBLIC rt Threads::Threads)
    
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
# Producer/consumer examples: only add when the example sources exist.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/examples/spm_xp_producer.c")
    add_executable(spm_xp_producer ${CMAKE_CURRENT_SOURCE_DIR}/examples/spm_xp_producer.c)
    target_link_libraries(spm_xp_producer spm_xp_shm_static)
endif()
 
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/examples/spm_xp_consumer.c")
    add_executable(spm_xp_consumer ${CMAKE_CURRENT_SOURCE_DIR}/examples/spm_xp_consumer.c)
    target_link_libraries(spm_xp_consumer spm_xp_shm_static)
endif()

option(BUILD_EXAMPLES "Build example programs" ON)
if(BUILD_EXAMPLES)
    # New: spm_ip interface example programs (migrated examples)
    # These examples demonstrate the spm_ip wrapper usage (producer/consumer and complex data).
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/examples/spm_ip_producer.c")
        add_executable(spm_ip_producer ${CMAKE_CURRENT_SOURCE_DIR}/examples/spm_ip_producer.c)
        target_link_libraries(spm_ip_producer spm_xp_shm_static)
    endif()

    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/examples/spm_ip_consumer.c")
        add_executable(spm_ip_consumer ${CMAKE_CURRENT_SOURCE_DIR}/examples/spm_ip_consumer.c)
        target_link_libraries(spm_ip_consumer spm_xp_shm_static)
    endif()

endif()

# Optional: Build test programs
option(BUILD_TESTS "Build test programs" ON)
if(BUILD_TESTS)
    enable_testing()
    # Add basic spm_ip_shm example test (simple smoke test created for development)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_shm_basic.c")
        add_executable(spm_ip_shm_basic_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_shm_basic.c)
        target_link_libraries(spm_ip_shm_basic_test spm_xp_shm_static)
        add_test(NAME SpmIpShmBasicTest COMMAND $<TARGET_FILE:spm_ip_shm_basic_test>)
    endif()
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_shm_named_alloc.c")
        add_executable(spm_shm_named_alloc_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_shm_named_alloc.c)
        target_link_libraries(spm_shm_named_alloc_test spm_xp_shm_static)
        add_test(NAME SpmIpShmNamedTest COMMAND $<TARGET_FILE:spm_shm_named_alloc_test>)
    endif()

    # Reuse test: fill shared memory, free half randomly, then try to reallocate
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_shm_reuse.c")
        add_executable(spm_shm_reuse_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_shm_reuse.c)
        target_link_libraries(spm_shm_reuse_test spm_xp_shm_static)
        add_test(NAME SpmIpShmReuseTest COMMAND $<TARGET_FILE:spm_shm_reuse_test>)
    endif()

    # Sync registry fill/invalidate test: fill registry, invalidate half entries, then re-create
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_sync_registry_fill.c")
        add_executable(spm_ip_sync_registry_fill_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_sync_registry_fill.c)
        target_link_libraries(spm_ip_sync_registry_fill_test spm_xp_shm_static)
        add_test(NAME SpmIpShmSyncRegistryFillTest COMMAND $<TARGET_FILE:spm_ip_sync_registry_fill_test>)
    endif()

    # Sync registry small test: create 3 named semaphores, destroy middle, recreate and verify reuse
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_sync_registry_small.c")
        add_executable(spm_ip_sync_registry_small_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_sync_registry_small.c)
        target_link_libraries(spm_ip_sync_registry_small_test spm_xp_shm_static)
        add_test(NAME SpmIpShmSyncRegistrySmallTest COMMAND $<TARGET_FILE:spm_ip_sync_registry_small_test>)
    endif()


    # Add concurrent multi-process stress test for spm_ip_shm
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_spm_ip_concurrent.c")
        add_executable(spm_ip_concurrent_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_spm_ip_concurrent.c)
        target_link_libraries(spm_ip_concurrent_test spm_xp_shm_static)
        add_test(NAME SpmIpShmConcurrentTest COMMAND $<TARGET_FILE:spm_ip_concurrent_test>)
    endif()

    # Add multi-producer multi-consumer MPMC test for spm_ip_shm
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_spm_ip_mpmc.c")
        add_executable(spm_ip_mpmc_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_spm_ip_mpmc.c)
        target_link_libraries(spm_ip_mpmc_test spm_xp_shm_static)
        add_test(NAME SpmIpShmMpmcTest COMMAND $<TARGET_FILE:spm_ip_mpmc_test>)
    endif()

    # Add single-process comprehensive interface test
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_all_interfaces.c")
        add_executable(spm_ip_all_interfaces_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_all_interfaces.c)
        target_link_libraries(spm_ip_all_interfaces_test spm_xp_shm_static)
        add_test(NAME SpmIpShmAllInterfacesTest COMMAND $<TARGET_FILE:spm_ip_all_interfaces_test>)
    endif()
    
    # Add multi-process comprehensive interface test (POSIX)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_all_interfaces_mp.c")
        add_executable(spm_ip_all_interfaces_mp_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_all_interfaces_mp.c)
        target_link_libraries(spm_ip_all_interfaces_mp_test spm_xp_shm_static)
        add_test(NAME SpmIpShmAllInterfacesMpTest COMMAND $<TARGET_FILE:spm_ip_all_interfaces_mp_test>)
    endif()
    
    # Add semaphore cross-process tests (POSIX)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_semaphore_crossproc.c")
        add_executable(spm_ip_semaphore_crossproc_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_semaphore_crossproc.c)
        target_link_libraries(spm_ip_semaphore_crossproc_test spm_xp_shm_static)
        add_test(NAME SpmIpShmSemaphoreCrossProcTest COMMAND $<TARGET_FILE:spm_ip_semaphore_crossproc_test>)
    endif()
    
    # Add condition variable cross-process tests (POSIX)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_condvar_crossproc.c")
        add_executable(spm_ip_condvar_crossproc_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_condvar_crossproc.c)
        target_link_libraries(spm_ip_condvar_crossproc_test spm_xp_shm_static)
        add_test(NAME SpmIpShmCondVarCrossProcTest COMMAND $<TARGET_FILE:spm_ip_condvar_crossproc_test>)
    endif()

    # Add named semaphore access cross-process test
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_named_semaphore_access.c")
        add_executable(spm_ip_named_semaphore_access_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_named_semaphore_access.c)
        target_link_libraries(spm_ip_named_semaphore_access_test spm_xp_shm_static)
        add_test(NAME SpmIpShmNamedSemaphoreAccessTest COMMAND $<TARGET_FILE:spm_ip_named_semaphore_access_test>)
    endif()

    # Add small named semaphore cross-process test (POSIX + Windows child-mode)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_named_semaphore_small.c")
        add_executable(spm_ip_named_semaphore_small_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_named_semaphore_small.c)
        target_link_libraries(spm_ip_named_semaphore_small_test spm_xp_shm_static)
        add_test(NAME SpmIpShmNamedSemaphoreSmallTest COMMAND $<TARGET_FILE:spm_ip_named_semaphore_small_test>)
    endif()
    
    # Add named condition variable access cross-process test
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_named_condvar_access.c")
        add_executable(spm_ip_named_condvar_access_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_named_condvar_access.c)
        target_link_libraries(spm_ip_named_condvar_access_test spm_xp_shm_static)
        add_test(NAME SpmIpShmNamedCondVarAccessTest COMMAND $<TARGET_FILE:spm_ip_named_condvar_access_test>)
    endif()
    
    # Add named mutex access cross-process test
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_named_mutex_access.c")
        add_executable(spm_ip_named_mutex_access_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_named_mutex_access.c)
        target_link_libraries(spm_ip_named_mutex_access_test spm_xp_shm_static)
        add_test(NAME SpmIpShmNamedMutexAccessTest COMMAND $<TARGET_FILE:spm_ip_named_mutex_access_test>)
    endif()

    # Prefer a unified multi-producer / multi-consumer test.
    # If a dedicated MPMC test target exists, use it as the single combined test.
    # Otherwise, if both producer and consumer example targets exist, create a single
    # ProducerConsumerTest that runs both processes together (platform-specific fallback).
    if(TARGET spm_ip_mpmc_test)
        add_test(NAME SPMShmMPMCTest COMMAND $<TARGET_FILE:spm_ip_mpmc_test> 3 3 200 64)
        set_tests_properties(SPMShmMPMCTest PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
    elseif(TARGET spm_ip_producer AND TARGET spm_ip_consumer)
        # Fallback: add separate Producer and Consumer tests but force ordering so they run
        # as a single logical step. This avoids complex shell quoting on Windows while
        # preserving test granularity for easier debugging.
        add_test(NAME ProducerTest COMMAND $<TARGET_FILE:spm_ip_producer> --count 10 --interval 100)
        add_test(NAME ConsumerTest COMMAND $<TARGET_FILE:spm_ip_consumer> --count 10)
        # Ensure tests run serially and consumer runs after producer to avoid races
        set_tests_properties(ProducerTest PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
        set_tests_properties(ConsumerTest PROPERTIES DEPENDS ProducerTest TIMEOUT 120 RUN_SERIAL TRUE)
    endif()
endif()

# Set TIMEOUT and RUN_SERIAL for multi-process tests to avoid hangs and ordering issues on Windows/CI.
# Each property block is guarded by an existence check so it only applies when the corresponding test was added.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_spm_ip_concurrent.c")
    set_tests_properties(SpmIpShmConcurrentTest PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)
endif()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_spm_ip_mpmc.c")
    set_tests_properties(SpmIpShmMpmcTest PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
endif()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_all_interfaces_mp.c")
    set_tests_properties(SpmIpShmAllInterfacesMpTest PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)
endif()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_semaphore_crossproc.c")
    set_tests_properties(SpmIpShmSemaphoreCrossProcTest PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE)
endif()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_condvar_crossproc.c")
    set_tests_properties(SpmIpShmCondVarCrossProcTest PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE)
endif()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_named_condvar_access.c")
    set_tests_properties(SpmIpShmNamedCondVarAccessTest PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE)
endif()

# Set timeout and run-serial for the small named semaphore test if present
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_named_semaphore_small.c")
    set_tests_properties(SpmIpShmNamedSemaphoreSmallTest PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE)
endif()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_shm_reuse.c")
    set_tests_properties(SpmIpShmReuseTest PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)
endif()

# Optional: Build examples
option(BUILD_EXAMPLES "Build example programs" ON)
if(BUILD_EXAMPLES)
    # Add specific example executables
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/examples/spm_ip_memory_rw.c")
        add_executable(spm_ip_memory_rw ${CMAKE_CURRENT_SOURCE_DIR}/examples/spm_ip_memory_rw.c)
        target_link_libraries(spm_ip_memory_rw spm_xp_shm_static)
    endif()
    
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/examples/spm_ip_mutex_example.c")
        add_executable(spm_ip_mutex_example ${CMAKE_CURRENT_SOURCE_DIR}/examples/spm_ip_mutex_example.c)
        target_link_libraries(spm_ip_mutex_example spm_xp_shm_static)
    endif()

    # Named-metadata example removed (implementation deleted)
    # The spm_xp_named_metadata implementation was removed from the project,
    # so this example is intentionally not built to avoid unresolved symbols.
    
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
#
# Benchmarks: build optional benchmark executable(s)
#
option(BUILD_BENCHMARKS "Build benchmark programs" ON)
if(BUILD_BENCHMARKS)
# Optional Windows-specific benchmark target
    if(WIN32)
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/spm_ip_named_alloc_bench.c")
            add_executable(spm_ip_named_alloc_bench ${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/spm_ip_named_alloc_bench.c)
            target_link_libraries(spm_ip_named_alloc_bench spm_xp_shm_static Threads::Threads Psapi)
            target_include_directories(spm_ip_named_alloc_bench PRIVATE
                $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
            )
            install(TARGETS spm_ip_named_alloc_bench RUNTIME DESTINATION bin)
        endif()
    else()
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/spm_ip_named_alloc_bench.c")
            add_executable(spm_ip_named_alloc_bench ${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/spm_ip_named_alloc_bench.c)
            target_link_libraries(spm_ip_named_alloc_bench spm_xp_shm_static Threads::Threads)
            target_include_directories(spm_ip_named_alloc_bench PRIVATE
                $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
            )
            # Install benchmark binary for convenience
            install(TARGETS spm_ip_named_alloc_bench RUNTIME DESTINATION bin)
        endif()
    endif()
endif()

# Installation rules
# Install library targets and any example targets that were actually built.
set(_INSTALL_TARGETS spm_xp_shm_static spm_xp_shm_shared)
if (TARGET spm_xp_producer)
    list(APPEND _INSTALL_TARGETS spm_xp_producer)
endif()
if (TARGET spm_xp_consumer)
    list(APPEND _INSTALL_TARGETS spm_xp_consumer)
endif()
install(TARGETS ${_INSTALL_TARGETS}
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

if(TARGET spm_xp_test_expansion_basic)
    install(TARGETS spm_xp_test_expansion_basic
            RUNTIME DESTINATION bin/tests)
endif()

if(TARGET spm_xp_test_expansion_boundary)
    install(TARGETS spm_xp_test_expansion_boundary
            RUNTIME DESTINATION bin/tests)
endif()

if(TARGET spm_xp_test_expansion_concurrent)
    install(TARGETS spm_xp_test_expansion_concurrent
            RUNTIME DESTINATION bin/tests)
endif()

install(FILES
        ${CMAKE_CURRENT_SOURCE_DIR}/include/spm_xp_shm.h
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

if(COMMAND cpack)
    include(CPack)
else()
    message(WARNING "CPack not available; skipping package configuration")
endif()

# Print configuration summary
message(STATUS "")
message(STATUS "Configuration Summary:")
message(STATUS "  Version: ${PROJECT_VERSION}")
message(STATUS "  Build type: ${CMAKE_BUILD_TYPE}")
message(STATUS "  Install prefix: ${CMAKE_INSTALL_PREFIX}")
message(STATUS "  Build tests: ${BUILD_TESTS}")
message(STATUS "  Build examples: ${BUILD_EXAMPLES}")


# Add ABA replay high-contention test (Plan B stage B3 verification)
add_executable(spm_ip_aba_replay_test tests/test_aba_replay.c)
# Ensure include path to project root so headers like "include/spm_ip_shm.h" resolve
target_include_directories(spm_ip_aba_replay_test PRIVATE ${CMAKE_SOURCE_DIR})
# Link against the static library target produced by the project (use the actual target name)
target_link_libraries(spm_ip_aba_replay_test PRIVATE spm_xp_shm_static)
# Register with CTest
add_test(NAME SpmIpAbaReplayTest COMMAND spm_ip_aba_replay_test)
