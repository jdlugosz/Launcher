# Launcher (Drop) - tools/drop-target/CMakeLists.txt
# <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

set(drop_resource "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/drop.generated.rc")
set(drop_flags "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/drop_build_flags.h")
configure_file(drop_version.h.in "${CMAKE_CURRENT_BINARY_DIR}/drop_version.h" @ONLY)
configure_file(drop.manifest "${LAUNCHER_GENERATED_RESOURCES}/drop.generated.manifest" @ONLY)
set(drop_flag_script "${PROJECT_SOURCE_DIR}/tools/generate-build-info.cmake")
# Reuse the instrumentation detection. Drop embeds only configuration and
# instrumentation, so there is no Git lookup or changing timestamp input.
add_custom_command(OUTPUT "${drop_flags}"
    COMMAND "${CMAKE_COMMAND}" -E env SOURCE_DATE_EPOCH=0 "${CMAKE_COMMAND}"
        "-DOUTPUT=${drop_flags}" "-DBUILD_CONFIGURATION=$<CONFIG>"
        "-DBUILD_INSTRUMENTATION=${LAUNCHER_BUILD_INSTRUMENTATION}"
        "-DBUILD_FLAGS=${CMAKE_CXX_FLAGS} ${CMAKE_EXE_LINKER_FLAGS} $<$<CONFIG:Debug>:${CMAKE_CXX_FLAGS_DEBUG} ${CMAKE_EXE_LINKER_FLAGS_DEBUG}>$<$<CONFIG:Release>:${CMAKE_CXX_FLAGS_RELEASE} ${CMAKE_EXE_LINKER_FLAGS_RELEASE}>$<$<CONFIG:RelWithDebInfo>:${CMAKE_CXX_FLAGS_RELWITHDEBINFO} ${CMAKE_EXE_LINKER_FLAGS_RELWITHDEBINFO}>"
        -P "${drop_flag_script}"
    DEPENDS "${drop_flag_script}"
    VERBATIM)
file(GENERATE OUTPUT "${drop_resource}" CONTENT
    "#include \"drop_build_flags.h\"\n#include \"${CMAKE_CURRENT_SOURCE_DIR}/drop.rc\"\n")
set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/drop.generated.rc" "${CMAKE_CURRENT_BINARY_DIR}/drop_build_flags.h" PROPERTIES GENERATED TRUE)
add_executable(LauncherDrop WIN32 main.cpp shortcut.cpp "${drop_resource}" "${drop_flags}")
set_target_properties(LauncherDrop PROPERTIES CXX_SCAN_FOR_MODULES ${LAUNCHER_USE_STD_MODULE}
    RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/$<CONFIG>" LAUNCHER_NO_RELEASE_PDB ON)
target_link_libraries(LauncherDrop PRIVATE LauncherCore shell32 ole32 uuid user32 gdi32 comctl32 advapi32 gdiplus dwmapi)
launcher_use_std_module(LauncherDrop)
target_include_directories(LauncherDrop PRIVATE
    "${PROJECT_SOURCE_DIR}/resources" "${LAUNCHER_GENERATED_RESOURCES}"
    "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>" "${CMAKE_CURRENT_BINARY_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_options(LauncherDrop PRIVATE /MANIFEST:NO "$<$<CONFIG:Release>:/Brepro>")
set_property(SOURCE "${drop_resource}" PROPERTY OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/drop.rc;${LAUNCHER_GENERATED_RESOURCES}/drop.generated.manifest;${CMAKE_CURRENT_SOURCE_DIR}/drop.ico;${CMAKE_CURRENT_SOURCE_DIR}/drop-icon.svg;${PROJECT_SOURCE_DIR}/resources/launcher.ico;${CMAKE_CURRENT_BINARY_DIR}/drop_version.h;${drop_flags}")

if(BUILD_TESTING)
    add_executable(LauncherDropTests tests.cpp shortcut.cpp)
    set_target_properties(LauncherDropTests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/$<CONFIG>")
    target_link_libraries(LauncherDropTests PRIVATE LauncherCore Catch2::Catch2WithMain shell32 ole32 uuid advapi32)
    launcher_use_std_module(LauncherDropTests)
    catch_discover_tests(LauncherDropTests PROPERTIES FIXTURES_REQUIRED LauncherTestRuntime)
endif()
