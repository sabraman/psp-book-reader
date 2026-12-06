cmake_minimum_required(VERSION 3.15)

project(pspepub_host_tests LANGUAGES C CXX)

option(PSPEPUB_BUILD_HOST_TESTS "Build PSP-independent host tests" ON)

if(PSPEPUB_BUILD_HOST_TESTS)
  enable_testing()
  set(CMAKE_CXX_STANDARD 11)
  set(CMAKE_CXX_STANDARD_REQUIRED ON)
  set(CMAKE_CXX_EXTENSIONS OFF)

  add_executable(pspepub_host_tests
    tests/host_tests.cpp
    src/storage/app_paths.cpp
    src/core/viewport.cpp
    src/parser/css_parser.cpp
    src/parser/document_model.cpp
    src/parser/xhtml_parser.cpp
    src/layout/layout_engine.cpp
  )
  target_include_directories(pspepub_host_tests PRIVATE include)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(pspepub_host_tests PRIVATE -Wall -Wextra -Wpedantic)
  endif()
  add_test(NAME pspepub_host_tests COMMAND pspepub_host_tests)

  add_executable(pspepub_persistence_tests
    tests/persistence/test_persistence.cpp
    src/storage/record_store.cpp
    src/storage/reader_state_store.cpp
  )
  target_include_directories(pspepub_persistence_tests PRIVATE include)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(pspepub_persistence_tests PRIVATE -Wall -Wextra -Wpedantic)
  endif()
  add_test(NAME pspepub_persistence_tests COMMAND pspepub_persistence_tests)

  add_executable(pspepub_epub_tests
    tests/epub/epub_reader_foundation_test.cpp
    src/epub/epub_reader.cpp
    lib/pugixml/pugixml.cpp
    lib/miniz/miniz.c
  )
  target_include_directories(pspepub_epub_tests PRIVATE
    include lib/pugixml lib/miniz)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(pspepub_epub_tests PRIVATE -Wall -Wextra -Wpedantic)
  endif()
  add_test(NAME pspepub_epub_tests COMMAND pspepub_epub_tests
    "${CMAKE_SOURCE_DIR}/books/old-epub-without-images.epub"
    "${CMAKE_SOURCE_DIR}/books/epub3-with-images.epub"
    "${CMAKE_SOURCE_DIR}/books/中文测试.epub")

  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(PSPEPUB_SDL2 QUIET sdl2)
  endif()

  find_package(Threads REQUIRED)
  add_executable(pspepub_async_tests
    tests/async/async_chapter_loader_test.cpp
    src/layout/async_chapter_loader.cpp
    src/core/debug_logger.cpp
    src/storage/app_paths.cpp
    src/epub/epub_reader.cpp
    lib/pugixml/pugixml.cpp
    lib/miniz/miniz.c
    src/parser/html_text_extractor.cpp
    src/parser/document_model.cpp
    src/parser/css_parser.cpp
    src/parser/xhtml_parser.cpp
    src/layout/layout_engine.cpp
  )
  target_include_directories(pspepub_async_tests PRIVATE
    include lib/pugixml lib/miniz ${PSPEPUB_SDL2_INCLUDE_DIRS})
  target_link_directories(pspepub_async_tests PRIVATE
    ${PSPEPUB_SDL2_LIBRARY_DIRS})
  target_link_libraries(pspepub_async_tests PRIVATE Threads::Threads ${PSPEPUB_SDL2_LIBRARIES})
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(pspepub_async_tests PRIVATE -Wall -Wextra -Wpedantic)
  endif()
  add_test(NAME pspepub_async_tests COMMAND pspepub_async_tests
    "${CMAKE_SOURCE_DIR}/books/old-epub-without-images.epub")

  if(PSPEPUB_SDL2_FOUND)
    add_executable(pspepub_input_tests
      tests/input/input_handler_test.cpp
      src/input/input_handler.cpp
    )
    target_include_directories(pspepub_input_tests PRIVATE
      include ${PSPEPUB_SDL2_INCLUDE_DIRS})
    target_link_directories(pspepub_input_tests PRIVATE
      ${PSPEPUB_SDL2_LIBRARY_DIRS})
    target_link_libraries(pspepub_input_tests PRIVATE ${PSPEPUB_SDL2_LIBRARIES})
    target_compile_options(pspepub_input_tests PRIVATE
      ${PSPEPUB_SDL2_CFLAGS_OTHER})
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
      target_compile_options(pspepub_input_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME pspepub_input_tests COMMAND pspepub_input_tests)
  else()
    message(STATUS "Host SDL2 not found; input tests will be skipped")
  endif()
endif()
