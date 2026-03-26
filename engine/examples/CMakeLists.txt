# C++ Testing Executables

# Find all .cpp files in this directory
file(GLOB TEST_FILES "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")

# Create an executable for each test file
foreach(TEST_FILE ${TEST_FILES})
    # Get the filename without extension
    get_filename_component(TEST_NAME ${TEST_FILE} NAME_WE)

    # Create executable
    add_executable(${TEST_NAME} ${TEST_FILE})

    # Link project settings
    target_link_libraries(${TEST_NAME} PRIVATE
        engine_options
        engine_warnings
        profiler
    )

    # Link RTM for SIMD examples
    if(TEST_NAME MATCHES ".*simd.*" OR TEST_NAME MATCHES ".*rtm.*")
        target_link_libraries(${TEST_NAME} PRIVATE rtm::rtm)
    endif()

    # Link engine_core for test harness example (needs log, test_report, etc.)
    if(TEST_NAME MATCHES ".*test_harness.*")
        target_link_libraries(${TEST_NAME} PRIVATE engine_core)
    endif()

    # Debug symbols (Clang)
    if(WIN32)
        target_compile_options(${TEST_NAME} PRIVATE /Zi)
        target_link_options(${TEST_NAME} PRIVATE /DEBUG)
    else()
        target_compile_options(${TEST_NAME} PRIVATE -g)
    endif()
endforeach()
