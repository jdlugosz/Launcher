# Launcher (Setup) - tools/installer/CMakeLists.txt
# <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

# Keep CRT-dependent runtime checks enabled for the rest of Launcher.
string(REGEX REPLACE "(^| )[-/]RTC[1csu]+( |$)" " " CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")

configure_file(LauncherSetup.rc.in LauncherSetup.rc @ONLY)
set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/LauncherSetup.rc" PROPERTIES
    OBJECT_DEPENDS "${PROJECT_SOURCE_DIR}/resources/launcher-setup.ico")
set(packing_inputs)
foreach(name IN ITEMS Worker.ps1 Maintenance.ps1 Discovery.ps1 Deployment.ps1 Lifecycle.ps1 Registration.ps1
                      Processes.ps1 WindowTextQuery.cs Install.ps1 Install.cmd Uninstall.cmd Presentation.ps1 PortableProfile.ps1)
    list(APPEND packing_inputs "${CMAKE_CURRENT_SOURCE_DIR}/${name}")
endforeach()
if(LAUNCHER_MAIN_FILE_VERSION)
    list(APPEND packing_inputs "${LAUNCHER_GENERATED_RESOURCES}/Launcher.package.json")
endif()
set(packing_example "${PROJECT_SOURCE_DIR}/examples/demo_many_colors.cmd")
if(LAUNCHER_ARCHIVE_BUILD_ID)
    list(APPEND packing_inputs "${LAUNCHER_GENERATED_RESOURCES}/ArchiveRecovery.ps1"
                               "${LAUNCHER_GENERATED_RESOURCES}/ArchiveSigner.cer"
                               "${LAUNCHER_GENERATED_RESOURCES}/Launcher.archive.json"
                               "${CMAKE_CURRENT_SOURCE_DIR}/ArchiveRestoreJournal.ps1")
endif()
set(packing_list "${PROJECT_BINARY_DIR}/$<CONFIG>/Launcher.payload.sha256")
set(packing_signature "${PROJECT_BINARY_DIR}/$<CONFIG>/Launcher.payload.p7s")
set(packing_policy "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/setup_manifest_policy.h")
set(packing_generator "${PROJECT_SOURCE_DIR}/tools/build-packing-list.cmake")
set(packing_outputs "${packing_list}")
set(packing_policy_arg "")
if(LAUNCHER_SIGN_PACKING_LIST_SCRIPT)
    file(GENERATE OUTPUT "${packing_policy}" CONTENT
        "#define LAUNCHER_MANIFEST_SIGNER_SHA256 L\"${LAUNCHER_PACKING_LIST_SIGNER_SHA256}\"\n")
else()
    # Local development uses a separate list too. It pins that particular
    # list by digest so a loose unsigned file cannot authorize elevated code.
    list(APPEND packing_outputs "${packing_policy}")
    set(packing_policy_arg "-DPOLICY_HEADER=${packing_policy}")
endif()
add_custom_command(OUTPUT ${packing_outputs}
    COMMAND "${CMAKE_COMMAND}" "-DOUTPUT=${packing_list}" "-DINPUTS=${packing_inputs}" "-DEXAMPLE=${packing_example}"
        "-DDEMO_ICON=${LAUNCHER_DEMO_ICON}" "-DFOLDER_INI=${LAUNCHER_ICONS_DESKTOP_INI}" "-DFOLDER_ICON=${LAUNCHER_ICONS_FOLDER_ICON}"
        "-DBINARIES=${launcher_payload};${drop_payload};${extractor_payload};${browser_payload}"
        "-DLAUNCHER_NAME=${LAUNCHER_EXECUTABLE_NAME}" ${packing_policy_arg} -P "${packing_generator}"
    DEPENDS ${packing_inputs} "${packing_example}" ${launcher_payload_dependencies}
        "${LAUNCHER_DEMO_ICON}" "${LAUNCHER_ICONS_DESKTOP_INI}" "${LAUNCHER_ICONS_FOLDER_ICON}"
        "${launcher_payload}" "${drop_payload}" "${extractor_payload}" "${browser_payload}" "${packing_generator}"
    VERBATIM)
if(LAUNCHER_SIGN_PACKING_LIST_SCRIPT)
    set(sign_packing_list "${PROJECT_SOURCE_DIR}/tools/sign-packing-list.ps1")
    add_custom_command(OUTPUT "${packing_signature}"
        COMMAND ${LAUNCHER_INSTALLER_CHECK} -NoProfile -ExecutionPolicy Bypass -File "${sign_packing_list}"
            -Manifest "${packing_list}" -Signature "${packing_signature}" -SignerSha256 "${LAUNCHER_PACKING_LIST_SIGNER_SHA256}"
            -Signer "${LAUNCHER_SIGN_PACKING_LIST_SCRIPT}"
        DEPENDS "${packing_list}" "${LAUNCHER_SIGN_PACKING_LIST_SCRIPT}" "${sign_packing_list}"
            "${LAUNCHER_PACKING_LIST_SIGNING_CERTIFICATE}"
        VERBATIM)
    add_custom_target(LauncherPackingList ALL DEPENDS "${packing_signature}")
    install(FILES "${packing_signature}" DESTINATION .)
else()
    add_custom_target(LauncherPackingList ALL DEPENDS ${packing_outputs})
endif()
install(FILES "${packing_list}" DESTINATION .)

add_executable(LauncherSetup WIN32 LauncherSetup.cpp "${CMAKE_CURRENT_BINARY_DIR}/LauncherSetup.rc")
if(NOT LAUNCHER_SIGN_PACKING_LIST_SCRIPT)
    add_dependencies(LauncherSetup LauncherPackingList)
endif()
set_target_properties(LauncherSetup PROPERTIES OUTPUT_NAME "Launcher Setup" CXX_SCAN_FOR_MODULES OFF
    RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/$<CONFIG>" MSVC_RUNTIME_CHECKS "")
target_include_directories(LauncherSetup PRIVATE "${PROJECT_SOURCE_DIR}/resources" "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>")
target_compile_options(LauncherSetup PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/GS-;/GR-;/Zl>")
target_link_options(LauncherSetup PRIVATE /ENTRY:launcher_setup_entry /NODEFAULTLIB /INCREMENTAL:NO "$<$<CONFIG:Release>:/Brepro>")
target_link_libraries(LauncherSetup PRIVATE kernel32 user32 shell32)
