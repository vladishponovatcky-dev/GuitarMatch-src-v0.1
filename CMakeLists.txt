cmake_minimum_required(VERSION 3.22)
project(GuitarMatch VERSION 0.6.0)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# JUCE: либо локальная папка (-DJUCE_DIR=...), либо скачивается автоматически
if(JUCE_DIR)
    add_subdirectory(${JUCE_DIR} juce)
else()
    include(FetchContent)
    FetchContent_Declare(juce
        URL https://github.com/juce-framework/JUCE/archive/refs/tags/8.0.10.zip)
    FetchContent_MakeAvailable(juce)
endif()

# Eigen (только заголовки) для Demucs; SOURCE_SUBDIR-заглушка: CMake Eigen не подключаем
include(FetchContent)
FetchContent_Declare(eigen
    URL https://gitlab.com/libeigen/eigen/-/archive/dd8c71e62852b2fe429edb6682ac91fd1c578a26/eigen-dd8c71e62852b2fe429edb6682ac91fd1c578a26.tar.gz
    SOURCE_SUBDIR no_cmake_here)
FetchContent_MakeAvailable(eigen)

# Demucs (demucs.cpp, MIT): выделение гитары из трека
file(GLOB GM_DEMUCS ${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty/demucs/*.cpp)
add_library(gm_demucs STATIC ${GM_DEMUCS})
target_include_directories(gm_demucs PUBLIC ThirdParty/demucs ${eigen_SOURCE_DIR})
set_target_properties(gm_demucs PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_options(gm_demucs PRIVATE /bigobj /utf-8 /W0 /O2 /fp:fast)
else()
    target_compile_options(gm_demucs PRIVATE -w -O3)
endif()

# NAM (Neural Amp Modeler Core, MIT): движок усилителя
file(GLOB GM_NAM ${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty/nam/NAM/*.cpp ${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty/nam/NAM/wavenet/*.cpp)
add_library(gm_nam OBJECT ${GM_NAM} Source/Amp/NamChain.cpp)
target_include_directories(gm_nam PUBLIC ThirdParty/nam Source ${eigen_SOURCE_DIR})
target_compile_definitions(gm_nam PUBLIC NAM_ENABLE_A2_FAST NOMINMAX)
set_target_properties(gm_nam PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_options(gm_nam PRIVATE /bigobj /utf-8 /W0 /O2 /fp:fast)
else()
    target_compile_options(gm_nam PRIVATE -w -O3)
endif()

juce_add_plugin(GuitarMatch
    COMPANY_NAME "Vladislav"
    PLUGIN_MANUFACTURER_CODE Vlad
    PLUGIN_CODE GtMt
    PRODUCT_NAME "Guitar Match"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    VST3_CATEGORIES Fx Distortion
    FORMATS VST3)

file(GLOB GM_FONTS ${CMAKE_CURRENT_SOURCE_DIR}/Fonts/*.ttf)
juce_add_binary_data(GuitarMatchData SOURCES ${GM_FONTS})
target_link_libraries(GuitarMatch PRIVATE GuitarMatchData)

target_sources(GuitarMatch PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
    Source/CaptureLibrary.cpp
    Source/NamMatch.cpp
    Source/Embedder.cpp
    Source/Separator.cpp
    Source/Core/Tone.cpp)
target_include_directories(GuitarMatch PRIVATE Source)
target_link_libraries(GuitarMatch PRIVATE gm_demucs gm_nam)

# ONNX Runtime (нейросеть AFx-Rep): только заголовки, DLL грузится в рантайме (GuitarMatch_ort.dll рядом с плагином)
set(GM_ORT_DIR "" CACHE PATH "Папка ONNX Runtime (include/)")
if(GM_ORT_DIR)
    target_include_directories(GuitarMatch PRIVATE ${GM_ORT_DIR}/include)
    target_compile_definitions(GuitarMatch PRIVATE GM_ORT=1)
endif()

target_compile_definitions(GuitarMatch PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_USE_MP3AUDIOFORMAT=1
    JUCE_USE_WINDOWS_MEDIA_FORMAT=1
    JUCE_PLUGINHOST_VST3=1
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0)

if(MSVC)
    target_compile_options(GuitarMatch PRIVATE /utf-8 /bigobj)
endif()

target_link_libraries(GuitarMatch
    PRIVATE juce::juce_audio_utils juce::juce_audio_formats
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_lto_flags juce::juce_recommended_warning_flags)

# Скриншоты окна для проверки дизайна (Linux CI): -DGM_SHOT=ON
option(GM_SHOT "Build screenshot tool" OFF)
if(GM_SHOT)
    juce_add_console_app(GuitarMatchShot PRODUCT_NAME "GuitarMatchShot")
    target_sources(GuitarMatchShot PRIVATE Tests/shot.cpp Source/PluginProcessor.cpp Source/PluginEditor.cpp
        Source/CaptureLibrary.cpp Source/NamMatch.cpp Source/Embedder.cpp Source/Separator.cpp Source/Core/Tone.cpp)
    target_include_directories(GuitarMatchShot PRIVATE Source)
    target_link_libraries(GuitarMatchShot PRIVATE gm_demucs gm_nam)
    target_compile_definitions(GuitarMatchShot PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_PLUGINHOST_VST3=1
        JUCE_USE_MP3AUDIOFORMAT=1 JUCE_MODAL_LOOPS_PERMITTED=1 JucePlugin_Name="Guitar Match")
    target_link_libraries(GuitarMatchShot PRIVATE GuitarMatchData juce::juce_audio_utils juce::juce_audio_formats
        juce::juce_audio_processors juce::juce_recommended_config_flags)
endif()
