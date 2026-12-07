cmake_minimum_required(VERSION 3.25)
project(RecycledViewportDemo VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

# Uses the exact same Qt 6.5+ Core/Quick stack as Picasa4-eva,
# with zero SQLite, FFmpeg, or platform-specific dependencies.
find_package(Qt6 6.5 REQUIRED COMPONENTS
    Core
    Gui
    Qml
    Quick
    QuickControls2
)

qt_standard_project_setup(REQUIRES 6.5)

qt_add_executable(RecycledViewportDemo
    main.cpp
    DemoViewportModel.h
    DemoViewportModel.cpp
)

qt_add_qml_module(RecycledViewportDemo
    URI RecycledViewportDemo
    VERSION 1.0
    QML_FILES
        Main.qml
)

# Hide the console window on Windows so it opens cleanly as a desktop GUI app.
set_target_properties(RecycledViewportDemo PROPERTIES
    WIN32_EXECUTABLE TRUE
)

target_link_libraries(RecycledViewportDemo PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Qml
    Qt6::Quick
    Qt6::QuickControls2
)
