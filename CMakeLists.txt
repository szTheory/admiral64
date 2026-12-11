cmake_minimum_required(VERSION 3.20)
project(admiral64 VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

include(CTest)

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
endif()
