cmake_minimum_required(VERSION 3.20)
project(admiral64_libfuturo_consumer LANGUAGES C)

if(NOT DEFINED A64_MOVED_PREFIX OR A64_MOVED_PREFIX STREQUAL "")
  message(FATAL_ERROR "A64_MOVED_PREFIX must name the relocated SDK prefix")
endif()
if(NOT DEFINED EXPECTED_BUILD_ID OR EXPECTED_BUILD_ID STREQUAL "")
  message(FATAL_ERROR "EXPECTED_BUILD_ID must come from the SDK configure receipt")
endif()

find_package(libfuturo 0.1.0 EXACT CONFIG REQUIRED
  PATHS
    "${A64_MOVED_PREFIX}/lib/cmake/libfuturo"
    "${A64_MOVED_PREFIX}/lib64/cmake/libfuturo"
  NO_DEFAULT_PATH
)

if(NOT libfuturo_BUILD_ID STREQUAL EXPECTED_BUILD_ID)
  message(FATAL_ERROR
    "exported libfuturo build ID '${libfuturo_BUILD_ID}' differs from producer '${EXPECTED_BUILD_ID}'")
endif()

function(assert_path_below_prefix path description)
  if(NOT IS_ABSOLUTE "${path}" OR NOT EXISTS "${path}")
    message(FATAL_ERROR "${description} is missing or non-absolute: ${path}")
  endif()
  file(REAL_PATH "${A64_MOVED_PREFIX}" _prefix_real)
  file(REAL_PATH "${path}" _path_real)
  string(FIND "${_path_real}" "${_prefix_real}/" _prefix_index)
  if(NOT _prefix_index EQUAL 0)
    message(FATAL_ERROR
      "${description} resolves outside relocated prefix: ${_path_real}")
  endif()
endfunction()

function(assert_imported_target_below_prefix target)
  if(NOT TARGET "${target}")
    message(FATAL_ERROR "required installed target is missing: ${target}")
  endif()
  get_target_property(_configurations "${target}" IMPORTED_CONFIGURATIONS)
  set(_locations IMPORTED_LOCATION IMPORTED_LOCATION_NOCONFIG)
  foreach(_configuration IN LISTS _configurations)
    string(TOUPPER "${_configuration}" _configuration_upper)
    list(APPEND _locations "IMPORTED_LOCATION_${_configuration_upper}")
  endforeach()
  set(_found_location FALSE)
  foreach(_property IN LISTS _locations)
    get_target_property(_location "${target}" "${_property}")
    if(_location AND NOT _location MATCHES "-NOTFOUND$")
      assert_path_below_prefix("${_location}" "${target} archive")
      set(_found_location TRUE)
    endif()
  endforeach()
  if(NOT _found_location)
    message(FATAL_ERROR "${target} has no imported archive location")
  endif()
  get_target_property(_includes "${target}" INTERFACE_INCLUDE_DIRECTORIES)
  if(NOT _includes OR _includes MATCHES "-NOTFOUND$")
    message(FATAL_ERROR "${target} has no installed include directory")
  endif()
  foreach(_include IN LISTS _includes)
    assert_path_below_prefix("${_include}" "${target} include directory")
  endforeach()
endfunction()

assert_imported_target_below_prefix(libfuturo::libfuturo)
assert_imported_target_below_prefix(nesturbator::nesturbator)

add_executable(admiral64_libfuturo_consumer main.c pal_diagnostic.h)
target_compile_features(admiral64_libfuturo_consumer PRIVATE c_std_17)
target_compile_definitions(admiral64_libfuturo_consumer PRIVATE
  "EXPECTED_BUILD_ID=\"${EXPECTED_BUILD_ID}\"")
target_link_libraries(admiral64_libfuturo_consumer PRIVATE
  libfuturo::libfuturo)

enable_testing()
add_test(NAME admiral64_relocated_profile
  COMMAND admiral64_libfuturo_consumer)
set_tests_properties(admiral64_relocated_profile PROPERTIES TIMEOUT 10)
