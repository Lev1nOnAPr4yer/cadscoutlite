cmake_minimum_required(VERSION 3.21)

# The version number lives in ONE place: "version-string" in vcpkg.json. The apps and
# build\version.txt all read it from there. To release a new version, change it there.
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/vcpkg.json" CADSCOUT_MANIFEST)
string(JSON CADSCOUT_VERSION GET "${CADSCOUT_MANIFEST}" "version-string")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/vcpkg.json")

project(CADscout VERSION ${CADSCOUT_VERSION} LANGUAGES CXX)
file(WRITE "${CMAKE_BINARY_DIR}/version.txt" "${CADSCOUT_VERSION}")

if(POLICY CMP0207)
  cmake_policy(SET CMP0207 NEW)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

set(CMAKE_AUTORCC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets OpenGLWidgets Svg)
find_package(OpenCASCADE CONFIG REQUIRED)
find_package(ZLIB REQUIRED)  # reads the zip container of 3MF files

set(CADSCOUT_SOURCES
  src/main.cpp
  src/MainWindow.cpp
  src/MainWindow.h
  src/Viewport.cpp
  src/Viewport.h
  src/ViewCube.cpp
  src/ViewCube.h
  src/StepLoader.cpp
  src/ModelCache.cpp
  src/ClipboardImage.cpp
  src/ClipboardImage.h
  src/InfoPanel.cpp
  src/InfoPanel.h
  src/InfoSection.h
  src/Translate.cpp
  src/Translate.h
  src/WindowsIntegration.cpp
  src/WindowsIntegration.h
  src/StepLoader.h
  src/ExtraFormats.cpp
  src/ExtraFormats.h
  src/Controls.h
  src/PlateSettings.h
  src/SettingsDialog.cpp
  src/SettingsDialog.h
  src/AboutDialog.cpp
  src/AboutDialog.h
  src/Support.h
  src/SupportButtons.cpp
  src/SupportButtons.h
  src/Icons.h
  resources/icons.qrc
  resources/legal.qrc
  resources/logo.qrc
)

add_executable(CADscoutLite WIN32 ${CADSCOUT_SOURCES} resources/app-lite.rc)
target_include_directories(CADscoutLite PRIVATE src)
target_compile_definitions(CADscoutLite PRIVATE CADSCOUT_VERSION="${CADSCOUT_VERSION}")
target_link_libraries(CADscoutLite PRIVATE
  Qt6::Core Qt6::Gui Qt6::Widgets Qt6::OpenGLWidgets Qt6::Svg
  TKernel TKMath TKG3d TKGeomBase TKBRep TKTopAlgo TKMesh
  TKXSBase TKXCAF TKLCAF TKCAF TKCDF TKDE TKDESTEP TKShHealing
  TKDEIGES TKDESTL TKDEOBJ TKDEVRML TKDEGLTF TKRWMesh
  ZLIB::ZLIB
  advapi32 shell32 ole32 uuid
)
if(MSVC)
  target_compile_options(CADscoutLite PRIVATE /utf-8 /MP)
endif()

# Qt platform plugin must sit next to the exe in platforms/.
find_file(QWINDOWS_PLUGIN qwindows.dll
  PATHS "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/Qt6/plugins/platforms"
  NO_DEFAULT_PATH)
if(QWINDOWS_PLUGIN)
  add_custom_command(TARGET CADscoutLite POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:CADscoutLite>/platforms"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${QWINDOWS_PLUGIN}" "$<TARGET_FILE_DIR:CADscoutLite>/platforms/")
  install(FILES "${QWINDOWS_PLUGIN}" DESTINATION platforms COMPONENT Lite)
else()
  message(WARNING "qwindows.dll not found: the installed program will not start without platforms/qwindows.dll")
endif()

install(TARGETS CADscoutLite
  RUNTIME_DEPENDENCY_SET CADscoutLiteRuntime
  RUNTIME DESTINATION . COMPONENT Lite
)
install(RUNTIME_DEPENDENCY_SET CADscoutLiteRuntime
  DIRECTORIES "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin"
  PRE_EXCLUDE_REGEXES
    "api-ms-.*" "ext-ms-.*"
    ".*azureattestmanager\\.dll" ".*azureattestnormal\\.dll" ".*hvsifiletrust\\.dll"
    ".*pdmutilities\\.dll" ".*wpaxholder\\.dll"
  POST_EXCLUDE_REGEXES
    ".*/[Ww][Ii][Nn][Dd][Oo][Ww][Ss]/[Ss][Yy][Ss][Tt][Ee][Mm]32/.*"
    ".*/[Ww][Ii][Nn][Dd][Oo][Ww][Ss]/[Ss][Yy][Ss][Ww][Oo][Ww]64/.*"
  RUNTIME DESTINATION . COMPONENT Lite
)

# The Microsoft C++ runtime (msvcp140.dll, vcruntime140.dll, ...) goes next to the exe, so the program also starts on
# PCs without the Visual C++ Redistributable.
set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION .)
set(CMAKE_INSTALL_SYSTEM_RUNTIME_COMPONENT Lite)
include(InstallRequiredSystemLibraries)

# License and third-party notices travel with the program (also embedded in the app, see resources/legal.qrc).
install(FILES LICENSE THIRD-PARTY-NOTICES.txt DESTINATION . COMPONENT Lite)

# List of the installed files, for Settings > General > Uninstall (it deletes exactly these, then the folder if it is empty).
# Must stay the last install rule of the component, so it sees every file.
install(CODE [[
  get_filename_component(_cadscout_dir "${CMAKE_INSTALL_PREFIX}" ABSOLUTE)  # --prefix may be relative
  file(GLOB_RECURSE _cadscout_files RELATIVE "${_cadscout_dir}" "${_cadscout_dir}/*")
  list(REMOVE_ITEM _cadscout_files "CADscoutLite-files.txt")
  list(APPEND _cadscout_files "CADscoutLite-files.txt")
  string(REPLACE ";" "\n" _cadscout_text "${_cadscout_files}")
  file(WRITE "${_cadscout_dir}/CADscoutLite-files.txt" "${_cadscout_text}\n")
]] COMPONENT Lite)
