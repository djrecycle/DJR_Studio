# Applies cmake/patches/juce-*.patch to the JUCE sources, once each.
#
# Done here rather than as FetchContent's PATCH_COMMAND, which is skipped when
# FETCHCONTENT_SOURCE_DIR_JUCE points at sources fetched earlier - the way the
# release build is set up. A patch already in place is recognised and left be.
function(djr_patch_juce source_dir)
    find_package(Git REQUIRED)
    file(GLOB patches "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/patches/juce-*.patch")
    list(SORT patches)

    foreach(patch IN LISTS patches)
        get_filename_component(name "${patch}" NAME)

        execute_process(COMMAND "${GIT_EXECUTABLE}" apply --reverse --check "${patch}"
                        WORKING_DIRECTORY "${source_dir}"
                        RESULT_VARIABLE applied OUTPUT_QUIET ERROR_QUIET)

        if(applied EQUAL 0)
            continue()
        endif()

        execute_process(COMMAND "${GIT_EXECUTABLE}" apply "${patch}"
                        WORKING_DIRECTORY "${source_dir}"
                        RESULT_VARIABLE failed ERROR_VARIABLE reason)

        if(NOT failed EQUAL 0)
            message(FATAL_ERROR "Could not apply ${name} to JUCE in ${source_dir}:\n${reason}")
        endif()

        message(STATUS "JUCE patched: ${name}")
    endforeach()
endfunction()
