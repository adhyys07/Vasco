cmake_minimum_required(VERSION 3.16)
project(minibrowser VERSION 0.3.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

# Sources grouped by subsystem; the browser pipeline runs net -> dom -> layout -> ui.
add_executable(minibrowser
  src/main.cpp
  src/core/poll_loop.cpp
  src/core/session_journal.cpp

  src/net/url.cpp
  src/net/http.cpp
  src/net/decode.cpp
  src/net/cache.cpp
  src/net/profile.cpp
  src/net/adblock.cpp
  src/net/storage.cpp
  src/net/passwords.cpp

  src/dom/dom.cpp
  src/dom/html.cpp
  src/dom/forms.cpp

  src/css/parser.cpp
  src/css/cascade.cpp
  src/css/animation.cpp
  src/css/fonts.cpp

  src/layout/style.cpp
  src/layout/layout.cpp

  src/ui/render.cpp
  src/ui/chrome.cpp
  src/ui/images.cpp
  src/ui/findbar.cpp
  src/ui/settings.cpp
  src/ui/crash.cpp
  src/ui/canvas.cpp
  src/ui/pip.cpp

  src/js/js.cpp
  src/js/prelude.cpp
  src/js/worker.cpp

  src/ext/json.cpp
  src/ext/package.cpp
  src/ext/extensions.cpp
  src/media/media.cpp

  src/js/extension_prelude.cpp
)

# All project headers are included src-root-relative, e.g. #include "net/url.h".
target_include_directories(minibrowser PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
  pkg_check_modules(SDL2PC QUIET sdl2)
  pkg_check_modules(TTFPC QUIET SDL2_ttf)
endif()

if(SDL2PC_FOUND AND TTFPC_FOUND)
  message(STATUS "SDL2 ${SDL2PC_VERSION} + SDL2_ttf ${TTFPC_VERSION} (pkg-config)")
  target_include_directories(minibrowser PRIVATE ${SDL2PC_INCLUDE_DIRS} ${TTFPC_INCLUDE_DIRS})
  target_link_directories(minibrowser PRIVATE ${SDL2PC_LIBRARY_DIRS} ${TTFPC_LIBRARY_DIRS})
  target_link_libraries(minibrowser PRIVATE ${SDL2PC_LIBRARIES} ${TTFPC_LIBRARIES})
else()
  message(STATUS "pkg-config did not find SDL2/SDL2_ttf, trying find_package")
  find_package(SDL2 REQUIRED)
  if(TARGET SDL2::SDL2)
    target_link_libraries(minibrowser PRIVATE SDL2::SDL2)
    if(TARGET SDL2::SDL2main)
      target_link_libraries(minibrowser PRIVATE SDL2::SDL2main)
    endif()
  else()
    target_include_directories(minibrowser PRIVATE ${SDL2_INCLUDE_DIRS})
    target_link_libraries(minibrowser PRIVATE ${SDL2_LIBRARIES})
  endif()

  find_library(SDL2_TTF_LIBRARY NAMES SDL2_ttf SDL2_ttf-2.0 REQUIRED)
  find_path(SDL2_TTF_INCLUDE_DIR NAMES SDL_ttf.h PATH_SUFFIXES SDL2 REQUIRED)
  target_include_directories(minibrowser PRIVATE ${SDL2_TTF_INCLUDE_DIR})
  target_link_libraries(minibrowser PRIVATE ${SDL2_TTF_LIBRARY})
endif()

if(PkgConfig_FOUND)
  pkg_check_modules(FTPC QUIET freetype2)
endif()
if(FTPC_FOUND)
  target_include_directories(minibrowser PRIVATE ${FTPC_INCLUDE_DIRS})
  target_link_directories(minibrowser PRIVATE ${FTPC_LIBRARY_DIRS})
  target_link_libraries(minibrowser PRIVATE ${FTPC_LIBRARIES})
else()
  find_package(Freetype REQUIRED)
  target_link_libraries(minibrowser PRIVATE Freetype::Freetype)
endif()

find_package(OpenSSL REQUIRED)
target_link_libraries(minibrowser PRIVATE OpenSSL::SSL OpenSSL::Crypto)

if(WIN32)
  target_link_libraries(minibrowser PRIVATE ws2_32 crypt32)
endif()

if(MSVC)
  target_compile_options(minibrowser PRIVATE /W4 /utf-8)
else()
  target_compile_options(minibrowser PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

find_path(QUICKJS_INCLUDE_DIR NAMES quickjs.h PATH_SUFFIXES quickjs-ng quickjs)
find_library(QUICKJS_LIBRARY NAMES qjs quickjs-ng quickjs PATH_SUFFIXES quickjs-ng quickjs)
if(NOT QUICKJS_INCLUDE_DIR OR NOT QUICKJS_LIBRARY)
  message(FATAL_ERROR "QuickJS not found. In an MSYS2 shell run: pacman -S mingw-w64-ucrt-x86_64-quickjs-ng")
endif()
message(STATUS "QuickJS: ${QUICKJS_LIBRARY}")
target_include_directories(minibrowser PRIVATE ${QUICKJS_INCLUDE_DIR})
target_link_libraries(minibrowser PRIVATE ${QUICKJS_LIBRARY})

if(MINGW)
  target_link_options(minibrowser PRIVATE -Wl,--stack,16777216)
elseif(MSVC)
  target_link_options(minibrowser PRIVATE /STACK:16777216)
endif()

find_package(ZLIB REQUIRED)
target_link_libraries(minibrowser PRIVATE ZLIB::ZLIB)

if(PkgConfig_FOUND)
  pkg_check_modules(BROTLIPC QUIET libbrotlidec)
endif()
if(BROTLIPC_FOUND)
  message(STATUS "brotli ${BROTLIPC_VERSION} (pkg-config)")
  target_include_directories(minibrowser PRIVATE ${BROTLIPC_INCLUDE_DIRS})
  target_link_directories(minibrowser PRIVATE ${BROTLIPC_LIBRARY_DIRS})
  target_link_libraries(minibrowser PRIVATE ${BROTLIPC_LIBRARIES})
else()
  find_library(BROTLIDEC_LIBRARY NAMES brotlidec)
  find_path(BROTLI_INCLUDE_DIR NAMES brotli/decode.h)
  if(NOT BROTLIDEC_LIBRARY OR NOT BROTLI_INCLUDE_DIR)
    message(FATAL_ERROR "brotli not found. In an MSYS2 shell run: pacman -S mingw-w64-ucrt-x86_64-brotli")
  endif()
  target_include_directories(minibrowser PRIVATE ${BROTLI_INCLUDE_DIR})
  target_link_libraries(minibrowser PRIVATE ${BROTLIDEC_LIBRARY})
endif()
if(PkgConfig_FOUND)
  pkg_check_modules(IMGPC QUIET SDL2_image)
endif()
if(IMGPC_FOUND)
  message(STATUS "SDL2_image ${IMGPC_VERSION} (pkg-config)")
  target_include_directories(minibrowser PRIVATE ${IMGPC_INCLUDE_DIRS})
  target_link_directories(minibrowser PRIVATE ${IMGPC_LIBRARY_DIRS})
  target_link_libraries(minibrowser PRIVATE ${IMGPC_LIBRARIES})
else()
  find_library(SDL2_IMAGE_LIBRARY NAMES SDL2_image SDL2_image-2.0 REQUIRED)
  find_path(SDL2_IMAGE_INCLUDE_DIR NAMES SDL_image.h PATH_SUFFIXES SDL2 REQUIRED)
  target_include_directories(minibrowser PRIVATE ${SDL2_IMAGE_INCLUDE_DIR})
  target_link_libraries(minibrowser PRIVATE ${SDL2_IMAGE_LIBRARY})
endif()

if(PkgConfig_FOUND)
  pkg_check_modules(FFMPEG QUIET libavformat libavcodec libavutil libswresample libswscale)
endif()
if(NOT FFMPEG_FOUND)
  message(FATAL_ERROR "FFmpeg not found. In an MSYS2 shell run: pacman -S mingw-w64-ucrt-x86_64-ffmpeg")
endif()
message(STATUS "FFmpeg: libavcodec ${FFMPEG_libavcodec_VERSION}")
target_include_directories(minibrowser PRIVATE ${FFMPEG_INCLUDE_DIRS})
target_link_directories(minibrowser PRIVATE ${FFMPEG_LIBRARY_DIRS})
target_link_libraries(minibrowser PRIVATE ${FFMPEG_LIBRARIES})

# Image downloads run on worker threads.
find_package(Threads REQUIRED)
target_link_libraries(minibrowser PRIVATE Threads::Threads)

# Tests: `ctest` in the build folder runs the unit tests and an offline smoke test.
option(VASCO_BUILD_TESTS "Build the unit tests" ON)
if(VASCO_BUILD_TESTS)
  enable_testing()
  add_executable(engine_tests tests/engine_tests.cpp src/core/poll_loop.cpp
                 src/core/session_journal.cpp src/ext/json.cpp)
  target_include_directories(engine_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  add_test(NAME engine COMMAND engine_tests ${CMAKE_CURRENT_BINARY_DIR}/engine-test.wal)
  add_executable(vasco_tests
    tests/vasco_tests.cpp
    src/net/url.cpp
    src/net/decode.cpp
    src/dom/dom.cpp
    src/dom/html.cpp
    src/dom/forms.cpp
    src/layout/style.cpp
    src/css/parser.cpp
    src/css/cascade.cpp
    src/css/fonts.cpp
    src/net/passwords.cpp
  )
  target_include_directories(vasco_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  target_link_libraries(vasco_tests PRIVATE ZLIB::ZLIB)
  if(BROTLIPC_FOUND)
    target_include_directories(vasco_tests PRIVATE ${BROTLIPC_INCLUDE_DIRS})
    target_link_directories(vasco_tests PRIVATE ${BROTLIPC_LIBRARY_DIRS})
    target_link_libraries(vasco_tests PRIVATE ${BROTLIPC_LIBRARIES})
  else()
    target_include_directories(vasco_tests PRIVATE ${BROTLI_INCLUDE_DIR})
    target_link_libraries(vasco_tests PRIVATE ${BROTLIDEC_LIBRARY})
  endif()
  add_test(NAME unit COMMAND vasco_tests)
  set_tests_properties(unit PROPERTIES ENVIRONMENT "VASCO_TEST_DIR=${CMAKE_CURRENT_BINARY_DIR}")
  if(WIN32)
    target_link_libraries(vasco_tests PRIVATE crypt32)
  endif()
  foreach(page about settings history)
    add_test(NAME smoke_${page}
             COMMAND ${CMAKE_COMMAND} -DEXE=$<TARGET_FILE:minibrowser> -DOUT=${CMAKE_CURRENT_BINARY_DIR}/smoke_${page}.png
                     -DPAGE=about:${page} -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/smoke.cmake)
    set_tests_properties(smoke_${page} PROPERTIES
                         ENVIRONMENT "APPDATA=${CMAKE_CURRENT_BINARY_DIR}/test-profile;HOME=${CMAKE_CURRENT_BINARY_DIR}/test-profile")
  endforeach()
endif()
