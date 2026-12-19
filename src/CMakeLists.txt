add_subdirectory(dom)
add_subdirectory(css_engine)
add_subdirectory(html)
add_subdirectory(url)

# --- SDL2 (windowing / input / rendering) ---
find_package(SDL2 QUIET CONFIG)

if(NOT SDL2_FOUND)
  find_package(SDL2 QUIET)
endif()

if(NOT TARGET SDL2::SDL2 AND NOT TARGET SDL2::SDL2-static)
  if(HOUND_FETCH_SDL2)
    include(FetchContent)
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
    set(SDL_TEST OFF CACHE BOOL "" FORCE)
    set(SDL_TESTS OFF CACHE BOOL "" FORCE)
    set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(
      SDL2
      GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
      GIT_TAG release-2.30.9
      GIT_SHALLOW TRUE
    )
    FetchContent_GetProperties(SDL2)
    if(NOT sdl2_POPULATED)
      FetchContent_Populate(SDL2)
      # Workaround: some Xlib/Xlibre setups conflict with SDL2's fallback typedef.
      set(_sdl_x11_xinput2_header "${sdl2_SOURCE_DIR}/src/video/x11/SDL_x11xinput2.h")
      if(EXISTS "${_sdl_x11_xinput2_header}")
        file(READ "${_sdl_x11_xinput2_header}" _sdl_x11_xinput2_content)
        string(REPLACE
          "#ifndef SDL_VIDEO_DRIVER_X11_SUPPORTS_GENERIC_EVENTS\n/* Define XGenericEventCookie as forward declaration when\n *xinput2 is not available in order to compile */\nstruct XGenericEventCookie;\ntypedef struct XGenericEventCookie XGenericEventCookie;\n#endif"
          "/* XGenericEventCookie is provided by system Xlib headers on this setup. */"
          _sdl_x11_xinput2_patched
          "${_sdl_x11_xinput2_content}")
        if(NOT _sdl_x11_xinput2_content STREQUAL "${_sdl_x11_xinput2_patched}")
          file(WRITE "${_sdl_x11_xinput2_header}" "${_sdl_x11_xinput2_patched}")
          message(STATUS "hound: applied SDL2 XGenericEventCookie compatibility patch")
        endif()
      endif()
      add_subdirectory(${sdl2_SOURCE_DIR} ${sdl2_BINARY_DIR})
    endif()
  else()
    message(FATAL_ERROR "SDL2 not found. Install SDL2 development package or set HOUND_FETCH_SDL2=ON.")
  endif()
endif()

set(CURL_USE_STATIC_LIBS OFF)
find_package(CURL REQUIRED)
# libcurl may need TLS libs resolved explicitly on this system.
find_library(_hound_ssl NAMES libssl.so.60 ssl)
find_library(_hound_crypto NAMES libcrypto.so.57 crypto)
set(_hound_curl_libs CURL::libcurl)
if(_hound_ssl)
  list(APPEND _hound_curl_libs ${_hound_ssl})
endif()
if(_hound_crypto)
  list(APPEND _hound_curl_libs ${_hound_crypto})
endif()

find_package(PkgConfig QUIET)
if(PKG_CONFIG_FOUND)
  pkg_check_modules(FREETYPE QUIET freetype2)
  pkg_check_modules(FONTCONFIG QUIET fontconfig)
endif()

add_executable(hound
  main.cpp
  browser/app.cpp
  css/simple_css.cpp
  layout/document_layout.cpp
  net/fetch.cpp
  platform/sdl_platform.cpp
  render/document_view.cpp
  text/font.cpp
  gfx/image.cpp
  url/url.cpp
)

target_include_directories(hound PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
  target_compile_options(hound PRIVATE -Wall -Wextra -Wpedantic)
  if(HOUND_WARNINGS_AS_ERRORS)
    target_compile_options(hound PRIVATE -Werror)
  endif()
endif()

# Normalize SDL2 target name across config/find/fetch paths.
set(_hound_sdl_target "")
if(TARGET SDL2::SDL2)
  set(_hound_sdl_target SDL2::SDL2)
elseif(TARGET SDL2::SDL2-static)
  set(_hound_sdl_target SDL2::SDL2-static)
elseif(TARGET SDL2-static)
  set(_hound_sdl_target SDL2-static)
elseif(TARGET SDL2)
  set(_hound_sdl_target SDL2)
endif()

if(_hound_sdl_target STREQUAL "")
  message(FATAL_ERROR "SDL2 target not found after configuration.")
endif()

target_link_libraries(hound PRIVATE ${_hound_sdl_target} ${_hound_curl_libs} hound_css_engine hound_dom hound_html)
# XI2 smooth-scroll on X11 is loaded via dlopen at runtime (no link dep).
if(FREETYPE_FOUND)
  target_include_directories(hound PRIVATE ${FREETYPE_INCLUDE_DIRS})
  target_link_libraries(hound PRIVATE ${FREETYPE_LINK_LIBRARIES})
endif()
if(FONTCONFIG_FOUND)
  target_include_directories(hound PRIVATE ${FONTCONFIG_INCLUDE_DIRS})
  target_link_libraries(hound PRIVATE ${FONTCONFIG_LINK_LIBRARIES})
endif()
# Transitive deps for freetype/fontconfig shared libs on this system.
target_link_libraries(hound PRIVATE png16 expat z m)
