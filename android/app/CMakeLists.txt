# Shredline's native library ("main", which SDLActivity runs) and SDL3,
# from the source `make android` fetched (SDL_SOURCE).
cmake_minimum_required(VERSION 3.22)
project(shredline LANGUAGES C CXX)

set(SDL_SHARED ON CACHE BOOL "" FORCE)
set(SDL_STATIC OFF CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
add_subdirectory(${SDL_SOURCE} sdl)

set(TOP ${CMAKE_CURRENT_SOURCE_DIR}/../..)
# The same lists as the Makefile's CORE, CORE_X, CORE_C, IMGUI and APP
# (less the Linux main).
set(CORE model gp gp345 gpif gpwrite drumkit_data notation playorder loops sequence player backing edit layout highway
    piano sing drums psarc rocksmith sng wem midi fingering sync)
set(APP app app_chrome app_dialogs app_highway app_keys app_lyrics app_sound app_recording app_mixer app_play app_score
    app_settings app_widgets scoreview highwayview pianoview singview drumview theme library state bravura_data)
set(SOURCES ${TOP}/android/main_android.cpp ${TOP}/third_party/pugixml/pugixml.cpp
    ${TOP}/third_party/miniz/miniz.c ${TOP}/src/miniaudio.c ${TOP}/src/stb_vorbis.c
    ${TOP}/third_party/imgui/imgui.cpp ${TOP}/third_party/imgui/imgui_draw.cpp ${TOP}/third_party/imgui/imgui_tables.cpp
    ${TOP}/third_party/imgui/imgui_widgets.cpp
    ${TOP}/third_party/imgui/backends_linux/imgui_impl_sdl3.cpp ${TOP}/third_party/imgui/backends_linux/imgui_impl_opengl3.cpp)
foreach(f ${CORE} ${APP})
    list(APPEND SOURCES ${TOP}/src/${f}.cpp)
endforeach()

add_library(main SHARED ${SOURCES})
set_target_properties(main PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
target_compile_definitions(main PRIVATE "IMGUI_USER_CONFIG=\"imconfig_fw.h\"")
target_include_directories(main PRIVATE ${TOP}/src ${TOP}/third_party ${TOP}/third_party/imgui ${TOP}/third_party/imgui/backends_linux)
target_compile_options(main PRIVATE -O2 -Wno-unused-parameter)
target_link_libraries(main PRIVATE SDL3::SDL3 GLESv3 log android OpenSLES)
