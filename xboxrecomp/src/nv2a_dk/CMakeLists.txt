cmake_minimum_required(VERSION 3.20)
project(nv2a_dk C)

# deko3d renderer for the pushbuffer executor (Switch only; skeleton, see
# nv2a_dk.c). Same shader generators as nv2a_vk, in their Vulkan dialect; the
# shaders come precompiled (DKSH from tools/deko3d/k1.py), no compiler at run
# time. In the game build with XBOXRECOMP_DEKO3D=ON (next to nv2a_vk, whose
# copies of the generators it uses), or on its own:
#   cmake -S xboxrecomp/src/nv2a_dk -B <dir> -G Ninja
#         -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/Switch.cmake && ninja -C <dir>
if(NOT NINTENDO_SWITCH)
    message(FATAL_ERROR "nv2a_dk needs the Switch toolchain (deko3d)")
endif()
if(TARGET xbox_nv2a_vk)
    add_library(xbox_nv2a_dk STATIC nv2a_dk.c)
    target_link_libraries(xbox_nv2a_dk PUBLIC xbox_nv2a_vk)
else()
    add_library(xbox_nv2a_dk STATIC
        nv2a_dk.c
        ../nv2a_gl/gl_vsh.c
        ../nv2a_gl/gl_psh.c
    )
endif()
# PRIVATE: a PUBLIC -I reaches every game source and rebuilds the lifted
# code when DEKO3D is switched (main.c declares nv2a_dk_install itself).
target_include_directories(xbox_nv2a_dk PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(xbox_nv2a_dk PUBLIC deko3d nx)
# nv2a_dk.c logs failed gpfifo kickoffs (deko3d aborts on them without a word).
target_link_options(xbox_nv2a_dk INTERFACE "LINKER:--wrap=nvGpuChannelKickoff")
target_compile_options(xbox_nv2a_dk PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -O2)
