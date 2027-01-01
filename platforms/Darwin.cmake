# PKG-CONFIG IS USED AS THE MAIN DRIVER
# bc cmake is inconsistent as fuuuckkk

find_package(PkgConfig REQUIRED)

add_executable(RetroEngine ${RETRO_FILES})

set(RETRO_SUBSYSTEM "VK" CACHE STRING "The subsystem to use")
set(RETRO_ICON ${RETRO_NAME}/${RETRO_NAME}.icns CACHE STRING "The icon to use for the application bundle")
set(DEP_PATH mac)

option(USE_MINIAUDIO "Whether or not to use MiniAudio." OFF)
option(RETRO_RESOURCES "Whether or not use macOS's bundle to house the game files" ON)

target_sources(RetroEngine PRIVATE ${RETRO_ICON} dependencies/${DEP_PATH}/cocoaHelpers.mm)

if (${RETRO_RESOURCES})
    set_source_files_properties(${RETRO_ICON} PROPERTIES MACOSX_PACKAGE_LOCATION "Resources")
endif()

pkg_check_modules(Ogg REQUIRED IMPORTED_TARGET GLOBAL ogg)

if(NOT ${Ogg_FOUND})
    message(FATAL_ERROR "libogg not found, please install libogg from homebrew")
else()
    message("found libogg")
    target_link_libraries(RetroEngine PkgConfig::Ogg)
endif()

pkg_check_modules(Theora REQUIRED IMPORTED_TARGET theora)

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
else()
    message(FATAL_ERROR "RETRO_SUBSYSTEM must be OGL, VK, or SDL2")
endif()

target_link_libraries(RetroEngine "-framework AppKit" "-framework IOKit")

set_target_properties(RetroEngine PROPERTIES
    MACOSX_BUNDLE ${RETRO_RESOURCES}
    MACOSX_BUNDLE_ICON_FILE ${RETRO_NAME}
    BUILD_RPATH "@loader_path/../../Frameworks"
)

target_compile_definitions(RetroEngine PRIVATE
    RETRO_AUDIODEVICE_MINI=$<BOOL:${USE_MINIAUDIO}>
    RETRO_RESOURCES=$<BOOL:${RETRO_RESOURCES}>
)

if (${WITH_RSDK} AND NOT ${GAME_STATIC} AND ${RETRO_RESOURCES} AND NOT EXISTS ${CMAKE_CURRENT_BINARY_DIR}/../Frameworks)
    add_custom_command(TARGET RetroEngine POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory
            $<TARGET_FILE_DIR:RetroEngine>/../Frameworks/
    )

    add_custom_command(TARGET RetroEngine POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:${GAME_NAME}>
            $<TARGET_FILE_DIR:RetroEngine>/../Frameworks/)
endif()
