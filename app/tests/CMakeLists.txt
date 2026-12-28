# Pruebas de la logica de la app (sin interfaz visible), capturas y prueba de carga de los plugins.
function(pipo_app_tool target)
  add_executable(${target} ${ARGN} "${PROJECT_SOURCE_DIR}/tests/Synth.cpp")
  # Mismo codigo y modulos que el plugin.
  target_compile_definitions(${target} PRIVATE $<TARGET_PROPERTY:PipoTempoIA,COMPILE_DEFINITIONS>)
  target_include_directories(${target} PRIVATE $<TARGET_PROPERTY:PipoTempoIA,INCLUDE_DIRECTORIES>
                                               "${PROJECT_SOURCE_DIR}/tests")
  target_link_libraries(${target} PRIVATE PipoTempoIA pipo_core)
  if(PIPO_WITH_ONNX)
    target_compile_definitions(${target} PRIVATE PIPO_TEST_MODEL="${PIPO_MODEL_FILE}")
    pipo_deploy_onnx(${target})
  endif()
endfunction()

pipo_app_tool(pipo_app_tests app_tests.cpp)
foreach(name load retarget export formats state cancel destroy stems missing_model preview swap instances editor anchor markers clips undo perf old_state bars bar_manual count_in harmony grid_combo bar_drag bar_shift bar_count bar_tap bar_ui respect listen layout pull pull_metres dynamics numbering arrange_ui)
  add_test(NAME app_${name} COMMAND pipo_app_tests ${name} "${CMAKE_CURRENT_BINARY_DIR}/work/${name}")
  set_tests_properties(app_${name} PROPERTIES TIMEOUT 120)
endforeach()

foreach(name folders lyr_clean lyr_align lyr_edit lyr_state lyr_map lyr_export lyr_download lyr_jobs lyr_real)
  add_test(NAME app_${name} COMMAND pipo_app_tests ${name} "${CMAKE_CURRENT_BINARY_DIR}/work/${name}")
  set_tests_properties(app_${name} PROPERTIES TIMEOUT 120)
endforeach()
# Sin el modelo de letra se informa como omitida, no como superada.
set_tests_properties(app_lyr_real PROPERTIES SKIP_RETURN_CODE 77)

foreach(name rit change accel metre slip doubt drift map count network)
  add_test(NAME app_tempo_${name} COMMAND pipo_app_tests tempo_${name} "${CMAKE_CURRENT_BINARY_DIR}/work/tempo_${name}")
  set_tests_properties(app_tempo_${name} PROPERTIES TIMEOUT 120)
endforeach()

# Capturas de la interfaz fuera de pantalla: pipo_app_snapshots carpeta
pipo_app_tool(pipo_app_snapshots snapshots.cpp)

# Carga un VST3 o AU ya compilado como lo haria un anfitrion: pipo_host_check ruta cancion.wav
juce_add_console_app(pipo_host_check PRODUCT_NAME pipo_host_check)
target_sources(pipo_host_check PRIVATE host_check.cpp)
target_compile_definitions(pipo_host_check PRIVATE
  JUCE_PLUGINHOST_VST3=1 JUCE_PLUGINHOST_AU=1 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
target_link_libraries(pipo_host_check PRIVATE juce::juce_audio_processors juce::juce_recommended_config_flags)
if(APPLE)
  target_link_libraries(pipo_host_check PRIVATE "-framework CoreAudioKit")
endif()

# Medida sobre canciones reales (no forma parte de ctest): pipo_app_songs trabajo cancion bpm
pipo_app_tool(pipo_app_songs songs.cpp)
