# SPDX-License-Identifier: GPL-3.0-or-later

cmake_minimum_required(VERSION 3.22)
project(zerodroid_guest_arm64 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(zerodroid_guest_arm64 STATIC
  src/arm64_elf_loader.cpp
  src/arm64_elf_image.cpp
  src/arm64_elf_load_transaction.cpp
  src/arm64_elf_load_map.cpp
  src/arm64_guest_address_space.cpp
)

target_include_directories(zerodroid_guest_arm64
  PUBLIC include
)

target_compile_options(zerodroid_guest_arm64
  PRIVATE -Wall -Wextra -Wpedantic -Werror
)

include(CTest)

if(BUILD_TESTING)
  add_executable(arm64_elf_loader_test tests/arm64_elf_loader_test.cpp)
  target_link_libraries(arm64_elf_loader_test PRIVATE zerodroid_guest_arm64)
  target_compile_options(arm64_elf_loader_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME arm64_elf_loader_test COMMAND arm64_elf_loader_test)

  add_executable(arm64_elf_load_map_test tests/arm64_elf_load_map_test.cpp)
  target_link_libraries(arm64_elf_load_map_test PRIVATE zerodroid_guest_arm64)
  target_compile_options(arm64_elf_load_map_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME arm64_elf_load_map_test COMMAND arm64_elf_load_map_test)

  add_executable(arm64_elf_load_transaction_test tests/arm64_elf_load_transaction_test.cpp)
  target_link_libraries(arm64_elf_load_transaction_test PRIVATE zerodroid_guest_arm64)
  target_compile_options(arm64_elf_load_transaction_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME arm64_elf_load_transaction_test COMMAND arm64_elf_load_transaction_test)

  add_executable(arm64_guest_address_space_test tests/arm64_guest_address_space_test.cpp)
  target_link_libraries(arm64_guest_address_space_test PRIVATE zerodroid_guest_arm64)
  target_compile_options(arm64_guest_address_space_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME arm64_guest_address_space_test COMMAND arm64_guest_address_space_test)
endif()
