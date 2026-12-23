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
#include "main_window.h"

#include <QApplication>
#include <QTextStream>
#include <QTimer>
#include <QtWidgets>
#include <fstream>
#include <sstream>

#include "Compiler/Compiler.h"
#include "Compiler/CompilerOpenFPGA_ql.h"
#include "Compiler/CompilerDefines.h"
#include "Compiler/Constraints.h"
#include "Compiler/QLDeviceLayoutInfo.h"
#include "Compiler/TaskManager.h"
#include "Compiler/TaskModel.h"
#include "Console/DummyParser.h"
#include "Console/StreamBuffer.h"
#include "Console/TclConsole.h"
#include "Console/TclConsoleBuilder.h"
#include "Console/TclConsoleWidget.h"
#include "Console/TclErrorParser.h"
#include "DesignRuns/runs_form.h"
#include "IpConfigurator/IpCatalogTree.h"
#include "IpConfigurator/IpConfigWidget.h"
#include "IpConfigurator/IpConfigurator.h"
#include "IpConfigurator/IpConfiguratorCreator.h"
#include "Main/CompilerNotifier.h"
#include "Main/DialogProvider.h"
#include "Main/Foedag.h"
#include "Main/ProjectFile/ProjectFileLoader.h"
#include "Main/licenseviewer.h"
#include "MainWindow/DockWidget.h"
#include "IpConfigurator/IPDialogBox.h"
#include "IpConfigurator/IpCatalogTree.h"
#include "IpConfigurator/IpConfigWidget.h"
#include "IpConfigurator/IpConfigurator.h"
#include "IpConfigurator/IpConfiguratorCreator.h"
#include "MainWindow/Session.h"
#include "MainWindow/WelcomePageWidget.h"
#include "MessagesTabWidget.h"
#include "NewFile/new_file.h"
#include "NewProject/Main/registerNewProjectCommands.h"
#include "NewProject/ProjectManager/DesignFileWatcher.h"
#include "NewProject/ProjectManager/TaskStatusWatcher.h"
#include "NewProject/new_project_dialog.h"
#include "PathEdit.h"
#include "PinAssignment/PinAssignmentCreator.h"
#include "PinAssignment/QLPortsLoader.h"
#include "ProjNavigator/PropertyWidget.h"
#include "ProjNavigator/sources_form.h"
#include "ProjNavigator/tcl_command_integration.h"
#include "ReportsTreeWidget.h"
#include "Tasks.h"
#include "TextEditor/text_editor.h"
#include "TextEditor/text_editor_form.h"
#include "Utils/FileUtils.h"
#include "Utils/QtUtils.h"
#include "Utils/StringUtils.h"
#include "WidgetFactory.h"
#include "foedag_version.h"
#include "Compiler/QLSettingsManager.h"
#include <QDateTime>

#include "GuiTestFramework/GuiTestMode.h"
#include "FloorPlanning/FloorPlanningWidget.h"
#include "FloorPlanning/SynthResourceExtractor.h"
#include "FloorPlanning/v2/AtomSets.h"
#include "FloorPlanning/v2/FloorPlanningWidget.h"
#include "FloorPlanning/v2/FloorplanningPaths.h"
#include "FloorPlanning/v2/RtlInstanceModel.h"
#include "FloorPlanning/v2/Partition.h"
#include "FloorPlanning/v2/QdcSerializer.h"
#include "nlohmann_json/json.hpp"

using namespace FOEDAG;
extern const char* foedag_version_number;
extern const char* foedag_build_date;
extern const char* foedag_git_hash;
extern const char* foedag_build_type;

static constexpr const char* LICENSES_DIR{"licenses"};

namespace {
const QString RECENT_PROJECT_KEY{"recent/proj%1"};
const QString SHOW_WELCOMEPAGE_KEY{"showWelcomePage"};
const QString SHOW_STOP_COMPILATION_MESSAGE_KEY{"showStopCompilationMessage"};
const QString BITSTREAM_ENABLE_KEY{"bitstreamEnable"};
constexpr uint RECENT_PROJECT_COUNT{10};
constexpr uint RECENT_PROJECT_COUNT_WP{5};
constexpr const char* WELCOME_PAGE_MENU_PROP{"showOnWelcomePage"};
constexpr const char* DEFAULT_PROJECT_PATH{"defaultProjectPath"};
constexpr const char* PIN_PLANNER_PIN_NAME{"pinPlannerPinName"};

namespace {

QWidget* createGroup(const std::vector<std::pair<QWidget*, int>> widgets, Qt::Orientation orientation)
{
  QWidget* container = new QWidget;
  QBoxLayout* layout = nullptr;
  if (orientation == Qt::Horizontal) {
    layout = new QHBoxLayout;
  } else {
    layout = new QVBoxLayout;
  }
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);

  container->setLayout(layout);

  int counter = 0;
  for (const auto& [widget, stretch]: widgets) {
    layout->addWidget(widget);
    layout->setStretch(counter, stretch);
    counter++;
  }

  if (orientation == Qt::Horizontal) {
    layout->addSpacerItem(new QSpacerItem{0, 0, QSizePolicy::Expanding, QSizePolicy::Minimum});
  } else {
    layout->addSpacerItem(new QSpacerItem{0, 0, QSizePolicy::Minimum, QSizePolicy::Expanding});
  }

  return container;
}

} // namespace

void centerWidget(QWidget& widget) {
  auto screenGeometry = qApp->primaryScreen()->availableGeometry();

  // Take 2/3 part of the screen.
  auto mainWindowSize =
      QSize(screenGeometry.width() * 2 / 3, screenGeometry.height() * 2 / 3);
  // Center main window on the screen. It will get this geometry after switching
  // from maximized mode.
  widget.setGeometry(QStyle::alignedRect(Qt::LeftToRight, Qt::AlignCenter,
                                         mainWindowSize, screenGeometry));
}
}  // namespace

MainWindow::MainWindow(Session* session)
    : m_session(session), m_settings("settings", QSettings::IniFormat) {
  /* Window settings */
  m_compiler = session->GetCompiler();
  if (m_compiler) m_compiler->setTaskStartHook([this]() { checkQdcFile(); });
  m_interpreter = session->TclInterp();

  m_showWelcomePage = m_settings.value(SHOW_WELCOMEPAGE_KEY, true).toBool();
  m_askStopCompilation =
      m_settings.value(SHOW_STOP_COMPILATION_MESSAGE_KEY, true).toBool();

  
  std::filesystem::path windowIconPath = GlobalSession->Context()->BinaryPath() / ".." / "share" / "aurora" / "etc" / "aurora_logo.svg";
  setWindowIcon(QIcon(QString::fromStdString(windowIconPath.string())));

#if UPSTREAM_UNUSED
  centerWidget(*this);

  // Initially, main window should be maximized.
  showMaximized();
#endif
  // support multiple screens correctly.
  // show() required before windowHandle() is valid!
  show();
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
  auto *screen = QGuiApplication::screenAt(QCursor::pos());
  if (!screen) screen = QGuiApplication::primaryScreen();
  windowHandle()->setScreen(screen);
  QRect desk_rect = screen->geometry();
#else
  QDesktopWidget dw;
  // set the screen to be displayed according to the mouse cursor position right now
  windowHandle()->setScreen(QGuiApplication::screenAt(QCursor::pos()));
  // set the geometry so that we are approximately 2/3 of the screen size
  QRect desk_rect = dw.screenGeometry(dw.screenNumber(QCursor::pos()));
#endif
  setGeometry(desk_rect.width() / 6, desk_rect.height() / 6, desk_rect.width() * 2 / 3,
              desk_rect.height() * 2 / 3);
  // move ourself so that we are centered
  move(desk_rect.width() / 2 - width() / 2 + desk_rect.left(), desk_rect.height() / 2 - height() / 2 + desk_rect.top());

  setDockNestingEnabled(true);

  setTabPosition(Qt::AllDockWidgetAreas, QTabWidget::North);

  /* Create actions that can be added to menu/tool bars */
  createActions();

  /* Create menu bars */
  createMenus();

  /* Create progress bar */
  createProgressBar();

  /* Create tool bars */
  createToolBars();

  /* Create status bar */
  statusBar();

  /* Create actions for recent projects */
  createRecentMenu();

  //  /* Add dummy text editors */
  //  QTextEdit* editor1 = new QTextEdit;
  //  QTextEdit* editor2 = new QTextEdit;
  //  QTextEdit* editor3 = new QTextEdit;

  //  /* Add widgets into floorplanning */
  //  QSplitter* leftSplitter = new QSplitter(Qt::Horizontal);
  //  leftSplitter->addWidget(editor1);
  //  leftSplitter->setStretchFactor(1, 1);

  //  QDockWidget* texteditorDockWidget = new QDockWidget(tr("Text Editor"));
  //  texteditorDockWidget->setObjectName("texteditorDockWidget");
  //  texteditorDockWidget->setWidget(editor2);
  //  texteditorDockWidget->setAllowedAreas(Qt::LeftDockWidgetArea |
  //                                        Qt::RightDockWidgetArea);
  //  addDockWidget(Qt::RightDockWidgetArea, texteditorDockWidget);

  //  QSplitter* mainSplitter = new QSplitter(Qt::Vertical);
  //  mainSplitter->addWidget(leftSplitter);
  //  mainSplitter->addWidget(editor3);
  //  mainSplitter->setStretchFactor(1, 1);

  //  setCentralWidget(mainSplitter);
  statusBar()->showMessage("Ready");
  m_projectInfo = {"AURORA", foedag_version_number, foedag_git_hash,
                   "https://github.com/QuickLogic-Corp/aurora2/commit/",
                   foedag_build_type};

  connect(this, &MainWindow::projectOpened, this,
          &MainWindow::handleProjectOpened);
  connect(this, &MainWindow::openProjectRequested, this,
          &MainWindow::onOpenProjectRequested, Qt::QueuedConnection);
  connect(DesignFileWatcher::Instance(), &DesignFileWatcher::designFilesChanged,
          this, &MainWindow::onDesignFilesChanged);
  connect(DesignFileWatcher::Instance(), &DesignFileWatcher::designCreated,
          this, &MainWindow::onDesignCreated);
#ifndef UPSTREAM_PINPLANNER
  connect(DesignFileWatcher::Instance(), &DesignFileWatcher::designFileContentChanged,
          TaskStatusWatcher::Instance(), &TaskStatusWatcher::onDesignFilesChanged);
  connect(TaskStatusWatcher::Instance(), &TaskStatusWatcher::synthSucceeded, this, [this](){
    if (m_pinAssignmentCreator) {
      m_pinAssignmentCreator->forceNextPcfFileCheck();
    }
    refreshPinPlanner();
  });
#endif

  QObject::connect(QLSettingsManager::getInstance(), &QLSettingsManager::settingsChanged, this, [this](){
    m_compiler->invalidateTaskStatuses();
    rememberQdcFile();
  });
  QObject::connect(DesignFileWatcher::Instance(), &DesignFileWatcher::designFilesChanged, this, [this](){
    m_compiler->invalidateTaskStatuses();
  });
}

void MainWindow::Tcl_NewProject(int argc, const char* argv[]) {
  ProjectManager* projectManager = new ProjectManager(this);
  projectManager->Tcl_CreateProject(argc, argv);
}

void MainWindow::Info(const ProjectInfo& info) { m_projectInfo = info; }

ProjectInfo MainWindow::Info() const { return m_projectInfo; }

void MainWindow::SetWindowTitle(const QString& filename, const QString& project,
                                QString& projectInfo) {
  if (project.isEmpty())
    setWindowTitle(projectInfo);
  else if (filename.isEmpty()) {
    setWindowTitle(QString("%1 - %2").arg(project, projectInfo));
  } else {
    setWindowTitle(QString("%1 - %2 - %3").arg(filename, project, projectInfo));
  }
}

void MainWindow::CloseOpenedTabs() {
  auto tabWidget = TextEditorForm::Instance()->GetTabWidget();
  while (tabWidget->count() != 0) {
    tabWidget->tabCloseRequested(tabWidget->currentIndex());
  }
}

void MainWindow::ProgressVisible(bool visible) {
  m_progressVisible = visible;
  m_progressBar->setVisible(visible);
}

void MainWindow::closeEvent(QCloseEvent* event) {
  if (confirmExitProgram() &&
      (!m_floorPlanningWidget || m_floorPlanningWidget->confirmClose()) &&
      (!m_floorPlanningLegacyWidget || m_floorPlanningLegacyWidget->confirmClose())) {
    if (m_floorPlanningWidget) {
      // [aurora2#1725] Destroy the panel here and now rather than close()ing it. close()
      // goes through the closed() handler, which disposes of the widget with deleteLater();
      // on this path the event loop never runs again -- accepting this event closes the
      // last window, which sends Qt's lastWindowClosed straight into Tcl's "exit" -- so
      // that deferred delete is only serviced from an atexit handler, by which point Qt's
      // GUI state is half torn down and destroying a widget segfaults. Nothing here is
      // running inside the panel's own code, so deleting it outright is safe.
      fp_v2::FloorPlanningWidget* floorPlanningWidget = m_floorPlanningWidget;
      m_floorPlanningWidget = nullptr;
      delete floorPlanningWidget;
    }
    closeFloorPlanningLegacy(/*deleteNow*/true);
    forceStopCompilation();
    event->accept();
  } else {
    event->ignore();
  }
}

void MainWindow::ScriptFinished() {
  ProgressVisible(false);
  DesignFileWatcher::Instance()->updateDesignFileWatchers(m_projectManager);
  rememberQdcFile();
  saveSettings();
}

void MainWindow::newFile() {
  //  QTextStream out(stdout);
  //  out << "New file is requested\n";
  NewFile* newfile = new NewFile(this);
  newfile->StartNewFile();
}

void MainWindow::newProjectDlg() {
  if (!closeProject(/*force*/false, /*skipWelcomePage*/true)) return;
  newProjdialog->Reset();
  newProjdialog->open();
}

void MainWindow::openExampleProject() {
  auto currentDir = GlobalSession->Context()->DataPath();
  std::filesystem::path examplesPath = currentDir / "examples";
  auto fileName = QFileDialog::getOpenFileName(
      this, tr("Open Project"), QString::fromStdString(examplesPath.string()),
      "FOEDAG Project File(*.ospr)");

  if (!fileName.isEmpty()) {
    QFileInfo info(fileName);
    QString file = info.fileName();
    QString src = info.dir().path();
    QString sampleName = info.dir().dirName();
    QString dest = QDir::homePath() + QDir::separator() + sampleName;

    // Warn user if they've already copied this sample before
    if (QDir(dest).exists()) {
      auto result =
          QMessageBox::question(this, "Copying Example",
                                "Copying this example will overwrite " + dest +
                                    ". Do you want to continue?",
                                QMessageBox::Yes | QMessageBox::No);
      if (result == QMessageBox::Yes) {
        QDir(dest).removeRecursively();
      } else {
        return;
      }
    }

    if (src != dest) {
      // QT doesn't have a convenience function for recursively copying a folder
      // so we'll use std::filesystem instead
      std::filesystem::path srcPath = std::filesystem::path(src.toStdString());
      std::filesystem::path destPath =
          std::filesystem::path(dest.toStdString());
      std::filesystem::copy(srcPath, destPath,
                            std::filesystem::copy_options::recursive);
    }

    // open the newly copied example project
    openProject(dest + QDir::separator() + file, false, false);
  }
}

void MainWindow::openProjectDialog(const QString& dir) {
  QString fileName;
  fileName = QFileDialog::getOpenFileName(this, tr("Open Project"), dir,
                                          "AURORA Project File(*.ospr)");
  if (!fileName.isEmpty()) openProject(fileName, false, false);
}

bool MainWindow::closeProject(bool force, bool skipWelcomePage) {
  if (m_projectManager && m_projectManager->HasDesign()) {
    if (!force && !confirmCloseProject()) {
      return false;
    }
    if (!force && m_floorPlanningWidget && !m_floorPlanningWidget->confirmClose()) {
      return false;
    }
    if (!force && m_floorPlanningLegacyWidget && !m_floorPlanningLegacyWidget->confirmClose()) {
      return false;
    }

    TaskStatusWatcher::Instance()->reset();
    GlobalSession->CmdLine()->Clear();
    CompilerOpenFPGA_ql* compiler_ql = static_cast<CompilerOpenFPGA_ql*>(m_compiler);
    if (compiler_ql) {
      compiler_ql->CleanScripts();
    }

    forceStopCompilation();
    // The panel shows this project's floorplan; it must not survive into the next one.
    if (m_floorPlanningWidget) {
      floorPlanningAction->setChecked(false);
      floorPlanningActionTriggered();
    }
    closeFloorPlanningLegacy();
    Project::Instance()->InitProject();
    newProjdialog->Reset();
    CloseOpenedTabs();

    if (skipWelcomePage) {
      ReShowWindow({});
    } else {
      m_showWelcomePage ? showWelcomePage() : ReShowWindow({});
    }

    setStatusAndProgressText(QString{});
    if (m_taskManager) {
      m_taskManager->reset();
    }
  }
  return true;
}

void MainWindow::openFileSlot() {
  const QString file = QFileDialog::getOpenFileName(this, tr("Open file"));
  openFilePath(file);
}

void MainWindow::openFilePath(const QString& filePath)
{
  auto editor = findChild<TextEditor*>("textEditor");
  if (editor) editor->SlotOpenFile(filePath);
}

void MainWindow::newDesignCreated(const QString& design) {
  const QFileInfo path(design);
  SetWindowTitle(QString(), path.baseName(), m_projectInfo.name);
  pinAssignmentAction->setEnabled(!design.isEmpty());
  pinAssignmentAction->setChecked(false);
  ipConfiguratorAction->setEnabled(!design.isEmpty());
  ipConfiguratorAction->setChecked(false);
  saveToRecentSettings(design);
  if (sourcesForm)
    sourcesForm->ProjectSettingsActions()->setEnabled(!design.isEmpty());
//   simulationMenu->setEnabled(!design.isEmpty());
  updateTaskTable();
}

void MainWindow::startStopButtonsState() {
  const bool startEn{m_taskManager->status() != TaskStatus::InProgress &&
                     !m_console->isRunning()};
  startAction->setEnabled(startEn);
  startSimAction->setEnabled(startEn);
  // Enable Stop action when there is something to stop
  stopAction->setEnabled(isRunning());
}

DockWidget* MainWindow::PrepareTab(const QString& name, const QString& objName,
                                    QWidget* widget, QDockWidget* tabToAdd,
                                    Qt::DockWidgetArea area) {
  DockWidget* dock = new DockWidget(name, this);
  dock->setObjectName(objName);
  dock->setWidget(widget);
  addDockWidget(area, dock);
  if (tabToAdd != nullptr) {
    tabifyDockWidget(tabToAdd, dock);
  }
  return dock;
}

#ifdef UPSTREAM_PINPLANNER
void MainWindow::addPinPlannerRefreshButton(QDockWidget* dock) {
  auto btn = new QPushButton{dock};
  btn->setObjectName("refreshButton");
  connect(btn, &QPushButton::clicked, this, &MainWindow::refreshPinPlanner);
  btn->setSizePolicy(QSizePolicy{QSizePolicy::Maximum, QSizePolicy::Maximum});
  btn->setText("Refresh");

  QWidget* w = new QWidget;
  auto layout = new QHBoxLayout;
  layout->addWidget(new QLabel{dock->windowTitle()});

  auto saveButton = new QPushButton;
  saveButton->setObjectName("savePcfButton");
  connect(saveButton, &QPushButton::clicked, this,
          &MainWindow::saveActionTriggered);
  saveButton->setSizePolicy(
      QSizePolicy{QSizePolicy::Maximum, QSizePolicy::Maximum});
  saveButton->setIcon(QIcon{":/images/save-action.png"});
  saveButton->setToolTip("Save to *.pcf file");

  layout->addWidget(saveButton);
  layout->addWidget(btn);
  layout->addSpacerItem(
      new QSpacerItem{10, 10, QSizePolicy::Expanding, QSizePolicy::Expanding});
  layout->setContentsMargins(9, 9, 9, 0);
  w->setLayout(layout);
  dock->setTitleBarWidget(w);

  btn->hide();
}
#else
QWidget* MainWindow::createPinPlannerToolBar(PinAssignmentCreator* creator) const {
  QWidget* w = new QWidget;
  auto layout = new QVBoxLayout;
  layout->setContentsMargins(1, 1, 0, 1);
  layout->setSpacing(1);
  w->setLayout(layout);

  auto saveButton = new QPushButton;
  connect(creator, &PinAssignmentCreator::allowSaving, saveButton, &QPushButton::setEnabled);

  saveButton->setObjectName("savePcfButton");
  connect(saveButton, &QPushButton::clicked, this,
          &MainWindow::saveActionTriggered);
  saveButton->setSizePolicy(
      QSizePolicy{QSizePolicy::Maximum, QSizePolicy::Maximum});
  saveButton->setIcon(QIcon{":/images/save-action.png"});
  saveButton->setToolTip(QString(tr("Save to %1")).arg(creator->data().pinFile));
  saveButton->setFixedSize(22, 22);

  layout->addWidget(saveButton);

  QLabel* warningIcon = new QLabel;
  warningIcon->setObjectName("pinPlannerOutdatedIcon");
  QPixmap pixmap(":/images/error.png");
  pixmap = pixmap.scaled(16, 16, Qt::KeepAspectRatio, Qt::SmoothTransformation);
  warningIcon->setPixmap(pixmap);
  warningIcon->setToolTip(tr("The port list may be outdated due to a detected change in one of the design files. To update the port list, the synthesis task must be executed."));
  warningIcon->setFixedSize(22, 22);
  warningIcon->setAlignment(Qt::AlignCenter);

  QPushButton* refreshPortsBn = new QPushButton;
  refreshPortsBn->setIcon(QIcon(":/images/update.png"));
  refreshPortsBn->setToolTip(tr("Run synthesis to refresh the port list."));
  refreshPortsBn->setFixedSize(22, 22);
  connect(refreshPortsBn, &QPushButton::clicked, w, [this](){
    if (!m_taskManager->currentTask()) {
      m_taskManager->startTask(SYNTHESIS);
    }
  });

  connect(TaskStatusWatcher::Instance(), &TaskStatusWatcher::synthSucceeded, w, [warningIcon, refreshPortsBn](){
    warningIcon->hide();
    refreshPortsBn->hide();
  });

  connect(TaskStatusWatcher::Instance(), &TaskStatusWatcher::synthResultDirty, w, [warningIcon, refreshPortsBn](){
    warningIcon->show();
    refreshPortsBn->show();
  });

  layout->addWidget(warningIcon);
  layout->addWidget(refreshPortsBn);

  layout->addSpacerItem(new QSpacerItem{0, 0, QSizePolicy::Expanding, QSizePolicy::Expanding});

  if (TaskStatusWatcher::Instance()->isSynthResultDirty()) {
    warningIcon->show();
    refreshPortsBn->show();
  } else {
    warningIcon->hide();
    refreshPortsBn->hide();
  }

  return w;
}
#endif

void MainWindow::cleanUpDockWidgets(std::vector<QDockWidget*>& dockWidgets) {
  for (const auto& dock : dockWidgets) {
    if (dock) {
      removeDockWidget(dock);
      delete dock->widget();
      delete dock;
    }
  }
  dockWidgets.clear();
}

void MainWindow::openProject(const QString& project, bool delayedOpen,
                             bool run) {
  if (delayedOpen) {
    emit openProjectRequested(project, run);
    return;
  }

  if (!closeProject(/*force*/false, /*skipWelcomePage*/true)) {
    return;
  }

  ReShowWindow(project);
  loadFile(project);
  emit projectOpened();

  // this should be first in order to keep console visible.
  // Otherwise message or repost tab become visible.
  m_dockConsole->setVisible(true);
  showMessagesTab();
  showReportsTab();

  if (run) startProject(false);
  // Queued, so it comes after the status of the IP replay that projectOpened's
  // handlers posted, and the status is always clear once a project is open.
  QMetaObject::invokeMethod(
      this, [this]() { setStatusAndProgressText(QString{}); },
      Qt::QueuedConnection);

  // attempt to restore metrics
  if (QLMetricsManager::getInstance()->isEmpty()) {
    QLMetricsManager::getInstance()->parseAll();
  }
}

bool MainWindow::isRunning() const {
  return m_taskManager->status() == TaskStatus::InProgress ||
         m_console->isRunning();
}

void MainWindow::onOpenProjectRequested(const QString& project, bool run) {
  openProject(project, false, run);
}

void MainWindow::stopCompilation() {
  bool stop{true};
  if (m_askStopCompilation) {
    QMessageBox question{QMessageBox::Question, "Stop compilation",
                         "Do you want stop compilation?",
                         QMessageBox::No | QMessageBox::Yes, this};
    auto combo = new QCheckBox("Do not show this message again");
    connect(combo, &QCheckBox::stateChanged, this, [this](int state) {
      stopCompileMessageAction->setChecked(state != Qt::Checked);
    });
    question.setCheckBox(combo);
    auto res{question.exec()};
    stop = (res == QMessageBox::Yes);
  }

  if (stop) {
    forceStopCompilation();
  }
}

void MainWindow::forceStopCompilation() {
  m_compiler->Stop();
  m_progressBar->hide();
}

void MainWindow::clearCompilationStates() {
  if (m_compiler) {
    m_compiler->clearCompilationCache();
  }
  clearCompilationStatesAction->setEnabled(false);
}

void MainWindow::showMessagesTab() {
  auto newWidget = new MessagesTabWidget(*m_taskManager);

  auto oldWidget = m_messagesDockWidget->widget();
  if (oldWidget) {
    delete oldWidget;
  } else {
    // Show messages tab for the first time compilation is finished
    m_messagesDockWidget->toggleViewAction()->setChecked(true);
  }
  // set new messages widget
  m_messagesDockWidget->setWidget(newWidget);
  if (m_messagesDockWidget->toggleViewAction()->isChecked())
    m_messagesDockWidget->show();
}

void MainWindow::showReportsTab() {
  auto newReportsWidget = new ReportsTreeWidget(m_compiler, *m_taskManager);
  // remove old config widget
  auto oldWidget = m_reportsDockWidget->widget();
  if (oldWidget) {
    delete oldWidget;
  } else {
    // Show reports tab for the first time compilation is finished
    m_reportsDockWidget->toggleViewAction()->setChecked(true);
  }
  // set new config widget
  m_reportsDockWidget->setWidget(newReportsWidget);
  if (m_reportsDockWidget->toggleViewAction()->isChecked())
    m_reportsDockWidget->show();
}

void MainWindow::fileModified(const QString& file) {
  if (m_blockRefereshEn) return;
  if (!m_pinAssignmentCreator) return;

  if (file == m_pinAssignmentCreator->data().pinFile) {
    setVisibleRefreshButtons(true);
  }
}

void MainWindow::refreshPinPlanner() {
  if (!m_pinAssignmentCreator) return;

  if (saveAction->isEnabled()) {  // changes from pin planner not saved to file
    auto answer = QMessageBox::question(
        this, "Pin planner",
        "Some changes are not saved. Do you want to continue?");
    if (answer == QMessageBox::No) return;
  }
  m_pinAssignmentCreator->refresh();
  pinPlannerSaved();
}

void MainWindow::defaultProjectPath() {
  auto defaultPath{QDir::homePath()};
  auto path = m_settings.value(DEFAULT_PROJECT_PATH, defaultPath).toString();
  PathEdit* edit = new PathEdit;
  edit->setText(path);

  QDialog dialog{this};
  dialog.setWindowTitle(defualtProjectPathAction->text());
  auto layout = new QGridLayout;
  dialog.setLayout(layout);
  auto buttons =
      new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  auto ok = buttons->button(QDialogButtonBox::Ok);
  auto cancel = buttons->button(QDialogButtonBox::Cancel);
  connect(ok, &QPushButton::clicked, &dialog, &QDialog::accept);
  connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
  layout->addWidget(edit);
  layout->addWidget(buttons, 1, 0);
  dialog.setModal(true);
  auto result = dialog.exec();
  if (result == QDialog::Accepted) {
    auto newPath = edit->text();
    if (QDir{newPath}.exists()) {
      m_settings.setValue(DEFAULT_PROJECT_PATH, newPath);
      newProjdialog->SetDefaultPath(newPath);
    }
  }
}

void MainWindow::pinPlannerPinName() {
  bool save{false};
  bool clean{false};
  if (saveAction->isEnabled()) {  // changes from pin planner not saved to file
    auto answer = QMessageBox::question(
        this, "Pin planner",
        "Some changes are not saved. Do you want to save them?",
        QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel);
    if (answer == QMessageBox::Yes) save = true;
    if (answer == QMessageBox::No) clean = true;
    if (answer == QMessageBox::Cancel) return;
  }
  QDialog dialog{this};
  dialog.setWindowTitle(pinPlannerPinNameAction->text());
  auto layout = new QGridLayout;
  dialog.setLayout(layout);
  auto buttons =
      new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  auto ok = buttons->button(QDialogButtonBox::Ok);
  auto cancel = buttons->button(QDialogButtonBox::Cancel);
  connect(ok, &QPushButton::clicked, &dialog, &QDialog::accept);
  connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);

  QLabel* label = new QLabel{"Selection type:"};
  layout->addWidget(label);

  QComboBox* combo = new QComboBox{};
  combo->addItem("Use Ball Names");
  combo->addItem("Use Ball IDs");
  if (m_settings.value(PIN_PLANNER_PIN_NAME, false).toBool())
    combo->setCurrentIndex(1);
  layout->addWidget(combo, 0, 1);
  layout->addWidget(buttons, 1, 0, 1, 2);

  dialog.setModal(true);
  auto result = dialog.exec();
  if (result == QDialog::Accepted) {
    if (save)
      if (!saveActionTriggered()) return;
    if (clean) pinPlannerSaved();
    bool useBallId = combo->currentIndex() == 1;
    m_settings.setValue(PIN_PLANNER_PIN_NAME, useBallId);
    if (m_pinAssignmentCreator) {
      m_pinAssignmentCreator->setUseBallId(useBallId);
    }
  }
}

void MainWindow::saveToRecentSettings(const QString& project) {
  if (project.isEmpty()) return;

  std::list<QString> projects;

  for (uint i = 0; i < RECENT_PROJECT_COUNT; i++) {
    auto key = RECENT_PROJECT_KEY.arg(QString::number(i));
    auto pr = m_settings.value(key).toString();
    if (pr.isEmpty()) break;
    projects.push_back(pr);
  }

  // check if exists
  auto it = std::find_if(projects.cbegin(), projects.cend(),
                         [&project](const QString& p) { return p == project; });
  if (it != projects.cend()) projects.erase(it);

  projects.push_back(project);
  while (projects.size() > RECENT_PROJECT_COUNT) projects.pop_front();

  uint projCounter = 0;
  for (const auto& pr : projects) {
    m_settings.setValue(RECENT_PROJECT_KEY.arg(QString::number(projCounter++)),
                        pr);
  }
  createRecentMenu();
}

void MainWindow::popRecentSetting() {
  std::list<QString> projects;

  for (uint i = 0; i < RECENT_PROJECT_COUNT; i++) {
    auto key = RECENT_PROJECT_KEY.arg(QString::number(i));
    auto pr = m_settings.value(key).toString();
    if (pr.isEmpty()) break;
    projects.push_back(pr);
  }

  projects.pop_back();

  uint projCounter = 0;
  for (const auto& pr : projects) {
    m_settings.setValue(RECENT_PROJECT_KEY.arg(QString::number(projCounter++)),
                        pr);
  }
  // clear last
  m_settings.setValue(RECENT_PROJECT_KEY.arg(QString::number(projCounter)),
                      QString{});
  createRecentMenu();
}

void MainWindow::onDesignFilesChanged() {
  QString msg = "Design files changed. Recompile might be needed.";
  setStatusAndProgressText(msg);
}

void MainWindow::onDesignCreated() {
  QString msg = "New Design, compile needed.";
  setStatusAndProgressText(msg);
}

#ifdef UPSTREAM_PINPLANNER
bool MainWindow::saveConstraintFile() {
  // KK: bypass saving constraint file section, as we don't use it (or pinassinment) yet.
  return false;
  // auto pinAssignment = findChild<PinAssignmentCreator*>();
  // if (!pinAssignment) return false;
  // auto constrFile = m_projectManager->getConstrPinFile();
  // if (constrFile.empty()) {
  //   newProjdialog->Reset(Mode::ProjectSettings);
  //   newProjdialog->SetPageActive(FormIndex::INDEX_ADDCONST);
  //   newProjdialog->exec();
  // }
  // constrFile = m_projectManager->getConstrPinFile();
  // if (constrFile.empty()) {
  //   QMessageBox::warning(this, "No *.pin constraint file...",
  //                        "Please create *.pin constraint file.");
  //   return false;
  // }
  // bool rewrite = false;
  // auto constraint = QString::fromStdString(constrFile);
  // QFile file{constraint};  // TODO @volodymyrk, need to fix
  //                          // issue with target constraint
  // QFile::OpenMode openFlags = QFile::ReadWrite;
  // if (file.size() != 0) {
  //   auto btns = QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel;
  //   auto msgBox = QMessageBox(
  //       QMessageBox::Question, tr("Save constraint file..."),
  //       tr("Do you want to rewrite current constraint file?"), btns, this);
  //   msgBox.button(QMessageBox::Yes)->setText("Rewrite");
  //   msgBox.button(QMessageBox::No)->setText("Append");
  //   msgBox.exec();
  //   auto answer = msgBox.buttonRole(msgBox.clickedButton());
  //   if (answer == QMessageBox::RejectRole) return false;
  //   rewrite = (answer == QMessageBox::YesRole);
  //   if (!rewrite) openFlags = QFile::ReadWrite | QIODevice::Append;
  // }
  // pinAssignment->setPinFile(constraint);
  // file.open(openFlags);
  // QString sdc{pinAssignment->generateSdc()};
  // if (rewrite)
  //   file.resize(0);  // clean content
  // else if (!sdc.isEmpty() && file.size() != 0)
  //   sdc.push_front('\n');  // make sure start with new line
  // file.write(sdc.toLatin1());
  // file.close();
  // return true;
}
#else
bool MainWindow::saveConstraintFile() {
  if (!m_pinAssignmentCreator) return false;
  const QString pcf = m_pinAssignmentCreator->generatePcf();
  FileUtils::WriteToFile(m_projectManager->getPcfFilePath().toStdString(), pcf.toStdString());
  // Reload now, so the timer does not take this write for an outside edit and
  // drop pins set after Save.
  m_pinAssignmentCreator->checkPcfFileNow();
  updateSourceTree();
  return true;
}
#endif

void MainWindow::loadFile(const QString& file) {
  if (m_projectFileLoader) {
    m_projectFileLoader->Load(file);
    if (sourcesForm) sourcesForm->InitSourcesForm();
    if (m_compiler) {
      updatePRViewButton(static_cast<int>(m_compiler->CompilerState()));
    }
    updateTaskTable();
  }
}

void MainWindow::createProgressBar() {
  m_progressWidget = new QWidget;
  m_progressBar = new QProgressBar(m_progressWidget);
  // the height seems to be 0 and Qt crashes saying height cannot be negative
  // so removed the -2, not sure what that's supposed to do!
  m_progressBar->setFixedHeight(menuBar()->sizeHint().height());
  m_progressBar->setFormat("%v/%m");
  QHBoxLayout* layout = new QHBoxLayout;
  layout->setContentsMargins(0, 0, 0, 0);
  m_progressWidgetLbl = new QLabel{};
  m_progressWidgetLbl->setFixedHeight(menuBar()->sizeHint().height());
  layout->addWidget(m_progressWidgetLbl);
  layout->addWidget(m_progressBar);
  m_progressWidget->setLayout(layout);
  menuBar()->setCornerWidget(m_progressWidget, Qt::Corner::TopRightCorner);
  m_progressBar->hide();
}

void MainWindow::createRecentMenu() {
  for (auto it{m_recentProjectsActions.begin()};
       it != m_recentProjectsActions.end(); ++it)
    delete it->first;
  m_recentProjectsActions.clear();

  for (int projCounter = RECENT_PROJECT_COUNT - 1; projCounter >= 0;
       projCounter--) {
    QString key = RECENT_PROJECT_KEY.arg(QString::number(projCounter));
    QString project = m_settings.value(key).toString();
    if (!project.isEmpty()) {
      QFileInfo info{project};
      auto projAction = new QAction(info.baseName());
      connect(projAction, &QAction::triggered, this,
              &MainWindow::recentProjectOpen);
      recentMenu->addAction(projAction);
      m_recentProjectsActions.push_back(std::make_pair(projAction, project));
    }
  }
}

void MainWindow::createMenus() {
  recentMenu = new QMenu("Recent Projects");
  recentMenu->menuAction()->setProperty(WELCOME_PAGE_MENU_PROP,
                                        WelcomePageActionVisibility::FULL);
  preferencesMenu = new QMenu{"Preferences"};
  fileMenu = menuBar()->addMenu(tr("&File"));
  fileMenu->menuAction()->setProperty(WELCOME_PAGE_MENU_PROP,
                                      WelcomePageActionVisibility::PARTIAL);
  fileMenu->addAction(newAction);
  fileMenu->addAction(openFile);
  fileMenu->addSeparator();
  fileMenu->addAction(newProjectAction);
  fileMenu->addAction(openProjectAction);
  fileMenu->addAction(openExampleAction);
  fileMenu->addAction(closeProjectAction);

  newProjectAction->setProperty(WELCOME_PAGE_MENU_PROP,
                                WelcomePageActionVisibility::FULL);
  openProjectAction->setProperty(WELCOME_PAGE_MENU_PROP,
                                 WelcomePageActionVisibility::FULL);
  openExampleAction->setProperty(WELCOME_PAGE_MENU_PROP,
                                 WelcomePageActionVisibility::FULL);

  fileMenu->addMenu(recentMenu);
  fileMenu->addSeparator();
  fileMenu->addMenu(preferencesMenu);
  fileMenu->addSeparator();
  fileMenu->addAction(exitAction);

  projectMenu = menuBar()->addMenu("Project");
//   simulationMenu = menuBar()->addMenu("Simulation");
//   simulationMenu->addAction(simRtlAction);
//   simulationMenu->addAction(simGateAction);
//   simulationMenu->addAction(simPnrAction);
//   simulationMenu->addAction(simBitstreamAction);
//   simulationMenu->setEnabled(false);

  viewMenu = menuBar()->addMenu("&View");
  // viewMenu->addAction(ipConfiguratorAction);
  // viewMenu->addAction(pinAssignmentAction);

  processMenu = menuBar()->addMenu(tr("&Processing"));
  processMenu->addAction(startAction);
//   processMenu->addAction(startSimAction);
  processMenu->addAction(stopAction);
  processMenu->addAction(clearCompilationStatesAction);

  helpMenu = menuBar()->addMenu("&Help");
  helpMenu->addAction(aboutAction);
  helpMenu->addSeparator();
  // helpMenu->addAction(documentationAction);
  // helpMenu->addAction(releaseNotesAction);
  // helpMenu->addSeparator();
  // helpMenu->addAction(licensesAction);

  preferencesMenu->addAction(defualtProjectPathAction);
  preferencesMenu->addAction(pinPlannerPinNameAction);
  preferencesMenu->addAction(showWelcomePageAction);
  preferencesMenu->addAction(stopCompileMessageAction);
  preferencesMenu->addAction(bitstreamAction);

  helpMenu->menuAction()->setProperty(WELCOME_PAGE_MENU_PROP,
                                      WelcomePageActionVisibility::FULL);
}

void MainWindow::createToolBars() {
  fileToolBar = addToolBar(tr("&File"));
  fileToolBar->addAction(newAction);

  saveToolBar = addToolBar(tr("Save"));
  saveToolBar->addAction(saveAction);
  saveToolBar->setHidden(true);

  debugToolBar = addToolBar(tr("Debug"));
  debugToolBar->addAction(startAction);
//   debugToolBar->addAction(startSimAction);
  debugToolBar->addAction(stopAction);
  debugToolBar->addAction(clearCompilationStatesAction);
}

void MainWindow::updateMenusVisibility(bool welcomePageShown) {
  updateActionsVisibility(menuBar()->actions(), welcomePageShown);

  fileToolBar->setVisible(!welcomePageShown);
  debugToolBar->setVisible(!welcomePageShown);
}

void MainWindow::updateActionsVisibility(const QList<QAction*>& actions,
                                         bool welcomePageShown) {
  for (auto menuAction : actions) {
    auto visibilityProp = menuAction->property(WELCOME_PAGE_MENU_PROP);
    if (auto actionMenu = menuAction->menu()) {
      // PARTIAL visibility indicates that some child items should be hidden
      if (visibilityProp.isValid() &&
          visibilityProp.toInt() == WelcomePageActionVisibility::PARTIAL)
        updateActionsVisibility(actionMenu->actions(), welcomePageShown);
    }

    if (welcomePageShown)
      menuAction->setVisible(
          menuAction->property(WELCOME_PAGE_MENU_PROP).isValid());
    else
      menuAction->setVisible(true);
  }
}

void MainWindow::createActions() {
  newAction = new QAction(tr("&New..."), this);
  newAction->setIcon(QIcon(":/images/icon_newfile.png"));
  newAction->setShortcut(QKeySequence::New);
  newAction->setToolTip(tr("Create a new source file"));
  connect(newAction, SIGNAL(triggered()), this, SLOT(newFile()));

  openProjectAction = new QAction(tr("Open &Project..."), this);
  openProjectAction->setObjectName("actionOpenProject");
  openProjectAction->setToolTip(tr("Open a new project"));
  connect(openProjectAction, SIGNAL(triggered()), this,
          SLOT(openProjectDialog()));

  openExampleAction = new QAction(tr("Open &Example Design..."), this);
  openExampleAction->setToolTip(tr("Open example design"));
  connect(openExampleAction, SIGNAL(triggered()), this,
          SLOT(openExampleProject()));

  closeProjectAction = new QAction(tr("&Close Project"), this);
  closeProjectAction->setToolTip(tr("Close current project"));
  connect(closeProjectAction, SIGNAL(triggered()), this, SLOT(closeProject()));

  newProjdialog = new newProjectDialog(this);
  newProjdialog->SetDefaultPath(
      m_settings.value(DEFAULT_PROJECT_PATH, QString{}).toString());
  connect(newProjdialog, SIGNAL(accepted()), this, SLOT(newDialogAccepted()));
  newProjectAction = new QAction(tr("&New Project..."), this);
  newProjectAction->setObjectName("actionNewProject");
  newProjectAction->setToolTip(tr("Create a new project"));
  connect(newProjectAction, SIGNAL(triggered()), this, SLOT(newProjectDlg()));

  openFile = new QAction(tr("&Open File..."), this);
  openFile->setToolTip(tr("Open file"));
  openFile->setIcon(QIcon(":/images/open-file.png"));
  connect(openFile, SIGNAL(triggered()), this, SLOT(openFileSlot()));

  exitAction = new QAction(tr("E&xit"), this);
  exitAction->setObjectName("actionExit");
  exitAction->setShortcut(tr("Ctrl+Q"));
  exitAction->setToolTip(tr("Exit the application"));

  startAction = new QAction(tr("Start"), this);
  startAction->setObjectName("actionStart");
  startAction->setIcon(QIcon(":/images/play.png"));
  startAction->setToolTip(tr("Start compilation tasks"));

  startSimAction = new QAction(tr("Start with Simulation"), this);
  startSimAction->setIcon(QIcon(":/images/playSim.png"));
  startSimAction->setToolTip(tr("Start compilation tasks with simulation"));

  stopAction = new QAction(tr("Stop"), this);
  stopAction->setIcon(QIcon(":/images/stop.png"));
  stopAction->setToolTip(tr("Stop compilation tasks"));
  stopAction->setEnabled(false);

  clearCompilationStatesAction = new QAction(tr("Clear compilation states"), this);
  clearCompilationStatesAction->setIcon(QIcon(":/images/erase_colored.png"));
  clearCompilationStatesAction->setToolTip(tr("Clear compilation states"));
  clearCompilationStatesAction->setEnabled(true);

  connect(startAction, &QAction::triggered, this,
          [this]() { startProject(false); });
  connect(startSimAction, &QAction::triggered, this,
          [this]() { startProject(true); });
  connect(stopAction, &QAction::triggered, this, &MainWindow::stopCompilation);
  connect(clearCompilationStatesAction, &QAction::triggered, this, &MainWindow::clearCompilationStates);

  aboutAction = new QAction(tr("About"), this);
  aboutAction->setObjectName("actionAbout");
#ifdef __APPLE__
  // Keep About in Help: Qt moves it to the app menu, leaving Help empty and hidden.
  aboutAction->setMenuRole(QAction::NoRole);
#endif
  connect(aboutAction, &QAction::triggered, this, [this]() {
    AboutWidget w(m_projectInfo, GlobalSession->Context()->BinaryPath(), this);
    w.exec();
  });

  // documentationAction = new QAction(tr("Documentation"), this);
  // releaseNotesAction = new QAction(tr("Release Notes"), this);
  // licensesAction = new QAction(tr("Licenses"), this);

  // connect(releaseNotesAction, &QAction::triggered, this,
  //         &MainWindow::onShowLicenses);

  // connect(licensesAction, &QAction::triggered, this,
  //         &MainWindow::onShowLicenses);

  connect(exitAction, &QAction::triggered, qApp, [this]() {
    if (this->confirmExitProgram()) {
      forceStopCompilation();
      Command cmd("gui_stop; exit");
      GlobalSession->CmdStack()->push_and_exec(&cmd);
    }
  });

  pinAssignmentAction = new QAction(tr("Pin Planner"), this);
  pinAssignmentAction->setObjectName("actionPinPlanner");
  pinAssignmentAction->setCheckable(true);
  pinAssignmentAction->setEnabled(false);
  connect(pinAssignmentAction, &QAction::triggered, this,
          &MainWindow::pinAssignmentActionTriggered);

  ipConfiguratorAction = new QAction(tr("IP Configurator"), this);
  ipConfiguratorAction->setObjectName("actionIpConfigurator");
  ipConfiguratorAction->setCheckable(true);
#ifdef USE_UPSTREAM_IP_CONFIGURATOR
  ipConfiguratorAction->setEnabled(false);
#endif
  connect(ipConfiguratorAction, &QAction::triggered, this,
          &MainWindow::ipConfiguratorActionTriggered);

  floorPlanningLegacyAction = new QAction(tr("Floorplanning"), this);
  floorPlanningLegacyAction->setObjectName("actionFloorplanning");
  floorPlanningLegacyAction->setCheckable(true);
  connect(floorPlanningLegacyAction, &QAction::triggered, this,
          &MainWindow::floorPlanningLegacyActionTriggered);

  floorPlanningAction = new QAction(tr("Floorplanning v2 (experimental)"), this);
  floorPlanningAction->setObjectName("actionFloorplanningV2");
  floorPlanningAction->setCheckable(true);
  connect(floorPlanningAction, &QAction::triggered, this,
          &MainWindow::floorPlanningActionTriggered);
          
  saveAction = new QAction(tr("Save"), this);
  connect(saveAction, &QAction::triggered, this,
          &MainWindow::saveActionTriggered);
  saveAction->setIcon(QIcon(":/images/save.png"));
  saveAction->setEnabled(false);

  showWelcomePageAction = new QAction(tr("Show welcome page"), this);
  showWelcomePageAction->setCheckable(true);
  showWelcomePageAction->setChecked(m_showWelcomePage);
  connect(showWelcomePageAction, &QAction::triggered, this,
          &MainWindow::onShowWelcomePage);

  defualtProjectPathAction = new QAction{tr("Default project path"), this};
  connect(defualtProjectPathAction, &QAction::triggered, this,
          &MainWindow::defaultProjectPath);

  pinPlannerPinNameAction = new QAction{tr("Pin planner pin selection"), this};
  connect(pinPlannerPinNameAction, &QAction::triggered, this,
          &MainWindow::pinPlannerPinName);

  stopCompileMessageAction =
      new QAction(tr("Show message on stop compilation"), this);
  stopCompileMessageAction->setCheckable(true);
  stopCompileMessageAction->setChecked(m_askStopCompilation);
  connect(stopCompileMessageAction, &QAction::toggled, this,
          &MainWindow::onShowStopMessage);

  bitstreamAction = new QAction(tr("Enable/Disable bitstream"), this);
  bitstreamAction->setObjectName("actionEnableBitstream");
  bitstreamAction->setCheckable(true);
  connect(bitstreamAction, &QAction::toggled, this,
          &MainWindow::bitstreamEnable);
#if UPSTREAM_UNUSED
  bitstreamAction->setChecked(
      m_settings.value(BITSTREAM_ENABLE_KEY, false).toBool());
#endif
  bitstreamAction->setChecked(
      m_settings.value(BITSTREAM_ENABLE_KEY, true).toBool());

  simRtlAction = new QAction(tr("Simulate RTL"), this);
  connect(simRtlAction, &QAction::triggered, this, [this]() {
    GlobalSession->CmdStack()->push_and_exec(new Command("simulate rtl"));
  });
  simPnrAction = new QAction(tr("Simulate PNR"), this);
  connect(simPnrAction, &QAction::triggered, this, [this]() {
    GlobalSession->CmdStack()->push_and_exec(new Command("simulate pnr"));
  });
  simGateAction = new QAction(tr("Simulate Gate"), this);
  connect(simGateAction, &QAction::triggered, this, [this]() {
    GlobalSession->CmdStack()->push_and_exec(new Command("simulate gate"));
  });
  simBitstreamAction = new QAction(tr("Simulate Bitstream"), this);
  connect(simBitstreamAction, &QAction::triggered, this, [this]() {
    GlobalSession->CmdStack()->push_and_exec(new Command("simulate bitstream"));
  });
}

void MainWindow::showEULADialog() {
  // check if user has already accepted all licenses, else
  // create a stacked widget, with a widget for each component license
  // on Accept move to next page
  // on last page Accept, store that user has accepted all licenses and don't show again
  // on any Decline, show popup that we will exit Aurora with 'OK' and exit

  std::filesystem::path license_accepted_dir_path;
  std::filesystem::path license_accepted_file_path;
  std::string license_accepted_file_name = "AURORA_EULA_ACCEPTED.txt";
  QString licenseAcceptedFileContent;
  QString imageDockerScriptsDirPath = QString::fromUtf8(qgetenv("AURORA_IMAGE_DOCKER_SCRIPTS_DIR"));
  if (!imageDockerScriptsDirPath.isEmpty() && QDir(imageDockerScriptsDirPath).exists()) {
    // running within docker container: 'license_accepted' should be in docker scripts dir
    license_accepted_dir_path = std::filesystem::path(imageDockerScriptsDirPath.toStdString());
  }
  else {
    // running as native application: 'license_accepted' should be in installation dir
    license_accepted_dir_path = GlobalSession->Context()->DataPath() / "..";
  }
  license_accepted_file_path = license_accepted_dir_path / license_accepted_file_name;

  if(FileUtils::FileExists(license_accepted_file_path)) {
    // user has already accepted the license, nothing to do!
    return;
  }

  // user has not yet accepted the license, show the EULA dialog

  m_EULADialog = new QDialog(this);

  m_EULADialog->setWindowFlags(Qt::Window | Qt::WindowTitleHint | Qt::CustomizeWindowHint);

  m_EULADialog->setWindowTitle("Aurora End User License Agreement");

  QVBoxLayout* m_EULADialogLayout = new QVBoxLayout();
  m_EULADialog->setLayout(m_EULADialogLayout);


  licensesStackedWidget = new QStackedWidget();
  m_EULADialogLayout->addWidget(licensesStackedWidget);

  ////////////////////////// introduction ++ //////////////////////////
  QWidget* licenseWidgetIntroduction = new QWidget();
  QVBoxLayout* licenseWidgetIntroductionLayout = new QVBoxLayout();
  licenseWidgetIntroduction->setLayout(licenseWidgetIntroductionLayout);
  QLabel* licenseWidgetIntroduction_description = new QLabel();
  licenseWidgetIntroductionLayout->addWidget(licenseWidgetIntroduction_description);
  licenseWidgetIntroduction_description->setTextFormat(Qt::RichText);
  licenseWidgetIntroduction_description->setText(QString("<h2> Introduction </h2>"));
  QTextBrowser* licenseWidgetIntroduction_content = new QTextBrowser();
  licenseWidgetIntroductionLayout->addWidget(licenseWidgetIntroduction_content);
  {
    std::filesystem::path licenseIntroductionFilePath = 
      GlobalSession->Context()->DataPath() /
      ".." /
      "share" /
      "aurora" /
      "etc" /
      "licenses_introduction.txt";
    QFile licenseIntroductionFile = QFile(QString::fromStdString(licenseIntroductionFilePath.string()));
    QString fileContent;
    if (licenseIntroductionFile.open(QIODevice::ReadOnly)) {
      QString fileContent = QTextStream(&licenseIntroductionFile).readAll();
      licenseWidgetIntroduction_content->setText(fileContent);
      licenseAcceptedFileContent += "\n\n----------------------------------------\n";
      licenseAcceptedFileContent += "Introduction";
      licenseAcceptedFileContent += "\n----------------------------------------\n\n";
      licenseAcceptedFileContent += fileContent;
      licenseAcceptedFileContent += "\n----------------------------------------\n\n";
  }
  licenseIntroductionFile.close();
  }
  QLabel* licenseWidgetIntroduction_cue = new QLabel();
  licenseWidgetIntroductionLayout->addWidget(licenseWidgetIntroduction_cue);
  licenseWidgetIntroduction_cue->setTextFormat(Qt::RichText);
  licenseWidgetIntroduction_cue->setText(QString("<b> Please press 'Next' to continue to next license... </b>"));
  licensesStackedWidget->addWidget(licenseWidgetIntroduction);
  ////////////////////////// introduction -- //////////////////////////


  ////////////////////////// foedag ++ //////////////////////////
  QWidget* licenseWidgetFOEDAG = new QWidget();
  QVBoxLayout* licenseWidgetFOEDAGLayout = new QVBoxLayout();
  licenseWidgetFOEDAG->setLayout(licenseWidgetFOEDAGLayout);
  QLabel* licenseWidgetFOEDAG_title = new QLabel();
  licenseWidgetFOEDAGLayout->addWidget(licenseWidgetFOEDAG_title);
  licenseWidgetFOEDAG_title->setTextFormat(Qt::RichText);
  licenseWidgetFOEDAG_title->setText(QString("<h2> FOEDAG </h2>"));
  QLabel* licenseWidgetFOEDAG_description = new QLabel();
  licenseWidgetFOEDAGLayout->addWidget(licenseWidgetFOEDAG_description);
  licenseWidgetFOEDAG_description->setTextFormat(Qt::RichText);
  licenseWidgetFOEDAG_description->setText(QString("<h3> <a href=\"https://github.com/QuickLogic-Corp/FOEDAG\">https://github.com/QuickLogic-Corp/FOEDAG</a> </h3>"));
  licenseWidgetFOEDAG_description->setTextInteractionFlags(Qt::TextBrowserInteraction);
  licenseWidgetFOEDAG_description->setOpenExternalLinks(true);
  QTextBrowser* licenseWidgetFOEDAG_content = new QTextBrowser();
  licenseWidgetFOEDAGLayout->addWidget(licenseWidgetFOEDAG_content);
  {
    std::filesystem::path licenseFOEDAGFilePath = 
      GlobalSession->Context()->DataPath() /
      ".." /
      "share" /
      "aurora" /
      "etc" /
      "license_foedag.txt";
    QFile licenseFOEDAGFile = QFile(QString::fromStdString(licenseFOEDAGFilePath.string()));
    QString fileContent;
    if (licenseFOEDAGFile.open(QIODevice::ReadOnly)) {
      QString fileContent = QTextStream(&licenseFOEDAGFile).readAll();
      licenseWidgetFOEDAG_content->setText(fileContent);
      licenseAcceptedFileContent += "\n\n----------------------------------------\n";
      licenseAcceptedFileContent += "FOEDAG";
      licenseAcceptedFileContent += "\n";
      licenseAcceptedFileContent += "https://github.com/QuickLogic-Corp/FOEDAG";
      licenseAcceptedFileContent += "\n----------------------------------------\n\n";
      licenseAcceptedFileContent += fileContent;
      licenseAcceptedFileContent += "\n----------------------------------------\n\n";
  }
  licenseFOEDAGFile.close();
  }
  QLabel* licenseWidgetFOEDAG_cue = new QLabel();
  licenseWidgetFOEDAGLayout->addWidget(licenseWidgetFOEDAG_cue);
  licenseWidgetFOEDAG_cue->setTextFormat(Qt::RichText);
  licenseWidgetFOEDAG_cue->setText(QString("<b> Please press 'Next' to continue to next license... </b>"));
  licensesStackedWidget->addWidget(licenseWidgetFOEDAG);
  ////////////////////////// foedag -- //////////////////////////


  ////////////////////////// yosys ++ //////////////////////////
  QWidget* licenseWidgetYosys = new QWidget();
  QVBoxLayout* licenseWidgetYosysLayout = new QVBoxLayout();
  licenseWidgetYosys->setLayout(licenseWidgetYosysLayout);
  QLabel* licenseWidgetYosys_title = new QLabel();
  licenseWidgetYosysLayout->addWidget(licenseWidgetYosys_title);
  licenseWidgetYosys_title->setTextFormat(Qt::RichText);
  licenseWidgetYosys_title->setText(QString("<h2> Yosys </h2>"));
  QLabel* licenseWidgetYosys_description = new QLabel();
  licenseWidgetYosysLayout->addWidget(licenseWidgetYosys_description);
  licenseWidgetYosys_description->setTextFormat(Qt::RichText);
  licenseWidgetYosys_description->setText(QString("<h3> <a href=\"https://github.com/YosysHQ/yosys\">https://github.com/YosysHQ/yosys</a> </h3>"));
  licenseWidgetYosys_description->setTextInteractionFlags(Qt::TextBrowserInteraction);
  licenseWidgetYosys_description->setOpenExternalLinks(true);
  QTextBrowser* licenseWidgetYosys_content = new QTextBrowser();
  licenseWidgetYosysLayout->addWidget(licenseWidgetYosys_content);
  {
    std::filesystem::path licenseYosysFilePath = 
      GlobalSession->Context()->DataPath() /
      ".." /
      "share" /
      "aurora" /
      "etc" /
      "license_yosys.txt";
    QFile licenseYosysFile = QFile(QString::fromStdString(licenseYosysFilePath.string()));
    QString fileContent;
    if (licenseYosysFile.open(QIODevice::ReadOnly)) {
      QString fileContent = QTextStream(&licenseYosysFile).readAll();
      licenseWidgetYosys_content->setText(fileContent);
      licenseAcceptedFileContent += "\n\n----------------------------------------\n";
      licenseAcceptedFileContent += "Yosys";
      licenseAcceptedFileContent += "\n";
      licenseAcceptedFileContent += "https://github.com/YosysHQ/yosys";
      licenseAcceptedFileContent += "\n----------------------------------------\n\n";
      licenseAcceptedFileContent += fileContent;
      licenseAcceptedFileContent += "\n----------------------------------------\n\n";
  }
  licenseYosysFile.close();
  }
  QLabel* licenseWidgetYosys_cue = new QLabel();
  licenseWidgetYosysLayout->addWidget(licenseWidgetYosys_cue);
  licenseWidgetYosys_cue->setTextFormat(Qt::RichText);
  licenseWidgetYosys_cue->setText(QString("<b> Please press 'Next' to continue to next license... </b>"));
  licensesStackedWidget->addWidget(licenseWidgetYosys);
  ////////////////////////// yosys -- //////////////////////////


  ////////////////////////// yosys_plugins ++ //////////////////////////
  QWidget* licenseWidgetYosysPlugins = new QWidget();
  QVBoxLayout* licenseWidgetYosysPluginsLayout = new QVBoxLayout();
  licenseWidgetYosysPlugins->setLayout(licenseWidgetYosysPluginsLayout);
  QLabel* licenseWidgetYosysPlugins_title = new QLabel();
  licenseWidgetYosysPluginsLayout->addWidget(licenseWidgetYosysPlugins_title);
  licenseWidgetYosysPlugins_title->setTextFormat(Qt::RichText);
  licenseWidgetYosysPlugins_title->setText(QString("<h2> Yosys Plugins </h2>"));
  QLabel* licenseWidgetYosysPlugins_description = new QLabel();
  licenseWidgetYosysPluginsLayout->addWidget(licenseWidgetYosysPlugins_description);
  licenseWidgetYosysPlugins_description->setTextFormat(Qt::RichText);
  licenseWidgetYosysPlugins_description->setText(QString("<h3> <a href=\"https://github.com/QuickLogic-Corp/yosys-f4pga-plugins\">https://github.com/QuickLogic-Corp/yosys-f4pga-plugins</a> </h3>"));
  licenseWidgetYosysPlugins_description->setTextInteractionFlags(Qt::TextBrowserInteraction);
  licenseWidgetYosysPlugins_description->setOpenExternalLinks(true);
  QTextBrowser* licenseWidgetYosysPlugins_content = new QTextBrowser();
  licenseWidgetYosysPluginsLayout->addWidget(licenseWidgetYosysPlugins_content);
  {
    std::filesystem::path licenseYosysPluginsFilePath = 
      GlobalSession->Context()->DataPath() /
      ".." /
      "share" /
      "aurora" /
      "etc" /
      "license_yosys_plugins.txt";
    QFile licenseYosysPluginsFile = QFile(QString::fromStdString(licenseYosysPluginsFilePath.string()));
    QString fileContent;
    if (licenseYosysPluginsFile.open(QIODevice::ReadOnly)) {
      QString fileContent = QTextStream(&licenseYosysPluginsFile).readAll();
      licenseWidgetYosysPlugins_content->setText(fileContent);
      licenseAcceptedFileContent += "\n\n----------------------------------------\n";
      licenseAcceptedFileContent += "Yosys Plugins";
      licenseAcceptedFileContent += "\n";
      licenseAcceptedFileContent += "https://github.com/QuickLogic-Corp/yosys-f4pga-plugins";
      licenseAcceptedFileContent += "\n----------------------------------------\n\n";
      licenseAcceptedFileContent += fileContent;
      licenseAcceptedFileContent += "\n----------------------------------------\n\n";
  }
  licenseYosysPluginsFile.close();
  }
  QLabel* licenseWidgetYosysPlugins_cue = new QLabel();
  licenseWidgetYosysPluginsLayout->addWidget(licenseWidgetYosysPlugins_cue);
  licenseWidgetYosysPlugins_cue->setTextFormat(Qt::RichText);
  licenseWidgetYosysPlugins_cue->setText(QString("<b> Please press 'Next' to continue to next license... </b>"));
  licensesStackedWidget->addWidget(licenseWidgetYosysPlugins);
  ////////////////////////// yosys_plugins -- //////////////////////////


  ////////////////////////// vtr ++ //////////////////////////
  QWidget* licenseWidgetVTR = new QWidget();
  QVBoxLayout* licenseWidgetVTRLayout = new QVBoxLayout();
  licenseWidgetVTR->setLayout(licenseWidgetVTRLayout);
  QLabel* licenseWidgetVTR_title = new QLabel();
  licenseWidgetVTRLayout->addWidget(licenseWidgetVTR_title);
  licenseWidgetVTR_title->setTextFormat(Qt::RichText);
  licenseWidgetVTR_title->setText(QString("<h2> Verilog-To-Routing </h2>"));
  QLabel* licenseWidgetVTR_description = new QLabel();
  licenseWidgetVTRLayout->addWidget(licenseWidgetVTR_description);
  licenseWidgetVTR_description->setTextFormat(Qt::RichText);
  licenseWidgetVTR_description->setText(QString("<h3> <a href=\"https://github.com/verilog-to-routing/vtr-verilog-to-routing\">https://github.com/verilog-to-routing/vtr-verilog-to-routing</a> </h3>"));
  licenseWidgetVTR_description->setTextInteractionFlags(Qt::TextBrowserInteraction);
  licenseWidgetVTR_description->setOpenExternalLinks(true);
  QTextBrowser* licenseWidgetVTR_content = new QTextBrowser();
  licenseWidgetVTRLayout->addWidget(licenseWidgetVTR_content);
  {
    std::filesystem::path licenseVTRFilePath = 
      GlobalSession->Context()->DataPath() /
      ".." /
      "share" /
      "aurora" /
      "etc" /
      "license_vtr.txt";
    QFile licenseVTRFile = QFile(QString::fromStdString(licenseVTRFilePath.string()));
    QString fileContent;
    if (licenseVTRFile.open(QIODevice::ReadOnly)) {
      QString fileContent = QTextStream(&licenseVTRFile).readAll();
      licenseWidgetVTR_content->setText(fileContent);
      licenseAcceptedFileContent += "\n\n----------------------------------------\n";
      licenseAcceptedFileContent += "Verilog-To-Routing";
      licenseAcceptedFileContent += "\n";
      licenseAcceptedFileContent += "https://github.com/verilog-to-routing/vtr-verilog-to-routing";
      licenseAcceptedFileContent += "\n----------------------------------------\n\n";
      licenseAcceptedFileContent += fileContent;
      licenseAcceptedFileContent += "\n----------------------------------------\n\n";
  }
  licenseVTRFile.close();
  }
  QLabel* licenseWidgetVTR_cue = new QLabel();
  licenseWidgetVTRLayout->addWidget(licenseWidgetVTR_cue);
  licenseWidgetVTR_cue->setTextFormat(Qt::RichText);
  licenseWidgetVTR_cue->setText(QString("<b> Please press 'Next' to continue to next license... </b>"));
  licensesStackedWidget->addWidget(licenseWidgetVTR);
  ////////////////////////// vtr -- //////////////////////////


  ////////////////////////// openfpga ++ //////////////////////////
  QWidget* licenseWidgetOpenFPGA = new QWidget();
  QVBoxLayout* licenseWidgetOpenFPGALayout = new QVBoxLayout();
  licenseWidgetOpenFPGA->setLayout(licenseWidgetOpenFPGALayout);
  QLabel* licenseWidgetOpenFPGA_title = new QLabel();
  licenseWidgetOpenFPGALayout->addWidget(licenseWidgetOpenFPGA_title);
  licenseWidgetOpenFPGA_title->setTextFormat(Qt::RichText);
  licenseWidgetOpenFPGA_title->setText(QString("<h2> OpenFPGA </h2>"));
  QLabel* licenseWidgetOpenFPGA_description = new QLabel();
  licenseWidgetOpenFPGALayout->addWidget(licenseWidgetOpenFPGA_description);
  licenseWidgetOpenFPGA_description->setTextFormat(Qt::RichText);
  licenseWidgetOpenFPGA_description->setText(QString("<h3> <a href=\"https://github.com/lnis-uofu/OpenFPGA\">https://github.com/lnis-uofu/OpenFPGA</a> </h3>"));
  licenseWidgetVTR_description->setTextInteractionFlags(Qt::TextBrowserInteraction);
  licenseWidgetVTR_description->setOpenExternalLinks(true);
  QTextBrowser* licenseWidgetOpenFPGA_content = new QTextBrowser();
  licenseWidgetOpenFPGALayout->addWidget(licenseWidgetOpenFPGA_content);
  {
    std::filesystem::path licenseOpenFPGAFilePath = 
      GlobalSession->Context()->DataPath() /
      ".." /
      "share" /
      "aurora" /
      "etc" /
      "license_openfpga.txt";
    QFile licenseOpenFPGAFile = QFile(QString::fromStdString(licenseOpenFPGAFilePath.string()));
    QString fileContent;
    if (licenseOpenFPGAFile.open(QIODevice::ReadOnly)) {
      QString fileContent = QTextStream(&licenseOpenFPGAFile).readAll();
      licenseWidgetOpenFPGA_content->setText(fileContent);
      licenseAcceptedFileContent += "\n\n----------------------------------------\n";
      licenseAcceptedFileContent += "OpenFPGA";
      licenseAcceptedFileContent += "\n";
      licenseAcceptedFileContent += "https://github.com/lnis-uofu/OpenFPGA";
      licenseAcceptedFileContent += "\n----------------------------------------\n\n";
      licenseAcceptedFileContent += fileContent;
      licenseAcceptedFileContent += "\n----------------------------------------\n\n";
  }
  licenseOpenFPGAFile.close();
  }
  QLabel* licenseWidgetOpenFPGA_cue = new QLabel();
  licenseWidgetOpenFPGALayout->addWidget(licenseWidgetOpenFPGA_cue);
  licenseWidgetOpenFPGA_cue->setTextFormat(Qt::RichText);
  licenseWidgetOpenFPGA_cue->setText(QString("<b> Please press 'Next' to continue to next license... </b>"));
  licensesStackedWidget->addWidget(licenseWidgetOpenFPGA);
  ////////////////////////// openfpga -- //////////////////////////


  ////////////////////////// or-tools ++ //////////////////////////
  QWidget* licenseWidgetORTools = new QWidget();
  QVBoxLayout* licenseWidgetORToolsLayout = new QVBoxLayout();
  licenseWidgetORTools->setLayout(licenseWidgetORToolsLayout);
  QLabel* licenseWidgetORTools_title = new QLabel();
  licenseWidgetORToolsLayout->addWidget(licenseWidgetORTools_title);
  licenseWidgetORTools_title->setTextFormat(Qt::RichText);
  licenseWidgetORTools_title->setText(QString("<h2> OR-Tools </h2>"));
  QLabel* licenseWidgetORTools_description = new QLabel();
  licenseWidgetORToolsLayout->addWidget(licenseWidgetORTools_description);
  licenseWidgetORTools_description->setTextFormat(Qt::RichText);
  licenseWidgetORTools_description->setText(QString("<h3> <a href=\"https://github.com/google/or-tools\">https://github.com/google/or-tools</a> </h3>"));
  licenseWidgetORTools_description->setTextInteractionFlags(Qt::TextBrowserInteraction);
  licenseWidgetORTools_description->setOpenExternalLinks(true);
  QTextBrowser* licenseWidgetORTools_content = new QTextBrowser();
  licenseWidgetORToolsLayout->addWidget(licenseWidgetORTools_content);
  {
    std::filesystem::path licenseORToolsFilePath =
      GlobalSession->Context()->DataPath() /
      ".." /
      "share" /
      "aurora" /
      "etc" /
      "license_ortools.txt";
    QFile licenseORToolsFile = QFile(QString::fromStdString(licenseORToolsFilePath.string()));
    QString fileContent;
    if (licenseORToolsFile.open(QIODevice::ReadOnly)) {
      QString fileContent = QTextStream(&licenseORToolsFile).readAll();
      licenseWidgetORTools_content->setText(fileContent);
      licenseAcceptedFileContent += "\n\n----------------------------------------\n";
      licenseAcceptedFileContent += "OR-Tools";
      licenseAcceptedFileContent += "\n";
      licenseAcceptedFileContent += "https://github.com/google/or-tools";
      licenseAcceptedFileContent += "\n----------------------------------------\n\n";
      licenseAcceptedFileContent += fileContent;
      licenseAcceptedFileContent += "\n----------------------------------------\n\n";
  }
  licenseORToolsFile.close();
  }
  QLabel* licenseWidgetORTools_cue = new QLabel();
  licenseWidgetORToolsLayout->addWidget(licenseWidgetORTools_cue);
  licenseWidgetORTools_cue->setTextFormat(Qt::RichText);
  licenseWidgetORTools_cue->setText(QString("<b> Please press 'Next' to continue to next license... </b>"));
  licensesStackedWidget->addWidget(licenseWidgetORTools);
  ////////////////////////// or-tools -- //////////////////////////


  ////////////////////////// tomli ++ //////////////////////////
  QWidget* licenseWidgetTomli = new QWidget();
  QVBoxLayout* licenseWidgetTomliLayout = new QVBoxLayout();
  licenseWidgetTomli->setLayout(licenseWidgetTomliLayout);
  QLabel* licenseWidgetTomli_title = new QLabel();
  licenseWidgetTomliLayout->addWidget(licenseWidgetTomli_title);
  licenseWidgetTomli_title->setTextFormat(Qt::RichText);
  licenseWidgetTomli_title->setText(QString("<h2> tomli </h2>"));
  QLabel* licenseWidgetTomli_description = new QLabel();
  licenseWidgetTomliLayout->addWidget(licenseWidgetTomli_description);
  licenseWidgetTomli_description->setTextFormat(Qt::RichText);
  licenseWidgetTomli_description->setText(QString("<h3> <a href=\"https://github.com/hukkin/tomli\">https://github.com/hukkin/tomli</a> </h3>"));
  licenseWidgetTomli_description->setTextInteractionFlags(Qt::TextBrowserInteraction);
  licenseWidgetTomli_description->setOpenExternalLinks(true);
  QTextBrowser* licenseWidgetTomli_content = new QTextBrowser();
  licenseWidgetTomliLayout->addWidget(licenseWidgetTomli_content);
  {
    std::filesystem::path licenseTomliFilePath =
      GlobalSession->Context()->DataPath() /
      ".." /
      "share" /
      "aurora" /
      "etc" /
      "license_tomli.txt";
    QFile licenseTomliFile = QFile(QString::fromStdString(licenseTomliFilePath.string()));
    QString fileContent;
    if (licenseTomliFile.open(QIODevice::ReadOnly)) {
      QString fileContent = QTextStream(&licenseTomliFile).readAll();
      licenseWidgetTomli_content->setText(fileContent);
      licenseAcceptedFileContent += "\n\n----------------------------------------\n";
      licenseAcceptedFileContent += "tomli";
      licenseAcceptedFileContent += "\n";
      licenseAcceptedFileContent += "https://github.com/hukkin/tomli";
      licenseAcceptedFileContent += "\n----------------------------------------\n\n";
      licenseAcceptedFileContent += fileContent;
      licenseAcceptedFileContent += "\n----------------------------------------\n\n";
  }
  licenseTomliFile.close();
  }
  QLabel* licenseWidgetTomli_cue = new QLabel();
  licenseWidgetTomliLayout->addWidget(licenseWidgetTomli_cue);
  licenseWidgetTomli_cue->setTextFormat(Qt::RichText);
  licenseWidgetTomli_cue->setText(QString("<b> Please press 'Next' to continue to next license... </b>"));
  licensesStackedWidget->addWidget(licenseWidgetTomli);
  ////////////////////////// tomli -- //////////////////////////


  ////////////////////////// aurora ++ //////////////////////////
  QWidget* licenseWidgetAurora = new QWidget();
  QVBoxLayout* licenseWidgetAuroraLayout = new QVBoxLayout();
  licenseWidgetAurora->setLayout(licenseWidgetAuroraLayout);
  QLabel* licenseWidgetAurora_description = new QLabel();
  licenseWidgetAuroraLayout->addWidget(licenseWidgetAurora_description);
  licenseWidgetAurora_description->setTextFormat(Qt::RichText);
  licenseWidgetAurora_description->setText(QString("<h2> Aurora </h2>"));
  QTextBrowser* licenseWidgetAurora_content = new QTextBrowser();
  licenseWidgetAuroraLayout->addWidget(licenseWidgetAurora_content);
  {
    std::filesystem::path licenseAuroraFilePath = 
      GlobalSession->Context()->DataPath() /
      ".." /
      "share" /
      "aurora" /
      "etc" /
      "LICENSE";
    QFile licenseAuroraFile = QFile(QString::fromStdString(licenseAuroraFilePath.string()));
    QString fileContent;
    if (licenseAuroraFile.open(QIODevice::ReadOnly)) {
      QString fileContent = QTextStream(&licenseAuroraFile).readAll();
      licenseWidgetAurora_content->setText(fileContent);
      licenseAcceptedFileContent += "\n\n----------------------------------------\n";
      licenseAcceptedFileContent += "Aurora";
      licenseAcceptedFileContent += "\n----------------------------------------\n\n";
      licenseAcceptedFileContent += fileContent;
      licenseAcceptedFileContent += "\n\n----------------------------------------\n\n";
  }
  licenseAuroraFile.close();
  }
  QLabel* licenseWidgetAurora_cue = new QLabel();
  licenseWidgetAuroraLayout->addWidget(licenseWidgetAurora_cue);
  licenseWidgetAurora_cue->setTextFormat(Qt::RichText);
  licenseWidgetAurora_cue->setText(QString("<b> Please press 'Accept' to accept all licenses and continue using Aurora, </b> <br>"
                                           "<b> or press 'Decline' to reject and exit Aurora... </b>"));
  licensesStackedWidget->addWidget(licenseWidgetAurora);
  ////////////////////////// aurora -- //////////////////////////


  QHBoxLayout* m_EULADialogButtonsLayout = new QHBoxLayout();
  m_EULADialogLayout->addLayout(m_EULADialogButtonsLayout);
  m_EULADialogBackButton = new QPushButton("Back");
  m_EULADialogNextButton = new QPushButton("Next");
  m_EULADialogDeclineButton = new QPushButton("Decline");
  m_EULADialogAcceptButton = new QPushButton("Accept");
  m_EULADialogBackButton->setEnabled(false);
  m_EULADialogDeclineButton->setEnabled(false);
  m_EULADialogAcceptButton->setEnabled(false);
  m_EULADialogNextButton->setEnabled(true);
  m_EULADialogButtonsLayout->addWidget(m_EULADialogBackButton);
  m_EULADialogButtonsLayout->addWidget(m_EULADialogNextButton);
  m_EULADialogButtonsLayout->addStretch();
  m_EULADialogButtonsLayout->addWidget(m_EULADialogDeclineButton);
  m_EULADialogButtonsLayout->addWidget(m_EULADialogAcceptButton);

QObject::connect(m_EULADialogBackButton, &QPushButton::released,
                     this,
                     [this]() {
                      this->licensesStackedWidget->setCurrentIndex(this->licensesStackedWidget->currentIndex() - 1);
                      if(this->licensesStackedWidget->currentIndex() == 0) {
                        this->m_EULADialogBackButton->setEnabled(false);
                      }
                      this->m_EULADialogNextButton->setEnabled(true);
                      this->m_EULADialogDeclineButton->setEnabled(false);
                      this->m_EULADialogAcceptButton->setEnabled(false);
                     }
  );

QObject::connect(m_EULADialogNextButton, &QPushButton::released,
                     this,
                     [this]() {
                      this->licensesStackedWidget->setCurrentIndex(this->licensesStackedWidget->currentIndex() + 1);
                      if(this->licensesStackedWidget->currentIndex() == (this->licensesStackedWidget->count() - 1)) {
                        this->m_EULADialogNextButton->setEnabled(false);
                        this->m_EULADialogDeclineButton->setEnabled(true);
                        this->m_EULADialogAcceptButton->setEnabled(true);
                      }
                      this->m_EULADialogBackButton->setEnabled(true);
                     }
  );

  QObject::connect(m_EULADialogDeclineButton, &QPushButton::released,
                     this,
                     [this]() {

                        QMessageBox msgBox;
                        msgBox.setWindowModality(Qt::WindowModality::WindowModal);
                        msgBox.setIcon(QMessageBox::Icon::Warning);
                        msgBox.setWindowTitle("Decline End User License Agreement?");
                        msgBox.setText(tr("Are you sure you want to decline the license agreements and exit the program?\n"));
                        msgBox.setStandardButtons(QMessageBox::Yes);
                        msgBox.addButton(QMessageBox::No);
                        msgBox.setDefaultButton(QMessageBox::No);
                        if(msgBox.exec() == QMessageBox::Yes) {
                          this->m_EULADialog->reject();
                        }
                     }
  );

  QObject::connect(m_EULADialogAcceptButton, &QPushButton::released,
                     this,
                     [this]() {
                        this->m_EULADialog->accept();
                     }
  );

  // set to 2/3 of application window for better UX
  m_EULADialog->resize((2*this->size().width()/3),(2*this->size().height()/3));

  m_EULADialog->setModal(true);
  int dialogCode = m_EULADialog->exec();

  if(dialogCode == QDialog::Accepted) {
    m_EULADialog->deleteLater();
    QDateTime local = QDateTime::currentDateTime();

    // write to file to indicate that user has accepted the licenses.
    std::ofstream license_accepted_file_stream(license_accepted_file_path);
    if(license_accepted_file_stream.is_open()) {
        license_accepted_file_stream << "\n\n----------------------------------------\n";
        license_accepted_file_stream << "Aurora End User License Agreement";
        license_accepted_file_stream << "\n----------------------------------------\n\n";
        license_accepted_file_stream << "Licenses Accepted on: "
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
                                     << QLocale::system().toString(local, QLocale::LongFormat).toStdString()
#else
                                     << local.toString(Qt::SystemLocaleLongDate).toStdString()
#endif
                                     << "\n\n";
        license_accepted_file_stream << licenseAcceptedFileContent;
    }
    license_accepted_file_stream.close();

    QMessageBox msgBox;
    msgBox.setWindowModality(Qt::WindowModality::WindowModal);
    msgBox.setIcon(QMessageBox::Icon::Information);
    msgBox.setWindowTitle("End User License Agreement Accepted !");
    msgBox.setText(QString("Thanks for accepting the Aurora End User License Agreement !\n\n") +
                   QString("The full text of the agreement can be found in the install location.\n\n") +
                   QString("file: ") + QString::fromStdString(license_accepted_file_name));
    msgBox.setStandardButtons(QMessageBox::Ok);
    msgBox.setDefaultButton(QMessageBox::Ok);
    msgBox.exec();
    
  }
  else if(dialogCode == QDialog::Rejected) {
    m_EULADialog->deleteLater();
    forceStopCompilation();
    // Defer past QApplication::exec() starting: this runs inside Tcl_AppInit,
    // before it, so exiting synchronously here would crash mid Qt startup.
    QTimer::singleShot(0, []() {
      Command cmd("gui_stop; exit");
      GlobalSession->CmdStack()->push_and_exec(&cmd);
    });
  }

}

void MainWindow::showErrorMessageBox(const QString& title, const QString& msg) {
  QMessageBox msgBox(this);
  msgBox.setWindowModality(Qt::WindowModality::WindowModal);
  msgBox.setIcon(QMessageBox::Critical);
  msgBox.setWindowTitle(title);
  msgBox.setText("An error occurred!");
  msgBox.setInformativeText(msg);
  msgBox.setStandardButtons(QMessageBox::Ok);
  msgBox.exec();
}

void MainWindow::gui_start(bool showWP) {
  ReShowWindow({});
  if (showWP && m_showWelcomePage) showWelcomePage();

  showEULADialog();
}

void MainWindow::showWelcomePage() {
  clearDockWidgets();
  takeCentralWidget()->hide();  // we can't delete it because of singleton

  newDesignCreated({});
  updateMenusVisibility(true);

  auto exeName =
      QString::fromStdString(GlobalSession->Context()->ExecutableName());
  auto centralWidget = new WelcomePageWidget(
      exeName, GlobalSession->Context()->DataPath(), this);

  centralWidget->addAction(*newProjectAction);
  centralWidget->addAction(*openProjectAction);
  centralWidget->addAction(*openExampleAction);
  uint counter{0};
  for (auto it{m_recentProjectsActions.cbegin()};
       it != m_recentProjectsActions.cend() &&
       counter < RECENT_PROJECT_COUNT_WP;
       ++it, counter++) {
    centralWidget->addRecentProject(*it->first);
  }

  connect(centralWidget, &WelcomePageWidget::welcomePageClosed,
          [&](bool permanently) {
            m_showWelcomePage = !permanently;
            if (permanently) saveWelcomePageConfig();
            ReShowWindow({});
          });

  setCentralWidget(centralWidget);

  centralWidget->show();
  centralWidget->setFocus();
}

void MainWindow::ReShowWindow(QString strProject) {
  clearDockWidgets();
  takeCentralWidget();

  newDesignCreated(strProject);

  resetIps();

  updateMenusVisibility(false);

  QDockWidget* sourceDockWidget = new QDockWidget(tr("Source"), this);
  sourceDockWidget->setObjectName("sourcedockwidget");
  sourcesForm = new SourcesForm(this);
  connect(
      sourcesForm, &SourcesForm::CloseProject, this,
      [this]() { closeProject(); }, Qt::QueuedConnection);
  connect(sourcesForm, &SourcesForm::OpenProjectSettings, this,
          &MainWindow::openProjectSettings);
  sourceDockWidget->setWidget(sourcesForm);
  addDockWidget(Qt::LeftDockWidgetArea, sourceDockWidget);
  m_projectManager = sourcesForm->ProjManager();
  projectMenu->clear();
  sourcesForm->ProjectSettingsActions()->setEnabled(!strProject.isEmpty());
  projectMenu->addAction(sourcesForm->ProjectSettingsActions());
  // If the project manager path changes, reload settings
  QObject::connect(m_projectManager, &ProjectManager::projectPathChanged, this,
                   &MainWindow::reloadSettings, Qt::UniqueConnection);

  delete m_projectFileLoader;
  m_projectFileLoader = new ProjectFileLoader{Project::Instance()};
  m_projectFileLoader->registerComponent(
      new ProjectManagerComponent{sourcesForm->ProjManager()},
      ComponentId::ProjectManager);
  reloadSettings();

  QDockWidget* propertiesDockWidget = new QDockWidget(tr("Properties"), this);
  PropertyWidget* propertyWidget =
      new PropertyWidget{sourcesForm->ProjManager()};
  connect(sourcesForm, &SourcesForm::ShowProperty, propertyWidget,
          &PropertyWidget::ShowProperty);
  connect(sourcesForm, &SourcesForm::ShowPropertyPanel, propertiesDockWidget,
          &QDockWidget::show);
  propertiesDockWidget->setWidget(propertyWidget->Widget());
  addDockWidget(Qt::LeftDockWidgetArea, propertiesDockWidget);
  propertiesDockWidget->hide();
  connect(sourcesForm, &SourcesForm::IpReconfigRequested, this,
          &MainWindow::openIpConfigurationDialog);
  connect(sourcesForm, &SourcesForm::IpRemoveRequested, this,
          &MainWindow::handleRemoveIpRequested);
  connect(sourcesForm, &SourcesForm::IpDeleteRequested, this,
          &MainWindow::handleDeleteIpRequested);
  connect(sourcesForm, &SourcesForm::IpSimulationRequested, this,
          &MainWindow::handleSimulationIpRequested);
  connect(sourcesForm, &SourcesForm::IpWaveFormRequest, this,
          &MainWindow::handlewaveFormRequested);
  connect(sourcesForm, &SourcesForm::IpAddToDesignRequest, this,
          &MainWindow::handleIpAddToDesignRequested);
  
  TextEditor* textEditor = new TextEditor(this);
  textEditor->RegisterCommands(GlobalSession);
  textEditor->setObjectName("textEditor");
  connect(sourcesForm, SIGNAL(OpenFile(QString)), textEditor,
          SLOT(SlotOpenFile(QString)));
  connect(textEditor, SIGNAL(CurrentFileChanged(QString)), sourcesForm,
          SLOT(SetCurrentFileItem(QString)));
  connect(textEditor, &TextEditor::FileChanged, this,
          &MainWindow::fileModified);

  connect(TextEditorForm::Instance()->GetTabWidget(),
          SIGNAL(currentChanged(int)), this, SLOT(slotTabChanged(int)));

  QWidget* centralWidget = new QWidget(this);
  QBoxLayout* layout = new QBoxLayout(QBoxLayout::TopToBottom, centralWidget);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);
  layout->addWidget(textEditor->GetTextEditor());
  centralWidget->setLayout(layout);

  setCentralWidget(centralWidget);

  // console
  QDockWidget* consoleDocWidget = new QDockWidget(tr("Console"), this);
  consoleDocWidget->setObjectName("consoledocwidget");
  m_dockConsole = consoleDocWidget;

  StreamBuffer* buffer = new StreamBuffer;
  auto tclConsole = std::make_unique<FOEDAG::TclConsole>(
      m_interpreter->getInterp(), buffer->getStream());
  FOEDAG::TclConsole* c = tclConsole.get();
  TclConsoleWidget* console{nullptr};
  QWidget* w =
      FOEDAG::createConsole(m_interpreter->getInterp(), std::move(tclConsole),
                            buffer, nullptr, &console);
  consoleDocWidget->setWidget(w);
  connect(console, &TclConsoleWidget::linkActivated, this,
          [textEditor](const ErrorInfo& eInfo) {
            textEditor->SlotOpenFileWithLine(eInfo.file, eInfo.line.toInt());
          });
  console->addParser(new DummyParser{});
  console->addParser(new TclErrorParser{});
  m_console = console;

  m_compiler->SetInterpreter(m_interpreter);
  m_compiler->SetOutStream(&buffer->getStream());
  m_compiler->SetErrStream(&console->getErrorBuffer()->getStream());
  // device_data was walked in this window's constructor, before the console the
  // compiler now writes to existed. Anything it found goes out here.
  QLDeviceManager::getInstance()->flushDeferredDeviceDataErrors();
  auto compilerNotifier = new FOEDAG::CompilerNotifier{c};
  m_compiler->SetTclInterpreterHandler(compilerNotifier);
  auto tclCommandIntegration = sourcesForm->createTclCommandIntegarion();
  m_compiler->setGuiTclSync(tclCommandIntegration);
  connect(tclCommandIntegration, &TclCommandIntegration::newDesign, this,
          &MainWindow::newDesignCreated);
  connect(tclCommandIntegration, &TclCommandIntegration::closeDesign, this,
          [this]() { closeProject(true); });

  addDockWidget(Qt::BottomDockWidgetArea, consoleDocWidget);

  // QDockWidget* runDockWidget = new QDockWidget(tr("Design Runs"), this);
  // runDockWidget->setObjectName("designrundockwidget");
  // RunsForm* runForm = new RunsForm(this);
  // runForm->RegisterCommands(GlobalSession);
  // runDockWidget->setWidget(runForm);
  // tabifyDockWidget(consoleDocWidget, runDockWidget);

  m_messagesDockWidget = PrepareTab(tr("Messages"), "messagesWidget", nullptr,
                                    m_dockConsole, Qt::BottomDockWidgetArea);
  m_messagesDockWidget->hide();

  m_reportsDockWidget = PrepareTab(tr("Reports"), "reportsTreeWidget", nullptr,
                                   m_dockConsole, Qt::BottomDockWidgetArea);
  m_reportsDockWidget->hide();

  // compiler task view
  delete m_taskView;
  m_taskView = prepareCompilerView(m_compiler, &m_taskManager);
  m_taskManager->setDialogProvider(new DialogProvider{this});
  m_taskView->setObjectName("compilerTaskView");
  m_taskView->setParent(this);
  m_taskModel = dynamic_cast<TaskModel*>(m_taskView->model());

  connect(m_taskManager, &TaskManager::progress, this,
          [this](int val, int max, const QString& statusMsg) {
            if (max < 2) {
              // If only 1 task is running, then change progress bar to
              // permaloading since 0/1 will have no visual progress until it
              // finishes
              m_progressBar->setMaximum(0);
              m_progressBar->setValue(0);
            } else {
              m_progressBar->setMaximum(max);
              m_progressBar->setValue(val);
              showMessagesTab();
              showReportsTab();
            }
            m_progressBar->show();
            setStatusAndProgressText(statusMsg);
          });

  connect(m_taskManager, &TaskManager::done, this, [this]() {
    if (!m_progressVisible) m_progressBar->hide();
    m_compiler->finish();
    showMessagesTab();
    showReportsTab();
    // [aurora2#1725 stage P7] A compile advances design_resources.json (tier 1 -> 2) and
    // rewrites atomsets.json / validation.json. Without this an open panel keeps showing
    // whatever was on disk when it was opened -- post-synthesis counts that a later
    // placement has already improved on. No-op when the panel is closed.
    refreshFloorPlanningData();
  });

  connect(m_taskManager, &TaskManager::started, this,
          [this]() { m_progressWidget->show(); });
  connect(m_taskManager, &TaskManager::taskReportCreated, this,
          [this](auto taskName) {
            statusBar()->showMessage(tr("%1 generated").arg(taskName));
          });

  connect(compilerNotifier, &CompilerNotifier::compilerStateChanged, this,
          &MainWindow::updatePRViewButton);
  m_projectFileLoader->registerComponent(
      new TaskManagerComponent{m_taskManager}, ComponentId::TaskManager);
  m_projectFileLoader->registerComponent(new CompilerComponent(m_compiler),
                                         ComponentId::Compiler);
  QDockWidget* taskDockWidget = new QDockWidget(tr("Task"), this);
  taskDockWidget->setWidget(m_taskView);
  addDockWidget(Qt::RightDockWidgetArea, taskDockWidget);

  connect(m_taskManager, &TaskManager::taskStateChanged, this,
          [this]() { startStopButtonsState(); });
  connect(console, &TclConsoleWidget::stateChanged, this,
          [this, console]() { startStopButtonsState(); });

#ifndef UPSTREAM_PINPLANNER
  connect(m_taskManager, &TaskManager::taskDone, TaskStatusWatcher::Instance(), &TaskStatusWatcher::onTaskDone);
  connect(m_taskManager, &TaskManager::taskDone, this, [this](){
    if (!clearCompilationStatesAction->isEnabled()) {
      if (m_compiler) {
        if (m_compiler->hasCompilationCache()) {
          clearCompilationStatesAction->setEnabled(true);
        }
      }
    }
  });
#endif

  sourcesForm->InitSourcesForm();
  // runForm->InitRunsForm();
  updatePRViewButton(static_cast<int>(m_compiler->CompilerState()));
  updateViewMenu();
  updateTaskTable();
  updateBitstream();

  // Update watcher files on newly created project
  DesignFileWatcher::Instance()->updateDesignFileWatchers(m_projectManager);
  rememberQdcFile();
}

void MainWindow::clearDockWidgets() {
  auto docks = findChildren<QDockWidget*>();
  for (auto dock : docks) {
    removeDockWidget(dock);
  }
}

void MainWindow::reloadSettings() {
  FOEDAG::Settings* settings = GlobalSession->GetSettings();
  if (settings) {
    // Clear out old settings
    settings->clear();

    QString separator = QString::fromStdString(
        std::string(1, std::filesystem::path::preferred_separator));

    // List of json files that will get loaded
    QStringList settingsFiles = {};

    // Helper function to add all json files in a dir to settingsFiles
    auto addFilesFromDir = [&settingsFiles](const QString& dirPath) {
      if (!dirPath.isEmpty()) {
        QDir dir(dirPath);
        QFileInfoList files =
            dir.entryInfoList(QStringList() << "*.json", QDir::Files);
        for (auto file : files) {
          settingsFiles << file.filePath();
        }
      }
    };

    // Add any json files from the system defaults json path
    QString settingsDir =
        GlobalSession->GetSettings()->getSystemDefaultSettingsDir();
    addFilesFromDir(settingsDir);

    // Add any json files from the [projectName].settings folder
    addFilesFromDir(Settings::getUserSettingsPath());

    // Load and merge all our json files
    settings->loadSettings(settingsFiles);
  }

  // ensure that we instantiate the QLSettingsManager
  QLSettingsManager* qlSettingsManagerInstance = QLSettingsManager::getInstance();
}

void MainWindow::updatePRViewButton(int state) {
  auto name = m_taskManager->task(PLACE_AND_ROUTE_VIEW)->title();
  auto view = findChild<QWidget*>("compilerTaskView");
  if (!view) return;

  if (auto btn = view->findChild<QPushButton*>(name)) {
    const QVector<Compiler::State> availableState{
        {Compiler::State::Routed, Compiler::State::TimingAnalyzed,
         Compiler::State::PowerAnalyzed, Compiler::State::BistreamGenerated}};
    btn->setEnabled(
        availableState.contains(static_cast<Compiler::State>(state)));
  }
}

bool MainWindow::saveActionTriggered() {
  // This blocking need because of Refresh button blinks. Button become visible
  // after file save and then we hide it.
  m_blockRefereshEn = true;
  // here file update will cause generating a signal from file watcher. After
  // this signal we will show refresh button on pin planner. So this signal
  // should be blocked.
  if (saveConstraintFile()) {
    QtUtils::AppendToEventQueue([this]() { m_blockRefereshEn = false; });
    pinPlannerSaved();
    if (auto* compiler_ql = dynamic_cast<CompilerOpenFPGA_ql*>(m_compiler)) {
      compiler_ql->onPcfFileSaved();
      updateSourceTree();
    }
    return true;
  } else {
    m_blockRefereshEn = false;
  }
  return false;
}

void MainWindow::pinAssignmentActionTriggered() {
  if (pinAssignmentAction->isChecked()) {
#ifdef UPSTREAM_PINPLANNER
    if (PinAssignmentCreator::searchPortsFile(
            m_projectManager->getProjectPath())
            .isEmpty()) {
      auto res = Tcl_Eval(GlobalSession->TclInterp()->getInterp(), "analyze");
      if (res != TCL_OK) {
        QMessageBox::critical(this, "'analyze' command failed",
                              "Please read console logs for 'analyze' above");
        pinAssignmentAction->setChecked(false);
        return;
      }
    }
#else
    QString portsFilePath = PinAssignmentCreator::searchPortsFile(m_projectManager->getProjectPath());
    if (portsFilePath.isEmpty()) {
      QMessageBox::critical(this, "Pin Planner cannot be started",
                                  "BLIF file is missing. Please run SYNTHESIS task and then activate Pin Planner again.");
      pinAssignmentAction->setChecked(false);
      return;
    }
#endif

    PinAssignmentData data;
    data.context = GlobalSession->Context();

#ifdef UPSTREAM_PINPLANNER
    data.pinMapFile =
        QString::fromStdString(m_compiler->PinmapCSVFile().string());
#else
    CompilerOpenFPGA_ql* compiler_ql = static_cast<CompilerOpenFPGA_ql*>(m_compiler);
    if (!compiler_ql) {
        qCritical() << "cannot get CompilerOpenFPGA_ql instance";
        pinAssignmentAction->setChecked(false);
        return;
    }

    auto [filepath_pin_table_csv, error] = compiler_ql->findCurrentDevicePinTableCsv();
    if (filepath_pin_table_csv.empty()) {
      QMessageBox::critical(this, "missing pin map csv file",
                            QString::fromStdString(error));
      pinAssignmentAction->setChecked(false);
      return;
    }
    data.pinMapFile = QString::fromStdString(filepath_pin_table_csv.string());
#endif

#ifdef UPSTREAM_PINPLANNER
    data.projectPath = m_projectManager->getProjectPath();
    data.portsFilePath = QString::fromStdString(
        m_compiler->FilePath(Compiler::Action::Analyze).string());
#else
    data.portsFilePath = m_projectManager->getProjectPath();
#endif

    data.target = QString::fromStdString(m_projectManager->getTargetDevice());
#ifdef UPSTREAM_PINPLANNER
    data.pinFile = QString::fromStdString(m_projectManager->getConstrPinFile());
#else
    data.pinFile = m_projectManager->getPcfFilePath();
#endif

#ifdef UPSTREAM_PINPLANNER
    QFile file{data.pinFile};
    if (file.open(QFile::ReadOnly)) {
      data.commands = QtUtils::StringSplit(QString{file.readAll()}, '\n');
    }
#else
    data.commands = PinAssignmentCreator::convertPcfToSdcCommands(PcfObserver::parsePcfFile(data.pinFile));
#endif

    data.useBallId = m_settings.value(PIN_PLANNER_PIN_NAME, false).toBool();

    // there are some cases(for instance sequence described in #754) when
    // deallocation of m_pinAssignmentCreator didn't happened, that's why we clear
    // previosly allocated instance if it's not nullptr right before allocating
    // new instance of m_pinAssignmentCreator, to avoid memory leak.
    if (m_pinAssignmentCreator) {
      m_pinAssignmentCreator->setParent(nullptr);
      delete m_pinAssignmentCreator;
      m_pinAssignmentCreator = nullptr;
    }
    m_pinAssignmentCreator = new PinAssignmentCreator{data, this};
    connect(m_pinAssignmentCreator, &PinAssignmentCreator::changed, this,
            &MainWindow::pinAssignmentChanged);

#ifdef UPSTREAM_PINPLANNER
    auto portsDockWidget = PrepareTab(tr("IO Ports"), "portswidget",
                                      m_pinAssignmentCreator->GetPortsWidget(), m_dockConsole);
    addPinPlannerRefreshButton(portsDockWidget);
#else // UPSTREAM_PINPLANNER
    connect(m_pinAssignmentCreator, &PinAssignmentCreator::openPcfFileRequested, this,
            &MainWindow::openFilePath);

    auto removeValueFromVec = [](std::vector<QDockWidget*>& vec, QDockWidget* value){
      vec.erase(std::remove(vec.begin(), vec.end(), value), vec.end());
    };

    QWidget* portsGroup = createGroup({
      std::make_pair(createPinPlannerToolBar(m_pinAssignmentCreator), 0),
      std::make_pair(m_pinAssignmentCreator->GetPortsWidget(), 2)}, Qt::Horizontal);
#ifdef ACTIVATE_PIN2PORT_TAB
    QString ioPortsTabName{tr("IO Ports")};
#else // ACTIVATE_PIN2PORT_TAB
    QString ioPortsTabName{tr("Pin Planner")};
#endif // ACTIVATE_PIN2PORT_TAB
    auto portsDockWidget = PrepareTab(ioPortsTabName, "portswidget",
                                   portsGroup , m_dockConsole);
    connect(portsDockWidget, &DockWidget::closed, this, [this, portsDockWidget, removeValueFromVec](){
      removeValueFromVec(m_pinAssignmentDocks, portsDockWidget);
      if (m_pinAssignmentDocks.empty() && pinAssignmentAction->isChecked()) {
        pinAssignmentAction->setChecked(false);
        pinAssignmentActionTriggered();
      }
    });
#endif // UPSTREAM_PINPLANNER

#ifdef ACTIVATE_PIN2PORT_TAB
#ifdef UPSTREAM_PINPLANNER
    auto packagePinDockWidget =
        PrepareTab(tr("Interface Pins"), "interfacepinwidget",
                   creator->GetPackagePinsWidget(), portsDockWidget);
    addPinPlannerRefreshButton(packagePinDockWidget);
#else // UPSTREAM_PINPLANNER
    QWidget* pinsGroup = createGroup({
      std::make_pair(createPinPlannerToolBar(m_pinAssignmentCreator), 0),
      std::make_pair(m_pinAssignmentCreator->GetPackagePinsWidget(), 2)}, Qt::Horizontal);
    auto packagePinDockWidget =
      PrepareTab(tr("Interface Pins"), "interfacepinwidget",
                  pinsGroup, portsDockWidget);
    connect(packagePinDockWidget, &DockWidget::closed, this, [this, packagePinDockWidget, removeValueFromVec](){
      removeValueFromVec(m_pinAssignmentDocks, packagePinDockWidget);
      if (m_pinAssignmentDocks.empty() && pinAssignmentAction->isChecked()) {
        pinAssignmentAction->setChecked(false);
        pinAssignmentActionTriggered();
      }
    });
#endif // UPSTREAM_PINPLANNER
#endif // ACTIVATE_PIN2PORT_TAB

#ifdef ACTIVATE_PIN2PORT_TAB
    m_pinAssignmentDocks = {portsDockWidget, packagePinDockWidget};
#else
    m_pinAssignmentDocks = {portsDockWidget};
#endif
    // Docked as a tab beside the console; show it rather than leave it behind.
    // The tab exists only once the dock layout has run, so raise it after.
    QTimer::singleShot(0, portsDockWidget, &QWidget::raise);

  } else {
    if (saveAction->isEnabled()) {
      auto answer = QMessageBox::question(
          this, "Warning",
          "Pin planner data were modified. Do you want to save it?",
          QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel,
          QMessageBox::Yes);
      if (answer == QMessageBox::No) {
        saveAction->setEnabled(false);
        cleanUpDockWidgets(m_pinAssignmentDocks);
      } else if (answer == QMessageBox::Yes) {
        saveActionTriggered();
        const bool saved = !saveAction->isEnabled();
        if (saved)
          cleanUpDockWidgets(m_pinAssignmentDocks);
        else
          pinAssignmentAction->setChecked(true);
      } else {  // Cancel or close button
        pinAssignmentAction->setChecked(true);
      }
    } else {
      cleanUpDockWidgets(m_pinAssignmentDocks);
    }
  }
  saveToolBar->setHidden(!pinAssignmentAction->isChecked());
  if (!pinAssignmentAction->isChecked()) {
    // cleanup pin planner
    if (m_pinAssignmentCreator) {
      m_pinAssignmentCreator->setParent(nullptr);
      delete m_pinAssignmentCreator;
      m_pinAssignmentCreator = nullptr;
    }
  }
}

void MainWindow::pinAssignmentChanged() {
  for (auto& dock : m_pinAssignmentDocks) {
    if (!dock->windowTitle().endsWith("*")) {
      dock->setWindowTitle(dock->windowTitle() + "*");
    }
  }
  saveAction->setEnabled(true);
}

void MainWindow::ipConfiguratorActionTriggered() {
  if (ipConfiguratorAction->isChecked()) {
    IpConfiguratorCreator creator;
    // Available IPs DockWidget
    auto availableIpsgDockWidget = PrepareTab(
        tr("IP Index"), "availableIpsWidget", creator.GetAvailableIpsWidget(),
        nullptr, Qt::RightDockWidgetArea);
    connect(availableIpsgDockWidget, &DockWidget::closed, ipConfiguratorAction,
            &QAction::trigger);

    m_availableIpsgDockWidget = availableIpsgDockWidget;

    // Get the actual IpCatalogTree
    auto ipsWidgets = m_availableIpsgDockWidget->findChildren<IpCatalogTree*>();
    if (ipsWidgets.count() > 0) {
      m_ipCatalogTree = ipsWidgets[0];

      // Update the IP Config widget when the Available IPs selection changes
      connect(m_ipCatalogTree, &IpCatalogTree::ipReady, this,
              &MainWindow::handleIpTreeSelectionChanged);
      connect(m_ipCatalogTree, &IpCatalogTree::openIpSettings, this,
              [this]() { openIpConfigurationDialog({}, {}, {}); });
    }

    // update the console for input incase the IP system printed any messages
    // which can break the console currently
    m_console->showPrompt();
  } else {
    std::vector<QDockWidget*> docks = {m_availableIpsgDockWidget,
                                       m_ipConfigDockWidget};
    cleanUpDockWidgets(docks);
    m_ipConfigDockWidget = nullptr;
    m_availableIpsgDockWidget = nullptr;
    m_ipCatalogTree = nullptr;
  }
}


// [aurora2#1725 stage P7] see the declaration in main_window.h.
bool MainWindow::loadFloorPlanningData(QString& error)
{
  if (!m_floorPlanningWidget) {
    error = tr("The Floor Planning panel is not open.");
    return false;
  }
  CompilerOpenFPGA_ql* compiler = static_cast<CompilerOpenFPGA_ql*>(m_compiler);

  // [aurora2#1725] The owner table synthesis wrote: the instance tree, the atoms each
  // instance owns and their cell types. Required: without it the tree and every resource
  // figure would be empty, so the panel refuses to open instead. Read the same way as the
  // batch checker reads it (REQ-004). Set before loadNetList()/build() below, which use it.
  fp_v2::OwnerTable table;
  {
    std::string tableError;
    if (!fp_v2::loadOwnerTable(
            fp_v2::floorplanningArtifactOrBare(compiler->ProjManager()->projectPath(),
                                            compiler->ProjManager()->projectName(),
                                            "atomsets.json"),
            table, tableError)) {
      error = tr("Cannot load floorplanning data: %1.").arg(QString::fromStdString(tableError));
      return false;
    }
  }
  fp_v2::RtlInstanceModel rtlModel;
  rtlModel.load(table);

  // [aurora2#1725 stage P4] Merge the verdicts, written by RunValidateInstances() after
  // synthesis. Optional: without them every instance stays "unknown". A malformed file is
  // reported but does not stop the user floorplanning.
  std::filesystem::path validationJsonPath =
      fp_v2::floorplanningArtifact(compiler->ProjManager()->projectPath(),
                                compiler->ProjManager()->projectName(), "validation.json");
  if (!rtlModel.mergeVerdicts(validationJsonPath) &&
      std::filesystem::exists(validationJsonPath)) {
    compiler->Message("Floor Planning: " + rtlModel.error());
  }

  m_floorPlanningWidget->setAtomsPerTile(fp_v2::FloorplanContext::kDefaultAtomsPerTile);
  m_floorPlanningWidget->context().netlistSha256 = table.netlistSha256;
  m_floorPlanningWidget->context().top = table.top;
  m_floorPlanningWidget->context().mergedAtomOwners = table.mergedAtomOwners;
  m_floorPlanningWidget->setOwnAtomCounts(table.ownAtomCounts);
  m_floorPlanningWidget->setAtomNames(table.atomNames);
  m_floorPlanningWidget->setAtomResources(table.atomResources);
  m_floorPlanningWidget->setAtomTypes(table.atomTypes);

  // [aurora2#1725 stage P7] design_resources.json -- per-instance clb/dsp/bram in ONE
  // schema whatever point the flow has reached (floorplanning/design_resources.py, A.13.5).
  // Written by RunDesignResources() at synthesis (tier 1) and placement (tier 2). Must be
  // set before loadNetList() below, which builds the trees and populates every partition:
  // Partition::addElement() reads it as it goes. A missing file leaves the figures at tier
  // 0 -- not an error.
  //
  // Cleared up front rather than only on success, so a missing or unreadable
  // design_resources.json does not keep the figures loaded earlier into this panel.
  m_floorPlanningWidget->setDesignResources(fp_v2::DesignResources{});

  std::filesystem::path designResourcesPath =
      fp_v2::floorplanningArtifact(compiler->ProjManager()->projectPath(),
                                compiler->ProjManager()->projectName(), "design_resources.json");
  if (FileUtils::FileExists(designResourcesPath)) {
    std::ifstream designResourcesStream(designResourcesPath);
    nlohmann::json designResourcesDoc;
    bool parsedOk = true;
    try {
      designResourcesStream >> designResourcesDoc;
    } catch (const std::exception&) {
      parsedOk = false;
    }
    if (parsedOk && designResourcesDoc.contains("tier") &&
        designResourcesDoc["tier"].is_number_integer()) {
      fp_v2::DesignResources resources;
      resources.tier = designResourcesDoc["tier"].get<int>();
      if (designResourcesDoc.contains("tier_name") &&
          designResourcesDoc["tier_name"].is_string()) {
        resources.tierName = designResourcesDoc["tier_name"].get<std::string>();
      }
      if (designResourcesDoc.contains("instances") &&
          designResourcesDoc["instances"].is_object()) {
        const auto& instances = designResourcesDoc["instances"];
        for (auto it = instances.begin(); it != instances.end(); ++it) {
          const auto& entry = it.value();
          if (!entry.is_object()) continue;
          // Read what the tier actually provides and leave the rest at 0: only tier 2
          // has clb_actual.
          fp_v2::DesignResourceEntry resourceEntry;
          auto readInt = [&entry](const char* key, int& target) {
            if (entry.contains(key) && entry[key].is_number_integer()) {
              target = entry[key].get<int>();
            }
          };
          readInt("clb_est", resourceEntry.clbEst);
          readInt("dsp", resourceEntry.dsp);
          readInt("bram", resourceEntry.bram);
          // Tier 2 only. The flag is explicit rather than a sentinel so "not measured"
          // cannot be read as "measured zero" -- before placement, CLBs do not exist yet.
          if (entry.contains("clb_actual") && entry["clb_actual"].is_number_integer()) {
            resourceEntry.clbActual = entry["clb_actual"].get<int>();
            resourceEntry.hasClbActual = true;
          }
          resourceEntry.clbActualShared =
              entry.value("clb_actual_is_shared_count", false);
          resources.instances[it.key()] = resourceEntry;
        }
      }
      m_floorPlanningWidget->setDesignResources(std::move(resources));
    }
  }

  // [aurora2#1725 stage P4] Hand the verdicts to the trees before loadNetList(), which is
  // what builds them: build() grades each row as it goes.
  std::map<std::string, fp_v2::InstanceVerdict> verdicts;
  for (const fp_v2::RtlInstance& instance : rtlModel.instances()) {
    verdicts[instance.path] =
        fp_v2::InstanceVerdict{instance.status, instance.statusReason, instance.notes};
  }
  m_floorPlanningWidget->setInstanceVerdicts(std::move(verdicts));

  // [aurora2#1725 stage P7] Measured placement, when a placement exists. Written by the
  // constraint-compliance stage, so it appears after place and is refreshed by the same
  // reload path as everything else here; absent before then, which leaves every row without
  // a status icon rather than with a wrong one.
  m_floorPlanningWidget->setPlacementVerdicts(fp_v2::loadPlacementVerdicts(
      fp_v2::floorplanningArtifact(compiler->ProjManager()->projectPath(),
                                compiler->ProjManager()->projectName(), "placement.json")));

  // [aurora2#1725] Every instance of the tree, deleted ones included: they are shown greyed
  // out and unselectable rather than dropped, because an instance that silently vanishes
  // from the tree is indistinguishable from a mistyped hierarchy path.
  fp_v2::NaturalStringSet paths;
  for (const fp_v2::RtlInstance& instance : rtlModel.instances()) {
    paths.insert(instance.path);
  }
  // [aurora2#1725 stage P1] Root the tree at the top module. Before loadNetList(), which is
  // what builds it. Without this the top is just another top-level row sitting BESIDE
  // "dut"/"core" -- the same design drawn one way on a flat design (where the top is the
  // only row, so it reads as the root) and another way on a hierarchical one.
  m_floorPlanningWidget->setTopInstance(rtlModel.topInstance());
  m_floorPlanningWidget->loadNetList(paths);

  // QLSettingsManager::getInstance()->getQDCFilePath() returns empty if file doesn't exists, that's why we cannot use it,
  // so we construct path based on json settings location file.
  std::filesystem::path qdcFilePath = StringUtils::replaceAll(QLSettingsManager::getInstance()->settings_json_filepath.string(), ".json", ".qdc");

  m_floorPlanningWidget->setQdcFilePath(qdcFilePath, /*load*/true);

  return true;
}

// [aurora2#1725 stage P7] see the declaration in main_window.h.
void MainWindow::refreshFloorPlanningData()
{
  // Never opens the panel. A compile finishing is not a reason to put a window on screen;
  // this only offers to bring an ALREADY-OPEN one up to date.
  if (!m_floorPlanningWidget) {
    return;
  }
  CompilerOpenFPGA_ql* compiler = static_cast<CompilerOpenFPGA_ql*>(m_compiler);

  // Only ask when there is genuinely newer data to load: a re-synthesised netlist, or
  // better resource figures for the same one (tier 1 after a synthesis, tier 2 after a
  // placement). Another compile that produced nothing newer is not worth interrupting for.
  const fp_v2::FloorplanContext& loaded = m_floorPlanningWidget->context();
  int diskTier = 0;
  {
    std::filesystem::path path =
        fp_v2::floorplanningArtifact(compiler->ProjManager()->projectPath(),
                                compiler->ProjManager()->projectName(), "design_resources.json");
    if (FileUtils::FileExists(path)) {
      std::ifstream stream(path);
      nlohmann::json doc;
      try {
        stream >> doc;
        if (doc.contains("tier") && doc["tier"].is_number_integer()) {
          diskTier = doc["tier"].get<int>();
        }
      } catch (const std::exception&) {
        diskTier = 0;
      }
    }
  }
  const std::string diskSha256 = fp_v2::readNetlistSha256(
      fp_v2::floorplanningArtifactOrBare(compiler->ProjManager()->projectPath(),
                                      compiler->ProjManager()->projectName(), "atomsets.json"));
  const bool netlistChanged = (diskSha256 != loaded.netlistSha256);
  if (!fp_v2::floorplanReloadNeeded(loaded.designResources.tier, loaded.netlistSha256, diskTier,
                                 diskSha256)) {
    return;
  }

  // Reloading repopulates the partitions from the .qdc on disk, so the choice differs by
  // whether there is anything of the user's to lose. Two buttons either way: saving is
  // offered only when there is something to save, rather than presenting a Save that would
  // write nothing and a Discard that would discard nothing.
  const bool dirty = m_floorPlanningWidget->hasUnsavedChanges();

  QMessageBox box(this);
  box.setIcon(QMessageBox::Question);
  box.setWindowTitle(tr("Floor Planning"));
  // [aurora2#1725 stage P7] Name the source that arrived rather than its level number.
  // The reason to interrupt is that the figures got better, which "tier 2" only conveys to
  // someone who already knows the ladder.
  if (netlistChanged) {
    box.setText(tr("The design was re-synthesised; the panel shows the previous netlist."));
  } else {
    const QString arrived = (diskTier >= 2)
                                ? tr("measured from the placement")
                                : tr("counted from the post-synthesis netlist");
    box.setText(tr("More accurate resource data is available: %1.").arg(arrived));
  }
  box.setInformativeText(
      dirty ? tr("Restarting floorplanning reloads the panel from the .qdc on disk, so your "
                 "unsaved changes must be saved first.\n\n"
                 "Saving a .qdc invalidates the compiled stages, so the run that just "
                 "finished will be marked out of date.")
            : tr("Restarting floorplanning reloads the panel so the partitions are measured "
                 "against the design that was just compiled."));

  QPushButton* proceed = box.addButton(
      dirty ? tr("Save QDC and restart floorplanning") : tr("Restart floorplanning"),
      QMessageBox::AcceptRole);
  box.addButton(tr("Cancel"), QMessageBox::RejectRole);
  box.setDefaultButton(proceed);
  box.exec();

  if (box.clickedButton() != proceed) {
    compiler->Message(
        "Floor Planning: keeping the current view. Its resource figures are from before "
        "this compile -- restart floorplanning to refresh them.");
    return;
  }

  if (dirty && !m_floorPlanningWidget->saveUnsavedChanges()) {
    compiler->Message(
        "Floor Planning: the .qdc was not saved, so floorplanning was not restarted and your "
        "edits are kept. Fix what the panel reports, save, then restart floorplanning.");
    return;
  }

  QString error;
  if (!loadFloorPlanningData(error)) {
    // Best-effort: the compile itself succeeded, so a failure to refresh the panel is
    // reported but must not raise a second modal over it.
    compiler->ErrorMessage("Floor Planning: could not restart floorplanning after the "
                           "compile: " + error.toStdString());
  }
}

std::filesystem::path MainWindow::backUpQdc(const std::filesystem::path& qdc,
                                            bool fileIsVersion2)
{
  std::error_code ec;
  const std::string stem = qdc.string() + (fileIsVersion2 ? ".v2." : ".v1.") +
                           QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss").toStdString();
  std::filesystem::path backup = stem + ".bak";
  for (int n = 1; std::filesystem::exists(backup, ec); ++n) {
    backup = stem + "-" + std::to_string(n) + ".bak";
  }
  if (!std::filesystem::copy_file(qdc, backup, ec)) {
    QMessageBox::critical(this, "Floor Planning cannot be started.",
                          QString("%1 was written by %2, and backing it up to %3 failed: %4")
                              .arg(QString::fromStdString(qdc.string()),
                                   fileIsVersion2 ? "Floorplanning v2" : "the legacy Floorplanning",
                                   QString::fromStdString(backup.string()),
                                   QString::fromStdString(ec.message())));
    return {};
  }
  return backup;
}

// Synthesis follows the .qdc version, so a panel asking for its synthesis mode first makes the
// .qdc its own version. set_region names mean different things in the two versions, so they go.
bool MainWindow::rewriteQdcForPanel(bool panelIsVersion2)
{
  const std::filesystem::path qdc =
      std::filesystem::path(StringUtils::replaceAll(
                                QLSettingsManager::getInstance()->settings_json_filepath.string(),
                                ".json", ".qdc"))
          .lexically_normal();
  const std::string header{fp_v2::QdcSerializer::kVersionHeader};
  std::error_code ec;
  const bool empty = !std::filesystem::exists(qdc, ec) || std::filesystem::file_size(qdc, ec) == 0;
  const bool fileIsVersion2 = !empty && fp_v2::QdcSerializer::isVersion2(qdc);
  if (fileIsVersion2 == panelIsVersion2) return true;

  std::filesystem::path backup;
  std::vector<std::string> kept;
  if (!empty) {
    backup = backUpQdc(qdc, fileIsVersion2);
    if (backup.empty()) return false;
    // Whole commands, so a set_region continued over several lines goes as a whole.
    for (const std::string& command : fp_v2::QdcSerializer::readCommands(qdc)) {
      if (fp_v2::QdcSerializer::isVersion2Line(command)) continue;
      if (fp_v2::QdcSerializer::isSetRegionCommand(command)) continue;
      kept.push_back(command);
    }
  }
  std::ofstream out(qdc, std::ios::trunc);
  if (panelIsVersion2) out << header << "\n";
  for (const std::string& line : kept) out << line << "\n";
  out.close();
  if (!out) {
    QMessageBox::critical(this, "Floor Planning cannot be started.",
                          QString("Writing %1 failed.").arg(QString::fromStdString(qdc.string())));
    return false;
  }
  // The synthesis that follows covers the change; the watcher must not start a compile step.
  rememberQdcFile();
  if (empty) return true;

  // The panel's synthesis request already said so; a second modal here would stack on it.
  m_compiler->WarningMessage(
      qdc.filename().string() + " was written by " +
      (fileIsVersion2 ? "Floorplanning v2" : "the legacy Floorplanning") + ". It is now a " +
      (panelIsVersion2 ? "Floorplanning v2" : "legacy Floorplanning") +
      " file, without its set_region commands. The original is backed up as " + backup.string() +
      ".");
  return true;
}

bool MainWindow::backUpQdcOfOtherVersion(bool panelIsVersion2)
{
  const std::filesystem::path qdc =
      std::filesystem::path(StringUtils::replaceAll(
                                QLSettingsManager::getInstance()->settings_json_filepath.string(),
                                ".json", ".qdc"))
          .lexically_normal();
  std::error_code ec;
  if (!std::filesystem::exists(qdc, ec) || std::filesystem::file_size(qdc, ec) == 0) {
    return true;
  }
  const bool fileIsVersion2 = fp_v2::QdcSerializer::isVersion2(qdc);
  if (fileIsVersion2 == panelIsVersion2) {
    return true;
  }

  const std::filesystem::path backup = backUpQdc(qdc, fileIsVersion2);
  if (backup.empty()) return false;

  QMessageBox warning(
      QMessageBox::Warning, "Floorplanning",
      QString("%1 was written by %2.\n\n"
              "This panel loads what it can read from it. Saving rewrites the file "
              "in the %3 format.\n\n"
              "The original is backed up as %4.")
          .arg(QString::fromStdString(qdc.filename().string()),
               fileIsVersion2 ? "Floorplanning v2" : "the legacy Floorplanning",
               panelIsVersion2 ? "Floorplanning v2" : "legacy Floorplanning",
               QString::fromStdString(backup.string())),
      QMessageBox::Ok, this);
  warning.setObjectName("floorplanningQdcVersionWarning");
  warning.exec();
  return true;
}

void MainWindow::closeFloorPlanningLegacy(bool deleteNow)
{
  if (m_floorPlanningLegacyVpr) {
    m_floorPlanningLegacyVpr->disconnect();
    m_floorPlanningLegacyVpr->kill();
    m_floorPlanningLegacyVpr->waitForFinished();
    m_floorPlanningLegacyVpr->deleteLater();
    m_floorPlanningLegacyVpr = nullptr;
  }
  if (m_floorPlanningLegacyWidget) {
    fp::FloorPlanningWidget* floorPlanningWidget = m_floorPlanningLegacyWidget;
    m_floorPlanningLegacyWidget = nullptr;
    floorPlanningWidget->disconnect(this);
    // On application exit the event loop never runs again, so a deferred delete would
    // only happen during teardown (see closeEvent).
    if (deleteNow) {
      delete floorPlanningWidget;
    } else {
      floorPlanningWidget->hide();
      floorPlanningWidget->deleteLater();
    }
  }
  QSignalBlocker sblocker(floorPlanningLegacyAction);
  floorPlanningLegacyAction->setChecked(false);
}

void MainWindow::floorPlanningLegacyActionTriggered()
{
  auto cleanFloorPlanningUI = [this]() {
      closeFloorPlanningLegacy();
  };

  if (floorPlanningLegacyAction->isChecked()) {
    if (refuseWhilePanelOpen(m_floorPlanningWidget, "Floorplanning", "Floorplanning v2")) {
      cleanFloorPlanningUI();
      return;
    }

    CompilerOpenFPGA_ql* compiler = static_cast<CompilerOpenFPGA_ql*>(m_compiler);
    std::filesystem::path postSynthBlifFilePath = compiler->getPostSynthBlifFilePath();
    if (FileUtils::FileExists(postSynthBlifFilePath) &&
        compiler->ownerTableState() == CompilerOpenFPGA_ql::OwnerTableState::Written) {
      QString text = "The last synthesis ran in floorplanning mode for Floorplanning v2. "
                     "It names cells in a way the legacy Floorplanning tool cannot use.\n\n"
                     "Re-run synthesis in standard mode?";
      const std::filesystem::path qdc = QLSettingsManager::getInstance()->getQDCFilePath();
      if (!qdc.empty() && FileUtils::FileExists(qdc) && fp_v2::QdcSerializer::isVersion2(qdc)) {
        text += " The QDC file is a Floorplanning v2 file, so it is first backed up and "
                "rewritten as a legacy file, without its set_region commands.";
      }
      QMessageBox box(QMessageBox::Information, "Floorplanning needs a new synthesis", text,
                      QMessageBox::Cancel, this);
      box.setObjectName("floorplanningLegacySynthesisRequest");
      QPushButton* rerun = box.addButton("Re-run Synthesis", QMessageBox::AcceptRole);
      box.setDefaultButton(rerun);
      box.exec();
      cleanFloorPlanningUI();
      if (box.clickedButton() != rerun) return;
      if (m_taskManager->currentTask()) {
        QMessageBox::information(this, "Floorplanning",
                                 "A task is running. Wait for it to finish, "
                                 "then open Floorplanning again.");
        return;
      }
      if (!rewriteQdcForPanel(/*panelIsVersion2*/false)) return;
      m_taskManager->startTask(SYNTHESIS);
      return;
    }
    if (FileUtils::FileExists(postSynthBlifFilePath)) {

      std::shared_ptr<VprArchitectureFileProfider> archFileProviderPtr = std::make_shared<VprArchitectureFileProfider>(compiler);
      if(archFileProviderPtr->get().empty()) {
        QMessageBox::critical(this, "Floor Planning cannot be started.", "Cannot proceed without VPR Architecture file.");
        cleanFloorPlanningUI();
        return;
      }

      // device_layout.json (QLDeviceLayoutInfo) is the only source of
      // floorplanning geometry now. Anything wrong with its contents is
      // reported by DeviceGridDescriptor below, which names the key it could
      // not read.
      const std::filesystem::path deviceLayoutFile =
          QLDeviceLayoutInfo::deviceLayoutJSONPath();
      QLDeviceManager* device_manager = QLDeviceManager::getInstance();
      const QLDeviceTarget current_device = device_manager->getCurrentDeviceTarget();
      const QLDeviceLayoutSettings layout_settings =
          device_manager->deviceLayoutSettings(current_device);
      const bool deferred = QLDeviceLayoutInfo::layoutIsResolvedDuringPacking(
          layout_settings, current_device);

      // For AUTO/RESOURCES, the file existing is not enough on its own: it
      // only ever gets removed the next time refresh() runs (a device
      // reselect, or Packing itself), so one left over from an earlier,
      // now-invalidated Packing run would otherwise be read as current. The
      // Packing task's own status is what actually says whether this run's
      // geometry is still good.
      Task* packingTask = compiler->GetTaskManager()
                              ? compiler->GetTaskManager()->task(PACKING)
                              : nullptr;
      const bool packingIsGreen =
          (packingTask != nullptr) && (packingTask->status() == TaskStatus::Success);

      if (!FileUtils::FileExists(deviceLayoutFile) || (deferred && !packingIsGreen)) {
        const QString message =
            deferred
                ? QString("This device uses AUTO/RESOURCES layout sizing, so its fabric "
                          "geometry is only known after Packing succeeds. Run Packing "
                          "first, then start Floor Planning again.")
                : QString("device_layout.json not found: %1")
                      .arg(QString::fromStdString(deviceLayoutFile.string()));
        QMessageBox::critical(this, "Floor Planning cannot be started.", message);
        cleanFloorPlanningUI();
        return;
      }
      fp::DeviceGridDescriptorPtr descriptor = std::make_shared<fp::DeviceGridDescriptor>(deviceLayoutFile);

      if (descriptor->hasError()) {
        QMessageBox::critical(this, "Floor Planning cannot be started.", descriptor->error());
        cleanFloorPlanningUI();
        return;
      }

      if (!backUpQdcOfOtherVersion(/*panelIsVersion2*/false)) {
        cleanFloorPlanningUI();
        return;
      }

      if (!m_floorPlanningLegacyWidget) {
        m_floorPlanningLegacyWidget = new fp::FloorPlanningWidget(compiler->ProjManager()->getProjectName());
        m_floorPlanningLegacyWidget->setObjectName("floorPlanningLegacyWindow");

        connect(m_floorPlanningLegacyWidget, &fp::FloorPlanningWidget::closed, this, [cleanFloorPlanningUI]{
          cleanFloorPlanningUI();
        });
        connect(m_floorPlanningLegacyWidget, &fp::FloorPlanningWidget::qdcFileSaved, this, [this, compiler](){
          compiler->onQdcFileSaved();
          rememberQdcFile();
          updateSourceTree();
        });
      
        m_floorPlanningLegacyWidget->setDeviceGridDescriptor(descriptor);

        // vpr proc
        QString vpr_program = "vpr";
        QList<QString> args;
        args.append(QString::fromStdString(archFileProviderPtr->get().string()));
        args.append(QString::fromStdString(postSynthBlifFilePath.string()));
        args.append("--circuit_format");
        args.append("eblif");
        args.append("--timing_analysis");
        args.append("off");
        args.append("--show_arch_resources");

        QProcess* process = new QProcess;
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert("QT_QPA_PLATFORM",
                   QString::fromStdString(Compiler::getQtPlatformPluginFor(
                       Compiler::IsVprGuiCommand(args.join(" ").toStdString()))));
        process->setProcessEnvironment(env);
        const std::filesystem::path projectPath = compiler->ProjManager()->projectPath();
        // Not current_path(): the settings and .qdc paths can be relative to Aurora's own.
        process->setWorkingDirectory(QString::fromStdString(projectPath.string()));
        m_floorPlanningLegacyVpr = process;
        process->start(vpr_program, args);
        //qDebug() << "run" << vpr_program << args.join(" ");

        // non-blocking: once the command executes, use the result and update the device_data structure to store the layout details:
        QObject::connect(process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this, [this, process, projectPath, cleanFloorPlanningUI, archFileProviderPtr](int exitCode) {
          //QDebug() << "vpr netlist dump proc finished" << exitCode;
          if (exitCode == 0) {
            if (m_floorPlanningLegacyWidget) {
              fp::SynthResourceExtractor resourceExtractor;
              std::filesystem::path vprEchoBlifFilePath(projectPath / "atom_netlist.cleaned.echo.blif");
              resourceExtractor.loadAtomNamesFromBlifFile(vprEchoBlifFilePath);
              if (!resourceExtractor.elements().empty()) {
                m_floorPlanningLegacyWidget->loadNetList(resourceExtractor.elements());
                // QLSettingsManager::getInstance()->getQDCFilePath() returns empty if file doesn't exists, that's why we cannot use it,
                // so we construct path based on json settings location file.
                std::filesystem::path qdcFilePath = StringUtils::replaceAll(QLSettingsManager::getInstance()->settings_json_filepath.string(), ".json", ".qdc"); 
      
                m_floorPlanningLegacyWidget->setQdcFilePath(qdcFilePath, /*load*/true);
              } else {
                QMessageBox::critical(this, "Floor Planning cannot be started.", QString("Net list elements are empty. Something wrong with %1?").arg(QString::fromStdString(vprEchoBlifFilePath.string())));
                cleanFloorPlanningUI();
              }
            } else {
              // normally never shouldn't go here
              QMessageBox::critical(this, "Floor Planning cannot be started.", QString("Unknown error"));
              cleanFloorPlanningUI();
            }
          } else {
            QMessageBox::critical(this, "Floor Planning cannot be started.", "VPR cannot dump netlist file");
            cleanFloorPlanningUI();
          }
          if (m_floorPlanningLegacyVpr == process) {
            m_floorPlanningLegacyVpr = nullptr;
          }
          process->deleteLater();
        });
      }
      
      m_floorPlanningLegacyWidget->show();
    } else {
      QMessageBox::critical(this, "Floor Planning cannot be started.", 
        QString("%1 file is missing.\nPlease run SYNTHESIS task first and then activate Floor Planning again.")
        .arg(QString::fromStdString(postSynthBlifFilePath.string())));
      cleanFloorPlanningUI();
    }
  } else {
    if (m_floorPlanningLegacyWidget) {
      if (!m_floorPlanningLegacyWidget->confirmClose()) {
        QSignalBlocker sblocker(floorPlanningLegacyAction);
        floorPlanningLegacyAction->setChecked(true);
        return;
      }
      cleanFloorPlanningUI();
    }
  }
}

// One floorplanning panel at a time, and only closing it frees the other (REQ-004).
bool MainWindow::refuseWhilePanelOpen(QWidget* openPanel, const QString& title,
                                      const QString& openPanelName) {
  if (!openPanel) return false;
  QMessageBox box(QMessageBox::Information, title,
                  openPanelName + " is open. Close it first: only one floorplanning panel "
                                  "can be open at a time.",
                  QMessageBox::Ok, this);
  box.setObjectName("floorplanningOtherPanelOpen");
  box.exec();
  openPanel->raise();
  openPanel->activateWindow();
  return true;
}


void MainWindow::floorPlanningActionTriggered()
{
  auto cleanFloorPlanningUI = [this]() {
      if (m_floorPlanningWidget) {
        m_floorPlanningWidget->hide();
        m_floorPlanningWidget->deleteLater();
        m_floorPlanningWidget = nullptr;
      }
      static_cast<CompilerOpenFPGA_ql*>(m_compiler)->setFloorplanningPanelOpen(false);
      QSignalBlocker sblocker(floorPlanningAction);
      floorPlanningAction->setChecked(false);
  };

  if (floorPlanningAction->isChecked()) {
    if (refuseWhilePanelOpen(m_floorPlanningLegacyWidget, "Floorplanning v2",
                             "The legacy Floorplanning panel")) {
      cleanFloorPlanningUI();
      return;
    }
    if (!m_floorPlanningV2NoticeShown) {
      m_floorPlanningV2NoticeShown = true;
      QMessageBox notice(QMessageBox::Information, "Floorplanning v2",
                         "Floorplanning v2 is experimental and may contain bugs.\n\n"
                         "If it gives you problems, use the legacy tool instead: "
                         "View > Floorplanning.",
                         QMessageBox::Ok, this);
      notice.setObjectName("floorplanningV2ExperimentalNotice");
      notice.exec();
    }
    CompilerOpenFPGA_ql* compiler = static_cast<CompilerOpenFPGA_ql*>(m_compiler);

    // [aurora2#1725] Floorplanning is a post-synthesis activity. Every figure the panel
    // shows -- the atom counts per instance, the resource tiers, each instance's
    // complete/partial/deleted verdict -- is derived from the synthesised netlist, and
    // none of it exists before synthesis has run. Opening earlier used to show an RTL
    // tree with empty columns and an estimate the user could not act on.
    //
    // Gated on the artifact rather than the SYNTHESIS task's in-memory status, matching
    // how Pin Planner gates itself above: a project reopened in a later session has a
    // netlist on disk but no task history, and refusing there would be wrong.
    if (!FileUtils::FileExists(compiler->getPostSynthBlifFilePath())) {
      QMessageBox::critical(this, "Floor Planning cannot be started.",
                            "The post-synthesis netlist is missing. Please run the "
                            "SYNTHESIS task, then open Floorplanning again.");
      cleanFloorPlanningUI();
      return;
    }

    QLDeviceManager* device_manager = QLDeviceManager::getInstance();
    const QLDeviceTarget current_device = device_manager->getCurrentDeviceTarget();
    const QLDeviceLayoutSettings layout_settings =
        device_manager->deviceLayoutSettings(current_device);
    const bool deferred = QLDeviceLayoutInfo::layoutIsResolvedDuringPacking(
        layout_settings, current_device);

    // [aurora2#3068] The panel needs the owner table, which only floorplanning
    // synthesis writes.
    using OwnerTableState = CompilerOpenFPGA_ql::OwnerTableState;
    const OwnerTableState tableState = compiler->ownerTableState();
    if (tableState == OwnerTableState::Unsupported) {
      QMessageBox::critical(
          this, "Floor Planning cannot be started.",
          "This synthesis cannot write the owner table Floor Planning "
          "needs: its synthesis plugin has no -owner_table, or the Yosys "
          "script writes no BLIF (-blif).");
      cleanFloorPlanningUI();
      return;
    }
    if (tableState != OwnerTableState::Written) {
      const bool standardMode = tableState == OwnerTableState::StandardMode;
      const std::filesystem::path qdc =
          QLSettingsManager::getInstance()->getQDCFilePath();
      std::error_code ec;
      const bool hasQdc = !qdc.empty() && std::filesystem::file_size(qdc, ec) > 0 && !ec;
      QString text =
          standardMode
              ? QString("Floor Planning needs synthesis in floorplanning mode, which "
                        "records the RTL instance that owns each cell. Synthesis ran "
                        "in standard mode because %1.\n\n"
                        "Re-run synthesis in floorplanning mode? It can use a few "
                        "more LUTs. %2")
                    .arg(hasQdc ? "the QDC file is a legacy (v1) file"
                                : "the project has no QDC file",
                         hasQdc ? "The QDC file is first backed up and rewritten as a "
                                  "Floorplanning v2 file, without its set_region commands."
                                : "A QDC file with the line \"# version 2.0\" is created "
                                  "first, so synthesis keeps this mode.")
              : "The QDC file is a Floorplanning v2 file, but the last synthesis "
                "ran in standard mode, so it did not record the RTL instance that "
                "owns each cell.\n\n"
                "Re-run synthesis in floorplanning mode? It can use a few "
                "more LUTs.";
      if (deferred) {
        text += "\n\nThis device is sized during Packing, so run Packing "
                "too before opening Floor Planning again.";
      }
      QMessageBox box(QMessageBox::Information,
                      "Floor Planning needs a new synthesis", text,
                      QMessageBox::Cancel, this);
      box.setObjectName("floorplanningSynthesisRequest");
      QPushButton* rerun =
          box.addButton("Re-run Synthesis", QMessageBox::AcceptRole);
      box.setDefaultButton(rerun);
      box.exec();
      cleanFloorPlanningUI();
      if (box.clickedButton() != rerun) return;
      if (m_taskManager->currentTask()) {
        QMessageBox::information(this, "Floor Planning",
                                 "A task is running. Wait for it to finish, "
                                 "then open Floor Planning again.");
        return;
      }
      if (!rewriteQdcForPanel(/*panelIsVersion2*/true)) return;
      m_taskManager->startTask(SYNTHESIS);
      return;
    }

    // [aurora2#1725 stage P7] Everything read from disk now lives in
    // loadFloorPlanningData(), called once the widget below exists, so the post-compile
    // refresh path runs exactly the same load.

    // device_layout.json (QLDeviceLayoutInfo) is the only source of
    // floorplanning geometry now. Anything wrong with its contents is
    // reported by DeviceGridDescriptor below, which names the key it could
    // not read.
    const std::filesystem::path deviceLayoutFile =
        QLDeviceLayoutInfo::deviceLayoutJSONPath();

    // For AUTO/RESOURCES, the file existing is not enough on its own: it
    // only ever gets removed the next time refresh() runs (a device
    // reselect, or Packing itself), so one left over from an earlier,
    // now-invalidated Packing run would otherwise be read as current. The
    // Packing task's own status is what actually says whether this run's
    // geometry is still good.
    Task* packingTask = compiler->GetTaskManager()
                            ? compiler->GetTaskManager()->task(PACKING)
                            : nullptr;
    const bool packingIsGreen =
        (packingTask != nullptr) && (packingTask->status() == TaskStatus::Success);

    if (!FileUtils::FileExists(deviceLayoutFile) || (deferred && !packingIsGreen)) {
      const QString message =
          deferred
              ? QString("This device uses AUTO/RESOURCES layout sizing, so its fabric "
                        "geometry is only known after Packing succeeds. Run Packing "
                        "first, then start Floor Planning again.")
              : QString("device_layout.json not found: %1")
                    .arg(QString::fromStdString(deviceLayoutFile.string()));
      QMessageBox::critical(this, "Floor Planning cannot be started.", message);
      cleanFloorPlanningUI();
      return;
    }

    // device descriptor
    fp_v2::DeviceGridDescriptorPtr descriptor = std::make_shared<fp_v2::DeviceGridDescriptor>(deviceLayoutFile);

    if (descriptor->hasError()) {
      QMessageBox::critical(this, "Floor Planning cannot be started.", descriptor->error());
      cleanFloorPlanningUI();
      return;
    }

    if (!backUpQdcOfOtherVersion(/*panelIsVersion2*/true)) {
      cleanFloorPlanningUI();
      return;
    }

    if (m_floorPlanningWidget) {
      m_floorPlanningWidget->hide();
      m_floorPlanningWidget->deleteLater();
      m_floorPlanningWidget = nullptr;
    }

    // create new floorplanning widget
    // Owned by the main window, but still a window of its own.
    m_floorPlanningWidget =
        new fp_v2::FloorPlanningWidget(compiler->ProjManager()->getProjectName(), this);
    m_floorPlanningWidget->setWindowFlag(Qt::Window);

    connect(m_floorPlanningWidget, &fp_v2::FloorPlanningWidget::closed, this, [cleanFloorPlanningUI]{
      cleanFloorPlanningUI();
    });
    connect(m_floorPlanningWidget, &fp_v2::FloorPlanningWidget::qdcFileSaved, this, [this, compiler](){
      compiler->onQdcFileSaved();
      rememberQdcFile();
      updateSourceTree();
    });

    // [aurora2#1725] What the panel finds goes to the compiler log, alongside the rest of the
    // flow's output, rather than to the terminal where a GUI user never sees it.
    connect(m_floorPlanningWidget, &fp_v2::FloorPlanningWidget::logMessage, this,
            [compiler](const QString& message){
      compiler->Message(message.toStdString());
    });
    // [aurora2#2377] Same destination, warning severity: for findings the user should
    // notice rather than merely have on record.
    connect(m_floorPlanningWidget, &fp_v2::FloorPlanningWidget::warningMessage, this,
            [compiler](const QString& message){
      compiler->WarningMessage(message.toStdString());
    });

    m_floorPlanningWidget->setDeviceGridDescriptor(descriptor);

    compiler->setFloorplanningPanelOpen(true);
    compiler->RefreshFloorplanningReports();
    QString loadError;
    if (!loadFloorPlanningData(loadError)) {
      QMessageBox::critical(this, "Floor Planning cannot be started.", loadError);
      cleanFloorPlanningUI();
      return;
    }


    FOEDAG::GuiTestMode::fixWindowSize(m_floorPlanningWidget);
    m_floorPlanningWidget->show();

  } else {
    if (m_floorPlanningWidget) {
      if (!m_floorPlanningWidget->confirmClose()) {
        QSignalBlocker sblocker(floorPlanningAction);
        floorPlanningAction->setChecked(true);
        return;
      }
      cleanFloorPlanningUI();
    }
  }
}

void MainWindow::newDialogAccepted() {
  if (newProjdialog->GetMode() == Mode::NewProject) {
    const QString strproject = newProjdialog->getProject();
    ReShowWindow(strproject);
  } else {
    sourcesForm->UpdateSrcHierachyTree();
  }
}

void MainWindow::updateSourceTree() {
  if (sourcesForm) {
    sourcesForm->InitSourcesForm();
  }
}

void MainWindow::handleIpTreeSelectionChanged() {
  // Create a config widget based off the current AvailableIps tree selection
  if (m_ipCatalogTree != nullptr) {
    auto items = m_ipCatalogTree->selectedItems();
    if (items.count() > 0) {
      // Create a new config widget for the selected IP
      // Note: passing null for the last 2 args causes a configure instead of a
      // re-configure
      handleIpReConfigRequested(items[0]->text(0), {});
    }
  }
}

void MainWindow::openIpConfigurationDialog(const QString& ipName,
                                           const QString& moduleName,
                                           const QStringList& paramList) {
  QString name{ipName};
  if (name.isEmpty()) {
    auto items = m_ipCatalogTree->selectedItems();
    if (items.count() > 0) name = items[0]->text(0);
  }
  if (!name.isEmpty()) {    
  #ifndef IPCONFIG_UPSTREAM
    std::filesystem::path deviceFile = QLDeviceManager::getInstance()->deviceVariantDirPath() / "vpr.xml.en";
  #else
    sdd::filesystem::path deviceFile = m_compiler->DeviceFile();
    if (m_compiler->DeviceFileLocal())
      deviceFile = Config::Instance()->customDeviceXml();
    if (deviceFile.empty()) deviceFile = Config::Instance()->deviceXml();
  #endif
    DeviceParameters deviceInfo{
        QString::fromStdString(m_projectManager->getTargetDevice()),
        deviceFile};
    IPDialogBox ipDialogBox{deviceInfo, this, name, moduleName, paramList};
    auto result = ipDialogBox.exec();
    if (result == QDialog::Accepted) updateSourceTree();
  }
}

void MainWindow::handleIpReConfigRequested(const QString& ipName,
                                           const QString& moduleName) {
  if (m_ipConfigDockWidget) {
    // remove old config widget
    auto oldWidget = m_ipConfigDockWidget->widget();
    if (oldWidget) delete m_ipConfigDockWidget->widget();
  }
  IpConfigWidget* configWidget = new IpConfigWidget(this, ipName, moduleName);

  // If dock widget has already been created
  if (m_ipConfigDockWidget) {
    // set new config widget
    m_ipConfigDockWidget->setWidget(configWidget);
    m_ipConfigDockWidget->show();
  } else {  // If dock widget hasn't been created
    // Create and place new dockwidget
    m_ipConfigDockWidget =
        PrepareTab(configWidget->windowTitle(), "configureIpsWidget",
                   configWidget, nullptr, Qt::RightDockWidgetArea);
  }
}

void MainWindow::handleRemoveIpRequested(const QString& moduleName) {
  Compiler* compiler{};
  IPGenerator* ipGen{};

  if ((compiler = GlobalSession->GetCompiler()) &&
      (ipGen = compiler->GetIPGenerator())) {
    ipGen->RemoveIPInstance(moduleName.toStdString());
  }

  updateSourceTree();
}

void MainWindow::handleDeleteIpRequested(const QString& moduleName) {
  Compiler* compiler{};
  IPGenerator* ipGen{};

  if ((compiler = GlobalSession->GetCompiler()) &&
      (ipGen = compiler->GetIPGenerator())) {
    ipGen->DeleteIPInstance(moduleName.toStdString());
  }

  updateSourceTree();
}


void MainWindow::handleSimulationIpRequested(const QString& moduleName) {
  Compiler* compiler{};
  IPGenerator* ipGen{};

  if ((compiler = GlobalSession->GetCompiler()) &&
      (ipGen = compiler->GetIPGenerator())) {
    auto module = moduleName.toStdString();
    auto [supported, message] = ipGen->IsSimulateIpSupported(module);
    if (!supported) {
      QMessageBox::critical(this, "IP Simulation",
                            QString::fromStdString(message));
      return;
    }
    ipGen->SimulateIp(module);
  }
  updateSourceTree();
}

void MainWindow::handlewaveFormRequested(const QString& moduleName) {
  Compiler* compiler{};
  IPGenerator* ipGen{};

  if ((compiler = GlobalSession->GetCompiler()) &&
      (ipGen = compiler->GetIPGenerator())) {
    auto module = moduleName.toStdString();
    auto [supported, message] = ipGen->IsSimulateIpSupported(module);
    const QString title{"View waveform"};
    if (!supported) {
      QMessageBox::critical(this, title, QString::fromStdString(message));
      return;
    }
    auto [ok, mes] = ipGen->OpenWaveForm(module);
    if (!ok) QMessageBox::critical(this, title, QString::fromStdString(mes));
  }
}

void MainWindow::handleIpAddToDesignRequested(const QString& moduleName) {
  m_interpreter->evalCmd(
      StringUtils::format("ip_add_to_design %", moduleName.toStdString()));
  
  // Update watcher files on adding ip to design
  DesignFileWatcher::Instance()->updateDesignFileWatchers(m_projectManager);
}

void MainWindow::resetIps() {
  Compiler* compiler{};
  IPGenerator* ipGen{};

  if ((compiler = GlobalSession->GetCompiler()) &&
      (ipGen = compiler->GetIPGenerator())) {
    ipGen->ResetIPList();
  }
}

void MainWindow::updateViewMenu() {
  viewMenu->clear();
  viewMenu->addAction(ipConfiguratorAction);
  viewMenu->addAction(pinAssignmentAction);
  viewMenu->addAction(floorPlanningLegacyAction);
  viewMenu->addAction(floorPlanningAction);
  const QList<QDockWidget*> dockwidgets = findChildren<QDockWidget*>();
  if (!dockwidgets.empty()) {
    viewMenu->addSeparator();
    for (int i = 0; i < dockwidgets.size(); ++i) {
      QDockWidget* dockWidget = dockwidgets.at(i);
      if (layout()->indexOf(dockWidget) == -1) continue;
      viewMenu->addAction(dockWidget->toggleViewAction());
    }
  }
}

void MainWindow::updateTaskTable() {
  if (!m_taskManager) return;
  const bool isPostSynthPure{m_projectManager->projectType() == PostSynth};
  m_taskManager->task(IP_GENERATE)->setEnable(!isPostSynthPure);
  m_taskManager->task(ANALYSIS)->setEnable(!isPostSynthPure);
  m_taskManager->task(SIMULATE_RTL)->setEnable(!isPostSynthPure);
  m_taskManager->task(SYNTHESIS)->setEnable(!isPostSynthPure);
  if (m_taskView && m_taskModel) {
    for (auto taskId : {IP_GENERATE, ANALYSIS, ANALYSIS_CLEAN, SIMULATE_RTL,
                        SIMULATE_RTL_CLEAN, SIMULATE_RTL_SETTINGS, SYNTHESIS,
                        SYNTHESIS_CLEAN, SYNTHESIS_SETTINGS}) {
      int row = m_taskModel->ToRowIndex(taskId);
      m_taskView->setRowHidden(row, isPostSynthPure);
    }
    for (auto taskId : {SIMULATE_BITSTREAM, SIMULATE_BITSTREAM_CLEAN,
                        SIMULATE_BITSTREAM_SETTINGS}) {
      int row = m_taskModel->ToRowIndex(taskId);
      m_taskView->setRowHidden(row, true);
    }
  }
  m_taskManager->task(SIMULATE_BITSTREAM)->setEnable(false);
  //m_taskManager->task(POWER)->setEnable(false);
}

void MainWindow::updateBitstream() {
  bitstreamEnable(bitstreamAction->isChecked());
}

void MainWindow::slotTabChanged(int index) {
  QString strName = TextEditorForm::Instance()->GetTabWidget()->tabText(index);
  SetWindowTitle((index == -1) ? QString() : strName,
                 m_projectManager->getProjectName(), m_projectInfo.name);
}

static std::string QdcFingerprint() {
  const std::filesystem::path qdc = QLSettingsManager::getInstance()->getQDCFilePath();
  if (qdc.empty() || !FileUtils::FileExists(qdc)) return {};
  std::ifstream stream(qdc, std::ios::binary);
  std::ostringstream content;
  content << stream.rdbuf();
  return qdc.string() + '\n' + content.str();
}

void MainWindow::rememberQdcFile() { m_qdcFingerprint = QdcFingerprint(); }

// An edit made outside Aurora is handled before the next task, on this thread.
void MainWindow::checkQdcFile() {
  if (QdcFingerprint() == m_qdcFingerprint) return;
  rememberQdcFile();
  if (!m_compiler || !m_projectManager || m_projectManager->getDesignFiles().empty()) return;
  static_cast<CompilerOpenFPGA_ql*>(m_compiler)->onQdcFileSaved();
}

void MainWindow::handleProjectOpened() {
  // this fires after openProject() has been fired

  // Reloading IPs after full project load as during ReShowWindow, the project
  // path variables haven't been updated yet
  IpConfigurator::ReloadIps();
  // Update tree to show new instances
  updateSourceTree();
  // Update watcher files
  DesignFileWatcher::Instance()->updateDesignFileWatchers(m_projectManager);
  rememberQdcFile();
}

void MainWindow::saveWelcomePageConfig() {
  m_settings.setValue(SHOW_WELCOMEPAGE_KEY, m_showWelcomePage);
  showWelcomePageAction->setChecked(m_showWelcomePage);
}

void MainWindow::recentProjectOpen() {
  auto action = qobject_cast<QAction*>(sender());
  auto project = std::find_if(m_recentProjectsActions.cbegin(),
                              m_recentProjectsActions.cend(),
                              [action](const std::pair<QAction*, QString>& p) {
                                return p.first == action;
                              });
  if (project != m_recentProjectsActions.end()) {
    const QString name = project->second;
    if (!name.isEmpty()) {
      if (!QFileInfo::exists(name)) {
        QMessageBox::critical(this, name,
                              QString{"Project %1 does not exist."}.arg(name));
        saveToRecentSettings(name);  // push on top
        popRecentSetting();
        return;
      }
      openProject(name, false, false);
    }
  }
}

void MainWindow::openProjectSettings() {
  newProjdialog->Reset(Mode::ProjectSettings);
  newProjdialog->open();
}

bool MainWindow::confirmCloseProject() {
  return (QMessageBox::question(
              this, "Close Project?",
              tr("Are you sure you want to close your project?\n"),
              QMessageBox::No | QMessageBox::Yes) == QMessageBox::Yes);
}
bool MainWindow::confirmExitProgram() {
  return (QMessageBox::question(
              this, "Exit Program?",
              tr("Are you sure you want to exit the program?\n"),
              QMessageBox::No | QMessageBox::Yes) == QMessageBox::Yes);
}

void MainWindow::setVisibleRefreshButtons(bool visible) {
  for (auto dock : m_pinAssignmentDocks) {
    auto button = dock->findChild<QPushButton*>("refreshButton");
    if (button) button->setVisible(visible);
  }
}

void MainWindow::pinPlannerSaved() {
  saveAction->setEnabled(false);
  for (auto& dock : m_pinAssignmentDocks) {
    if (dock->windowTitle().endsWith("*")) {
      dock->setWindowTitle(
          dock->windowTitle().mid(0, dock->windowTitle().size() - 1));
    }
  }
  QtUtils::AppendToEventQueue([this]() { setVisibleRefreshButtons(false); });
}
void MainWindow::setStatusAndProgressText(const QString& text) {
  m_progressWidgetLbl->setText("<strong>STATUS</strong> " + text);
  m_progressWidgetLbl->setVisible(!text.isEmpty());
  menuBar()->adjustSize();

  // Duplicate status in the actual window status bar
  statusBar()->showMessage(text);
}

void MainWindow::saveSettings() {
  if (m_taskManager) {
    const auto tasks = m_taskManager->tasks();
    for (const Task* const t : tasks) {
      if (!t->settingsKey().isEmpty()) {
        auto d = FOEDAG::createTaskDialog(t->settingsKey());
        if (d) {
          QDialogButtonBox* btnBox =
              d->findChild<QDialogButtonBox*>(DlgBtnBoxName);
          if (btnBox) btnBox->button(QDialogButtonBox::Ok)->click();
        }
      }
    }
  }
}

void MainWindow::onShowWelcomePage(bool show) {
  m_showWelcomePage = show;
  saveWelcomePageConfig();
}

void MainWindow::startProject(bool simulation) {
  m_session->CmdStack()->clear();
  m_progressWidget->show();
  m_compiler->start();
  m_taskManager->startAll(simulation);
}

void MainWindow::onShowStopMessage(bool showStopCompilationMsg) {
  m_askStopCompilation = showStopCompilationMsg;
  m_settings.setValue(SHOW_STOP_COMPILATION_MESSAGE_KEY, m_askStopCompilation);
}

void MainWindow::bitstreamEnable(bool enable) {
  if (m_taskManager) {
    m_taskManager->task(BITSTREAM)->setEnable(enable);
  }
  m_settings.setValue(BITSTREAM_ENABLE_KEY, enable);
}

void MainWindow::onShowLicenses() {
  auto licensePath = GlobalSession->Context()->DataPath() / LICENSES_DIR;
  if (!FileUtils::FileExists(licensePath)) return;

  LicenseViewer viewer(licensePath, m_projectInfo.name, this);
  centerWidget(viewer);
  viewer.exec();
}
