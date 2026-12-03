/*
Copyright 2021 The Foedag team

GPL License

Copyright (c) 2021 The Open-Source FPGA Foundation

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

// clang-format off

#if defined(_MSC_VER)
#include <direct.h>
#include <process.h>
#else
#include <sys/param.h>
#include <unistd.h>
#endif

#include <string.h>
#include <sys/stat.h>
extern "C" {
#include <tcl.h>
}

#include <QApplication>
#include <QDir>
#include <QGuiApplication>
#include <QLabel>
#include <QStyleFactory>
#include <QThreadPool>
//#include <QQmlApplicationEngine>
//#include <QQmlContext>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "Command/CommandStack.h"
#include "CommandLine.h"
#include "Console/StreamBuffer.h"
#include "Console/TclWorker.h"
#include "EventLoopProbe.h"
#include "FoedagStyle.h"
#include "GuiTestFramework/GuiRecorder.h"
#include "GuiTestFramework/GuiTestHub.h"
#include "GuiTestFramework/GuiTestMode.h"
#include "Main/Foedag.h"
#include "Main/ToolContext.h"
#include "MainWindow/Session.h"
#include "MainWindow/main_window.h"
#include "NewProject/ProjectManager/DesignFileWatcher.h"
#include "NewProject/ProjectManager/config.h"
#include "ProjNavigator/tcl_command_integration.h"
#include "ProjectFile/ProjectFileLoader.h"
#include "Tcl/TclInterpreter.h"
#include "Utils/FileUtils.h"
#include "Utils/PathUtils.h"
#include "qttclnotifier.hpp"

#if (defined(__MINGW32__))
#include <windows.h>  // for FreeConsole()
#endif

// On Windows + Qt6, Qt propagates -DUNICODE via INTERFACE_COMPILE_DEFINITIONS,
// which makes tcl.h alias Tcl_MainEx -> Tcl_MainExW (wchar_t**). Pull in the
// Win32 headers needed to convert the command line to wide chars.
#if defined(_WIN32) && (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
#include <windows.h>
#include <shellapi.h>  // for CommandLineToArgvW
#endif

FOEDAG::Session* GlobalSession;

inline void initializeResources() { 
  Q_INIT_RESOURCE(floorplanning_resource); 
}

using namespace FOEDAG;

FOEDAG::GUI_TYPE Foedag::getGuiType(const bool& withQt, const bool& withQml) {
  if (!withQt) return FOEDAG::GUI_TYPE::GT_NONE;
  if (withQml)
    return FOEDAG::GUI_TYPE::GT_QML;
  else
    return FOEDAG::GUI_TYPE::GT_WIDGET;
}

void loadTclInitFile(CommandStack* commandStack, TclInterpreter* interpreter,
                     const std::string& initFilePrefix) {
  if (!commandStack) return;

  // Get the home and the local paths
  // std c++ doesn't have a concept of a home dir so we use QDir instead
  std::filesystem::path homeDir =
      std::filesystem::path(QDir::homePath().toStdString());
  std::filesystem::path localDir =
      std::filesystem::path(QDir::currentPath().toStdString());
  std::vector<std::filesystem::path> searchPaths{homeDir, localDir};

  // Search for and load/source each file match in searchPaths
  std::string fileName = initFilePrefix + "_init.tcl";

  // Sourced first and unrecorded, so home/cwd init files can override it
  std::filesystem::path installInit =
      PathUtils::instance().installDir() / "share" / "aurora" / fileName;
  std::error_code ec;
  const bool hasInstallInit =
      interpreter && std::filesystem::is_regular_file(installInit, ec);
  std::filesystem::path installCanon;
  if (hasInstallInit) {
    installCanon = std::filesystem::weakly_canonical(installInit, ec);
    interpreter->evalCmd("source {" + installInit.string() + "}");
  }

  for (auto path : FileUtils::FindFileInDirs(fileName, searchPaths, true)) {
    // Already sourced above when home or cwd is the install share dir
    if (hasInstallInit &&
        std::filesystem::weakly_canonical(path, ec) == installCanon)
      continue;
    std::string cmd = "source " + path.string();
    commandStack->push_and_exec(new Command(cmd));
  }
}

Foedag::Foedag(FOEDAG::CommandLine* cmdLine, MainWindowBuilder* mainWinBuilder,
               RegisterTclFunc* registerTclFunc, Compiler* compiler,
               Settings* settings, ToolContext* context)
    : m_cmdLine(cmdLine),
      m_mainWinBuilder(mainWinBuilder),
      m_registerTclFunc(registerTclFunc),
      m_compiler(compiler),
      m_settings(settings),
      m_context(context) {
  if (context == nullptr)
    m_context = new ToolContext("Aurora", "QuickLogic", "aurora");
  if (m_context->BinaryPath().empty()) {
    m_context->BinaryPath(PathUtils::instance().exeDir());
    std::filesystem::path installDir = PathUtils::instance().installDir();
    
    // for generic usage (not specific to device-data) use the DataPath()
    // API which will always be 'install_dir_path'/device_data/
    // this is used as reference to derive other installation paths.
    // for device-data specific usage, use the QLDeviceManager::getInstance()->deviceDataRootDirPath()
    // API instead.

    // removing this, because there are other stuff, such as scripts/ and files
    // which are indirectly derived from the DataPath() API value, and these
    // will break if the DataPath() is set to some path outside the Aurora installation!!
    // this needs to be fixed in the future, but for now, we will leave it alone.
    // [1] prefer to take the datapath from environment variable, if set:
    // if (m_context->DataPath().empty()) {
    //   const char* const path_device_data = std::getenv("AURORA2_DEVICE_DATA_DIR");  // this is from setup.sh
    //   if (path_device_data != nullptr) {
    //     std::filesystem::path dataDir = std::string(path_device_data);
    //     if(FileUtils::FileExists(dataDir)) {
    //       m_context->DataPath(dataDir);
    //     }
    //   }
    // }

    // [2] check convention, if we have device_data dir in the installation directory:
    if (m_context->DataPath().empty()) {
      std::filesystem::path dataDir = installDir /
                                      std::string("device_data");
      if(FileUtils::FileExists(dataDir)) {
        m_context->DataPath(dataDir);
      }
    }

    // [3] check convention, if we have share/PROGRAM_NAME dir in the installation directory:
    if (m_context->DataPath().empty()) {
      std::filesystem::path dataDir = installDir /
                                  std::string("share") /
                                  m_context->ExecutableName();
      if(FileUtils::FileExists(dataDir)) {
        m_context->DataPath(dataDir);
      }
    }
  }
}

Foedag::~Foedag() { delete m_tclChannelHandler; }

bool Foedag::initGui() {
  initializeResources();
  // close the console on Windows, we don't need it
#if (defined(__MINGW32__))
  FreeConsole();  // Closes the console window, but it still shows for a small instant.
#endif
  // Gui mode with Qt Widgets
  int argc = m_cmdLine->Argc();
  // Must run before the QApplication exists, to set its platform.
  FOEDAG::GuiTestMode::prepareEnvironment(!m_cmdLine->GuiTestScript().empty());
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
  // Heap-allocate so the destructor can be called via std::atexit (registered
  // in aboutToQuit below). Tcl_MainEx calls C exit() which bypasses stack
  // unwinding, so a stack-local QApplication would never be destroyed.
  new QApplication(argc, m_cmdLine->Argv());
#else
  QApplication app(argc, m_cmdLine->Argv());
#endif
  // Replay renders with Fusion, the same on every platform (REQ-014).
  QApplication::setStyle(new FoedagStyle(
      FOEDAG::GuiTestMode::isActive() ? QStyleFactory::create("Fusion")
                                      : QApplication::style()));
  FOEDAG::GuiTestMode::applyToApplication();
  FOEDAG::EventLoopProbe::fromEnvironment(qApp);
  FOEDAG::TclInterpreter* interpreter =
      new FOEDAG::TclInterpreter(m_cmdLine->Argv()[0]);
  Config::Instance()->dataPath(m_context->DataPath());
  FOEDAG::CommandStack* commands =
      new FOEDAG::CommandStack(interpreter, m_context->ExecutableName());

  loadTclInitFile(commands, interpreter, m_context->ExecutableName());

  QWidget* mainWin = nullptr;

  // Before the main window, so objects it creates are bridged and recorded.
  const bool replay = !m_cmdLine->GuiTestScript().empty();
  const bool record = !m_cmdLine->GuiRecordFile().empty();
  if (replay || record) {
    FOEDAG::GuiTestHub::instance()->enable();
    // Qt's own file dialog, so file choices are visible to the recorder and
    // to the gui_* commands (REQ-027).
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
  }
  if (record) {
    QString error;
    if (!FOEDAG::GuiRecorder::instance()->start(
            QString::fromStdString(m_cmdLine->GuiRecordFile()), &error)) {
      std::cerr << "ERROR: " << error.toStdString() << std::endl;
      return false;
    }
  }

  GlobalSession = new FOEDAG::Session(nullptr, interpreter, commands, m_cmdLine,
                                      m_context, m_compiler, m_settings);
  DesignFileWatcher::Instance()->init();
  GlobalSession->setGuiType(GUI_TYPE::GT_WIDGET);
  if (m_mainWinBuilder) {
    mainWin = m_mainWinBuilder(GlobalSession);
    GlobalSession->MainWindow(mainWin);
  }

  registerBasicGuiCommands(GlobalSession);
  if (m_registerTclFunc) {
    m_registerTclFunc(GlobalSession->MainWindow(), GlobalSession);
  }

  QtTclNotify::QtTclNotifier::setup();  // Registers notifier with Tcl

  // Tell Tcl to run Qt as the main event loop once the interpreter is
  // initialized
  Tcl_SetMainLoop([]() { QApplication::exec(); });

  // --replay <script> Gui replay, register test
  if (!GlobalSession->CmdLine()->GuiTestScript().empty()) {
    const std::string error =
        interpreter->evalGuiTestFile(GlobalSession->CmdLine()->GuiTestScript());
    // Otherwise nothing runs the script and the run waits for its timeout.
    if (error.rfind("Tcl Error: ", 0) == 0) {
      std::cerr << error << std::endl;
      std::exit(1);
    }
  }

  // Tcl_AppInit
  auto tcl_init = [](Tcl_Interp* interp) -> int {
    // --script <script>
    // Moved to after the GUI and console are created

    // --cmd \"tcl cmd\"
    if (!GlobalSession->CmdLine()->TclCmd().empty()) {
      int res =
          Tcl_EvalEx(interp, GlobalSession->CmdLine()->TclCmd().c_str(), -1, 0);
      if (res != TCL_OK) {
        std::cout << std::string(Tcl_GetStringResult(interp)) << std::endl;
      }
    }
    // --replay <script> Gui replay, invoke test
    if (!GlobalSession->CmdLine()->GuiTestScript().empty()) {
      std::string proc = "call_test";
      Tcl_EvalEx(interp, proc.c_str(), -1, 0);
    } else {
      Tcl_EvalEx(interp, "gui_start", -1, 0);
    }
    return 0;
  };

  // exit tcl after last window is closed
  QObject::connect(qApp, &QApplication::lastWindowClosed, [interpreter]() {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    // NOTE: waitForDone() here is intentionally duplicated from the aboutToQuit
    // handler below. Tcl_EvalEx("exit") calls Tcl_Exit() -> C exit() directly,
    // which bypasses exec() returning and therefore bypasses aboutToQuit
    // entirely. Without this, the Qt6 "QThreadStorage: entry N destroyed before
    // end of thread" warning fires on the window-close exit path.
    QThreadPool::globalInstance()->setExpiryTimeout(0);
    QThreadPool::globalInstance()->waitForDone();
#endif
    Tcl_EvalEx(interpreter->getInterp(), "exit", -1, 0);
  });

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
  // aboutToQuit is the last Qt signal fired before exec() returns. We use it
  // to register two cleanup actions that must complete before C exit() runs:
  //
  // 1. std::atexit(delete qApp) — registered here, after all Qt statics have
  //    been initialized, so C++ guarantees it runs before every one of their
  //    destructors. QApplication::~QApplication() cleans up the main thread's
  //    per-thread data, preventing the Qt6 "QThreadStorage: entry N destroyed
  //    before end of thread" warning that fires when QThreadStorage statics
  //    destruct while the main thread's slot data is still registered.
  //    (Tcl_MainEx calls C exit() after exec() returns, bypassing stack
  //    unwinding, so this destructor would never run without atexit.)
  //
  // 2. waitForDone() — joins global thread-pool threads before exit() triggers
  //    static destructors, preventing the same warning from worker threads.
  QObject::connect(qApp, &QCoreApplication::aboutToQuit, []() {
    std::atexit([]() { delete qApp; });
    QThreadPool::globalInstance()->setExpiryTimeout(0);
    QThreadPool::globalInstance()->waitForDone();
  });
#endif

  // Start Loop
#if defined(_WIN32) && (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
  // tcl.h aliases Tcl_MainEx to Tcl_MainExW (wchar_t**) under -DUNICODE
  // (propagated by Qt6 on Windows). Get a wide-char argv from Win32 directly.
  int wargc = 0;
  LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
  Tcl_MainExW(wargc, wargv, tcl_init, interpreter->getInterp());
  LocalFree(wargv);
#else
  Tcl_MainEx(argc, m_cmdLine->Argv(), tcl_init, interpreter->getInterp());
#endif

  delete GlobalSession;
  return 0;
}

bool Foedag::initQmlGui() {
  // close the console on Windows, we don't need it
#if (defined(__MINGW32__))
  FreeConsole();  // Closes the console window, but it still shows for a small instant.
#endif
  // Gui mode with QML
  /*
  int argc = m_cmdLine->Argc();
  QApplication app(argc, m_cmdLine->Argv());
  QApplication::setStyle(new FoedagStyle(app.style()));
  FOEDAG::TclInterpreter* interpreter =
      new FOEDAG::TclInterpreter(m_cmdLine->Argv()[0]);
  FOEDAG::CommandStack* commands =
      new FOEDAG::CommandStack(interpreter, m_context->ExecutableName());

  MainWindowModel* windowModel = new MainWindowModel(interpreter);

  QQmlApplicationEngine engine;
  engine.addImportPath(QStringLiteral("qrc:/"));
  const QUrl url(QStringLiteral("qrc:/mainWindow.qml"));
  QObject::connect(
      &engine, &QQmlApplicationEngine::objectCreated, &app,
      [url](QObject* obj, const QUrl& objUrl) {
        if (!obj && url == objUrl) QCoreApplication::exit(-1);
      },
      Qt::QueuedConnection);

  engine.rootContext()->setContextProperty(QStringLiteral("windowModel"),
                                           windowModel);

  engine.load(url);

  GlobalSession = new FOEDAG::Session(nullptr, interpreter, commands, m_cmdLine,
                                      m_context, m_compiler, m_settings);
  GlobalSession->setGuiType(GUI_TYPE::GT_QML);
  GlobalSession->setWindowModel(windowModel);

  registerBasicGuiCommands(GlobalSession);
  if (m_registerTclFunc) {
    m_registerTclFunc(GlobalSession->MainWindow(), GlobalSession);
  }

  QtTclNotify::QtTclNotifier::setup();  // Registers notifier with Tcl

  // Tell Tcl to run Qt as the main event loop once the interpreter is
  // initialized
  Tcl_SetMainLoop([]() { QApplication::exec(); });

  // --replay <script> Gui replay, register test
  if (!GlobalSession->CmdLine()->GuiTestScript().empty()) {
    const std::string error =
        interpreter->evalGuiTestFile(GlobalSession->CmdLine()->GuiTestScript());
    // Otherwise nothing runs the script and the run waits for its timeout.
    if (error.rfind("Tcl Error: ", 0) == 0) {
      std::cerr << error << std::endl;
      std::exit(1);
    }
  }

  // Tcl_AppInit
  auto tcl_init = [](Tcl_Interp* interp) -> int {
    // --script <script>
    if (!GlobalSession->CmdLine()->Script().empty()) {
      int res =
          Tcl_EvalFile(interp, GlobalSession->CmdLine()->Script().c_str());
      if (res != TCL_OK) {
        std::cout << std::string(Tcl_GetStringResult(interp)) << std::endl;
      }
    }
    // --cmd \"tcl cmd\"
    if (!GlobalSession->CmdLine()->TclCmd().empty()) {
      int res =
          Tcl_EvalEx(interp, GlobalSession->CmdLine()->TclCmd().c_str(), -1, 0);
      if (res != TCL_OK) {
        std::cout << std::string(Tcl_GetStringResult(interp)) << std::endl;
      }
    }
    // --replay <script> Gui replay, invoke test
    if (!GlobalSession->CmdLine()->GuiTestScript().empty()) {
      std::string proc = "call_test";
      Tcl_EvalEx(interp, proc.c_str(), -1, 0);
    }
    return 0;
  };

  // Start Loop
  char** argv = new char*[1];
  argv[0] = strdup(m_cmdLine->Argv()[0]);
  Tcl_MainEx(argc, argv, tcl_init, interpreter->getInterp());

  delete GlobalSession;
  */
  return 0;
}

bool Foedag::init(GUI_TYPE guiType) {
  if (m_cmdLine->PrintHelp()) {
    m_compiler->Help(&std::cout);
    return false;
  }
  if (m_cmdLine->PrintVersion()) {
    m_compiler->Version(&std::cout);
    return false;
  }
  bool result;
  switch (guiType) {
    case GUI_TYPE::GT_NONE:
      result = initBatch();
      break;
    case GUI_TYPE::GT_WIDGET:
      result = initGui();
      break;
    case GUI_TYPE::GT_QML:
      result = initQmlGui();
      break;
    default:
      break;
  }
  return result;
}

bool Foedag::initBatch() {
  // Batch mode
  FOEDAG::TclInterpreter* interpreter =
      new FOEDAG::TclInterpreter(m_cmdLine->Argv()[0]);
  const bool mute{m_cmdLine->Mute() && !m_cmdLine->Script().empty()};
  Config::Instance()->dataPath(m_context->DataPath());
  FOEDAG::CommandStack* commands =
      new FOEDAG::CommandStack(interpreter, m_context->ExecutableName(), mute);
  GlobalSession =
      new FOEDAG::Session(m_mainWin, interpreter, commands, m_cmdLine,
                          m_context, m_compiler, m_settings);

  loadTclInitFile(commands, interpreter, m_context->ExecutableName());

  GlobalSession->setGuiType(GUI_TYPE::GT_NONE);
  m_compiler->setGuiTclSync(
      new TclCommandIntegration{new ProjectManager, nullptr});

  m_projectFileLoader.reset(new ProjectFileLoader{Project::Instance()});
  m_projectFileLoader->registerComponent(
      new ProjectManagerComponent{m_compiler->ProjManager()},
      ComponentId::ProjectManager);
  auto taskM = new TaskManager(m_compiler);
  m_compiler->setTaskManager(taskM);
  m_projectFileLoader->registerComponent(new TaskManagerComponent{taskM},
                                         ComponentId::TaskManager);
  m_projectFileLoader->registerComponent(new CompilerComponent{m_compiler},
                                         ComponentId::Compiler);
  GlobalSession->ProjectFileLoader(m_projectFileLoader);

  if (mute) {
    std::cout.rdbuf(nullptr);
  } else {
    auto logger =
        new FileLoggerBuffer{commands->OutLogger(), std::cout.rdbuf()};
    std::cout.rdbuf(logger);
    std::cerr.rdbuf(logger);
    m_tclChannelHandler = new FOEDAG::TclWorker(interpreter->getInterp(),
                                                std::cout, &std::cerr, true);
  }

  registerBasicBatchCommands(GlobalSession);
  if (m_registerTclFunc) {
    m_registerTclFunc(nullptr, GlobalSession);
  }
  // Tcl_AppInit
  auto tcl_init = [](Tcl_Interp* interp) -> int {
    // --script <script>
    if (!GlobalSession->CmdLine()->Script().empty()) {
      int res =
          Tcl_EvalFile(interp, GlobalSession->CmdLine()->Script().c_str());
      if (res != TCL_OK) {
        GlobalSession->ReturnStatus(res);
        Tcl_EvalEx(interp, "puts $errorInfo", -1, 0);
      }
      GlobalSession->ProjectFileLoader()->Save();
      exit(GlobalSession->ReturnStatus());
    }
    // --cmd \"tcl cmd\"
    if (!GlobalSession->CmdLine()->TclCmd().empty()) {
      int res =
          Tcl_EvalEx(interp, GlobalSession->CmdLine()->TclCmd().c_str(), -1, 0);
      if (res != TCL_OK) {
        GlobalSession->ReturnStatus(res);
        Tcl_EvalEx(interp, "puts $errorInfo", -1, 0);
      }
      exit(GlobalSession->ReturnStatus());
    }
    // --replay <script> Gui replay, invoke test
    if (!GlobalSession->CmdLine()->GuiTestScript().empty()) {
      std::string proc = "call_test";
      Tcl_EvalEx(interp, proc.c_str(), -1, 0);
    }
    return 0;
  };

  // Start Loop
#if defined(_WIN32) && (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
  // tcl.h aliases Tcl_MainEx to Tcl_MainExW (wchar_t**) under -DUNICODE.
  int wargc = 0;
  LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
  // Pass argc=1 so Tcl scripts only see the program name (mirrors char path).
  Tcl_MainExW(1, wargv, tcl_init, interpreter->getInterp());
  LocalFree(wargv);
#else
  char** argv = new char*[1];
  argv[0] = strdup(m_cmdLine->Argv()[0]);
  Tcl_MainEx(1, argv, tcl_init, interpreter->getInterp());
#endif
  int returnStatus = GlobalSession->ReturnStatus();
  delete GlobalSession;
  return returnStatus;
}

// clang-format on
