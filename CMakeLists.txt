cmake_minimum_required(VERSION 3.20)
# The release version has one source: version.txt. release-please updates it and
# tools/set-version.sh propagates it to the other enforced sites.
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/version.txt" ADMIRAL64_VERSION)
string(STRIP "${ADMIRAL64_VERSION}" ADMIRAL64_VERSION)
project(admiral64 VERSION ${ADMIRAL64_VERSION} LANGUAGES C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

include(CTest)

# Authored cartridge fixtures are committed so every platform reads the same
# bytes. The shell generator cannot run reliably under the Windows job, where
# it produced no files the native tests could open; the committed copies are
# the build input, and tools/check-cartridge-fixtures.sh proves on Unix that
# they still equal tools/make-cartridge-fixtures.sh's output.
if(BUILD_TESTING)
  set(A64_CARTRIDGE_FIXTURES_DIR
    "${CMAKE_CURRENT_BINARY_DIR}/cartridge_fixtures")
  file(MAKE_DIRECTORY "${A64_CARTRIDGE_FIXTURES_DIR}")
  file(COPY
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/cartridges/normal-8k.crt"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/cartridges/normal-16k.crt"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/cartridges/normal-16k-single.crt"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/cartridges/normal-ultimax.crt"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/cartridges/normal-magic-desk.crt"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/cartridges/normal-ocean.crt"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/cartridges/normal-gs3.crt"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/cartridges/normal-dinamic.crt"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/cartridges/normal-zaxxon.crt"
    DESTINATION "${A64_CARTRIDGE_FIXTURES_DIR}")
  add_custom_target(cartridge_fixtures)
  if(NOT WIN32)
    add_test(NAME cartridge_fixtures_repro
      COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/tools/check-cartridge-fixtures.sh")
    set_tests_properties(cartridge_fixtures_repro PROPERTIES TIMEOUT 30)
  endif()
endif()

set(A64_TEST_ROM_DIR "$ENV{A64_TEST_ROM_DIR}" CACHE PATH
  "External pinned firmware directory for opt-in Open ROM tests")
option(A64_BUILD_SDL3 "Build the optional SDL3 desktop player" OFF)
option(A64_BUILD_LIBRETRO "Build the opt-in libretro core for Linux x86_64 or macOS" OFF)

add_library(admiral64_machine STATIC src/machine.c src/cpu6510.c src/sid.c)
add_library(admiral64::machine ALIAS admiral64_machine)
target_include_directories(admiral64_machine PUBLIC
  "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
)

# The CRT decoder is a pure bytes-to-spans translation unit. It is defined at
# the top level so the differential matrix and the native tracer can link it
# with -DA64_BUILD_LIBRETRO=OFF.
add_library(admiral64_crt_decode STATIC integrations/libretro/crt_decode.c)
target_include_directories(admiral64_crt_decode PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/integrations/libretro"
  "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_compile_options(admiral64_crt_decode PRIVATE
  $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic>)

if(A64_BUILD_SDL3)
  find_package(SDL3 3.2 CONFIG REQUIRED)
  add_library(admiral64_sdl3_frontend STATIC
    integrations/sdl3/frontend.c
  )
  target_include_directories(admiral64_sdl3_frontend PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/integrations/sdl3"
  )
  target_link_libraries(admiral64_sdl3_frontend
    PUBLIC admiral64::machine SDL3::SDL3
  )
  add_executable(admiral64-play integrations/sdl3/main.c)
  target_link_libraries(admiral64-play PRIVATE admiral64_sdl3_frontend)
endif()

if(A64_BUILD_LIBRETRO)
  if(NOT CMAKE_SYSTEM_NAME STREQUAL "Darwin" AND
     NOT (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND
          CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$"))
    message(FATAL_ERROR "A64_BUILD_LIBRETRO requires Linux x86_64 or macOS")
  endif()

  set_target_properties(admiral64_machine PROPERTIES
    POSITION_INDEPENDENT_CODE ON)
  add_library(admiral64_libretro MODULE
    integrations/libretro/admiral64_adapter.c
    integrations/libretro/firmware_issue_names.c)
  target_include_directories(admiral64_libretro PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/integrations/libretro")
  target_link_libraries(admiral64_libretro PRIVATE
    admiral64::machine admiral64_crt_decode)
  target_compile_definitions(admiral64_libretro PRIVATE A64_VERSION="${PROJECT_VERSION}")
  target_compile_definitions(admiral64_libretro PRIVATE _POSIX_C_SOURCE=200809L)
  target_compile_options(admiral64_libretro PRIVATE -Wall -Wextra -Wpedantic)
  if(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    set_target_properties(admiral64_machine PROPERTIES C_VISIBILITY_PRESET hidden)
    set_target_properties(admiral64_libretro PROPERTIES SUFFIX ".dylib")
  else()
    target_link_options(admiral64_libretro PRIVATE
      "LINKER:--version-script=${CMAKE_CURRENT_SOURCE_DIR}/integrations/libretro/libretro.exports")
  endif()
  set_target_properties(admiral64_libretro PROPERTIES
    PREFIX ""
    OUTPUT_NAME "admiral64_libretro"
    C_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN YES)

  if(BUILD_TESTING)
    add_executable(libretro_abi_test tests/libretro_abi.c)
    target_include_directories(libretro_abi_test PRIVATE
      "${CMAKE_CURRENT_SOURCE_DIR}"
      "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_compile_options(libretro_abi_test PRIVATE -Wall -Wextra -Wpedantic)
    if(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
      target_compile_definitions(libretro_abi_test PRIVATE _DARWIN_C_SOURCE)
    endif()
    target_link_libraries(libretro_abi_test PRIVATE "${CMAKE_DL_LIBS}")
    target_compile_definitions(libretro_abi_test PRIVATE
      A64_VERSION="${PROJECT_VERSION}")
    add_test(NAME libretro_abi_halt
      COMMAND libretro_abi_test halt "$<TARGET_FILE:admiral64_libretro>")
    set_tests_properties(libretro_abi_halt PROPERTIES TIMEOUT 45)
    add_test(NAME libretro_abi_pads
      COMMAND libretro_abi_test pads "$<TARGET_FILE:admiral64_libretro>")
    set_tests_properties(libretro_abi_pads PROPERTIES TIMEOUT 45)
    add_test(NAME libretro_abi_audio
      COMMAND libretro_abi_test audio "$<TARGET_FILE:admiral64_libretro>")
    set_tests_properties(libretro_abi_audio PROPERTIES TIMEOUT 45)
    add_test(NAME libretro_abi_crt_layout
      COMMAND libretro_abi_test crt-layout "$<TARGET_FILE:admiral64_libretro>")
    set_tests_properties(libretro_abi_crt_layout PROPERTIES TIMEOUT 45)
    add_test(NAME libretro_abi_16k
      COMMAND libretro_abi_test cartridge-16k "$<TARGET_FILE:admiral64_libretro>"
        "${A64_CARTRIDGE_FIXTURES_DIR}/normal-16k.crt")
    set_tests_properties(libretro_abi_16k PROPERTIES TIMEOUT 45)
    add_test(NAME libretro_abi_16k_single
      COMMAND libretro_abi_test cartridge-16k-single
        "$<TARGET_FILE:admiral64_libretro>"
        "${A64_CARTRIDGE_FIXTURES_DIR}/normal-16k-single.crt")
    set_tests_properties(libretro_abi_16k_single PROPERTIES TIMEOUT 45)
    add_test(NAME libretro_abi_ultimax
      COMMAND libretro_abi_test cartridge-ultimax
        "$<TARGET_FILE:admiral64_libretro>"
        "${A64_CARTRIDGE_FIXTURES_DIR}/normal-ultimax.crt")
    set_tests_properties(libretro_abi_ultimax PROPERTIES TIMEOUT 45)
    add_test(NAME libretro_abi_magic_desk
      COMMAND libretro_abi_test cartridge-magic-desk
        "$<TARGET_FILE:admiral64_libretro>"
        "${A64_CARTRIDGE_FIXTURES_DIR}/normal-magic-desk.crt")
    set_tests_properties(libretro_abi_magic_desk PROPERTIES TIMEOUT 45)
    add_test(NAME libretro_abi_ocean
      COMMAND libretro_abi_test cartridge-ocean
        "$<TARGET_FILE:admiral64_libretro>"
        "${A64_CARTRIDGE_FIXTURES_DIR}/normal-ocean.crt")
    set_tests_properties(libretro_abi_ocean PROPERTIES TIMEOUT 45)
    add_test(NAME libretro_abi_gs3
      COMMAND libretro_abi_test cartridge-gs3
        "$<TARGET_FILE:admiral64_libretro>"
        "${A64_CARTRIDGE_FIXTURES_DIR}/normal-gs3.crt")
    set_tests_properties(libretro_abi_gs3 PROPERTIES TIMEOUT 45)
    add_test(NAME libretro_abi_dinamic
      COMMAND libretro_abi_test cartridge-dinamic
        "$<TARGET_FILE:admiral64_libretro>"
        "${A64_CARTRIDGE_FIXTURES_DIR}/normal-dinamic.crt")
    set_tests_properties(libretro_abi_dinamic PROPERTIES TIMEOUT 45)
    add_test(NAME libretro_abi_zaxxon
      COMMAND libretro_abi_test cartridge-zaxxon
        "$<TARGET_FILE:admiral64_libretro>"
        "${A64_CARTRIDGE_FIXTURES_DIR}/normal-zaxxon.crt")
    set_tests_properties(libretro_abi_zaxxon PROPERTIES TIMEOUT 45)
    add_dependencies(libretro_abi_test cartridge_fixtures)
    add_executable(cartridge_sweep tests/cartridge_sweep.c
      tests/cartridge_classify.c)
    target_include_directories(cartridge_sweep PRIVATE
      "${CMAKE_CURRENT_SOURCE_DIR}"
      "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_compile_options(cartridge_sweep PRIVATE -Wall -Wextra -Wpedantic)
    if(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
      target_compile_definitions(cartridge_sweep PRIVATE _DARWIN_C_SOURCE)
    endif()
    target_link_libraries(cartridge_sweep PRIVATE "${CMAKE_DL_LIBS}")
    target_compile_definitions(cartridge_sweep PRIVATE
      A64_CARTRIDGE_FIXTURES_SCRIPT="${CMAKE_CURRENT_SOURCE_DIR}/tools/make-cartridge-fixtures.sh")
    add_test(NAME cartridge_sweep_selftest
      COMMAND cartridge_sweep --self-test
        "$<TARGET_FILE:admiral64_libretro>")
    set_tests_properties(cartridge_sweep_selftest PROPERTIES TIMEOUT 600)
    if(A64_TEST_ROM_DIR)
      add_test(NAME libretro_abi_tracer
        COMMAND libretro_abi_test tracer
          "$<TARGET_FILE:admiral64_libretro>" "${A64_TEST_ROM_DIR}")
      set_tests_properties(libretro_abi_tracer PROPERTIES TIMEOUT 45)
      add_test(NAME libretro_abi_lifecycle
        COMMAND libretro_abi_test lifecycle
          "$<TARGET_FILE:admiral64_libretro>" "${A64_TEST_ROM_DIR}")
      set_tests_properties(libretro_abi_lifecycle PROPERTIES TIMEOUT 45)
    endif()
  endif()
endif()

if(BUILD_TESTING)
  # Tests keep whole machine frames and PCM buffers on the stack (the largest
  # frame is about 1.3 MB). Windows reserves 1 MB by default; Linux and macOS
  # give 8 MB, so ask for the same.
  if(MSVC)
    add_link_options("/STACK:8388608")
  endif()

  # Compiles the CPU core with the test's own bus, so it must not also link
  # admiral64::machine.
  add_executable(cpu_vectors_test tests/cpu_vectors.c src/cpu6510.c)
  target_include_directories(cpu_vectors_test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include")
  if(A64_BUILD_SDL3)
    # Authored firmware only, so these run without the pinned ROM directory.
    add_executable(desktop_present_test tests/desktop_present.c)
    target_link_libraries(desktop_present_test
      PRIVATE admiral64_sdl3_frontend)
    add_test(NAME desktop_play_present COMMAND desktop_present_test)
    set_tests_properties(desktop_play_present PROPERTIES
      ENVIRONMENT
        "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy;SDL_RENDER_DRIVER=software"
      TIMEOUT 30)
    add_test(NAME desktop_play_halt COMMAND desktop_present_test --halt)
    set_tests_properties(desktop_play_halt PROPERTIES
      ENVIRONMENT
        "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy;SDL_RENDER_DRIVER=software"
      TIMEOUT 30)
  endif()

  add_test(NAME cpu_vectors COMMAND cpu_vectors_test)
  set_tests_properties(cpu_vectors PROPERTIES TIMEOUT 10)
  add_test(NAME cpu_brk COMMAND cpu_vectors_test --brk)
  set_tests_properties(cpu_brk PROPERTIES TIMEOUT 10)
  add_test(NAME cpu_stalls COMMAND cpu_vectors_test --stalls)
  set_tests_properties(cpu_stalls PROPERTIES TIMEOUT 10)
  add_test(NAME cpu_undocumented COMMAND cpu_vectors_test --undocumented)
  set_tests_properties(cpu_undocumented PROPERTIES TIMEOUT 10)

  add_executable(native_cartridge_test tests/native_cartridge.c)
  target_link_libraries(native_cartridge_test PRIVATE
    admiral64::machine admiral64_crt_decode)
  add_test(NAME native_cartridge_boot COMMAND native_cartridge_test)
  set_tests_properties(native_cartridge_boot PROPERTIES TIMEOUT 5)
  add_test(NAME native_cartridge_halt COMMAND native_cartridge_test --halt)
  set_tests_properties(native_cartridge_halt PROPERTIES TIMEOUT 5)
  add_test(NAME native_cartridge_image COMMAND native_cartridge_test --image)
  set_tests_properties(native_cartridge_image PROPERTIES TIMEOUT 10)
  add_test(NAME native_cartridge_decode COMMAND native_cartridge_test --decode)
  set_tests_properties(native_cartridge_decode PROPERTIES TIMEOUT 10)
  add_dependencies(native_cartridge_test cartridge_fixtures)
  add_test(NAME native_cartridge_16k
    COMMAND native_cartridge_test --16k
      "${A64_CARTRIDGE_FIXTURES_DIR}/normal-16k.crt")
  set_tests_properties(native_cartridge_16k PROPERTIES TIMEOUT 10)
  add_test(NAME native_cartridge_ultimax
    COMMAND native_cartridge_test --ultimax
      "${A64_CARTRIDGE_FIXTURES_DIR}/normal-ultimax.crt")
  set_tests_properties(native_cartridge_ultimax PROPERTIES TIMEOUT 10)
  add_test(NAME native_cartridge_magic_desk
    COMMAND native_cartridge_test --magic-desk
      "${A64_CARTRIDGE_FIXTURES_DIR}/normal-magic-desk.crt")
  set_tests_properties(native_cartridge_magic_desk PROPERTIES TIMEOUT 10)
  add_test(NAME native_cartridge_ocean
    COMMAND native_cartridge_test --ocean
      "${A64_CARTRIDGE_FIXTURES_DIR}/normal-ocean.crt")
  set_tests_properties(native_cartridge_ocean PROPERTIES TIMEOUT 10)
  add_test(NAME native_cartridge_gs3
    COMMAND native_cartridge_test --gs3
      "${A64_CARTRIDGE_FIXTURES_DIR}/normal-gs3.crt")
  set_tests_properties(native_cartridge_gs3 PROPERTIES TIMEOUT 10)
  add_test(NAME native_cartridge_dinamic
    COMMAND native_cartridge_test --dinamic
      "${A64_CARTRIDGE_FIXTURES_DIR}/normal-dinamic.crt")
  set_tests_properties(native_cartridge_dinamic PROPERTIES TIMEOUT 10)
  add_test(NAME native_cartridge_zaxxon
    COMMAND native_cartridge_test --zaxxon
      "${A64_CARTRIDGE_FIXTURES_DIR}/normal-zaxxon.crt")
  set_tests_properties(native_cartridge_zaxxon PROPERTIES TIMEOUT 10)

  # The end-to-end tracer links the extracted decoder directly, so it builds
  # and runs in the cheap preflight without the libretro core.
  add_executable(native_mapper_test tests/native_mapper.c
    tests/cartridge_classify.c
    integrations/libretro/firmware_issue_names.c)
  target_compile_options(native_mapper_test PRIVATE
    $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic>)
  target_link_libraries(native_mapper_test PRIVATE
    admiral64::machine admiral64_crt_decode)
  add_test(NAME native_mapper_tracer COMMAND native_mapper_test --tracer)
  set_tests_properties(native_mapper_tracer PROPERTIES TIMEOUT 10)
  add_test(NAME native_mapper_tracer_ocean
    COMMAND native_mapper_test --tracer-ocean)
  set_tests_properties(native_mapper_tracer_ocean PROPERTIES TIMEOUT 10)
  add_test(NAME native_mapper_tracer_gs3
    COMMAND native_mapper_test --tracer-gs3)
  set_tests_properties(native_mapper_tracer_gs3 PROPERTIES TIMEOUT 10)
  add_test(NAME native_mapper_tracer_dinamic
    COMMAND native_mapper_test --tracer-dinamic)
  set_tests_properties(native_mapper_tracer_dinamic PROPERTIES TIMEOUT 10)
  add_test(NAME native_mapper_tracer_zaxxon
    COMMAND native_mapper_test --tracer-zaxxon)
  set_tests_properties(native_mapper_tracer_zaxxon PROPERTIES TIMEOUT 10)
  add_test(NAME native_mapper_issue_name COMMAND native_mapper_test --issue-name)
  set_tests_properties(native_mapper_issue_name PROPERTIES TIMEOUT 10)
  add_test(NAME native_mapper_contract COMMAND native_mapper_test --contract)
  set_tests_properties(native_mapper_contract PROPERTIES TIMEOUT 10)
  add_test(NAME native_mapper_descriptor COMMAND native_mapper_test --descriptor)
  set_tests_properties(native_mapper_descriptor PROPERTIES TIMEOUT 10)
  add_test(NAME native_mapper_banked COMMAND native_mapper_test --banked)
  set_tests_properties(native_mapper_banked PROPERTIES TIMEOUT 10)
  add_test(NAME native_mapper_latch COMMAND native_mapper_test --latch)
  set_tests_properties(native_mapper_latch PROPERTIES TIMEOUT 10)
  add_test(NAME native_mapper_preflight COMMAND native_mapper_test --preflight)
  set_tests_properties(native_mapper_preflight PROPERTIES TIMEOUT 10)
  add_test(NAME native_mapper_zaxxon COMMAND native_mapper_test --zaxxon)
  set_tests_properties(native_mapper_zaxxon PROPERTIES TIMEOUT 10)

  # The differential matrix links the decoder and compiles the sweep's own
  # classifier source, so the two implementations are compared without either
  # depending on the libretro core.
  add_executable(crt_decode_matrix_test tests/crt_decode_matrix.c
    tests/cartridge_classify.c)
  target_compile_options(crt_decode_matrix_test PRIVATE
    $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic>)
  target_link_libraries(crt_decode_matrix_test PRIVATE admiral64_crt_decode)
  add_test(NAME crt_decode_matrix COMMAND crt_decode_matrix_test)
  set_tests_properties(crt_decode_matrix PROPERTIES TIMEOUT 10)

  add_executable(original_material_test tests/original_material.c)
  target_link_libraries(original_material_test PRIVATE admiral64::machine)
  if(NOT WIN32)
    target_link_libraries(original_material_test PRIVATE m)
  endif()
  add_test(NAME original_material COMMAND original_material_test)
  set_tests_properties(original_material PROPERTIES TIMEOUT 5)

  add_executable(pal_diagnostic_test tests/pal_diagnostic.c)
  target_link_libraries(pal_diagnostic_test PRIVATE admiral64::machine)
  add_test(NAME pal_reset_pixel COMMAND pal_diagnostic_test)
  set_tests_properties(pal_reset_pixel PROPERTIES TIMEOUT 5)
  add_test(NAME pal_nmos_branch COMMAND pal_diagnostic_test --cpu-branch)
  set_tests_properties(pal_nmos_branch PROPERTIES TIMEOUT 5)
  add_test(NAME pal_zero_page_indexed_stores
    COMMAND pal_diagnostic_test --zero-page-indexed-stores)
  set_tests_properties(pal_zero_page_indexed_stores PROPERTIES TIMEOUT 5)
  add_test(NAME pal_cpu_vic COMMAND pal_diagnostic_test --cpu-vic)
  set_tests_properties(pal_cpu_vic PROPERTIES TIMEOUT 10)
  add_test(NAME pal_cpu_ba_aec COMMAND pal_diagnostic_test --cpu-ba-aec)
  set_tests_properties(pal_cpu_ba_aec PROPERTIES TIMEOUT 10)
  add_test(NAME pal_vic_sprites COMMAND pal_diagnostic_test --vic-sprites)
  set_tests_properties(pal_vic_sprites PROPERTIES TIMEOUT 5)
  add_test(NAME pal_vic_sprite_text_alignment
    COMMAND pal_diagnostic_test --vic-sprite-text-alignment)
  add_test(NAME pal_vic_sprite_collisions
    COMMAND pal_diagnostic_test --vic-sprite-collisions)
  set_tests_properties(pal_vic_sprite_collisions PROPERTIES TIMEOUT 5)
  add_test(NAME pal_vic_sprite_timing
    COMMAND pal_diagnostic_test --vic-sprite-timing)
  set_tests_properties(pal_vic_sprite_timing PROPERTIES TIMEOUT 5)
  add_test(NAME pal_vic_badline_den
    COMMAND pal_diagnostic_test --vic-badline-den)
  set_tests_properties(pal_vic_badline_den PROPERTIES TIMEOUT 15)
  add_test(NAME pal_vic_sprite_dma
    COMMAND pal_diagnostic_test --vic-sprite-dma)
  set_tests_properties(pal_vic_sprite_dma PROPERTIES TIMEOUT 15)
  add_test(NAME pal_cia_sid COMMAND pal_diagnostic_test --cia-sid)
  set_tests_properties(pal_cia_sid PROPERTIES TIMEOUT 10)
  add_test(NAME pal_sid_voices COMMAND pal_diagnostic_test --sid-voices)
  set_tests_properties(pal_sid_voices PROPERTIES TIMEOUT 15)
  add_test(NAME pal_sid_readback COMMAND pal_diagnostic_test --sid-readback)
  set_tests_properties(pal_sid_readback PROPERTIES TIMEOUT 10)
  add_test(NAME pal_sid_mix COMMAND pal_diagnostic_test --sid-mix)
  set_tests_properties(pal_sid_mix PROPERTIES TIMEOUT 15)
  add_test(NAME pal_sid_noise COMMAND pal_diagnostic_test --sid-noise)
  set_tests_properties(pal_sid_noise PROPERTIES TIMEOUT 15)
  add_test(NAME pal_partition COMMAND pal_diagnostic_test --partition)
  set_tests_properties(pal_partition PROPERTIES TIMEOUT 15)
  add_test(NAME pal_instruction_retire
    COMMAND pal_diagnostic_test --instruction-retire)
  set_tests_properties(pal_instruction_retire PROPERTIES TIMEOUT 10)

  # Built and run in Release directly by tools/check-speed.sh; there is no
  # CTest entry because a Debug speed number is meaningless. It measures with
  # clock_gettime(CLOCK_MONOTONIC), so it is POSIX-only and the speed gate runs
  # on Linux and macOS; MSVC has no equivalent constant in this form.
  if(NOT MSVC)
    add_executable(core_speed_test tests/core_speed.c)
    target_include_directories(core_speed_test PRIVATE
      "${CMAKE_CURRENT_SOURCE_DIR}"
      "${CMAKE_CURRENT_SOURCE_DIR}/include"
      "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_options(core_speed_test PRIVATE -Wall -Wextra -Wpedantic)
    if(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
      target_compile_definitions(core_speed_test PRIVATE _DARWIN_C_SOURCE)
    else()
      target_compile_definitions(core_speed_test PRIVATE
        _POSIX_C_SOURCE=200809L)
    endif()
    target_link_libraries(core_speed_test PRIVATE admiral64::machine)
  endif()

  add_executable(open_firmware_test tests/open_firmware.c)
  target_include_directories(open_firmware_test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(open_firmware_test PRIVATE admiral64::machine)
  add_dependencies(open_firmware_test cartridge_fixtures)
  add_test(NAME open_firmware_cld COMMAND open_firmware_test --cld)
  set_tests_properties(open_firmware_cld PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_txs COMMAND open_firmware_test --txs)
  set_tests_properties(open_firmware_txs PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_tsx COMMAND open_firmware_test --tsx)
  set_tests_properties(open_firmware_tsx PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_jsr COMMAND open_firmware_test --jsr)
  set_tests_properties(open_firmware_jsr PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_jmpi COMMAND open_firmware_test --jmp-indirect)
  set_tests_properties(open_firmware_jmpi PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_absx COMMAND open_firmware_test --absx)
  set_tests_properties(open_firmware_absx PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_cmpx COMMAND open_firmware_test --cmpx)
  set_tests_properties(open_firmware_cmpx PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_cmp COMMAND open_firmware_test --cmp-absolute)
  set_tests_properties(open_firmware_cmp PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_cmpabsy COMMAND open_firmware_test --cmp-abs-y)
  set_tests_properties(open_firmware_cmpabsy PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_rts COMMAND open_firmware_test --rts)
  set_tests_properties(open_firmware_rts PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_pha COMMAND open_firmware_test --pha)
  set_tests_properties(open_firmware_pha PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_pla COMMAND open_firmware_test --pla)
  set_tests_properties(open_firmware_pla PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_ldx COMMAND open_firmware_test --ldx)
  set_tests_properties(open_firmware_ldx PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_ldy COMMAND open_firmware_test --ldy)
  set_tests_properties(open_firmware_ldy PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_ldaabsy COMMAND open_firmware_test --lda-absy)
  set_tests_properties(open_firmware_ldaabsy PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_tay COMMAND open_firmware_test --tay)
  set_tests_properties(open_firmware_tay PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_cpyi COMMAND open_firmware_test --cpy-immediate)
  set_tests_properties(open_firmware_cpyi PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_plp COMMAND open_firmware_test --php-plp)
  set_tests_properties(open_firmware_plp PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_bit COMMAND open_firmware_test --bit-absolute)
  set_tests_properties(open_firmware_bit PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_and_abs COMMAND open_firmware_test --and-abs)
  set_tests_properties(open_firmware_and_abs PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_logic_memory
    COMMAND open_firmware_test --logic-memory)
  set_tests_properties(open_firmware_logic_memory PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_ora_abs_y COMMAND open_firmware_test --ora-abs-y)
  set_tests_properties(open_firmware_ora_abs_y PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_ora_abs COMMAND open_firmware_test --ora-abs)
  set_tests_properties(open_firmware_ora_abs PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_compare_zp
    COMMAND open_firmware_test --compare-zp)
  set_tests_properties(open_firmware_compare_zp PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_cpy_abs COMMAND open_firmware_test --cpy-abs)
  set_tests_properties(open_firmware_cpy_abs PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_inc_abs COMMAND open_firmware_test --inc-abs)
  set_tests_properties(open_firmware_inc_abs PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_zp_index
    COMMAND open_firmware_test --zp-index)
  set_tests_properties(open_firmware_zp_index PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_vic_scroll
    COMMAND open_firmware_test --vic-y-scroll)
  set_tests_properties(open_firmware_vic_scroll PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_stx COMMAND open_firmware_test --stx-zp)
  set_tests_properties(open_firmware_stx PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_stazp COMMAND open_firmware_test --sta-zp)
  set_tests_properties(open_firmware_stazp PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_stay COMMAND open_firmware_test --sta-y)
  set_tests_properties(open_firmware_stay PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_yindex COMMAND open_firmware_test --y-index)
  set_tests_properties(open_firmware_yindex PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_cpx COMMAND open_firmware_test --cpx)
  set_tests_properties(open_firmware_cpx PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_cpxi COMMAND open_firmware_test --cpx-immediate)
  set_tests_properties(open_firmware_cpxi PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_adczp COMMAND open_firmware_test --adc-zp)
  set_tests_properties(open_firmware_adczp PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_adc_absolute
    COMMAND open_firmware_test --adc-absolute)
  set_tests_properties(open_firmware_adc_absolute PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_decimal COMMAND open_firmware_test --decimal)
  set_tests_properties(open_firmware_decimal PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_adcx COMMAND open_firmware_test --adc-abs-x)
  set_tests_properties(open_firmware_adcx PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_indirect_y_reads
    COMMAND open_firmware_test --indirect-y-reads)
  set_tests_properties(open_firmware_indirect_y_reads PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_eori COMMAND open_firmware_test --eor-immediate)
  set_tests_properties(open_firmware_eori PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_orazp COMMAND open_firmware_test --ora-zp)
  set_tests_properties(open_firmware_orazp PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_ldazp COMMAND open_firmware_test --lda-zp)
  set_tests_properties(open_firmware_ldazp PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_sbca COMMAND open_firmware_test --sbc-abs)
  set_tests_properties(open_firmware_sbca PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_sbczp COMMAND open_firmware_test --sbc-zp)
  set_tests_properties(open_firmware_sbczp PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_sbcy COMMAND open_firmware_test --sbc-abs-y)
  set_tests_properties(open_firmware_sbcy PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_sbci COMMAND open_firmware_test --sbc-immediate)
  set_tests_properties(open_firmware_sbci PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_shift_a
    COMMAND open_firmware_test --accumulator-shift)
  set_tests_properties(open_firmware_shift_a PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_accumulator_rotates
    COMMAND open_firmware_test --accumulator-rotate)
  set_tests_properties(open_firmware_accumulator_rotates PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_inczp COMMAND open_firmware_test --inc-zp)
  set_tests_properties(open_firmware_inczp PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_deczp COMMAND open_firmware_test --dec-zp)
  set_tests_properties(open_firmware_deczp PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_dec_absolute
    COMMAND open_firmware_test --dec-absolute)
  set_tests_properties(open_firmware_dec_absolute PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_ror_absolute
    COMMAND open_firmware_test --ror-absolute)
  set_tests_properties(open_firmware_ror_absolute PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_asl_absolute
    COMMAND open_firmware_test --asl-absolute)
  set_tests_properties(open_firmware_asl_absolute PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_absolute_shifts
    COMMAND open_firmware_test --absolute-shifts)
  set_tests_properties(open_firmware_absolute_shifts PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_zero_page_shifts
    COMMAND open_firmware_test --zero-page-shifts)
  set_tests_properties(open_firmware_zero_page_shifts PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_sty COMMAND open_firmware_test --sty-zp)
  set_tests_properties(open_firmware_sty PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_indy COMMAND open_firmware_test --lda-indy)
  set_tests_properties(open_firmware_indy PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_indys COMMAND open_firmware_test --sta-indy)
  set_tests_properties(open_firmware_indys PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_stax COMMAND open_firmware_test --sta-x)
  set_tests_properties(open_firmware_stax PROPERTIES TIMEOUT 5)
  add_test(NAME open_firmware_refusal COMMAND open_firmware_test --refusal)
  set_tests_properties(open_firmware_refusal PROPERTIES TIMEOUT 10)
  add_executable(native_prg_test tests/native_prg.c)
  target_include_directories(native_prg_test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(native_prg_test PRIVATE admiral64::machine)
  add_test(NAME native_prg_refusal COMMAND native_prg_test)
  set_tests_properties(native_prg_refusal PROPERTIES TIMEOUT 10)
  add_test(NAME native_prg_game COMMAND native_prg_test --game)
  set_tests_properties(native_prg_game PROPERTIES TIMEOUT 10)
  if(A64_TEST_ROM_DIR)
    find_program(A64_CL65_EXECUTABLE NAMES cl65)
    if(A64_CL65_EXECUTABLE)
      set(A64_TRAIL_QUEST_DIR "${CMAKE_CURRENT_BINARY_DIR}/trail_quest_fixture")
      set(A64_TRAIL_QUEST_SOURCE "${A64_TRAIL_QUEST_DIR}/trail_quest.c")
      set(A64_TRAIL_QUEST_PRG "${A64_TRAIL_QUEST_DIR}/trail_quest.prg")
      file(MAKE_DIRECTORY "${A64_TRAIL_QUEST_DIR}")
      add_custom_command(
        OUTPUT "${A64_TRAIL_QUEST_PRG}"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
          "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/trail_quest.c"
          "${A64_TRAIL_QUEST_SOURCE}"
        COMMAND "${A64_CL65_EXECUTABLE}" -t c64 -Oirs
          -o "${A64_TRAIL_QUEST_PRG}"
          trail_quest.c
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/trail_quest.c"
        WORKING_DIRECTORY "${A64_TRAIL_QUEST_DIR}"
        VERBATIM
      )
      add_custom_target(trail_quest_prg DEPENDS "${A64_TRAIL_QUEST_PRG}")
      add_dependencies(open_firmware_test trail_quest_prg)
    endif()
    add_test(NAME open_firmware_ready
      COMMAND open_firmware_test --ready "${A64_TEST_ROM_DIR}")
    set_tests_properties(open_firmware_ready PROPERTIES TIMEOUT 20)
    add_test(NAME open_firmware_cartridge_16k
      COMMAND open_firmware_test --cartridge-16k "${A64_TEST_ROM_DIR}"
        "${A64_CARTRIDGE_FIXTURES_DIR}/normal-16k.crt")
    set_tests_properties(open_firmware_cartridge_16k PROPERTIES TIMEOUT 30)
    add_test(NAME open_firmware_cartridge_16k_single
      COMMAND open_firmware_test --cartridge-16k-single "${A64_TEST_ROM_DIR}"
        "${A64_CARTRIDGE_FIXTURES_DIR}/normal-16k-single.crt")
    set_tests_properties(open_firmware_cartridge_16k_single PROPERTIES TIMEOUT 30)
    add_test(NAME open_firmware_typing
      COMMAND open_firmware_test --typing "${A64_TEST_ROM_DIR}")
    set_tests_properties(open_firmware_typing PROPERTIES TIMEOUT 30)
    if(A64_CL65_EXECUTABLE)
      add_test(NAME open_firmware_play
        COMMAND open_firmware_test --play "${A64_TEST_ROM_DIR}"
          "${A64_TRAIL_QUEST_PRG}")
      set_tests_properties(open_firmware_play PROPERTIES TIMEOUT 180)

      if(A64_BUILD_SDL3)
        add_executable(desktop_play_test tests/desktop_play.c)
        target_link_libraries(desktop_play_test
          PRIVATE admiral64_sdl3_frontend
        )
        add_dependencies(desktop_play_test trail_quest_prg)
        add_test(NAME desktop_play
          COMMAND desktop_play_test "${A64_TEST_ROM_DIR}"
            "${A64_TRAIL_QUEST_PRG}")
        set_tests_properties(desktop_play PROPERTIES
          ENVIRONMENT
            "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy;SDL_RENDER_DRIVER=software"
          TIMEOUT 60
        )
        add_test(NAME desktop_play_gamepad
          COMMAND desktop_play_test "${A64_TEST_ROM_DIR}"
            "${A64_TRAIL_QUEST_PRG}" --gamepad)
        set_tests_properties(desktop_play_gamepad PROPERTIES
          ENVIRONMENT
            "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy;SDL_RENDER_DRIVER=software"
          TIMEOUT 60
        )

        set(A64_DESKTOP_BAD_PRG
          "${A64_TRAIL_QUEST_DIR}/malformed.prg")
        file(WRITE "${A64_DESKTOP_BAD_PRG}" "bad")
        add_test(NAME desktop_play_cli_missing_firmware
          COMMAND "${CMAKE_COMMAND}"
            "-DPLAYER=$<TARGET_FILE:admiral64-play>"
            "-DFIRMWARE_DIR=${A64_TEST_ROM_DIR}/missing-firmware"
            "-DPRG_PATH=${A64_TRAIL_QUEST_PRG}"
            "-DEXPECTED_TEXT=BASIC ROM file"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/desktop_play_cli.cmake"
        )
        set_tests_properties(desktop_play_cli_missing_firmware PROPERTIES
          TIMEOUT 20)
        add_test(NAME desktop_play_cli_bad_prg
          COMMAND "${CMAKE_COMMAND}"
            "-DPLAYER=$<TARGET_FILE:admiral64-play>"
            "-DFIRMWARE_DIR=${A64_TEST_ROM_DIR}"
            "-DPRG_PATH=${A64_DESKTOP_BAD_PRG}"
            "-DEXPECTED_TEXT=was refused"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/desktop_play_cli.cmake"
        )
        set_tests_properties(desktop_play_cli_bad_prg PROPERTIES TIMEOUT 20)
      endif()
    endif()
  endif()
endif()
