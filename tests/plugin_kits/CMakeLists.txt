# Kits, programs and outputs on the real firmware: program recall, a SysEx kit file, the six
# individual outputs, user programs 25..39 shared between instances, and a saved set.
#   cmake -S tests/plugin_kits -B build-kits -DJUCE_DIR=../JUCE
#   cmake --build build-kits
#   DRUMSTATION_ROM_DIR=<a copy of roms> build-kits/Kits_artefacts/Release/Kits <the kit .syx the checks expect>
# It writes user_programs.bin next to that ROM folder, so point it at a copy.
cmake_minimum_required(VERSION 3.22)
project(DrumStationKits VERSION 0.1.0 LANGUAGES C CXX)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)
set(REPO "${CMAKE_CURRENT_SOURCE_DIR}/../..")
set(JUCE_DIR "${REPO}/../JUCE" CACHE PATH "JUCE source directory")
add_subdirectory(${JUCE_DIR} ${CMAKE_BINARY_DIR}/JUCE EXCLUDE_FROM_ALL)
juce_add_console_app(Kits PRODUCT_NAME "Kits")
file(GLOB DRUMSTATION_PLUGIN_ASSETS CONFIGURE_DEPENDS ${REPO}/plugin/assets/*.png)
juce_add_binary_data(DrumStationKitsAssets SOURCES ${DRUMSTATION_PLUGIN_ASSETS})
target_sources(Kits PRIVATE kits.cpp ${REPO}/vendor/adsp2181/adsp2181_core.c ${REPO}/vendor/mn1880/mn1880.cpp)
target_include_directories(Kits PRIVATE ${REPO}/plugin ${REPO}/src ${REPO}/vendor/adsp2181 ${REPO}/vendor/mn1880)
target_compile_definitions(Kits PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_MODAL_LOOPS_PERMITTED=1)
target_link_libraries(Kits PRIVATE DrumStationKitsAssets juce::juce_audio_utils juce::juce_recommended_config_flags)
