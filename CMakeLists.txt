cmake_minimum_required(VERSION 3.16)
project(Tainah VERSION 3.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    # Release builds have always shipped from RelWithDebInfo; keep the same code generation.
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif ()

include(CTest)
include(GNUInstallDirs)

# ---- WORLD vocoder (vendored, modified BSD) ----------------------------------
file(GLOB WORLD_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/third_party/world/src/*.cpp)
add_library(tainah_world STATIC ${WORLD_SOURCES})
target_include_directories(tainah_world PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/third_party/world/src)
# Keep WORLD internal to the engine: only the lt_* ABI is exported.
set_target_properties(tainah_world PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN YES)
target_compile_options(tainah_world PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/W0> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-w>)

# ---- Engine: shared library with the C ABI ------------------------------------
add_library(tainah_motor SHARED
    src/abi.cpp
    src/analysis_cache.cpp
    src/formants.cpp
    src/options.cpp
    src/pitch_curve.cpp
    src/render.cpp
    src/world_model.cpp
)
target_include_directories(tainah_motor
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(tainah_motor PRIVATE tainah_world)
target_compile_definitions(tainah_motor PRIVATE MOTOR_TAINAH_BUILD)
set_target_properties(tainah_motor PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN YES
    VERSION 1.0.0
    SOVERSION 1
)

# ---- Classic UTAU resampler executable ----------------------------------------
add_executable(Tainah cli/main.cpp cli/utau_args.cpp cli/wav.cpp)
target_link_libraries(Tainah PRIVATE tainah_motor)
target_compile_options(Tainah PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
if (APPLE)
    set_target_properties(Tainah PROPERTIES INSTALL_RPATH "@loader_path" BUILD_RPATH "@loader_path" BUILD_WITH_INSTALL_RPATH TRUE)
else ()
    set_target_properties(Tainah PROPERTIES INSTALL_RPATH "$ORIGIN" BUILD_RPATH "$ORIGIN" BUILD_WITH_INSTALL_RPATH TRUE)
endif ()

install(TARGETS tainah_motor
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(TARGETS Tainah RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES include/tainah.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/tainah-motor)

# ---- Tests ---------------------------------------------------------------------
if (BUILD_TESTING)
    find_package(Threads REQUIRED)
    add_executable(tainah_abi_test tests/abi_test.cpp)
    target_link_libraries(tainah_abi_test PRIVATE tainah_motor Threads::Threads)
    add_test(NAME tainah_abi COMMAND tainah_abi_test)

    add_executable(tainah_timing_test tests/timing_test.cpp)
    target_include_directories(tainah_timing_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/src)
    add_test(NAME tainah_timing COMMAND tainah_timing_test)
endif ()
