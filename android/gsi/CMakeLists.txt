# SPDX-License-Identifier: GPL-3.0-or-later

cmake_minimum_required(VERSION 3.22)
project(zerodroid_gsi_contract LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(zerodroid_gsi_contract STATIC
  src/gsi_image_descriptor.cpp
  src/sparse_image.cpp
)

target_include_directories(zerodroid_gsi_contract
  PUBLIC include
)

target_compile_options(zerodroid_gsi_contract
  PRIVATE -Wall -Wextra -Wpedantic -Werror
)

include(CTest)

if(BUILD_TESTING)
  add_executable(gsi_image_descriptor_test
    tests/gsi_image_descriptor_test.cpp
  )
  target_link_libraries(gsi_image_descriptor_test
    PRIVATE zerodroid_gsi_contract
  )
  target_compile_options(gsi_image_descriptor_test
    PRIVATE -Wall -Wextra -Wpedantic -Werror
  )
  add_test(NAME gsi_image_descriptor_test COMMAND gsi_image_descriptor_test)

  add_executable(sparse_image_test
    tests/sparse_image_test.cpp
  )
  target_link_libraries(sparse_image_test
    PRIVATE zerodroid_gsi_contract
  )
  target_compile_options(sparse_image_test
    PRIVATE -Wall -Wextra -Wpedantic -Werror
  )
  add_test(NAME sparse_image_test COMMAND sparse_image_test)
endif()
