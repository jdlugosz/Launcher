# Launcher (development tools) - tools/build-packing-list.cmake
# <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

cmake_minimum_required(VERSION 3.25)

set(manifest "Launcher Setup payload v1\n")
function(append_payload_file path name)
    file(SHA256 "${path}" digest)
    string(APPEND manifest "${digest} *${name}\n")
    set(manifest "${manifest}" PARENT_SCOPE)
endfunction()

foreach(path IN LISTS INPUTS BINARIES)
    cmake_path(GET path FILENAME name)
    if(name STREQUAL "Launcher.exe")
        set(name "${LAUNCHER_NAME}")
    endif()
    append_payload_file("${path}" "${name}")
endforeach()
append_payload_file("${EXAMPLE}" "examples\\demo_many_colors.cmd")
append_payload_file("${DEMO_ICON}" "examples\\Icons\\many-colors.svg")
append_payload_file("${FOLDER_INI}" "examples\\Icons\\desktop.ini")
append_payload_file("${FOLDER_ICON}" "examples\\Icons\\folder-icons.ico")

get_filename_component(directory "${OUTPUT}" DIRECTORY)
file(MAKE_DIRECTORY "${directory}")
file(CONFIGURE OUTPUT "${OUTPUT}" CONTENT "${manifest}" @ONLY NEWLINE_STYLE LF)
if(POLICY_HEADER)
    file(SHA256 "${OUTPUT}" digest)
    get_filename_component(directory "${POLICY_HEADER}" DIRECTORY)
    file(MAKE_DIRECTORY "${directory}")
    file(CONFIGURE OUTPUT "${POLICY_HEADER}" CONTENT "#define LAUNCHER_MANIFEST_SHA256 L\"${digest}\"\n" @ONLY NEWLINE_STYLE LF)
endif()
