cmake_minimum_required(VERSION 3.15)

project(unittest LANGUAGES CXX)

enable_testing()
include(GoogleTest)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_definitions(-DGTEST_LANGUAGE_CXX20)

find_package(Qt${QT_VERSION_MAJOR} COMPONENTS Test REQUIRED)

if(MSVC)
  # Microsoft reports the value of __cplusplus wrong and gmock/gtest pulls in the
  # string_view implementation based on it's value. Microsoft's solution is to
  # provide additional flags to make the value correct. More info can be found here -
  #
  #   https://docs.microsoft.com/en-us/cpp/build/reference/zc-cplusplus?view=msvc-160
  #   https://devblogs.microsoft.com/cppblog/msvc-now-correctly-reports-__cplusplus/
  target_compile_options(gmock PRIVATE /Zc:__cplusplus)
  target_compile_options(gmock_main PRIVATE /Zc:__cplusplus)
  target_compile_options(gtest PRIVATE /Zc:__cplusplus)
  target_compile_options(gtest_main PRIVATE /Zc:__cplusplus)
endif()

set (CPP_LIST
    Tcl/TclInterpreter_test.cpp
    Command/Command_test.cpp
    Utils/StringUtils_test.cpp
    NewProject/ProjectManager_test.cpp
    PinAssignment/BufferedComboBox_test.cpp
#    PinAssignment/PinAssignmentCreator_test.cpp // TODO @volodymyrk RG-181
#    PinAssignment/PinsBaseModel_test.cpp // TODO @volodymyrk RG-181
    PinAssignment/PortsLoader_test.cpp
    PinAssignment/PcfObserver_test.cpp
    PinAssignment/PortsView_test.cpp
#    PinAssignment/PackagePinsLoader_test.cpp // TODO @volodymyrk RG-181
    PinAssignment/QLPackagePinsLoader_test.cpp
    Settings/Settings_test.cpp
    IPGenerator/IPGenerator_test.cpp
    IPGenerator/IPDialogBox_gui_test.cpp
    FloorPlanning/FloorPlanning_test.cpp
    FloorPlanning/v2/FloorPlanning_test.cpp
    NewProject/source_grid_test.cpp
    Utils/sequential_map_test.cpp
    Utils/QtUtils_test.cpp
    PinAssignment/TestLoader.cpp
    PinAssignment/TestPortsLoader.cpp
    Compiler/CompilerDefines_test.cpp
    Compiler/QLDeviceManager_test.cpp
    Compiler/QLDeviceLayoutInfo_test.cpp
    Compiler/QLDevicePath_test.cpp
    Compiler/BlifParser_test.cpp
    Compiler/PackLayout_test.cpp
    Compiler/QLMetricsManager_test.cpp
    Compiler/EngineStatusRefresh_test.cpp
    Compiler/NoIncremental_test.cpp
    Compiler/CommandWrapper_test.cpp
    Compiler/TaskCompilationStateManager_test.cpp
    Compiler/TaskManager_test.cpp
    Compiler/FlowEngineClient_test.cpp
    Compiler/EngineBackend_test.cpp
    Compiler/PrivateTempDir_test.cpp
    Compiler/DumpOptions_test.cpp
    Compiler/DumpOptionsGuard_test.cpp
    Compiler/EncryptedCopy_test.cpp
    Compiler/ClockBinding_test.cpp
    Compiler/QtPlatformPlugin_test.cpp
    Compiler/VprRenderer_test.cpp
    Compiler/DspChainLength_test.cpp
    Compiler/VerificLibraryFile_test.cpp
    Main/EventLoopProbe_test.cpp
    Main/ReportView_gui_test.cpp
    ProjectFile/ProjectFileLoader_test.cpp
    PinAssignment/PortsModel_test.cpp
    PinAssignment/PinAssignmentBaseView_test.cpp
    Simulation/Simulation_test.cpp
    GuiTestFramework/GuiTestHub_test.cpp
    GuiTestFramework/GuiTestRunner_test.cpp
    GuiTestFramework/GuiRecorder_test.cpp
    GuiTestFramework/GuiScreenshot_test.cpp

)

if (USE_IPA)
  set(CPP_LIST ${CPP_LIST}
    InteractivePathAnalysis/ZlibUtils_test.cpp
    InteractivePathAnalysis/ConvertUtils_test.cpp
    InteractivePathAnalysis/TelegramParser_test.cpp
    InteractivePathAnalysis/TelegramBuffer_test.cpp
    InteractivePathAnalysis/NCriticalPathModel_test.cpp
    InteractivePathAnalysis/NCriticalPathView_test.cpp
    InteractivePathAnalysis/VprProcess_test.cpp
  )
endif()

set (H_LIST
    PinAssignment/TestLoader.h
    PinAssignment/TestPortsLoader.h
)

add_executable(unittest unittest_main.cpp ${CPP_LIST} ${H_LIST} resources.qrc)

include_directories(${PROJECT_SOURCE_DIR}/../../src ${PROJECT_SOURCE_DIR}/.. ${CMAKE_CURRENT_BINARY_DIR}/../../include/)

target_link_libraries(unittest PRIVATE
  gtest
  gmock
  gtest_main
  pinassignment
  floorplanning
  floorplanningui_v2
  newproject
  foedag
  foedagcore
  Qt6::Test)

# Fixture manifests are read from the source tree as real files on disk, so
# the tests exercise the same parsing path the catalog walk uses.
target_compile_definitions(unittest PRIVATE
  FOEDAG_TEST_DATA_DIR="${PROJECT_SOURCE_DIR}/../../tests")

add_test(NAME unittest COMMAND unittest)
