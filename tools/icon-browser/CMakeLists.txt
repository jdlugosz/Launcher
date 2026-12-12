# Launcher (Icon Browser) - tools/icon-browser/CMakeLists.txt
# <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

configure_file(icon-browser-version.h.in icon-browser-version.h @ONLY)
configure_file(icon-browser.manifest icon-browser.generated.manifest @ONLY)
add_executable(LauncherIconBrowser WIN32 main.cpp catalog.cpp preview-pane.cpp runtime.cpp sources.cpp icon-browser.rc)
target_include_directories(LauncherIconBrowser PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(LauncherIconBrowser PRIVATE LauncherIconRendering LauncherFileAccess tomlplusplus::tomlplusplus
    comctl32 gdi32 msimg32 ole32 shell32 user32 uuid windowscodecs)
target_link_options(LauncherIconBrowser PRIVATE /MANIFEST:NO "$<$<CONFIG:Release>:/Brepro>")
launcher_use_std_module(LauncherIconBrowser)
if(LAUNCHER_USE_JMD_MODULES)
    jmd_use_modules(LauncherIconBrowser dialog)
endif()
set_target_properties(LauncherIconBrowser PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIG>" LAUNCHER_NO_RELEASE_PDB ON)
set_source_files_properties(icon-browser.rc PROPERTIES
    OBJECT_DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/icon-browser.generated.manifest;${CMAKE_CURRENT_SOURCE_DIR}/icon-browser.ico;${CMAKE_CURRENT_SOURCE_DIR}/icon-browser.svg;${CMAKE_CURRENT_SOURCE_DIR}/append-bolt.svg")
