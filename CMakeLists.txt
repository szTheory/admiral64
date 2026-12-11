cmake_minimum_required(VERSION 3.20)
project(admiral64 VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

include(CTest)

set(A64_TEST_ROM_DIR "$ENV{A64_TEST_ROM_DIR}" CACHE PATH
  "External pinned firmware directory for opt-in Open ROM tests")

add_library(admiral64_machine STATIC src/machine.c src/cpu6510.c)
add_library(admiral64::machine ALIAS admiral64_machine)
target_include_directories(admiral64_machine PUBLIC
  "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
)

if(BUILD_TESTING)
  add_executable(pal_diagnostic_test tests/pal_diagnostic.c)
  target_link_libraries(pal_diagnostic_test PRIVATE admiral64::machine)
  add_test(NAME pal_reset_pixel COMMAND pal_diagnostic_test)
  set_tests_properties(pal_reset_pixel PROPERTIES TIMEOUT 5)
  add_test(NAME pal_cpu_vic COMMAND pal_diagnostic_test --cpu-vic)
  set_tests_properties(pal_cpu_vic PROPERTIES TIMEOUT 10)
  add_test(NAME pal_cia_sid COMMAND pal_diagnostic_test --cia-sid)
  set_tests_properties(pal_cia_sid PROPERTIES TIMEOUT 10)
  add_test(NAME pal_partition COMMAND pal_diagnostic_test --partition)
  set_tests_properties(pal_partition PROPERTIES TIMEOUT 15)

  add_executable(open_firmware_test tests/open_firmware.c)
  target_include_directories(open_firmware_test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(open_firmware_test PRIVATE admiral64::machine)
  add_test(NAME open_firmware_cld COMMAND open_firmware_test --cld)
  set_tests_properties(open_firmware_cld PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_txs COMMAND open_firmware_test --txs)
  set_tests_properties(open_firmware_txs PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_jsr COMMAND open_firmware_test --jsr)
  set_tests_properties(open_firmware_jsr PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_absx COMMAND open_firmware_test --absx)
  set_tests_properties(open_firmware_absx PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_cmpx COMMAND open_firmware_test --cmpx)
  set_tests_properties(open_firmware_cmpx PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_rts COMMAND open_firmware_test --rts)
  set_tests_properties(open_firmware_rts PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_stx COMMAND open_firmware_test --stx-zp)
  set_tests_properties(open_firmware_stx PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_stay COMMAND open_firmware_test --sta-y)
  set_tests_properties(open_firmware_stay PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_yindex COMMAND open_firmware_test --y-index)
  set_tests_properties(open_firmware_yindex PROPERTIES TIMEOUT 5)
  if(A64_TEST_ROM_DIR)
    add_test(NAME open_firmware_ready
      COMMAND open_firmware_test --ready "${A64_TEST_ROM_DIR}")
    set_tests_properties(open_firmware_ready PROPERTIES TIMEOUT 20)
  endif()
endif()
