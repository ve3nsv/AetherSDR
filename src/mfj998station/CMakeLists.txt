# mfj998-station. Part of the AetherSDR build, and buildable alone (Qt Core,
# Network and SerialPort only): cmake -S src/mfj998station -B build-station
cmake_minimum_required(VERSION 3.25)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(mfj998-station LANGUAGES CXX)
    set(CMAKE_CXX_STANDARD 20)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_AUTOMOC ON)
    find_package(Qt6 6.12 REQUIRED COMPONENTS Core Network SerialPort)
endif()

set(MFJ998_SRC ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_executable(mfj998-station
    main.cpp
    Mfj998StationServer.cpp
    ${MFJ998_SRC}/core/Mfj998Connection.cpp
    ${MFJ998_SRC}/core/Mfj998Protocol.cpp
    ${MFJ998_SRC}/core/Mfj998Station.cpp
)
target_include_directories(mfj998-station PRIVATE ${MFJ998_SRC} ${MFJ998_SRC}/core)
target_compile_definitions(mfj998-station PRIVATE HAVE_SERIALPORT)
target_link_libraries(mfj998-station PRIVATE Qt6::Core Qt6::Network Qt6::SerialPort)
set_target_properties(mfj998-station PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
