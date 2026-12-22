# Patches a vendored dependency without touching its submodule (AGENTS.md section 7): the sources are copied into the
# build directory and the patch is applied to the copy when CMake configures.
#
#   gambit_patched_sources(<output variable> <source directory> <patch file> <file name patterns>...)
#
# <output variable> becomes the directory of the patched copy, which holds the files of <source directory> (not of its
# subdirectories) that match the patterns. The patch is a unified diff with paths a/<file> and b/<file>. Configuring
# fails when it does not apply, for example after the submodule was updated.

function(gambit_patched_sources output source_dir patch)
    find_package(Git REQUIRED QUIET)
    cmake_path(GET source_dir FILENAME name)
    set(root "${CMAKE_BINARY_DIR}/patched")
    set(staging "${root}/${name}.staging")
    set(target_dir "${root}/${name}")

    list(TRANSFORM ARGN PREPEND "${source_dir}/" OUTPUT_VARIABLE patterns)
    file(GLOB sources ${patterns})
    if(NOT sources)
        message(FATAL_ERROR "gambit_patched_sources: ${source_dir} has no ${ARGN}")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${patch}" ${sources})

    # The patch has LF line ends; so do the copies, whatever the submodule was checked out with.
    file(REMOVE_RECURSE "${staging}")
    set(names "")
    foreach(source IN LISTS sources)
        cmake_path(GET source FILENAME file)
        list(APPEND names "${file}")
        file(READ "${source}" content)
        string(REPLACE "\r\n" "\n" content "${content}")
        file(CONFIGURE OUTPUT "${staging}/${file}" CONTENT "@content@" @ONLY NEWLINE_STYLE LF)
    endforeach()

    file(STRINGS "${patch}" changed REGEX "^\\+\\+\\+ b/")
    list(TRANSFORM changed REPLACE "^\\+\\+\\+ b/([^\t]+).*$" "\\1")
    foreach(file IN LISTS changed)
        file(SHA256 "${staging}/${file}" "before_${file}")
    endforeach()

    # Below a ceiling git does not find the repository around the build directory, whose rules would make it skip files.
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E env "GIT_CEILING_DIRECTORIES=${root}"
            "${GIT_EXECUTABLE}" apply --whitespace=nowarn "${patch}"
        WORKING_DIRECTORY "${staging}"
        RESULT_VARIABLE result
        ERROR_VARIABLE errors)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "${patch} does not apply to ${source_dir}:\n${errors}")
    endif()
    foreach(file IN LISTS changed)
        file(SHA256 "${staging}/${file}" after)
        if(after STREQUAL before_${file})
            message(FATAL_ERROR "${patch} left ${file} unchanged")
        endif()
    endforeach()

    # Unchanged files keep their time stamps, so that configuring again does not rebuild them.
    file(MAKE_DIRECTORY "${target_dir}")
    foreach(file IN LISTS names)
        file(COPY_FILE "${staging}/${file}" "${target_dir}/${file}" ONLY_IF_DIFFERENT)
    endforeach()
    file(REMOVE_RECURSE "${staging}")
    set(${output} "${target_dir}" PARENT_SCOPE)
endfunction()
