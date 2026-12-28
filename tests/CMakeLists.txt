add_executable(pipo_tests test_main.cpp Synth.cpp)
target_link_libraries(pipo_tests PRIVATE pipo_core)
set(PIPO_TEST_NAMES)
if(PIPO_WITH_ONNX)
  target_compile_definitions(pipo_tests PRIVATE PIPO_TEST_MODEL="${PIPO_MODEL_FILE}")
  pipo_deploy_onnx(pipo_tests)
  set(PIPO_TEST_NAMES ai_44_pickup ai_34 ai_insert24 ai_pulseless)
endif()

foreach(name drift step step_large identity pitch jitter_map errors cancel wav
    format_44100_1 format_44100_2 format_48000_1 format_48000_2 hard_intro16 hard_48k hard_intro32 bars_3 bars_5 bars_6
    post_halffull post_duplicates post_gaps post_step post_bars missing_model ${PIPO_TEST_NAMES})
  add_test(NAME ${name} COMMAND pipo_tests ${name} ${CMAKE_CURRENT_BINARY_DIR})
  set_tests_properties(${name} PROPERTIES TIMEOUT 300)
endforeach()

add_test(NAME cli COMMAND ${CMAKE_COMMAND}
  -DCLI=$<TARGET_FILE:pipotempo> -DTESTS=$<TARGET_FILE:pipo_tests> -DDIR=${CMAKE_CURRENT_BINARY_DIR} -DWITH_ONNX=${PIPO_WITH_ONNX}
  -P ${CMAKE_CURRENT_SOURCE_DIR}/cli_test.cmake)
set_tests_properties(cli PROPERTIES TIMEOUT 300)

add_executable(pipo_music_tests test_music.cpp Synth.cpp)
target_link_libraries(pipo_music_tests PRIVATE pipo_core)
if(PIPO_WITH_ONNX)
  pipo_deploy_onnx(pipo_music_tests)
endif()
foreach(name harmony metre bars_complete)
  add_test(NAME ${name} COMMAND pipo_music_tests ${name})
  set_tests_properties(${name} PROPERTIES TIMEOUT 120)
endforeach()
