cmake_minimum_required(VERSION 3.22)
project(Escapement VERSION 0.5.0 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>") # runs without the Visual C++ runtime installed
enable_testing()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/external/JUCE/CMakeLists.txt")
    add_subdirectory(external/JUCE EXCLUDE_FROM_ALL)
else() # downloaded on the first configure
    include(FetchContent)
    FetchContent_Declare(JUCE GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 9.0.7 GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(JUCE)
endif()

juce_add_gui_app(Escapement PRODUCT_NAME "Escapement")
target_sources(Escapement PRIVATE src/Main.cpp src/PianoUsb.cpp src/SoundHelper.cpp)
juce_add_console_app(SelfTest PRODUCT_NAME "SelfTest")
target_sources(SelfTest PRIVATE tests/SelfTest.cpp src/PianoUsb.cpp src/SoundHelper.cpp)
add_test(NAME SelfTest COMMAND SelfTest)

file(GLOB ui_assets CONFIGURE_DEPENDS assets/fonts/*.ttf)
juce_add_binary_data(UiAssets SOURCES ${ui_assets})

foreach(t Escapement SelfTest)
    target_include_directories(${t} PRIVATE src)
    target_compile_definitions(${t} PRIVATE
        JUCE_ASIO=1 JUCE_PLUGINHOST_VST3=1 JUCE_DIRECTSOUND=0 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
    target_link_libraries(${t} PRIVATE
        juce::juce_audio_devices juce::juce_audio_processors juce::juce_dsp juce::juce_gui_basics UiAssets cfgmgr32 ole32 shell32 advapi32
        juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)
endforeach()
