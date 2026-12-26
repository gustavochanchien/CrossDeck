# Structure-aware mutation fuzzer for ZipFile (EPUB containers) and XtcParser
# (XTC/XTCH page tables). AddressSanitizer + UndefinedBehaviorSanitizer are the
# oracle, so the parser sources are compiled into this target with them on.
# The run is deterministic (fixed seed, bounded iterations); see FormatFuzz.cpp.

set(FORMAT_FUZZ_ITERATIONS 20000 CACHE STRING "Mutated cases per FormatFuzz CTest run")
set(FORMAT_FUZZ_SEED 0xC0FFEE CACHE STRING "PRNG seed for the FormatFuzz CTest run")

add_executable(FormatFuzz
  FormatFuzz.cpp
  ${REPO_ROOT}/lib/ZipFile/ZipFile.cpp
  ${REPO_ROOT}/lib/Xtc/Xtc/XtcParser.cpp
  ${REPO_ROOT}/lib/miniz/src/InflateStream.cpp
  ${REPO_ROOT}/lib/miniz/src/miniz_impl.c
  ${REPO_ROOT}/lib/Memory/BuildScratch.cpp
  ${REPO_ROOT}/lib/hal/HalMemory.cpp
)
target_include_directories(FormatFuzz BEFORE PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/stubs
  ${REPO_ROOT}/lib/ZipFile
  ${REPO_ROOT}/lib/Xtc/Xtc
  ${REPO_ROOT}/lib/Memory
  ${REPO_ROOT}/lib/hal
  ${REPO_ROOT}/lib/miniz/src
)
target_link_libraries(FormatFuzz PRIVATE crosspoint_test_common)

include(CheckCXXSourceCompiles)
set(FORMAT_FUZZ_SANITIZER_FLAGS -fsanitize=address,undefined -fno-sanitize-recover=all)
set(CMAKE_REQUIRED_FLAGS "-fsanitize=address,undefined")
set(CMAKE_REQUIRED_LINK_OPTIONS "-fsanitize=address,undefined")
check_cxx_source_compiles("int main() { return 0; }" CROSSDECK_HAVE_ASAN_UBSAN)
unset(CMAKE_REQUIRED_FLAGS)
unset(CMAKE_REQUIRED_LINK_OPTIONS)

if(CROSSDECK_HAVE_ASAN_UBSAN)
  target_compile_options(FormatFuzz PRIVATE ${FORMAT_FUZZ_SANITIZER_FLAGS} -fno-omit-frame-pointer -g)
  target_link_options(FormatFuzz PRIVATE ${FORMAT_FUZZ_SANITIZER_FLAGS})
  target_compile_definitions(FormatFuzz PRIVATE FORMAT_FUZZ_SANITIZED=1)
else()
  message(WARNING "FormatFuzz: this compiler cannot build with -fsanitize=address,undefined; "
                  "the fuzzer will only catch crashes, hangs and contract violations")
endif()

add_test(NAME FormatFuzz
  COMMAND FormatFuzz
    --iterations ${FORMAT_FUZZ_ITERATIONS}
    --seed ${FORMAT_FUZZ_SEED}
    --corpus-dir ${REPO_ROOT}/test/epubs
    --artifact-dir ${CMAKE_CURRENT_BINARY_DIR}/artifacts)
set_tests_properties(FormatFuzz PROPERTIES LABELS fuzz TIMEOUT 300)
