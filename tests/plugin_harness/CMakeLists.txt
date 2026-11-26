# Plugin test harness: the real plugin code against a recording fake board, no ROMs needed.
# Checks the routing of every control into the firmware, save/restore, MIDI, audition and
# fault handling, and renders the editor to a PNG.
#   cmake -S tests/plugin_harness -B build-harness -DJUCE_DIR=../JUCE
#   cmake --build build-harness
#   build-harness/Harness_artefacts/Harness editor.png      (Linux: xvfb-run -a in front)
cmake_minimum_required(VERSION 3.22)
project(DrumStationHarness VERSION 0.1.0 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 20)
set(REPO "${CMAKE_CURRENT_SOURCE_DIR}/../..")
set(JUCE_DIR "${REPO}/../JUCE" CACHE PATH "JUCE source directory")
add_subdirectory(${JUCE_DIR} ${CMAKE_BINARY_DIR}/JUCE EXCLUDE_FROM_ALL)
juce_add_console_app(Harness PRODUCT_NAME "Harness")
file(GLOB DRUMSTATION_PLUGIN_ASSETS CONFIGURE_DEPENDS ${REPO}/plugin/assets/*.png)
juce_add_binary_data(DrumStationHarnessAssets SOURCES ${DRUMSTATION_PLUGIN_ASSETS})
target_sources(Harness PRIVATE harness.cpp fake_adsp.c)
target_include_directories(Harness PRIVATE fake ${REPO}/plugin)
target_compile_definitions(Harness PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_MODAL_LOOPS_PERMITTED=1)
target_link_libraries(Harness PRIVATE DrumStationHarnessAssets juce::juce_audio_utils juce::juce_recommended_config_flags)
