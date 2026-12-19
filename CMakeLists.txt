cmake_minimum_required(VERSION 3.24)
project(JA11EQ VERSION 0.3.4 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(wxWidgets 3.2 CONFIG QUIET)
if(TARGET wx::core)
  set(ja11_widgets wx::core wx::base)
else()
  find_package(wxWidgets 3.2 MODULE REQUIRED COMPONENTS core base)
  include(${wxWidgets_USE_FILE})
  set(ja11_widgets ${wxWidgets_LIBRARIES})
endif()
find_package(hidapi CONFIG QUIET)
if(TARGET hidapi::hidraw)
  set(ja11_hid hidapi::hidraw)
elseif(TARGET hidapi::hidapi)
  set(ja11_hid hidapi::hidapi)
else()
  find_package(PkgConfig REQUIRED)
  pkg_search_module(HID REQUIRED IMPORTED_TARGET hidapi-hidraw hidapi)
  set(ja11_hid PkgConfig::HID)
endif()
find_package(Threads REQUIRED)
find_package(CURL REQUIRED)

# The EQ engine and wire protocol can be tested without a window or a DAC.
add_library(eq STATIC
  src/eq/preset.cpp
  src/autoeq/measurement.cpp
  src/autoeq/fit.cpp
  src/device/protocol.cpp
)
target_include_directories(eq PUBLIC src)

add_executable(ja11 MACOSX_BUNDLE WIN32
  src/app.cpp
  src/device/device.cpp
  src/storage/preset_library.cpp
  src/autoeq/catalog.cpp
  src/ui/editor.cpp
  src/ui/editor_layout.cpp
  src/ui/graph.cpp
  src/ui/graph_data.cpp
  src/ui/autoeq_dialog.cpp
)
if(NOT WIN32)
  set(icon_png "${CMAKE_CURRENT_SOURCE_DIR}/assets/ja11-eq.png")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${icon_png}")
  file(READ "${icon_png}" icon_bytes HEX)
  string(REGEX REPLACE "(..)" "0x\\1," icon_bytes "${icon_bytes}")
  configure_file(src/ui/app_icon.hpp.in generated/app_icon.hpp @ONLY)
  target_include_directories(ja11 PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
endif()
if(APPLE)
  enable_language(OBJCXX)
  set_source_files_properties(assets/ja11-eq.icns LICENSE PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
  target_sources(ja11 PRIVATE src/ui/native_ui.mm assets/ja11-eq.icns LICENSE)
  set_target_properties(ja11 PROPERTIES OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED ON
    MACOSX_BUNDLE_ICON_FILE ja11-eq.icns)
  # Finder's custom icon metadata belongs outside the signed application bundle.
  set(bare_executable "$<TARGET_BUNDLE_DIR:ja11>/../JA11 EQ")
  add_custom_command(TARGET ja11 POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:ja11>" "${bare_executable}"
    COMMAND /usr/bin/osascript -l JavaScript "${CMAKE_CURRENT_SOURCE_DIR}/cmake/macos-file-icon.js"
            "${CMAKE_CURRENT_SOURCE_DIR}/assets/ja11-eq.icns" "${bare_executable}"
    VERBATIM)
elseif(WIN32)
  enable_language(RC)
  target_sources(ja11 PRIVATE assets/ja11.rc)
  target_include_directories(ja11 PRIVATE assets)
elseif(UNIX)
  install(FILES assets/ja11-eq.png DESTINATION share/icons/hicolor/256x256/apps)
  install(FILES assets/ja11-eq.desktop DESTINATION share/applications)
endif()
target_link_libraries(ja11 PRIVATE eq CURL::libcurl ${ja11_hid} ${ja11_widgets} Threads::Threads)
set_target_properties(ja11 PROPERTIES OUTPUT_NAME "JA11 EQ"
  MACOSX_BUNDLE_GUI_IDENTIFIER "day.vishesh.ja11eq"
  MACOSX_BUNDLE_BUNDLE_NAME "JA11 EQ"
  MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
  MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}")
if(MSVC)
  target_compile_options(ja11 PRIVATE /utf-8)
endif()

include(CTest)
if(BUILD_TESTING)
  add_executable(eq_tests tests/eq_tests.cpp src/ui/graph_data.cpp)
  target_link_libraries(eq_tests PRIVATE eq)
  add_test(NAME eq COMMAND eq_tests)

  add_executable(storage_tests tests/storage_tests.cpp src/storage/preset_library.cpp src/autoeq/catalog.cpp)
  target_link_libraries(storage_tests PRIVATE eq CURL::libcurl ${ja11_widgets})
  add_test(NAME storage COMMAND storage_tests)

  add_executable(usb_worker_tests tests/usb_worker_tests.cpp src/device/device.cpp)
  target_link_libraries(usb_worker_tests PRIVATE eq ${ja11_hid} Threads::Threads)
  add_test(NAME usb_worker COMMAND usb_worker_tests)
endif()

install(TARGETS ja11 BUNDLE DESTINATION . RUNTIME DESTINATION bin)
if(APPLE)
  install(CODE [[
    include(BundleUtilities)
    set(app "${CMAKE_INSTALL_PREFIX}/JA11 EQ.app")
    # Some Homebrew dependencies refer to sibling libraries via @rpath.
    find_program(brew brew)
    if(brew)
      execute_process(COMMAND "${brew}" --prefix OUTPUT_VARIABLE brew_prefix
                      OUTPUT_STRIP_TRAILING_WHITESPACE)
      set(bundle_dirs "${brew_prefix}/lib;${brew_prefix}/opt/webp/lib")
    endif()
    fixup_bundle("${app}" "" "${bundle_dirs}")
    execute_process(COMMAND /usr/bin/codesign --force --deep --sign - "${app}"
                    COMMAND_ERROR_IS_FATAL ANY)
    file(TOUCH_NOCREATE "${app}")
  ]])
else()
  install(FILES LICENSE DESTINATION share/licenses/ja11-eq)
endif()
