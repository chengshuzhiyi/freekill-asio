# alpine_static.cmake

# CMake may load a toolchain repeatedly, including inside try_compile projects.
# Keep it limited to idempotent settings; dependency targets belong to the project.
set(FK_STATIC_BUILD ON)
set(CMAKE_BUILD_TYPE MinSizeRel CACHE STRING "Build type")
set(BUILD_SHARED_LIBS OFF)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
set(CMAKE_EXE_LINKER_FLAGS_INIT "-static -static-libgcc -static-libstdc++ -Wl,--gc-sections")
