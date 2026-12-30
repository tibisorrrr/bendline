cmake_minimum_required(VERSION 3.22)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
project(BendLine VERSION 1.0.0)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)
FetchContent_Declare(
  JUCE
  GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
  GIT_TAG 8.0.4
  GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(JUCE)

# Works whether the files are uploaded inside a Source folder or flat.
file(GLOB_RECURSE BL_ALL CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/*.h")
set(BL_SRC "")
foreach(f ${BL_ALL})
  if(f MATCHES "/(build|_deps|\\.git|Tests)/" OR f MATCHES "Tests\\.cpp$")
    continue()
  endif()
  list(APPEND BL_SRC "${f}")
endforeach()
set(BL_INC "")
foreach(f ${BL_SRC})
  get_filename_component(d "${f}" DIRECTORY)
  list(APPEND BL_INC "${d}")
endforeach()
list(REMOVE_DUPLICATES BL_INC)

# A VST3 has no "MIDI effect" type: this is an instrument (silent audio) that outputs MIDI.
juce_add_plugin(BendLine
  COMPANY_NAME "BeatTools"
  PLUGIN_MANUFACTURER_CODE Beat
  PLUGIN_CODE Bndl
  FORMATS VST3 Standalone
  PRODUCT_NAME "BendLine"
  IS_SYNTH TRUE
  NEEDS_MIDI_INPUT TRUE
  NEEDS_MIDI_OUTPUT TRUE
  IS_MIDI_EFFECT FALSE
  COPY_PLUGIN_AFTER_BUILD FALSE
  VST3_CATEGORIES Instrument)

target_sources(BendLine PRIVATE ${BL_SRC})
target_include_directories(BendLine PRIVATE ${BL_INC})

target_compile_definitions(BendLine PUBLIC
  JUCE_WEB_BROWSER=0
  JUCE_USE_CURL=0
  JUCE_VST3_CAN_REPLACE_VST2=0
  JUCE_PLUGINHOST_VST3=1)

target_link_libraries(BendLine
  PRIVATE
    juce::juce_audio_utils
  PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags)

# Plain C++ test (no JUCE)
file(GLOB_RECURSE BL_TEST "${CMAKE_CURRENT_SOURCE_DIR}/*EngineTests.cpp")
enable_testing()
if(BL_TEST)
  add_executable(EngineTests ${BL_TEST})
  target_include_directories(EngineTests PRIVATE ${BL_INC})
  add_test(NAME EngineTests COMMAND EngineTests)
endif()
