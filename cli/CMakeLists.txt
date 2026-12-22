cmake_minimum_required(VERSION 3.20)
if(NOT DEFINED CMAKE_BUILD_TYPE AND NOT DEFINED CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()
if(APPLE AND NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET)
  set(CMAKE_OSX_DEPLOYMENT_TARGET 13.0 CACHE STRING "")
endif()
project(paddle_ocr LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreaded)

# macOS x86_64 has no static Paddle Inference in this release: that slice only
# identifies itself and reports unsupported_target. Other targets must have it.
set(inference_default ON)
if(APPLE AND (CMAKE_OSX_ARCHITECTURES STREQUAL "x86_64" OR
              (NOT CMAKE_OSX_ARCHITECTURES AND CMAKE_SYSTEM_PROCESSOR STREQUAL "x86_64")))
  set(inference_default OFF)
endif()
option(PADDLE_OCR_INFERENCE "Link the static Paddle Inference SDK" ${inference_default})
set(PADDLE_OCR_SDK "$ENV{PADDLE_OCR_SDK}" CACHE PATH "Output of cli/deps/build_sdk.py")

if(MSVC)
  add_compile_options(/W4 /utf-8 /permissive- /EHsc)
  add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
else()
  add_compile_options(-Wall -Wextra)
endif()

add_library(paddle_ocr_core STATIC
  src/arguments.cpp
  src/commands.cpp
  src/image_header.cpp
  src/model_registry.cpp
  src/options.cpp
  src/platform.cpp
  src/reading_order.cpp
  src/request_handler.cpp
  src/sha256.cpp)
target_include_directories(paddle_ocr_core PUBLIC include)
target_include_directories(paddle_ocr_core SYSTEM PUBLIC third_party)

if(PADDLE_OCR_INFERENCE)
  if(NOT PADDLE_OCR_SDK)
    set(PADDLE_OCR_SDK "${CMAKE_CURRENT_SOURCE_DIR}/../build/sdk")
  endif()
  include("${PADDLE_OCR_SDK}/sdk.cmake" OPTIONAL RESULT_VARIABLE sdk)
  if(NOT sdk)
    message(FATAL_ERROR "No inference SDK at ${PADDLE_OCR_SDK}. Run: python3 cli/deps/build_sdk.py")
  endif()
  target_sources(paddle_ocr_core PRIVATE
    src/detection.cpp src/image_decoder.cpp src/paddle_engine.cpp third_party/clipper/clipper.cpp)
  target_include_directories(paddle_ocr_core SYSTEM PRIVATE third_party/clipper)
  target_link_libraries(paddle_ocr_core PRIVATE paddle_ocr_sdk)
else()
  target_sources(paddle_ocr_core PRIVATE src/stub_engine.cpp)
endif()

add_executable(paddle-ocr main.cpp)
target_link_libraries(paddle-ocr PRIVATE paddle_ocr_core)
if(APPLE)
  # Paddle's archives carry far more kernels than OCR needs; registrations keep
  # the referenced ones alive, so unreferenced code and local symbols can go.
  target_link_options(paddle-ocr PRIVATE -Wl,-dead_strip -Wl,-no_exported_symbols -Wl,-x)
endif()
if(WIN32)
  # UTF-8 active code page and long paths.
  target_sources(paddle-ocr PRIVATE paddle-ocr.manifest)
  target_link_options(paddle-ocr PRIVATE /ENTRY:wmainCRTStartup)
endif()

include(CTest)
if(BUILD_TESTING)
  add_executable(paddle_ocr_tests tests/unit_tests.cpp)
  target_link_libraries(paddle_ocr_tests PRIVATE paddle_ocr_core)
  target_compile_definitions(paddle_ocr_tests PRIVATE PADDLE_OCR_INFERENCE=$<BOOL:${PADDLE_OCR_INFERENCE}>)
  add_test(NAME unit COMMAND paddle_ocr_tests)
endif()
