cmake_minimum_required(VERSION 3.15)

project(nlohmann_json LANGUAGES CXX)

set(CMAKE_INCLUDE_CURRENT_DIR ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include_directories(${PROJECT_SOURCE_DIR}/../../src ${PROJECT_SOURCE_DIR}/.. ${CMAKE_CURRENT_BINARY_DIR}/../../include/)

set (SRC_H_LIST
    json.hpp
)

# Copied at configure time: many targets include this header without depending on
# nlohmann_json, so a build-time copy could run after they compile.
configure_file(${PROJECT_SOURCE_DIR}/json.hpp
               ${CMAKE_CURRENT_BINARY_DIR}/../../include/nlohmann_json/json.hpp
               COPYONLY)

# Kept for the existing add_dependencies() on it.
add_custom_target(nlohmann_json)

install(
   FILES ${PROJECT_SOURCE_DIR}/json.hpp
   DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/foedag/nlohmann_json)

