# PKG-CONFIG IS USED AS THE MAIN DRIVER
# bc cmake is inconsistent as fuuuckkk

find_package(PkgConfig REQUIRED)

add_executable(RetroEngine ${RETRO_FILES})

set(RETRO_SUBSYSTEM "OGL" CACHE STRING "The subsystem to use")
option(USE_SDL_AUDIO "Whether or not to use SDL for audio instead of the default MiniAudio." OFF)

# Some distros like Debian 11 need this to prevent link errors (used by std::thread in Audio devices)
find_package(Threads REQUIRED)
target_link_libraries(RetroEngine Threads::Threads)

pkg_check_modules(Ogg REQUIRED IMPORTED_TARGET GLOBAL ogg)

if(NOT ${Ogg_FOUND})
    message(FATAL_ERROR "libogg not found, please install libogg from homebrew")
else()
    message("found libogg")
    target_link_libraries(RetroEngine PkgConfig::Ogg)
endif()

pkg_check_modules(Theora REQUIRED IMPORTED_TARGET theora theoradec)

if (NOT ${Theora_FOUND})
    message(FATAL_ERROR "theora not found, please install theora from homebrew")
else()
    message("found theora")
    target_link_libraries(RetroEngine PkgConfig::Theora)
endif()

if(RETRO_SUBSYSTEM STREQUAL "OGL")
    set(USE_MINIAUDIO ON)
    pkg_check_modules(GLFW REQUIRED IMPORTED_TARGET GLOBAL glfw3)

    if(NOT ${GLFW_FOUND})
        message(FATAL_ERROR "could not find glfw, please install glfw from homebrew")
    else()
        message("found GLFW")
    endif()

    pkg_check_modules(GLEW REQUIRED IMPORTED_TARGET GLOBAL glew)

    if(NOT ${GLEW_FOUND})
        message(FATAL_ERROR "could not find glew, please install glew from homebrew")
    else()
        message("found GLEW")
    endif()

    target_link_libraries(RetroEngine
        PkgConfig::GLEW
        PkgConfig::GLFW
    )
elseif(RETRO_SUBSYSTEM STREQUAL "VK")
    set(USE_MINIAUDIO ON)
    pkg_check_modules(GLFW REQUIRED IMPORTED_TARGET GLOBAL glfw3)

    if(NOT ${GLFW_FOUND})
        message(FATAL_ERROR "could not find glfw, please install from homebrew")
    else()
        message("found GLFW")
    endif()

    pkg_check_modules(Vulkan REQUIRED IMPORTED_TARGET GLOBAL vulkan)

    target_compile_definitions(RetroEngine PRIVATE VULKAN_USE_GLFW=1)
    target_link_libraries(RetroEngine
        PkgConfig::GLFW
        PkgConfig::Vulkan
    )
elseif(RETRO_SUBSYSTEM STREQUAL "SDL2")
    pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET GLOBAL sdl2)
    if(NOT ${SDL2_FOUND})
        message(FATAL_ERROR "could not find sdl2, please install from homebrew")
    else()
        message("found sdl2")
        target_link_libraries(RetroEngine PkgConfig::SDL2)
    endif()
elseif(RETRO_SUBSYSTEM STREQUAL "SDL3")
    pkg_check_modules(SDL3 REQUIRED IMPORTED_TARGET GLOBAL sdl3)
    if(NOT ${SDL3_FOUND})
        message(FATAL_ERROR "could not find sdl3, please install from homebrew")
    else()
        message("found sdl3")
        target_link_libraries(RetroEngine PkgConfig::SDL3)
    endif()
else()
    message(FATAL_ERROR "RETRO_SUBSYSTEM must be OGL, VK, SDL2, or SDL3 if available")
endif()

if(NOT RETRO_SUBSYSTEM STREQUAL SDL3)
    if(USE_SDL_AUDIO)
        pkg_check_modules(SDL3 sdl3 REQUIRED)
        target_link_libraries(RetroEngine ${SDL3_STATIC_LIBRARIES})
        target_link_options(RetroEngine PRIVATE ${SDL3_STATIC_LDLIBS_OTHER})
        target_compile_options(RetroEngine PRIVATE ${SDL3_STATIC_CFLAGS})
        target_compile_definitions(RetroEngine PRIVATE RETRO_AUDIODEVICE_SDL3=1)
    endif()
endif()
