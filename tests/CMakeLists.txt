include(${PROJECT_SOURCE_DIR}/submodules/catch2.cmake)

# --- unit tests ---
function(add_bw64_test name)
  add_executable(${name} ${name}.cpp)
  target_link_libraries(${name}
    PRIVATE
    bw64
    catch2
  )
  target_include_directories(${name} PRIVATE
    ${CMAKE_SOURCE_DIR}/submodules
  )
  add_test(
    NAME ${name}
    COMMAND $<TARGET_FILE:${name}>
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/test_data"
  )
endfunction()

# copy test files so unit test can find them relative to their running location
# when executed as "test" target
file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/test_data" DESTINATION ${CMAKE_BINARY_DIR})

add_bw64_test(utils_tests)
add_bw64_test(chunk_tests)
add_bw64_test(file_tests)

# The compiled audio file layer, whichever backend BW64_AUDIO_BACKEND chose: the same test for both.
if(BW64_AUDIO_FILE)
  add_bw64_test(audio_file_tests)
  target_link_libraries(audio_file_tests PRIVATE bw64_audio)
  # The files the test writes: a folder of the build tree, made at configure time.
  set(BW64_AUDIO_TEST_SCRATCH "${CMAKE_BINARY_DIR}/audio_test_scratch")
  file(MAKE_DIRECTORY "${BW64_AUDIO_TEST_SCRATCH}")
  target_compile_definitions(audio_file_tests PRIVATE BW64_AUDIO_TEST_SCRATCH="${BW64_AUDIO_TEST_SCRATCH}")
  if(BW64_AUDIO_BACKEND_CHOSEN STREQUAL "AUDIOTOOLBOX")
    target_compile_definitions(audio_file_tests PRIVATE BW64_AUDIO_EXPECTED_BACKEND="AudioToolbox")
  else()
    target_compile_definitions(audio_file_tests PRIVATE BW64_AUDIO_EXPECTED_BACKEND="libbw64")
  endif()
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(audio_file_tests PRIVATE -Wall -Wextra)
  endif()

  add_bw64_test(audio_file_bext_tests)
  target_link_libraries(audio_file_bext_tests PRIVATE bw64_audio)
  target_compile_definitions(audio_file_bext_tests PRIVATE BW64_AUDIO_TEST_SCRATCH="${BW64_AUDIO_TEST_SCRATCH}")
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(audio_file_bext_tests PRIVATE -Wall -Wextra)
  endif()

  # Files around the 4 GiB limit of RIFF: real files of about 4.3 GB, written only when BW64_AUDIO_BIG is set in the
  # environment (the default run skips and passes).
  add_bw64_test(audio_file_big_tests)
  target_link_libraries(audio_file_big_tests PRIVATE bw64_audio)
  target_compile_definitions(audio_file_big_tests PRIVATE BW64_AUDIO_TEST_SCRATCH="${BW64_AUDIO_TEST_SCRATCH}")
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(audio_file_big_tests PRIVATE -Wall -Wextra)
  endif()
endif()
