cmake_minimum_required(VERSION 3.25)
project(Picasa4-eva VERSION 1.8.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS
    Core
    Gui
    Qml
    Quick
    QuickControls2
    Sql
    Concurrent
    Multimedia
    Network
    LinguistTools
)

qt_standard_project_setup(REQUIRES 6.5)

set(PICASA4EVA_CORE_SOURCES
    src/db/DatabaseManager.h
    src/db/DatabaseManager.cpp
    src/scanner/FolderScanner.h
    src/scanner/FolderScanner.cpp
    src/cache/WinImageDecoder.h
    src/cache/WinImageDecoder.cpp
    src/cache/ThumbnailProvider.h
    src/cache/ThumbnailProvider.cpp
    src/cache/MediaImageProvider.h
    src/cache/MediaImageProvider.cpp
    src/cache/OsmTileProvider.h
    src/cache/OsmTileProvider.cpp
    src/models/CollectionTreeModel.h
    src/models/CollectionTreeModel.cpp
    src/models/UnifiedGalleryModel.h
    src/models/UnifiedGalleryModel.cpp
    src/models/MapClusterModel.h
    src/models/MapClusterModel.cpp
    src/core/MediaMetadataReader.h
    src/core/MediaMetadataReader.cpp
    src/core/EmailDraftBuilder.h
    src/core/EmailDraftBuilder.cpp
    src/core/WinShareHelper.h
    src/core/WinShareHelper.cpp
    src/core/AndroidMtpImporter.h
    src/core/AndroidMtpImporter.cpp
    src/core/HtmlGalleryExporter.h
    src/core/HtmlGalleryExporter.cpp
    src/collage/CollageEngine.h
    src/collage/CollageEngine.cpp
    src/core/AppController.h
    src/core/AppController.cpp
)

if(WIN32)
    list(APPEND PICASA4EVA_CORE_SOURCES
        src/scanner/WinRecursiveWatcher.h
        src/scanner/WinRecursiveWatcher.cpp
    )
endif()

add_library(picasa4eva_core STATIC ${PICASA4EVA_CORE_SOURCES})
target_include_directories(picasa4eva_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(picasa4eva_core PUBLIC
    Qt6::Core
    Qt6::Gui
    Qt6::Qml
    Qt6::Quick
    Qt6::QuickControls2
    Qt6::Sql
    Qt6::Concurrent
    Qt6::Multimedia
    Qt6::Network
)

if(WIN32)
    target_link_libraries(picasa4eva_core PUBLIC
        shell32
        ole32
        oleaut32
        gdi32
        windowscodecs
        portabledeviceguids
    )
    if(MSVC)
        target_link_libraries(picasa4eva_core PUBLIC windowsapp)
    endif()
endif()

qt_add_executable(Picasa4-eva src/main.cpp)
target_link_libraries(Picasa4-eva PRIVATE picasa4eva_core)

qt_add_qml_module(Picasa4-eva
    URI Picasa4Eva
    VERSION 1.0
    QML_FILES
        qml/Main.qml
        qml/FolderManagerDialog.qml
        qml/EditViewOverlay.qml
        qml/CollageOverlay.qml
        qml/MapViewOverlay.qml
        qml/OsmMapView.qml
        qml/AndroidImportDialog.qml
        qml/ExportHtmlDialog.qml
        qml/MoveToFolderDialog.qml
        qml/HelpGuideDialog.qml
        qml/LicensesDialog.qml
        qml/StyledButton.qml
        qml/StyledTextField.qml
        qml/StyledComboBox.qml
)

qt_add_resources(Picasa4-eva "app_icons"
    PREFIX "/"
    FILES
        resources/luminaphoto.png
        resources/gps_pin.png
)

file(GLOB TS_FILES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/l10n/*.ts")
if(TS_FILES)
    set_property(SOURCE ${TS_FILES} PROPERTY OUTPUT_LOCATION "${CMAKE_CURRENT_BINARY_DIR}/l10n")
    qt6_add_translation(QM_FILES ${TS_FILES})
    qt_add_resources(Picasa4-eva "app_translations"
        PREFIX "/l10n"
        BASE "${CMAKE_CURRENT_BINARY_DIR}/l10n"
        FILES ${QM_FILES}
    )
endif()

if(WIN32)
    target_sources(Picasa4-eva PRIVATE resources/luminaphoto.rc)
endif()

option(ENABLE_CRASH_DIAGNOSTICS "Build with crash minidump handler and file logging" OFF)
if(ENABLE_CRASH_DIAGNOSTICS)
    target_sources(Picasa4-eva PRIVATE
        src/core/CrashDiagnostics.h
        src/core/CrashDiagnostics.cpp
    )
    target_compile_definitions(Picasa4-eva PRIVATE ENABLE_CRASH_DIAGNOSTICS)
    if(WIN32)
        target_link_libraries(Picasa4-eva PRIVATE dbghelp)
    endif()
endif()

set_target_properties(Picasa4-eva PROPERTIES
    WIN32_EXECUTABLE TRUE
    MACOSX_BUNDLE TRUE
)

if(NOT WIN32)
    set_target_properties(Picasa4-eva PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
endif()

option(PICASA4EVA_BUILD_TESTS "Build unit tests" OFF)
if(PICASA4EVA_BUILD_TESTS)
    enable_testing()
    find_package(Qt6 REQUIRED COMPONENTS Test)
    add_subdirectory(tests)
endif()
