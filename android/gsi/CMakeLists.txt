# SPDX-License-Identifier: GPL-3.0-or-later

cmake_minimum_required(VERSION 3.22)
project(zerodroid_gsi_contract LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(ZLIB REQUIRED)
find_package(Threads REQUIRED)

add_library(zerodroid_gsi_contract STATIC
  src/gsi_image_descriptor.cpp
  src/gsi_partition_set_validator.cpp
  src/gsi_import_plan.cpp
  src/gsi_import_execution.cpp
  src/gsi_sparse_import_execution.cpp
  src/gsi_partition_import_execution.cpp
  src/gsi_partition_import_storage.cpp
  src/gsi_partition_set_manifest.cpp
  src/gsi_guest_system_image_set.cpp
  src/gsi_guest_block_device.cpp
  src/gsi_guest_mount_coordinator.cpp
  src/gsi_guest_mount_namespace.cpp
  src/gsi_guest_file_access.cpp
  src/gsi_guest_vfs.cpp
  src/gsi_guest_process_fd_table.cpp
  src/gsi_guest_inode_cache.cpp
  src/gsi_guest_dentry_cache.cpp
  src/sha256.cpp
  src/gsi_image_analyzer.cpp
  src/partitioned_gsi_metadata_source.cpp
  src/partitioned_vintf_metadata.cpp
  src/partitioned_vintf_compatibility.cpp
  src/vintf_metadata_validator.cpp
  src/vintf_compatibility_checker.cpp
  src/vintf_model_parser.cpp
  src/guest_filesystem_image_probe.cpp
  src/erofs_reader.cpp
  src/ext4_reader.cpp
  src/crc32c.cpp
  src/sparse_image.cpp
  src/sparse_image_stream.cpp
  src/zip_archive.cpp
  src/zlib_raw_deflate_decoder.cpp
  src/gsi_importer.cpp
)

target_include_directories(zerodroid_gsi_contract
  PUBLIC include
)

target_link_libraries(zerodroid_gsi_contract
  PUBLIC ZLIB::ZLIB
)

target_compile_options(zerodroid_gsi_contract
  PRIVATE -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers
)

include(CTest)

if(BUILD_TESTING)
  add_executable(sha256_test tests/sha256_test.cpp)
  target_link_libraries(sha256_test PRIVATE zerodroid_gsi_contract)
  target_compile_options(sha256_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME sha256_test COMMAND sha256_test)

  add_executable(gsi_image_descriptor_test tests/gsi_image_descriptor_test.cpp)
  target_link_libraries(gsi_image_descriptor_test PRIVATE zerodroid_gsi_contract)
  target_compile_options(gsi_image_descriptor_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME gsi_image_descriptor_test COMMAND gsi_image_descriptor_test)

  add_executable(partitioned_vintf_compatibility_test tests/partitioned_vintf_compatibility_test.cpp)
  target_link_libraries(partitioned_vintf_compatibility_test PRIVATE zerodroid_gsi_contract)
  target_compile_options(partitioned_vintf_compatibility_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME partitioned_vintf_compatibility_test COMMAND partitioned_vintf_compatibility_test)

  add_executable(partitioned_vintf_metadata_test tests/partitioned_vintf_metadata_test.cpp)
  target_link_libraries(partitioned_vintf_metadata_test PRIVATE zerodroid_gsi_contract)
  target_compile_options(partitioned_vintf_metadata_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME partitioned_vintf_metadata_test COMMAND partitioned_vintf_metadata_test)

  add_executable(partitioned_gsi_metadata_source_test tests/partitioned_gsi_metadata_source_test.cpp)
  target_link_libraries(partitioned_gsi_metadata_source_test PRIVATE zerodroid_gsi_contract)
  target_compile_options(partitioned_gsi_metadata_source_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME partitioned_gsi_metadata_source_test COMMAND partitioned_gsi_metadata_source_test)

  add_executable(gsi_import_plan_test tests/gsi_import_plan_test.cpp)
  target_link_libraries(gsi_import_plan_test PRIVATE zerodroid_gsi_contract)
  target_compile_options(gsi_import_plan_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME gsi_import_plan_test COMMAND gsi_import_plan_test)

  add_executable(gsi_import_execution_test tests/gsi_import_execution_test.cpp)
  target_link_libraries(gsi_import_execution_test PRIVATE zerodroid_gsi_contract)
  target_compile_options(gsi_import_execution_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME gsi_import_execution_test COMMAND gsi_import_execution_test)

  add_executable(gsi_sparse_import_execution_test tests/gsi_sparse_import_execution_test.cpp)
  target_link_libraries(gsi_sparse_import_execution_test PRIVATE zerodroid_gsi_contract)
  target_compile_options(gsi_sparse_import_execution_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME gsi_sparse_import_execution_test COMMAND gsi_sparse_import_execution_test)

  add_executable(gsi_partition_import_execution_test tests/gsi_partition_import_execution_test.cpp)
  target_link_libraries(gsi_partition_import_execution_test PRIVATE zerodroid_gsi_contract)
  target_compile_options(gsi_partition_import_execution_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME gsi_partition_import_execution_test COMMAND gsi_partition_import_execution_test)

  add_executable(gsi_partition_set_manifest_test tests/gsi_partition_set_manifest_test.cpp)
  target_link_libraries(gsi_partition_set_manifest_test PRIVATE zerodroid_gsi_contract)
  target_compile_options(gsi_partition_set_manifest_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME gsi_partition_set_manifest_test COMMAND gsi_partition_set_manifest_test)

  add_executable(gsi_guest_block_device_test tests/gsi_guest_block_device_test.cpp)
  target_link_libraries(gsi_guest_block_device_test PRIVATE zerodroid_gsi_contract)
  target_compile_options(gsi_guest_block_device_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME gsi_guest_block_device_test COMMAND gsi_guest_block_device_test)

  add_executable(gsi_guest_mount_coordinator_test tests/gsi_guest_mount_coordinator_test.cpp)
  target_link_libraries(gsi_guest_mount_coordinator_test PRIVATE zerodroid_gsi_contract)
  target_compile_options(gsi_guest_mount_coordinator_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME gsi_guest_mount_coordinator_test COMMAND gsi_guest_mount_coordinator_test)

  add_executable(gsi_guest_mount_namespace_test tests/gsi_guest_mount_namespace_test.cpp)
  target_link_libraries(gsi_guest_mount_namespace_test PRIVATE zerodroid_gsi_contract)
  target_compile_options(gsi_guest_mount_namespace_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME gsi_guest_mount_namespace_test COMMAND gsi_guest_mount_namespace_test)

  add_executable(gsi_guest_file_access_test tests/gsi_guest_file_access_test.cpp)
  target_link_libraries(gsi_guest_file_access_test PRIVATE zerodroid_gsi_contract)
  target_compile_options(gsi_guest_file_access_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME gsi_guest_file_access_test COMMAND gsi_guest_file_access_test)

  add_executable(gsi_guest_vfs_test tests/gsi_guest_vfs_test.cpp)
  target_link_libraries(gsi_guest_vfs_test PRIVATE zerodroid_gsi_contract)
  target_compile_options(gsi_guest_vfs_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME gsi_guest_vfs_test COMMAND gsi_guest_vfs_test)

  add_executable(gsi_guest_process_fd_table_test tests/gsi_guest_process_fd_table_test.cpp)
  target_link_libraries(gsi_guest_process_fd_table_test PRIVATE zerodroid_gsi_contract Threads::Threads)
  target_compile_options(gsi_guest_process_fd_table_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME gsi_guest_process_fd_table_test COMMAND gsi_guest_process_fd_table_test)

  add_executable(gsi_guest_inode_cache_test tests/gsi_guest_inode_cache_test.cpp)
  target_link_libraries(gsi_guest_inode_cache_test PRIVATE zerodroid_gsi_contract)
  target_compile_options(gsi_guest_inode_cache_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME gsi_guest_inode_cache_test COMMAND gsi_guest_inode_cache_test)

  add_executable(gsi_guest_dentry_cache_test tests/gsi_guest_dentry_cache_test.cpp)
  target_link_libraries(gsi_guest_dentry_cache_test PRIVATE zerodroid_gsi_contract)
  target_compile_options(gsi_guest_dentry_cache_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME gsi_guest_dentry_cache_test COMMAND gsi_guest_dentry_cache_test)

  add_executable(gsi_guest_system_image_set_test tests/gsi_guest_system_image_set_test.cpp)
  target_link_libraries(gsi_guest_system_image_set_test PRIVATE zerodroid_gsi_contract)
  target_compile_options(gsi_guest_system_image_set_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME gsi_guest_system_image_set_test COMMAND gsi_guest_system_image_set_test)

  add_executable(gsi_partition_import_storage_test tests/gsi_partition_import_storage_test.cpp)
  target_link_libraries(gsi_partition_import_storage_test PRIVATE zerodroid_gsi_contract)
  target_compile_options(gsi_partition_import_storage_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME gsi_partition_import_storage_test COMMAND gsi_partition_import_storage_test)

  add_executable(gsi_partition_set_validator_test tests/gsi_partition_set_validator_test.cpp)
  target_link_libraries(gsi_partition_set_validator_test PRIVATE zerodroid_gsi_contract)
  target_compile_options(gsi_partition_set_validator_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME gsi_partition_set_validator_test COMMAND gsi_partition_set_validator_test)

  add_executable(gsi_image_analyzer_test tests/gsi_image_analyzer_test.cpp)
  target_link_libraries(gsi_image_analyzer_test PRIVATE zerodroid_gsi_contract)
  target_compile_options(gsi_image_analyzer_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME gsi_image_analyzer_test COMMAND gsi_image_analyzer_test)

  add_executable(vintf_metadata_validator_test tests/vintf_metadata_validator_test.cpp)
  target_link_libraries(vintf_metadata_validator_test PRIVATE zerodroid_gsi_contract)
  target_compile_options(vintf_metadata_validator_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME vintf_metadata_validator_test COMMAND vintf_metadata_validator_test)

  add_executable(vintf_compatibility_checker_test tests/vintf_compatibility_checker_test.cpp)
  target_link_libraries(vintf_compatibility_checker_test PRIVATE zerodroid_gsi_contract)
  target_compile_options(vintf_compatibility_checker_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME vintf_compatibility_checker_test COMMAND vintf_compatibility_checker_test)

  add_executable(vintf_model_parser_test tests/vintf_model_parser_test.cpp)
  target_link_libraries(vintf_model_parser_test PRIVATE zerodroid_gsi_contract)
  target_compile_options(vintf_model_parser_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME vintf_model_parser_test COMMAND vintf_model_parser_test)

  add_executable(guest_filesystem_image_probe_test tests/guest_filesystem_image_probe_test.cpp)
  target_link_libraries(guest_filesystem_image_probe_test PRIVATE zerodroid_gsi_contract)
  target_compile_options(guest_filesystem_image_probe_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME guest_filesystem_image_probe_test COMMAND guest_filesystem_image_probe_test)

  add_executable(erofs_reader_test tests/erofs_reader_test.cpp)
  target_link_libraries(erofs_reader_test PRIVATE zerodroid_gsi_contract)
  target_compile_options(erofs_reader_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME erofs_reader_test COMMAND erofs_reader_test)

  add_executable(crc32c_test tests/crc32c_test.cpp)
  target_link_libraries(crc32c_test PRIVATE zerodroid_gsi_contract)
  target_compile_options(crc32c_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME crc32c_test COMMAND crc32c_test)

  add_executable(ext4_reader_test tests/ext4_reader_test.cpp)
  target_link_libraries(ext4_reader_test PRIVATE zerodroid_gsi_contract)
  target_compile_options(ext4_reader_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME ext4_reader_test COMMAND ext4_reader_test)

  add_executable(filesystem_image_interop_test tests/filesystem_image_interop_test.cpp)
  target_link_libraries(filesystem_image_interop_test PRIVATE zerodroid_gsi_contract)
  target_compile_options(filesystem_image_interop_test PRIVATE -Wall -Wextra -Wpedantic -Werror)

  add_executable(filesystem_image_corruption_test tests/filesystem_image_corruption_test.cpp)
  target_link_libraries(filesystem_image_corruption_test PRIVATE zerodroid_gsi_contract)
  target_compile_options(filesystem_image_corruption_test PRIVATE -Wall -Wextra -Wpedantic -Werror)

  add_executable(sparse_image_stream_test tests/sparse_image_stream_test.cpp)
  target_link_libraries(sparse_image_stream_test PRIVATE zerodroid_gsi_contract)
  target_compile_options(sparse_image_stream_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME sparse_image_stream_test COMMAND sparse_image_stream_test)

  add_executable(sparse_image_test tests/sparse_image_test.cpp)
  target_link_libraries(sparse_image_test PRIVATE zerodroid_gsi_contract)
  target_compile_options(sparse_image_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME sparse_image_test COMMAND sparse_image_test)

  add_executable(zip_archive_test tests/zip_archive_test.cpp)
  target_link_libraries(zip_archive_test PRIVATE zerodroid_gsi_contract)
  target_compile_options(zip_archive_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME zip_archive_test COMMAND zip_archive_test)

  add_executable(gsi_importer_test tests/gsi_importer_test.cpp)
  target_link_libraries(gsi_importer_test PRIVATE zerodroid_gsi_contract)
  target_compile_options(gsi_importer_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME gsi_importer_test COMMAND gsi_importer_test)
endif()
