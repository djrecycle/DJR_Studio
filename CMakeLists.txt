cmake_minimum_required(VERSION 3.22)

# Version -----------------------------------------------------------------
# The numeric part is set here; the rest is derived from git so a build can
# always be traced back to the exact commit it came from. Bump DJR_VERSION_BASE
# for a release and tag it; everything else follows.
set(DJR_VERSION_BASE "1.5.0")
set(DJR_VERSION_STAGE "")

# Deliberately the commit hash, not "git describe": once a release is tagged,
# describe would return the tag itself and the version would repeat itself as
# 0.2.0-beta+v0.2.0-beta. A hash always points at something traceable.
set(DJR_GIT_HASH "")
find_package(Git QUIET)

if(GIT_FOUND AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.git")
    execute_process(
        COMMAND ${GIT_EXECUTABLE} rev-parse --short=7 HEAD
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        OUTPUT_VARIABLE DJR_GIT_HASH
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET)

    # Mark builds made from uncommitted changes, so an artefact never claims to
    # be a commit it is not.
    execute_process(
        COMMAND ${GIT_EXECUTABLE} status --porcelain
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        OUTPUT_VARIABLE DJR_GIT_DIRTY
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET)

    if(NOT DJR_GIT_DIRTY STREQUAL "")
        set(DJR_GIT_HASH "${DJR_GIT_HASH}-dirty")
    endif()
endif()

if(DJR_VERSION_STAGE STREQUAL "")
    set(DJR_VERSION_STRING "${DJR_VERSION_BASE}")
else()
    set(DJR_VERSION_STRING "${DJR_VERSION_BASE}-${DJR_VERSION_STAGE}")
endif()

if(NOT DJR_GIT_HASH STREQUAL "")
    set(DJR_VERSION_STRING "${DJR_VERSION_STRING}+${DJR_GIT_HASH}")
endif()

message(STATUS "DJR_Studio version: ${DJR_VERSION_STRING}")

project(DJR_Studio
    VERSION ${DJR_VERSION_BASE}
    DESCRIPTION "Linux DAW with MIDI, recording, mixer, piano roll, and VST3 support"
    HOMEPAGE_URL "https://github.com/djrecycle/DJR_Studio"
    LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

include(FetchContent)
include(GNUInstallDirs)
find_package(PkgConfig REQUIRED)

pkg_check_modules(ALSA REQUIRED IMPORTED_TARGET alsa)
pkg_check_modules(JACK IMPORTED_TARGET jack)
pkg_check_modules(CURL REQUIRED IMPORTED_TARGET libcurl)
pkg_check_modules(XCB REQUIRED IMPORTED_TARGET xcb)

set(DJR_JUCE_TAG "8.0.8" CACHE STRING "JUCE git tag to fetch")

FetchContent_Declare(
    JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG ${DJR_JUCE_TAG}
    GIT_SHALLOW TRUE)

FetchContent_MakeAvailable(JUCE)

# Fixes to JUCE itself, kept as patches in cmake/patches.
include(cmake/PatchJuce.cmake)
djr_patch_juce("${juce_SOURCE_DIR}")

# The DSP half of the app, shared with the offline engine tests. Absolute paths
# so the tests subdirectory can reuse the list.
set(DJR_ENGINE_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/src/audio/Transport.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/audio/AutomationLane.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/audio/ChannelSettings.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/audio/ChannelEq.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/audio/ChannelCompressor.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/audio/Track.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/audio/AudioTrack.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/audio/PlaylistClipboard.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/audio/AudioClip.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/audio/PeakSummary.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/audio/SampleTools.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/audio/AudioAnalysis.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/audio/NoteMap.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/audio/NoteRender.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/audio/TimeStretch.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/audio/BusTrack.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/audio/MidiTrack.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/audio/AlignmentDelay.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/audio/Mixer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/audio/MasterBus.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/audio/Metronome.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/audio/TapTempo.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/audio/BlockSizeGuard.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/audio/JackDevices.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/audio/SimpleSynth.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/app/EditHistory.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/app/CrashRecovery.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/app/SessionState.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/midi/MidiClip.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/midi/PianoRollModel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/midi/MidiEngine.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/midi/Chord.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/midi/Scale.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/midi/MidiFileIO.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/plugins/PluginChain.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/plugins/Lv2TtlInspector.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/plugins/Lv2UiLibraryPinning.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/plugins/StarterKitSamples.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/plugins/synth/SynthParameters.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/plugins/synth/SynthEngine.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/plugins/synth/SynthPresets.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/plugins/drums/DrumEngine.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/plugins/drums/DrumKits.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/plugins/drums/DrumInputMap.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/plugins/drums/DrumImport.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/plugins/drums/DrumGrooves.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/project/Project.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/project/ProjectManager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/project/ProjectSerializer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/project/ProjectTrackLayout.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/recording/Recorder.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/recording/RecordingBuffer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/recording/SampleCapture.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/export/ExportManager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/export/TrackRenderer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/utils/Logger.cpp)

set(DJR_STUDIO_SOURCES
    ${DJR_ENGINE_SOURCES}
    src/main.cpp
    src/app/DJRStudioApplication.cpp
    src/app/MainWindow.cpp
    src/app/LoadingScreen.cpp
    src/app/Shortcuts.cpp
    src/app/SessionWindow.cpp
    src/app/Localisation.cpp
    src/app/Settings.cpp
    src/app/TypingKeyboard.cpp
    src/app/UiScale.cpp
    src/app/UserPreferences.cpp
    src/audio/AudioEngine.cpp
    src/audio/JackServer.cpp
    src/audio/ExternalAppBridge.cpp
    src/plugins/PluginManager.cpp
    src/plugins/AudioEditorProcessor.cpp
    src/plugins/MidiSamplerProcessor.cpp
    src/plugins/SynthProcessor.cpp
    src/plugins/DrumsProcessor.cpp
    src/plugins/PluginScanner.cpp
    src/plugins/PluginDialogGuard.cpp
    src/plugins/PluginKeyboard.cpp
    src/plugins/PluginWindow.cpp
    src/project/DrumsMigration.cpp
    src/project/Sessions.cpp
    src/ui/Knob.cpp
    src/ui/PreviewSynthPanel.cpp
    src/ui/ParameterPanel.cpp
    src/ui/ParameterKnob.cpp
    src/ui/SynthEditor.cpp
    src/ui/DrumsEditor.cpp
    src/ui/ZoomScrollBar.cpp
    src/ui/MainComponent.cpp
    src/ui/MenuBarView.cpp
    src/ui/TransportBar.cpp
    src/ui/BrowserPanel.cpp
    src/ui/ExternalAppConnector.cpp
    src/ui/ArrangementView.cpp
    src/ui/EditorPanel.cpp
    src/ui/MixerView.cpp
    src/ui/MixerChannelStrip.cpp
    src/ui/ChannelEqEditor.cpp
    src/ui/ChannelCompressorEditor.cpp
    src/ui/PanelWindow.cpp
    src/ui/PanelHost.cpp
    src/ui/PianoRollView.cpp
    src/ui/VelocityLane.cpp
    src/ui/StepSequencerView.cpp
    src/ui/AudioEditorStyle.cpp
    src/ui/SampleEditorView.cpp
    src/ui/NoteEditorView.cpp
    src/ui/PluginBrowserView.cpp
    src/ui/InsertChainPanel.cpp
    src/ui/StatusBar.cpp
    src/ui/ProjectManagerDialog.cpp
    src/ui/SessionChooser.cpp
    src/ui/PreferencesDialog.cpp
    src/ui/ShortcutListView.cpp
    src/ui/Icons.cpp
    src/ui/UiControls.cpp
    src/ui/TrackNameEditor.cpp
    src/ui/DJRLookAndFeel.cpp
    src/ui/Theme.cpp
    src/utils/FileUtils.cpp)

# Compiled into the binary rather than loaded from disk at runtime: a
# watermark is small, never changes, and this way it works identically
# whether the app is run from the build directory or installed - no
# resource-path resolution to get right for it. The app icon rides along
# for the same reason: ICON_BIG below only feeds macOS/Windows/iOS
# packaging (JUCE's CMake has no Linux branch for it at all), so showing
# this icon on Linux needs a runtime peer->setIcon() call - see
# MainWindow.cpp.
juce_add_binary_data(djr_studio_binary_data
    SOURCES
        docs/branding/watermark.png
        docs/branding/splash.png
        packaging/icons/djr_studio.png)

# DJR Drums' panel: its kit picture and the fonts of its design, so it looks
# the same on every machine whatever fonts are installed. Kept apart from the
# app's own so the tests, which build the panel too, link it without the rest.
juce_add_binary_data(djr_drums_binary_data
    HEADER_NAME DrumsBinaryData.h
    NAMESPACE DrumsBinaryData
    SOURCES
        assets/drums/drum-kit.png
        assets/drums/fonts/BarlowCondensed-Medium.ttf
        assets/drums/fonts/BarlowCondensed-SemiBold.ttf
        assets/drums/fonts/BarlowCondensed-Bold.ttf
        assets/drums/fonts/Barlow-Regular.ttf
        assets/drums/fonts/Barlow-Medium.ttf
        assets/drums/fonts/Barlow-SemiBold.ttf
        assets/drums/fonts/JetBrainsMono-Medium.ttf)

juce_add_gui_app(djr_studio
    PRODUCT_NAME "DJR_Studio"
    VERSION ${PROJECT_VERSION}
    COMPANY_NAME "DJR Audio Lab"
    COMPANY_WEBSITE "https://github.com/djrecycle"
    COMPANY_EMAIL "rangga@example.local"
    BUNDLE_ID "audio.djraudiolab.djrstudio"
    ICON_BIG "packaging/icons/djr_studio.png")

target_sources(djr_studio PRIVATE ${DJR_STUDIO_SOURCES})

target_include_directories(djr_studio PRIVATE src)

# The synth renders every voice sample by sample. Unoptimised it is an order of
# magnitude slower - enough for a debug build to drop out on a chord - so this
# one file is compiled for speed whatever the build type.
set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/src/plugins/synth/SynthEngine.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/plugins/drums/DrumEngine.cpp
    TARGET_DIRECTORY djr_studio
    PROPERTIES COMPILE_OPTIONS "$<$<CXX_COMPILER_ID:GNU,Clang>:-O2>")

set_target_properties(djr_studio PROPERTIES
    OUTPUT_NAME "djr_studio")

target_compile_definitions(djr_studio
    PRIVATE
        JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:djr_studio,JUCE_PRODUCT_NAME>"
        JUCE_APPLICATION_VERSION_STRING="${DJR_VERSION_STRING}"
        DJR_STUDIO_VERSION_STRING="${DJR_VERSION_STRING}"
        JUCE_REPORT_APP_USAGE=0
        JUCE_STRICT_REFCOUNTEDPOINTER=1
        JUCE_PLUGINHOST_VST=0
        JUCE_PLUGINHOST_VST3=1
        # The Linux plugin library is overwhelmingly LV2 - on a typical Ubuntu
        # Studio install it is hundreds of plugins against a handful of VST3.
        # VST2 stays off: hosting it needs the Steinberg SDK, which is no longer
        # distributable, and Carla loaded as an LV2 covers that case anyway.
        JUCE_PLUGINHOST_LV2=1
        # LADSPA plugins (Calf, CAPS, CMT, swh-plugins, and the private copy
        # LMMS bundles for its own effects) are a plain, open C ABI with no
        # SDK-availability issue like VST2 above - JUCE already hosts them,
        # this just turns that host on.
        JUCE_PLUGINHOST_LADSPA=1
        JUCE_PLUGINHOST_AU=0
        JUCE_ALSA=1
        JUCE_JACK=1
        # JUCE's own default JACK client name is the literal "JUCEJack" - fine
        # for a plugin host with only one client ever open, but this app's own
        # External Apps bridge (ExternalAppBridge.cpp) has to name a specific
        # target for jack_connect to patch other apps' ports into, and every
        # patchbay (qjackctl included) shows this name to the user too.
        JUCE_JACK_CLIENT_NAME="DJR_Studio"
        JUCE_USE_CURL=1
        # Reading .mp3 files (JUCE's own decoder; it is off unless asked for). Writing
        # them is not part of it: that needs an encoder this app does not ship.
        JUCE_USE_MP3AUDIOFORMAT=1
        JUCE_WEB_BROWSER=0)

target_compile_options(djr_studio PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic>)

target_link_libraries(djr_studio
    PRIVATE
        djr_studio_binary_data
        djr_drums_binary_data
        juce::juce_core
        juce::juce_data_structures
        juce::juce_events
        juce::juce_graphics
        juce::juce_gui_basics
        juce::juce_gui_extra
        juce::juce_audio_basics
        juce::juce_audio_devices
        juce::juce_audio_formats
        juce::juce_audio_processors
        juce::juce_audio_utils
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags
        PkgConfig::ALSA
        PkgConfig::CURL
        PkgConfig::XCB)

if(TARGET PkgConfig::JACK)
    target_link_libraries(djr_studio PRIVATE PkgConfig::JACK)
endif()

# Everything the app needs at runtime goes in one component. JUCE is pulled in
# with FetchContent and brings its own install rules - headers, cmake config,
# helper tools - which have no business in a user facing .deb, so the package is
# limited to this component below.
install(TARGETS djr_studio
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    COMPONENT runtime)

install(FILES packaging/djr_studio.desktop
    DESTINATION share/applications
    COMPONENT runtime)

install(FILES packaging/icons/djr_studio.png
    DESTINATION share/icons/hicolor/512x512/apps
    COMPONENT runtime)

install(DIRECTORY resources/
    DESTINATION share/djr_studio
    COMPONENT runtime)

option(DJR_STUDIO_BUILD_TESTS "Build DJR_Studio unit smoke tests" OFF)
if(DJR_STUDIO_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

set(CPACK_GENERATOR "DEB")
# Package only our runtime files; see the install rules above for why.
# CPACK_COMPONENTS_ALL alone is ignored by the monolithic DEB generator, so the
# component has to be named here: "<build dir>;<project>;<component>;<subdir>".
set(CPACK_INSTALL_CMAKE_PROJECTS "${CMAKE_BINARY_DIR};${PROJECT_NAME};runtime;/")
set(CPACK_PACKAGE_NAME "djr-studio")
set(CPACK_PACKAGE_VERSION "${DJR_VERSION_BASE}")
# A tilde sorts *below* the plain version in Debian, which is exactly what a
# pre-release should do: 0.2.0~beta upgrades cleanly to 0.2.0 later. A stable
# release (empty stage) uses the plain version - no trailing tilde.
if(DJR_VERSION_STAGE STREQUAL "")
    set(CPACK_DEBIAN_PACKAGE_VERSION "${DJR_VERSION_BASE}")
    set(CPACK_PACKAGE_FILE_NAME "djr-studio-${DJR_VERSION_BASE}-Linux")
else()
    set(CPACK_DEBIAN_PACKAGE_VERSION "${DJR_VERSION_BASE}~${DJR_VERSION_STAGE}")
    set(CPACK_PACKAGE_FILE_NAME "djr-studio-${DJR_VERSION_BASE}-${DJR_VERSION_STAGE}-Linux")
endif()
set(CPACK_PACKAGE_VENDOR "DJR Audio Lab")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Linux DAW - MIDI, audio, VST3, mixer, piano roll")
set(CPACK_PACKAGE_CONTACT "djrecycle <djrecycle@users.noreply.github.com>")
set(CPACK_DEBIAN_PACKAGE_MAINTAINER "djrecycle <djrecycle@users.noreply.github.com>")
set(CPACK_DEBIAN_PACKAGE_SECTION "sound")
set(CPACK_DEBIAN_PACKAGE_PRIORITY "optional")
set(CPACK_DEBIAN_PACKAGE_ARCHITECTURE "amd64")
set(CPACK_DEBIAN_PACKAGE_DEPENDS
    "libasound2, libjack-jackd2-0, libfreetype6, libx11-6, libxcb1, libxext6, libxinerama1, libxcursor1, libxrandr2, libgl1, libcurl4")
# Third-party plugins are never bundled: their licences are their own, and a
# DAW is no place to ship them. Ubuntu Studio's installer is what lets a user
# add whole sets of them in a few clicks, so apt installs it along with this
# (a recommendation, so a system without it still installs DJR_Studio). The
# plugin packages themselves are only offered. DJR_Studio's own instruments are
# built in and need none of this. The drum kit packages are offered the same
# way: DJR Drums lists what they install under "Import a kit on this computer",
# but they are hundreds of megabytes, so apt only suggests them.
set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "ubuntustudio-installer")
set(CPACK_DEBIAN_PACKAGE_SUGGESTS
    "ubuntustudio-audio-plugins, synthv1-lv2, drumkv1-lv2, samplv1-lv2, padthv1-lv2, x42-plugins, zam-plugins, calf-plugins, lsp-plugins-lv2, lsp-plugins-vst3, dragonfly-reverb-lv2, avldrums.lv2, guitarix-lv2, geonkick, hydrogen-drumkits, avldrums.lv2-soundfont, fluid-soundfont-gm, timgm6mb-soundfont")
set(CPACK_DEBIAN_PACKAGE_CONTROL_EXTRA
    "${CMAKE_CURRENT_SOURCE_DIR}/packaging/debian/postinst;${CMAKE_CURRENT_SOURCE_DIR}/packaging/debian/postrm")

include(CPack)
