cmake_minimum_required(VERSION 3.15)

project(floorplanning LANGUAGES CXX)

set(CMAKE_INCLUDE_CURRENT_DIR ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    set(STANDALONE_FP_APP TRUE)
else()
    set(STANDALONE_FP_APP FALSE)
endif()

if (MSVC)
else()
  set(CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} -Werror")
  set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} -Werror")
endif()

include (../../cmake/cmake_qt.txt)

set(CMAKE_AUTORCC ON)

include_directories(${PROJECT_SOURCE_DIR}/../../src ${CMAKE_CURRENT_BINARY_DIR}/../../include/)

set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/../../lib)

set (SRC_LIST
  # widgets
  FloorPlanningWidget.cpp
  DeviceGridWidget.cpp
  SynthResourceHierarchyWidget.cpp
  PartitionsListWidget.cpp
  NewUniqueNameDialog.cpp
  IssuesListWidget.cpp
  CheckableButton.cpp
  # widgets

  DeviceGridDescriptor.cpp
  SynthResourceExtractor.cpp
  QdcSerializer.cpp
  DeviceGrid.cpp
  Tile.cpp
  Partition.cpp
  Region.cpp
  PointAnimation.cpp
)

set (HDR_LIST
  # widgets
  FloorPlanningWidget.h
  DeviceGridWidget.h
  SynthResourceHierarchyWidget.h
  PartitionsListWidget.h
  NewUniqueNameDialog.h
  IssuesListWidget.h
  CheckableButton.h
  # widgets

  DeviceGridDescriptor.h
  TileDescriptor.h
  SynthResourceExtractor.h
  QdcSerializer.h
  DeviceGrid.h
  Tile.h
  Partition.h
  Region.h
  HierarhyElement.h
  PointAnimation.h
)

# [aurora2#1725] Two targets, not one. The core half carries no QWidget and no
# Q_OBJECT, so anything that only needs to read a .qdc or run the headless check --
# the compiler does both -- links it without dragging in the panel. The UI
# depends on the core; nothing depends the other way.
set (FLOORPLANNING_SRC_LIST
  v2/DeviceGridDescriptor.cpp
  v2/AtomSets.cpp
  v2/FloorplanChecker.cpp
  v2/PackOverflow.cpp
  v2/QdcSerializer.cpp
  v2/RtlInstanceModel.cpp
  v2/DeviceGrid.cpp
  v2/Tile.cpp
  v2/Partition.cpp
  v2/Region.cpp
)

set (FLOORPLANNING_HDR_LIST
  v2/DeviceGridDescriptor.h
  v2/AtomSets.h
  v2/FloorplanChecker.h
  v2/PackOverflow.h
  v2/FloorplanningPaths.h
  v2/TileDescriptor.h
  v2/QdcSerializer.h
  v2/RtlInstanceModel.h
  v2/DeviceGrid.h
  v2/Tile.h
  v2/Partition.h
  v2/FloorplanContext.h
  v2/Region.h
  v2/HierarhyElement.h
  v2/NaturalSort.h
)

set (FLOORPLANNINGUI_SRC_LIST
  v2/FloorPlanningWidget.cpp
  v2/DeviceGridWidget.cpp
  v2/SynthResourceHierarchyWidget.cpp
  v2/PartitionsListWidget.cpp
  v2/NewUniqueNameDialog.cpp
  v2/IssuesListWidget.cpp
  v2/SelectedResourcesWidget.cpp
  v2/CheckableButton.cpp
  v2/PointAnimation.cpp
)

set (FLOORPLANNINGUI_HDR_LIST
  v2/FloorPlanningWidget.h
  v2/DeviceGridWidget.h
  v2/SynthResourceHierarchyWidget.h
  v2/PartitionsListWidget.h
  v2/NewUniqueNameDialog.h
  v2/IssuesListWidget.h
  v2/SelectedResourcesWidget.h
  v2/CheckableButton.h
  v2/PointAnimation.h
)

set(QRC_LIST
    data/floorplanning_resource.qrc
)

# Both panels share these images; one target so the resource is defined once.
add_library(floorplanning_resources STATIC
  ${QRC_LIST}
)

target_link_libraries(floorplanning_resources PUBLIC Qt6::Core)

add_library(floorplanning STATIC
  ${SRC_LIST}
  ${HDR_LIST}
)

target_link_libraries(floorplanning PUBLIC floorplanning_resources Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Xml)

target_compile_definitions(floorplanning PRIVATE FP_UI_MARGIN=0)

add_library(floorplanning_v2 STATIC
  ${FLOORPLANNING_SRC_LIST}
  ${FLOORPLANNING_HDR_LIST}
)

# No Qt6::Widgets: QColor pulls in Gui and the .qdc parser needs Xml, but nothing
# here draws. Keep it that way -- a QWidget include here silently re-links the
# panel into every consumer.
target_link_libraries(floorplanning_v2 PUBLIC Qt6::Core Qt6::Gui Qt6::Xml)

add_library(floorplanningui_v2 STATIC
  ${FLOORPLANNINGUI_SRC_LIST}
  ${FLOORPLANNINGUI_HDR_LIST}
)

target_link_libraries(floorplanningui_v2 PUBLIC floorplanning_v2 floorplanning_resources Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Xml)

target_compile_definitions(floorplanningui_v2 PRIVATE FP_UI_MARGIN=0)

install (
  FILES ${CMAKE_CURRENT_BINARY_DIR}/../../lib/$<TARGET_FILE_NAME:floorplanning_resources>
        ${CMAKE_CURRENT_BINARY_DIR}/../../lib/$<TARGET_FILE_NAME:floorplanning>
        ${CMAKE_CURRENT_BINARY_DIR}/../../lib/$<TARGET_FILE_NAME:floorplanning_v2>
        ${CMAKE_CURRENT_BINARY_DIR}/../../lib/$<TARGET_FILE_NAME:floorplanningui_v2>
  DESTINATION ${CMAKE_INSTALL_LIBDIR}/foedag)

set (HEADER_INSTALL_LIST "")
foreach(HEADER ${SRC_H_LIST})
  list(APPEND HEADER_INSTALL_LIST ${PROJECT_SOURCE_DIR}/../FloorPlanning/${HEADER})
endforeach()

install(
 FILES ${HEADER_INSTALL_LIST}
 DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/foedag/FloorPlanning)


if (STANDALONE_FP_APP)
    add_executable(floorplanning_bin
        Test/FloorPlanning_main.cpp
        ../Utils/StringUtils.cpp
        ../Utils/FileUtils.cpp
        ../Widgets/RoundProgressWidget.cpp
        ../Utils/StringUtils.h
        ../Utils/FileUtils.h
        ../Widgets/RoundProgressWidget.h
    )
    target_link_libraries(floorplanning_bin PUBLIC floorplanning Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Xml)

    target_compile_definitions(floorplanning_bin PRIVATE FP_UI_MARGIN=0)

    add_executable(floorplanning_bin_v2
        v2/Test/FloorPlanning_main.cpp
        ../Utils/StringUtils.cpp
        ../Utils/FileUtils.cpp
        ../Widgets/RoundProgressWidget.cpp
        ../Utils/StringUtils.h
        ../Utils/FileUtils.h
        ../Widgets/RoundProgressWidget.h
    )
    target_link_libraries(floorplanning_bin_v2 PUBLIC floorplanningui_v2 Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Xml)

    target_compile_definitions(floorplanning_bin_v2 PRIVATE FP_UI_MARGIN=0)
endif()
