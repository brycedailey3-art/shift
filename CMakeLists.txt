cmake_minimum_required(VERSION 3.22)
project(Shift VERSION 2.0.0)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)

# Reuse the JUCE source the other plugin builds already fetched, so
# this project does not re-download JUCE. Falls back to a fresh fetch.
if (EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/../simple-lowpass/build/_deps/juce-src/CMakeLists.txt)
    set(FETCHCONTENT_SOURCE_DIR_JUCE ${CMAKE_CURRENT_SOURCE_DIR}/../simple-lowpass/build/_deps/juce-src)
endif()

FetchContent_Declare(JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 8.0.4
    GIT_SHALLOW ON)
FetchContent_MakeAvailable(JUCE)

juce_add_plugin(Shift
    COMPANY_NAME "j5002"
    PLUGIN_MANUFACTURER_CODE j500
    PLUGIN_CODE Shf1
    FORMATS VST3
    PRODUCT_NAME "Shift v2"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE)

target_sources(Shift PRIVATE Shift.cpp)

target_compile_definitions(Shift PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0)

target_link_libraries(Shift
    PRIVATE
        juce::juce_audio_utils
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)
