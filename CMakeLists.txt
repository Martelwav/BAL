cmake_minimum_required(VERSION 3.22)

project(BAL VERSION 1.10.5 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "macOS minimum")

if(APPLE AND NOT CMAKE_OSX_ARCHITECTURES)
    set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "" FORCE)
endif()

# ---------------------------------------------------------------- JUCE
set(BAL_JUCE_DIR "" CACHE PATH "Chemin vers un clone local de JUCE (sinon téléchargé)")
option(BAL_BUILD_TESTS "Construire les tests DSP / sandbox / timecode" ON)
option(BAL_BUILD_APP "Construire l'application" ON)
set(BAL_ASIO_SDK_DIR "" CACHE PATH "Chemin du SDK ASIO de Steinberg (Windows, optionnel)")

if(BAL_JUCE_DIR)
    add_subdirectory(${BAL_JUCE_DIR} JUCE EXCLUDE_FROM_ALL)
else()
    include(FetchContent)
    FetchContent_Declare(JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 8.0.18-security
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(JUCE)
endif()

# Les sources contiennent des littéraux UTF-8 (interface en français)
if(MSVC)
    add_compile_options(/utf-8 /MP /bigobj)
    # runtime statique : pas de redistribuable Visual C++ à installer
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
if(MINGW)
    # build croisé Windows depuis Linux (JUCE 7) : exécutable autonome, sans DLL MinGW
    add_compile_options(-Wa,-mbig-obj -Wno-deprecated-declarations)
    add_link_options(-static -static-libgcc -static-libstdc++ -mwindows)
endif()

# ---------------------------------------------------------------- sources
set(BAL_CORE_SOURCES
    Source/Core/AudioEngine.cpp
    Source/Core/PluginRunner.cpp
    Source/Core/PluginSlot.cpp
    Source/Core/Rack.cpp
    Source/Core/Session.cpp
    Source/Core/PluginManager.cpp
    Source/Core/ControlRouter.cpp
    Source/Core/Automation.cpp
    Source/Core/Timecode.cpp
    Source/Core/AudioPlayer.cpp
    Source/Core/RemoteServer.cpp
    Source/Core/SystemLoad.cpp
    Source/Core/AudioThreadPriority.cpp
    Source/ThirdParty/qrcodegen/qrcodegen.cpp
    Source/Core/Multitrack.cpp
    Source/Sandbox/IpcSemaphore.cpp
    Source/Sandbox/SandboxRunner.cpp
    Source/Sandbox/SandboxWorker.cpp
    Source/Plugins/InternalPlugins.cpp
    Source/Plugins/BalEditor.cpp)

set(BAL_UI_SOURCES
    Source/UI/MainComponent.cpp
    Source/UI/RackView.cpp
    Source/UI/WireView.cpp
    Source/UI/SlotStrip.cpp
    Source/UI/SettingsWindows.cpp
    Source/UI/SnapshotPanel.cpp
    Source/UI/TimelinePanel.cpp
    Source/UI/PlayerPanel.cpp
    Source/UI/MultitrackPanel.cpp
    Source/UI/BalLookAndFeel.cpp)

set(BAL_JUCE_MODULES
    juce::juce_audio_utils
    juce::juce_audio_processors
    juce::juce_audio_devices
    juce::juce_dsp
    juce::juce_osc
    juce::juce_cryptography)

set(BAL_DEFINES
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_LV2=1
    JUCE_PLUGINHOST_LADSPA=0
    JUCE_DISPLAY_SPLASH_SCREEN=0
    JUCE_REPORT_APP_USAGE=0
    JUCE_ALSA=1
    $<IF:$<PLATFORM_ID:Linux>,JUCE_JACK=1,JUCE_JACK=0>
    JUCE_WASAPI=1
    JUCE_DIRECTSOUND=1
    JUCE_USE_WINDOWS_MEDIA_FORMAT=0
    JUCE_MODAL_LOOPS_PERMITTED=1
    JUCE_USE_MP3AUDIOFORMAT=1
    JUCE_USE_FLAC=1
    JUCE_USE_OGGVORBIS=1
    BAL_VERSION_STRING="${PROJECT_VERSION}")

if(APPLE)
    list(APPEND BAL_DEFINES JUCE_PLUGINHOST_AU=1)
endif()

# ASIO (Windows) : le SDK Steinberg est disponible sous GPLv3 ou licence propriétaire gratuite.
set(BAL_ASIO_ENABLED 0)
if(WIN32 AND BAL_ASIO_SDK_DIR)
    file(GLOB_RECURSE _bal_asio_hdr "${BAL_ASIO_SDK_DIR}/iasiodrv.h")
    if(_bal_asio_hdr)
        list(GET _bal_asio_hdr 0 _bal_asio_first)
        get_filename_component(BAL_ASIO_INCLUDE "${_bal_asio_first}" DIRECTORY)
        set(BAL_ASIO_ENABLED 1)
        list(APPEND BAL_DEFINES JUCE_ASIO=1)
        message(STATUS "BAL: ASIO activé (${BAL_ASIO_INCLUDE})")
    else()
        message(WARNING "BAL: iasiodrv.h introuvable sous ${BAL_ASIO_SDK_DIR}, ASIO désactivé")
    endif()
endif()

# ---------------------------------------------------------------- polices (Barlow, OFL)
juce_add_binary_data(BALFonts HEADER_NAME BalFonts.h NAMESPACE BalFonts SOURCES
    Resources/fonts/BarlowSemiCondensed_400.ttf
    Resources/fonts/BarlowSemiCondensed_500.ttf
    Resources/fonts/BarlowSemiCondensed_600.ttf
    Resources/fonts/BarlowCondensed_600.ttf
    Resources/fonts/BarlowCondensed_700.ttf
    Resources/logo_128.png
    Resources/fav_logo.png
    Resources/fav_mark.png
    Resources/remote.html)
set_target_properties(BALFonts PROPERTIES POSITION_INDEPENDENT_CODE ON)

# ---------------------------------------------------------------- application
if(BAL_BUILD_APP)
juce_add_gui_app(BAL
    PRODUCT_NAME "La Boite A Live"
    COMPANY_NAME "BAL Audio"
    BUNDLE_ID "com.balaudio.bal"
    VERSION ${PROJECT_VERSION}
    ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/Resources/icon.png"
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT "BAL traite l'audio en direct de vos entrées."
    DOCUMENT_EXTENSIONS bal
    PLIST_TO_MERGE "<plist><dict><key>NSAppSleepDisabled</key><true/><key>NSSupportsAutomaticTermination</key><false/><key>LSApplicationCategoryType</key><string>public.app-category.music</string><key>NSHighResolutionCapable</key><true/></dict></plist>"
    PLUGINHOST_AU TRUE)

juce_generate_juce_header(BAL)

target_sources(BAL PRIVATE Source/Main.cpp ${BAL_CORE_SOURCES} ${BAL_UI_SOURCES})
target_include_directories(BAL PRIVATE Source)
target_compile_definitions(BAL PRIVATE ${BAL_DEFINES})
if(BAL_ASIO_ENABLED)
    target_include_directories(BAL PRIVATE "${BAL_ASIO_INCLUDE}")
endif()
target_link_libraries(BAL PRIVATE ${BAL_JUCE_MODULES} BALFonts
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)
if(UNIX AND NOT APPLE)
    target_link_libraries(BAL PRIVATE pthread rt)
endif()
endif()

# ---------------------------------------------------------------- tests
if(BAL_BUILD_TESTS)
    juce_add_console_app(BALTests PRODUCT_NAME "BALTests")
    target_sources(BALTests PRIVATE Tests/BalTests.cpp ${BAL_CORE_SOURCES})
    target_include_directories(BALTests PRIVATE Source)
    target_compile_definitions(BALTests PRIVATE ${BAL_DEFINES} JUCE_PLUGINHOST_AU=0 BAL_TESTS=1)
    if(BAL_ASIO_ENABLED)
        target_include_directories(BALTests PRIVATE "${BAL_ASIO_INCLUDE}")
    endif()
    target_link_libraries(BALTests PRIVATE ${BAL_JUCE_MODULES} juce::juce_gui_extra BALFonts
        PUBLIC juce::juce_recommended_config_flags)
    if(UNIX AND NOT APPLE)
        target_link_libraries(BALTests PRIVATE pthread rt)
    endif()
endif()
