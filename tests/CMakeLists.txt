add_executable(djr_studio_basic_tests basic_tests.cpp)
target_compile_features(djr_studio_basic_tests PRIVATE cxx_std_20)
add_test(NAME djr_studio_basic_tests COMMAND djr_studio_basic_tests)

# Drives the real mixer offline, so the audio graph is checked without a device.
juce_add_console_app(djr_studio_engine_tests
    PRODUCT_NAME "DJR_Studio Engine Tests")

target_sources(djr_studio_engine_tests PRIVATE
    engine_tests.cpp
    ${DJR_ENGINE_SOURCES}
    # The one piece of the UI worth checking offline: how a level becomes a
    # meter reading is arithmetic, and getting it wrong is not visible in a
    # screenshot until someone plays something at a normal level.
    ${CMAKE_SOURCE_DIR}/src/ui/Theme.cpp
    # MidiSamplerProcessor's own engine is synchronous and deterministic (see
    # its test block in engine_tests.cpp) - worth the extra couple of files
    # to headless-test, unlike AudioEditorProcessor (timer-driven, async
    # capture, deliberately left untested here). UiControls.cpp/Icons.cpp
    # are pulled in only because its editor references PillButton/Icon - the
    # editor itself is never instantiated by the test.
    ${CMAKE_SOURCE_DIR}/src/ui/UiControls.cpp
    # What a finished edit does with the name - kept, trimmed, thrown away -
    # needs no window.
    ${CMAKE_SOURCE_DIR}/src/ui/TrackNameEditor.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/Icons.cpp
    ${CMAKE_SOURCE_DIR}/src/plugins/MidiSamplerProcessor.cpp
    # PluginShell's zero-size-editor guard (see its test block in
    # engine_tests.cpp) is plain Component logic with no window/peer
    # involved, so it is headless-testable the same way - Knob.cpp and
    # PreviewSynthPanel.cpp are pulled in only to satisfy what PluginWindow.cpp
    # itself references, neither is instantiated by the test.
    ${CMAKE_SOURCE_DIR}/src/ui/Knob.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/PreviewSynthPanel.cpp
    # The plugin parameter panel: which control a parameter gets, and that the
    # control and the parameter follow each other, need no window.
    ${CMAKE_SOURCE_DIR}/src/ui/ParameterPanel.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/ParameterKnob.cpp
    # DJR Synth: the engine is plain arithmetic (in DJR_ENGINE_SOURCES), and the
    # plugin round it - presets, saved state, the panel - needs no window.
    ${CMAKE_SOURCE_DIR}/src/plugins/SynthProcessor.cpp
    ${CMAKE_SOURCE_DIR}/src/plugins/DrumsProcessor.cpp
    # Moving an old project's sampler drums over to DJR Drums, in its data.
    ${CMAKE_SOURCE_DIR}/src/project/DrumsMigration.cpp
    ${CMAKE_SOURCE_DIR}/src/project/ProjectSerializer.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/SynthEditor.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/DrumsEditor.cpp
    # The step sequencer's rows for a kit, and the typing keyboard's drum
    # keys: which notes, which keys - no window, no key actually pressed.
    ${CMAKE_SOURCE_DIR}/src/ui/StepSequencerView.cpp
    # A note clicked or dragged in the piano roll is heard: which key is held, when.
    ${CMAKE_SOURCE_DIR}/src/ui/PianoRollView.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/ZoomScrollBar.cpp
    # The sample editor's selection and edits - cut, paste, trim, silence -
    # and DJR Audio Editor's undo and playback: plain buffers, no window.
    ${CMAKE_SOURCE_DIR}/src/ui/AudioEditorStyle.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/SampleEditorView.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/NoteEditorView.cpp
    ${CMAKE_SOURCE_DIR}/src/plugins/AudioEditorProcessor.cpp
    ${CMAKE_SOURCE_DIR}/src/app/TypingKeyboard.cpp
    ${CMAKE_SOURCE_DIR}/src/app/Shortcuts.cpp
    # Which dialog to bring back is a plain decision; only the thread around
    # it needs an X server.
    ${CMAKE_SOURCE_DIR}/src/plugins/PluginDialogGuard.cpp
    ${CMAKE_SOURCE_DIR}/src/plugins/PluginKeyboard.cpp
    ${CMAKE_SOURCE_DIR}/src/plugins/PluginWindow.cpp
    # PluginScanner::getExtraPathsFor() (see its test block in
    # engine_tests.cpp) is plain path logic with no scanning thread ever
    # started, so it is headless-testable the same way - Settings.cpp is
    # pulled in only because PluginScanner.cpp's other (untested here)
    # methods reference it.
    ${CMAKE_SOURCE_DIR}/src/app/Settings.cpp
    # UiScale::chooseAutoFactor()/resolveFactor() (see its test block in
    # engine_tests.cpp) are plain arithmetic on a measured screen - no
    # display is ever asked.
    ${CMAKE_SOURCE_DIR}/src/app/UiScale.cpp
    # How preferences are written down and read back.
    ${CMAKE_SOURCE_DIR}/src/app/UserPreferences.cpp
    # Naming, finding and reading sessions: files and text, no window.
    ${CMAKE_SOURCE_DIR}/src/project/Sessions.cpp
    ${CMAKE_SOURCE_DIR}/src/utils/FileUtils.cpp
    # PanelHost's layout save/restore and window-resize fitting (see its test
    # block in engine_tests.cpp) is plain Component geometry with no peer, so
    # it is headless-testable the same way.
    ${CMAKE_SOURCE_DIR}/src/ui/PanelWindow.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/PanelHost.cpp
    # Where a tooltip lands relative to the pointer (getTooltipBounds) is plain
    # rectangle arithmetic - no tooltip window is ever shown.
    ${CMAKE_SOURCE_DIR}/src/ui/DJRLookAndFeel.cpp
    # The send controls' level arithmetic (drag, wheel, fill) - static
    # helpers, no strip is ever shown.
    ${CMAKE_SOURCE_DIR}/src/ui/MixerChannelStrip.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/ChannelEqEditor.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/ChannelCompressorEditor.cpp
    ${CMAKE_SOURCE_DIR}/src/plugins/PluginScanner.cpp
    # ExternalAppBridge::parseJackLspOutput() (see its test block in
    # engine_tests.cpp) is plain text parsing with no process ever started
    # and no JACK server ever contacted, so it is headless-testable the same
    # way.
    ${CMAKE_SOURCE_DIR}/src/audio/ExternalAppBridge.cpp)

set_source_files_properties(${CMAKE_SOURCE_DIR}/src/plugins/synth/SynthEngine.cpp
    ${CMAKE_SOURCE_DIR}/src/plugins/drums/DrumEngine.cpp
    TARGET_DIRECTORY djr_studio_engine_tests
    PROPERTIES COMPILE_OPTIONS "$<$<CXX_COMPILER_ID:GNU,Clang>:-O2>")

target_include_directories(djr_studio_engine_tests PRIVATE ${CMAKE_SOURCE_DIR}/src)

target_compile_definitions(djr_studio_engine_tests
    PRIVATE
        # Needed to pump PluginShell's editor-resize grace period with
        # runDispatchLoopUntil() in its test (engine_tests.cpp) - this test
        # console app has no running event loop of its own otherwise. Not
        # defined for the shipped app (CMakeLists.txt), which uses JUCE's
        # async APIs instead.
        JUCE_MODAL_LOOPS_PERMITTED=1
        JUCE_APPLICATION_NAME_STRING="DJR_Studio Engine Tests"
        JUCE_APPLICATION_VERSION_STRING="${PROJECT_VERSION}"
        JUCE_REPORT_APP_USAGE=0
        JUCE_STRICT_REFCOUNTEDPOINTER=1
        JUCE_PLUGINHOST_VST=0
        JUCE_PLUGINHOST_VST3=1
        JUCE_PLUGINHOST_LV2=1
        JUCE_PLUGINHOST_LADSPA=1
        JUCE_PLUGINHOST_AU=0
        JUCE_ALSA=1
        JUCE_JACK=0
        JUCE_USE_CURL=0
        JUCE_USE_MP3AUDIOFORMAT=1
        JUCE_WEB_BROWSER=0)

target_compile_options(djr_studio_engine_tests PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic>)

target_link_libraries(djr_studio_engine_tests
    PRIVATE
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
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags
        PkgConfig::ALSA
        PkgConfig::XCB
        djr_drums_binary_data)

# An LV2 plugin of our own, built into a bundle beside the test binary, so the
# LV2 host is checked against a real plugin without one being installed.
set(DJR_TEST_LV2_DIR ${CMAKE_CURRENT_BINARY_DIR}/lv2)
set(DJR_TEST_LV2_BUNDLE ${DJR_TEST_LV2_DIR}/instance_order.lv2)
add_library(djr_test_lv2_instance_order MODULE fixtures/lv2_instance_order.lv2/instance_order.c)
target_include_directories(djr_test_lv2_instance_order PRIVATE
    ${JUCE_SOURCE_DIR}/modules/juce_audio_processors/format_types/LV2_SDK/lv2)
set_target_properties(djr_test_lv2_instance_order PROPERTIES
    PREFIX ""
    OUTPUT_NAME instance_order
    LIBRARY_OUTPUT_DIRECTORY ${DJR_TEST_LV2_BUNDLE})
foreach(ttl manifest.ttl instance_order.ttl)
    configure_file(fixtures/lv2_instance_order.lv2/${ttl} ${DJR_TEST_LV2_BUNDLE}/${ttl} COPYONLY)
endforeach()
add_dependencies(djr_studio_engine_tests djr_test_lv2_instance_order)
target_compile_definitions(djr_studio_engine_tests PRIVATE DJR_TEST_LV2_DIR="${DJR_TEST_LV2_DIR}")

add_test(NAME djr_studio_engine_tests COMMAND djr_studio_engine_tests)
