# Does every plugin control change the sound? Runs the real plugin code on the real emulator
# with your ROMs, renders each voice three times at factory settings and once per control with
# the knob at the other end, and saves every take. analyse.py then compares onset-aligned
# features (level, attack, tail, length, brightness, pitch, spectrum, balance).
#   cmake -S tests/plugin_audibility -B build-audible -DJUCE_DIR=../JUCE
#   cmake --build build-audible
#   DRUMSTATION_ROM_DIR=roms DUMP_DIR=takes build-audible/Audible_artefacts/Audible
#   python3 tests/plugin_audibility/analyse.py takes
cmake_minimum_required(VERSION 3.22)
project(DrumStationAudible VERSION 0.1.0 LANGUAGES C CXX)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)
set(REPO "${CMAKE_CURRENT_SOURCE_DIR}/../..")
set(JUCE_DIR "${REPO}/../JUCE" CACHE PATH "JUCE source directory")
add_subdirectory(${JUCE_DIR} ${CMAKE_BINARY_DIR}/JUCE EXCLUDE_FROM_ALL)
juce_add_console_app(Audible PRODUCT_NAME "Audible")
file(GLOB DRUMSTATION_PLUGIN_ASSETS CONFIGURE_DEPENDS ${REPO}/plugin/assets/*.png)
juce_add_binary_data(DrumStationAudibleAssets SOURCES ${DRUMSTATION_PLUGIN_ASSETS})
target_sources(Audible PRIVATE audible.cpp ${REPO}/vendor/adsp2181/adsp2181_core.c ${REPO}/vendor/mn1880/mn1880.cpp)
target_include_directories(Audible PRIVATE ${REPO}/plugin ${REPO}/src ${REPO}/vendor/adsp2181 ${REPO}/vendor/mn1880)
target_compile_definitions(Audible PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_MODAL_LOOPS_PERMITTED=1)
target_link_libraries(Audible PRIVATE DrumStationAudibleAssets juce::juce_audio_utils juce::juce_recommended_config_flags)
