/*
Copyright 2026 The Foedag team

GPL License

Copyright (c) 2026 The Open-Source FPGA Foundation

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
#include "GuiTestFramework/GuiRecorder.h"

#include <tcl.h>

#include <QAbstractScrollArea>
#include <QAction>
#include <QApplication>
#include <QBuffer>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QLabel>
#include <QTimer>
#include <QIntValidator>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QShortcut>
#include <QTableWidget>
#include <QWheelEvent>
#include <QDockWidget>
#include <QMainWindow>
#include <QTabBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <iostream>
#include <sstream>

#include "FloorPlanning/v2/DeviceGridDescriptor.h"
#include "FloorPlanning/v2/DeviceGridWidget.h"
#include "GuiTestFramework/GuiMilestone.h"
#include "GuiTestFramework/GuiTestCommands.h"
#include "GuiTestFramework/GuiTestHub.h"
#include "GuiTestFramework/GuiTestMode.h"
#include "TextEditor/editor.h"
#include "gtest/gtest.h"

using namespace FOEDAG;

// FloorPlanning_test.cpp: a 32 x 32 grid with DSP and BRAM columns.
fp_v2::DeviceGridDescriptorPtr genTestDescriptor();

namespace {

class GuiRecorderTest : public ::testing::Test {
 protected:
  void SetUp() override {
    GuiTestHub::instance()->enable();
    window.setObjectName("win");
    window.setLayout(new QVBoxLayout);
  }
  void TearDown() override {
    GuiRecorder::instance()->stop();
    GuiTestHub::instance()->disable();
  }

  template <typename W>
  W *add(W *widget, const QString &name) {
    widget->setObjectName(name);
    window.layout()->addWidget(widget);
    return widget;
  }

  // Call once the widgets are shown, so their window.shown is not recorded.
  void record() {
    buffer.open(QIODevice::ReadWrite);
    GuiRecorder *r = GuiRecorder::instance();
    r->setDirsForTest("/work/run", "/opt/aurora");
    r->setClockForTest([this]() { return clock; });
    r->start(&buffer);
  }

  // The recorded lines after the header, without waits unless asked.
  std::string lines(bool waits = false) {
    GuiRecorder::instance()->flush();
    QStringList all =
        QString::fromUtf8(buffer.data()).split('\n', Qt::SkipEmptyParts);
    EXPECT_EQ(all.value(0), "# gui-test: sync");
    EXPECT_EQ(all.value(1), "gui_start");
    QStringList result;
    for (const QString &line : all.mid(2))
      if (waits || !line.startsWith("gui_wait_event")) result << line;
    return result.join("\n").toStdString();
  }

  static std::string join(const QStringList &expected) {
    return expected.join("\n").toStdString();
  }

  QWidget window;
  QBuffer buffer;
  qint64 clock{0};
};

}  // namespace

// A device that takes the first `room` bytes, then refuses, as a full disk does.
class FullDevice : public QBuffer {
 public:
  explicit FullDevice(qint64 room) : m_room{room} {}

 protected:
  qint64 writeData(const char *data, qint64 size) override {
    if (QBuffer::size() + size > m_room) {
      setErrorString("No space left on device");
      return -1;
    }
    return QBuffer::writeData(data, size);
  }

 private:
  qint64 m_room;
};

// A failed write is reported, and nothing after it is written.
TEST(GuiRecorderWrite, ReportsAFailedWriteAndStops) {
  FullDevice device{20};  // room for the header line only
  device.open(QIODevice::WriteOnly);
  std::ostringstream err;
  std::streambuf *saved = std::cerr.rdbuf(err.rdbuf());
  GuiRecorder *r = GuiRecorder::instance();
  r->start(&device);
  r->stop();
  std::cerr.rdbuf(saved);
  EXPECT_EQ(device.data().toStdString(), "# gui-test: sync\n");
  EXPECT_EQ(err.str(),
            "ERROR: recorder: cannot write the recording (No space left on "
            "device); it ends before: gui_start\n");
}

// U-011: each widget type maps to its command.
TEST_F(GuiRecorderTest, WidgetTypesMapToCommands) {
  auto button = add(new QPushButton("Run"), "runButton");
  auto combo = add(new QComboBox, "modeCombo");
  combo->addItems({"fast", "slow mode"});
  auto tree = add(new QTreeWidget, "taskTree");
  tree->setColumnCount(2);
  auto item = new QTreeWidgetItem(tree, {"synth", "done"});
  auto tabs = add(new QTabWidget, "pages");
  tabs->addTab(new QWidget, "General");
  tabs->addTab(new QWidget, "Advanced");
  auto edit = add(new QLineEdit, "nameEdit");
  QAction action{"Exit"};
  action.setObjectName("actionExit");
  window.addAction(&action);
  window.show();
  record();

  QTest::mouseClick(button, Qt::LeftButton);
  QTest::keyClick(combo, Qt::Key_Down);
  QTest::mouseClick(tree->viewport(), Qt::LeftButton, {},
                    tree->visualItemRect(item).center() +
                        QPoint(tree->columnWidth(0), 0));
  QTest::mouseClick(tabs->tabBar(), Qt::LeftButton, {},
                    tabs->tabBar()->tabRect(1).center());
  QTest::keyClicks(edit, "two words");
  QTest::keyClick(edit, Qt::Key_Return);
  {
    GuiRecorder::Frame frame{&action};  // as gui_trigger_action does it
    action.trigger();
  }

  QDialog dialog{&window};
  dialog.setModal(true);
  auto box = new QDialogButtonBox(
      QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
  dialog.show();
  QTest::mouseClick(box->button(QDialogButtonBox::Ok), Qt::LeftButton);
  dialog.show();
  QTest::mouseClick(box->button(QDialogButtonBox::Cancel), Qt::LeftButton);

  EXPECT_EQ(lines(), join({"gui_click runButton",
                                  "gui_select modeCombo {slow mode}",
                                  "gui_select taskTree done -column 1",
                                  "gui_select pages Advanced",
                                  "gui_set_text nameEdit {two words}",
                                  "gui_trigger_action actionExit",
                                  "gui_dialog accept", "gui_dialog reject"}));
}

// A click on a tab of the main window's dock tab bar, which Qt leaves
// unnamed, is recorded by the dock's name.
TEST_F(GuiRecorderTest, DockTabRecordsDockName) {
  QMainWindow main;
  auto console = new QDockWidget("Console", &main);
  console->setObjectName("consoleDock");
  main.addDockWidget(Qt::BottomDockWidgetArea, console);
  auto reports = new QDockWidget("Reports", &main);
  reports->setObjectName("reportsDock");
  main.addDockWidget(Qt::BottomDockWidgetArea, reports);
  main.tabifyDockWidget(console, reports);
  // A reopened project leaves the old dock alive, out of the layout.
  auto stale = new QDockWidget("Reports", &main);
  stale->setObjectName("reportsDock");
  main.addDockWidget(Qt::BottomDockWidgetArea, stale);
  main.removeDockWidget(stale);
  console->raise();
  main.show();
  QTest::qWait(50);
  record();

  QTabBar *bar{nullptr};
  for (QTabBar *b : main.findChildren<QTabBar *>(Qt::FindDirectChildrenOnly))
    if (b->isVisible()) bar = b;
  ASSERT_NE(bar, nullptr);
  ASSERT_EQ(bar->tabText(1), "Reports");
  QTest::mouseClick(bar, Qt::LeftButton, {}, bar->tabRect(1).center());

  EXPECT_EQ(lines(), "gui_click reportsDock -tab");
}

// U-012: an unnamed widget gives a comment and a warning, no gui_* line.
TEST_F(GuiRecorderTest, UnnamedWidgetIsReported) {
  auto button = new QPushButton("Press");
  window.layout()->addWidget(button);
  window.show();
  record();

  std::ostringstream err;
  std::streambuf *old = std::cerr.rdbuf(err.rdbuf());
  QTest::mouseClick(button, Qt::LeftButton);
  const QString recorded = QString::fromStdString(lines());
  std::cerr.rdbuf(old);

  EXPECT_FALSE(recorded.contains('\n')) << recorded.toStdString();
  EXPECT_TRUE(recorded.startsWith("# UNRECORDED: QPushButton Press < "))
      << recorded.toStdString();
  EXPECT_TRUE(recorded.contains("QWidget(win)"));
  EXPECT_NE(err.str().find("WARNING"), std::string::npos);
}

// U-013: paths under the project or install dir use their variables.
TEST_F(GuiRecorderTest, PathsAreRewritten) {
  auto edit = add(new QLineEdit, "pathEdit");
  window.show();
  record();

  for (const char *path : {"/work/run", "/work/run/sub/a b.v",
                           "/opt/aurora/share/x", "/elsewhere/f"}) {
    edit->clear();
    QTest::keyClicks(edit, path);
    QTest::keyClick(edit, Qt::Key_Return);
  }
  EXPECT_EQ(lines(), join({
                "gui_set_text pathEdit $::gui_test::project_dir",
                "gui_set_text pathEdit \"$::gui_test::project_dir/sub/a b.v\"",
                "gui_set_text pathEdit \"$::gui_test::install_dir/share/x\"",
                "# absolute path, not under the project or install directory",
                "gui_set_text pathEdit /elsewhere/f"}));
}

// U-016: one wait per sync milestone kind, for its last occurrence.
TEST_F(GuiRecorderTest, WaitsAreInsertedFromMilestones) {
  auto button = add(new QPushButton("Run"), "runButton");
  window.show();
  record();

  QTest::mouseClick(button, Qt::LeftButton);  // clock 0
  clock = 100;
  GUI_MILESTONE("x.done", "a");
  clock = 200;
  GUI_MILESTONE("y.done", "");
  GUI_MILESTONE("task.started", "");  // info: never waited for
  clock = 10000;
  GUI_MILESTONE("x.done", "a");
  clock = 11000;
  QTest::mouseClick(button, Qt::LeftButton);

  EXPECT_EQ(lines(true), join({"gui_click runButton",
                                      "gui_wait_event y.done -timeout 60000",
                                      "gui_wait_event x.done a -timeout 100000",
                                      "gui_click runButton"}));
}

// Checkpoints (REQ-026) write asserts for the focused widget's value.
TEST_F(GuiRecorderTest, CheckpointWritesAsserts) {
  auto edit = add(new QLineEdit("a \"b\""), "nameEdit");
  auto check = add(new QPushButton("Opt"), "optButton");
  check->setCheckable(true);
  window.show();
  record();

  GuiRecorder::instance()->checkpoint(edit);
  GuiRecorder::instance()->checkpoint(check);
  EXPECT_EQ(lines(),
            join({"gui_assert {[gui_get nameEdit -text] eq \"a \\\"b\\\"\"}",
                  "gui_screenshot recording/01 -widget win",
                  "gui_assert {![gui_get optButton checked]}",
                  "gui_screenshot recording/02 -widget win"}));
}

// Ctrl+Shift+S in a window with no focused widget, such as Floor Planning,
// takes a screenshot of that window.
TEST_F(GuiRecorderTest, CheckpointWithoutFocusShotsActiveWindow) {
  window.show();
  QWidget other;
  other.setObjectName("otherWindow");
  other.show();
  QApplication::setActiveWindow(&other);
  ASSERT_EQ(QApplication::activeWindow(), &other);
  ASSERT_EQ(QApplication::focusWidget(), nullptr);
  record();

  QTest::keyClick(&other, Qt::Key_S, Qt::ControlModifier | Qt::ShiftModifier);
  EXPECT_EQ(lines(),
            join({"gui_screenshot recording/01 -widget otherWindow"}));
}

// The chosen text is recorded even when a handler rebuilds the items, as the
// Pin Planner does when a pin is taken.
TEST_F(GuiRecorderTest, ComboRecordsChosenTextAfterRebuild) {
  auto combo = add(new QComboBox, "pinCombo");
  combo->addItems({"", "p1", "p2", "p3"});
  QObject::connect(combo, &QComboBox::activated, combo, [combo]() {
    const QString chosen = combo->currentText();
    combo->clear();
    combo->addItems({"", "p3", chosen, "p2"});
  });
  window.show();
  record();

  QTest::keyClick(combo, Qt::Key_Down);  // "" -> p1, then p3 is at its index
  EXPECT_EQ(lines(), join({"gui_select pinCombo p1"}));
}

// A double-click on an item replays as one gui_click, not as a select first.
TEST_F(GuiRecorderTest, DoubleClickIsOneLine) {
  auto tree = add(new QTreeWidget, "taskTree");
  auto synth = new QTreeWidgetItem(tree, {"synth"});
  auto place = new QTreeWidgetItem(tree, {"place"});
  window.show();
  record();

  QTest::mouseClick(tree->viewport(), Qt::LeftButton, {},
                    tree->visualItemRect(synth).center());
  QTest::mouseDClick(tree->viewport(), Qt::LeftButton, {},
                     tree->visualItemRect(place).center());
  EXPECT_EQ(lines(), join({"gui_select taskTree synth",
                           "gui_click taskTree -item place -double"}));
}

// The preview window shows the script as it is written, raises no window
// milestone, and input in it is not recorded.
TEST_F(GuiRecorderTest, PreviewShowsScriptAndIsNotRecorded) {
  auto tree = add(new QTreeWidget, "taskTree");
  auto synth = new QTreeWidgetItem(tree, {"synth"});
  window.show();
  QTemporaryDir dir;
  const QString file = dir.filePath("rec.tcl");
  const int shown = GuiTestHub::instance()->count("window.shown", {});
  QString error;
  ASSERT_TRUE(GuiRecorder::instance()->start(file, &error))
      << error.toStdString();
  QWidget *preview = nullptr;
  for (QWidget *w : QApplication::topLevelWidgets())
    if (w->isVisible() && w->windowTitle() == "Recording rec.tcl")
      preview = w;
  ASSERT_NE(preview, nullptr);
  EXPECT_EQ(GuiTestHub::instance()->count("window.shown", {}), shown);
  auto script = preview->findChild<QPlainTextEdit *>();
  auto pending = preview->findChild<QLabel *>();
  ASSERT_TRUE(script && pending);

  QTest::mouseClick(tree->viewport(), Qt::LeftButton, {},
                    tree->visualItemRect(synth).center());
  EXPECT_TRUE(pending->isVisible());
  EXPECT_EQ(pending->text().toStdString(), "gui_select taskTree synth");
  QTest::keyClick(script, Qt::Key_S, Qt::ControlModifier | Qt::ShiftModifier);
  QTest::mouseClick(script->viewport(), Qt::LeftButton);
  EXPECT_TRUE(pending->isVisible()) << "a click in the preview is no new input";

  GuiRecorder::instance()->flush();
  EXPECT_FALSE(pending->isVisible());
  QFile written(file);
  ASSERT_TRUE(written.open(QIODevice::ReadOnly | QIODevice::Text));
  const QString text = QString::fromUtf8(written.readAll());
  EXPECT_EQ(text.toStdString(),
            "# gui-test: sync\ngui_start\ngui_select taskTree synth\n");
  EXPECT_EQ((script->toPlainText() + "\n").toStdString(), text.toStdString());
}

// accept/reject name a button only when no other button has that answer.
TEST_F(GuiRecorderTest, AmbiguousDialogButtonsUseTheirText) {
  window.show();
  record();

  QMessageBox box{QMessageBox::Question, "Save", "Save changes?",
                  QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel,
                  &window};
  box.setModal(true);
  for (auto button : {QMessageBox::Yes, QMessageBox::No, QMessageBox::Cancel}) {
    box.show();
    QTest::mouseClick(box.button(button), Qt::LeftButton);
  }
  // As gui_dialog clicks: the dialog closes before the recorder sees clicked.
  QDialog dialog{&window};
  dialog.setModal(true);
  auto buttons = new QDialogButtonBox(
      QDialogButtonBox::Open | QDialogButtonBox::Cancel, &dialog);
  QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog,
                   &QDialog::accept);
  dialog.show();
  {
    GuiRecorder::Frame frame{&dialog};
    buttons->button(QDialogButtonBox::Open)->click();
  }
  EXPECT_EQ(lines(), join({"gui_dialog accept", "gui_dialog button No",
                           "gui_dialog button Cancel", "gui_dialog accept"}));
}

// A standard button is recorded by its Qt name, which replays on any desktop.
TEST_F(GuiRecorderTest, ARelabelledStandardButtonIsRecordedByItsQtName) {
  window.show();
  record();

  QMessageBox box{QMessageBox::Warning, "Warning", "Discard the changes?",
                  QMessageBox::Discard | QMessageBox::Save | QMessageBox::Cancel,
                  &window};
  box.button(QMessageBox::Discard)->setText("Close without Saving");
  box.setModal(true);
  box.show();
  QTest::mouseClick(box.button(QMessageBox::Discard), Qt::LeftButton);
  EXPECT_EQ(lines(), join({"gui_dialog button Discard"}));
}

// Typing in the text editor is one gui_set_text with the final text; loading
// the file is not recorded.
TEST_F(GuiRecorderTest, EditorTypingIsOneSetText) {
  QTemporaryDir dir;
  const QString file = dir.filePath("x.pcf");
  {
    QFile f{file};
    ASSERT_TRUE(f.open(QIODevice::WriteOnly));
    f.write("a\n");
  }
  auto editor = new Editor(file, FILE_TYPE_UNKOWN);
  window.layout()->addWidget(editor);
  auto button = add(new QPushButton("Run"), "runButton");
  window.show();
  record();

  auto text = editor->findChild<QAbstractScrollArea *>();
  ASSERT_NE(text, nullptr);
  text->setFocus();
  QTest::keyClicks(text, "b[c]");
  editor->reload();
  QTest::mouseClick(button, Qt::LeftButton);
  {
    GuiRecorder::Frame frame{editor};  // as gui_set_text does it
    editor->setText("x\ty\n");
  }
  EXPECT_EQ(lines(), join({"gui_set_text editor_x.pcf \"b\\[c\\]a\\n\"",
                           "gui_click runButton",
                           "gui_set_text editor_x.pcf \"x\\ty\\n\""}));
}

// A click that takes focus from a field finishes the text typed in it. The
// text is written first, as the user typed it first.
TEST_F(GuiRecorderTest, TextFinishedByAClickIsWrittenBeforeIt) {
  auto edit = add(new QLineEdit, "depth");
  auto button = add(new QPushButton("Generate"), "generate");
  window.show();
  record();

  edit->setText("1");
  {
    GuiRecorder::Frame frame{button};  // as gui_click does it
    GuiRecorder::instance()->aboutToClick(button);
    emit edit->editingFinished();
  }
  EXPECT_EQ(lines(), join({"gui_set_text depth 1", "gui_click generate"}));
}

// The wizard's name field starts filled; clearing it is an edit to record.
TEST_F(GuiRecorderTest, ClearedFieldIsRecorded) {
  auto edit = add(new QLineEdit("project_1"), "nameEdit");
  window.show();
  record();

  QTest::keyClick(edit, Qt::Key_A, Qt::ControlModifier);
  QTest::keyClick(edit, Qt::Key_Delete);
  QTest::keyClick(edit, Qt::Key_Return);
  EXPECT_EQ(lines(), join({"gui_set_text nameEdit {}"}));
}

// A password field's text is never written to the recording.
TEST_F(GuiRecorderTest, HiddenFieldTextIsNotRecorded) {
  auto edit = add(new QLineEdit, "passwordEdit");
  edit->setEchoMode(QLineEdit::Password);
  window.show();
  record();

  QTest::keyClicks(edit, "secret");
  QTest::keyClick(edit, Qt::Key_Return);
  EXPECT_EQ(lines(),
            join({"# passwordEdit: a hidden field, its text is not recorded"}));
  EXPECT_FALSE(buffer.data().contains("secret"));
}

// A checkpoint on a password field, named or not, writes no assert on its text.
TEST_F(GuiRecorderTest, HiddenFieldCheckpointIsNotRecorded) {
  auto edit = add(new QLineEdit("secret"), "passwordEdit");
  edit->setEchoMode(QLineEdit::Password);
  auto unnamed = add(new QLineEdit("hush"), "");
  unnamed->setEchoMode(QLineEdit::PasswordEchoOnEdit);
  window.show();
  record();

  GuiRecorder::instance()->checkpoint(edit);
  GuiRecorder::instance()->checkpoint(unnamed);
  EXPECT_EQ(lines(),
            join({"# passwordEdit: a hidden field, its text is not recorded",
                  "gui_screenshot recording/01 -widget win",
                  "# QLineEdit: a hidden field, its text is not recorded",
                  "gui_screenshot recording/02 -widget win"}));
  EXPECT_FALSE(buffer.data().contains("secret"));
  EXPECT_FALSE(buffer.data().contains("hush"));
}

// A field that finishes invalid text on losing focus, and warns in a modal
// box when it does, as the IP Configurator's fields do.
class WarningField : public QLineEdit {
 public:
  WarningField() {
    setValidator(new QIntValidator(4, 64, this));
    connect(this, &QLineEdit::editingFinished, this, [this]() {
      if (!hasAcceptableInput())
        QMessageBox::warning(this, "Invalid", "Invalid value");
    });
  }

 protected:
  void focusOutEvent(QFocusEvent *e) override {
    QLineEdit::focusOutEvent(e);
    if (!hasAcceptableInput()) emit editingFinished();
  }
};

// A user's press on a button takes focus from a field that then warns. The
// box takes the press, so the button is not clicked. The recording must still
// show the click, after the text and before the answer, so it replays.
TEST_F(GuiRecorderTest, PressTakenByAFocusOutWarningIsRecorded) {
  auto edit = add(new WarningField, "depth");
  auto button = add(new QPushButton("Generate"), "generate");
  int clicked = 0;
  QObject::connect(button, &QPushButton::clicked, [&]() { ++clicked; });
  window.show();
  window.activateWindow();
  ASSERT_TRUE(QTest::qWaitForWindowActive(&window));
  record();

  edit->setFocus();
  QTest::keyClicks(edit, "1");
  int answered = 0;
  QTimer answer;
  QObject::connect(&answer, &QTimer::timeout, [&]() {
    auto box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
    if (!box || !box->isVisible()) return;
    ++answered;
    // The user lets go of the button while the box is up.
    QTest::mouseRelease(button, Qt::LeftButton);
    QTest::mouseClick(box->button(QMessageBox::Ok), Qt::LeftButton);
  });
  answer.start(10);
  QTest::mousePress(button, Qt::LeftButton);
  answer.stop();
  EXPECT_EQ(answered, 1);
  EXPECT_EQ(clicked, 0);
  EXPECT_EQ(lines(), join({"gui_set_text depth 1", "gui_click generate",
                           "gui_dialog accept"}));
}

// With a valid value nothing warns: the press reaches the button, and the
// click is recorded once, after the text.
TEST_F(GuiRecorderTest, PressThatMovesFocusIsRecordedOnce) {
  auto edit = add(new WarningField, "depth");
  auto button = add(new QPushButton("Generate"), "generate");
  int clicked = 0;
  QObject::connect(button, &QPushButton::clicked, [&]() { ++clicked; });
  window.show();
  window.activateWindow();
  ASSERT_TRUE(QTest::qWaitForWindowActive(&window));
  record();

  edit->setFocus();
  QTest::keyClicks(edit, "16");
  QTest::mouseClick(button, Qt::LeftButton);
  EXPECT_EQ(clicked, 1);
  EXPECT_EQ(lines(), join({"gui_set_text depth 16", "gui_click generate"}));
}

// The trace writes a command the way the recorder would (G-013).
TEST(GuiRecorderTrace, WritesCommandsAsRecorded) {
  const QByteArray path = (GuiRecorder::projectDir() + "/sub/a b.v").toUtf8();
  const char *argv[] = {"gui_set_text", "editor_x.pcf", "a\nb [c]",
                        path.constData(), "two words"};
  EXPECT_EQ(traceLine(5, argv).toStdString(),
            "gui_set_text editor_x.pcf \"a\\nb \\[c\\]\" "
            "\"$::gui_test::project_dir/sub/a b.v\" {two words}");
}

// A right-click names the item a context menu is for; replay selects it the
// same way before the menu's action runs.
TEST_F(GuiRecorderTest, RightClickOnItemIsRecorded) {
  auto tree = add(new QTreeWidget, "taskTree");
  new QTreeWidgetItem(tree, {"synth"});
  auto place = new QTreeWidgetItem(tree, {"place"});
  window.show();
  record();

  QTest::mouseClick(tree->viewport(), Qt::RightButton, {},
                    tree->visualItemRect(place).center());
  EXPECT_EQ(lines(), join({"gui_click taskTree -item place -button right"}));
}

// A context-menu action is a child of its view and is added to a widget only
// while its menu is open. Triggered without the menu, as in a replay, it is
// still recorded.
TEST_F(GuiRecorderTest, ContextMenuActionWithoutMenuIsRecorded) {
  auto tree = add(new QTreeWidget, "taskTree");
  auto action = new QAction("Remove", tree);
  action->setObjectName("actionRemove");
  window.show();
  record();

  {
    GuiRecorder::Frame frame{action};  // as gui_trigger_action does it
    action->trigger();
  }
  EXPECT_EQ(lines(), join({"gui_trigger_action actionRemove"}));
}

// An unnamed item picked from a context menu, as the task table builds one
// on each right-click, is recorded by its text.
TEST_F(GuiRecorderTest, UnnamedContextMenuItemIsRecordedByText) {
  auto tree = add(new QTreeWidget, "taskTree");
  window.show();
  record();

  auto menu = new QMenu(tree);
  auto logs = new QAction("View &Logs", tree);
  menu->addAction(logs);
  menu->popup(tree->mapToGlobal(QPoint{5, 5}));
  QTest::mouseClick(menu, Qt::LeftButton, {},
                    menu->actionGeometry(logs).center());
  EXPECT_EQ(lines(), join({"gui_menu {View Logs}"}));
}

namespace {

void sendMouse(QWidget *widget, QEvent::Type type, const QPoint &pos,
               Qt::MouseButton button, Qt::MouseButtons buttons) {
  QMouseEvent event{type, QPointF(pos), QPointF(widget->mapToGlobal(pos)),
                    button, buttons, Qt::NoModifier};
  QApplication::sendEvent(widget, &event);
}

void drag(QWidget *widget, const QPoint &from, const QPoint &to,
          Qt::MouseButton button) {
  sendMouse(widget, QEvent::MouseButtonPress, from, button, button);
  sendMouse(widget, QEvent::MouseMove, to, Qt::NoButton, button);
  sendMouse(widget, QEvent::MouseButtonRelease, to, button, Qt::NoButton);
}

}  // namespace

// A point on a tile grid is recorded by its nearest tile, plus the pixel
// offset that gives the same point back. A drag that pans the view gives its
// end from the press tile, since a replay places both ends before the drag.
TEST_F(GuiRecorderTest, GridInputIsRecordedByTile) {
  auto grid = add(new fp_v2::DeviceGridWidget, "fpDeviceGrid");
  grid->setMinimumSize(800, 800);
  grid->constructTiles(genTestDescriptor());
  grid->createNewPartition("p1");
  window.show();
  grid->zoomFit();
  record();

  const QPoint a = grid->tileRect(3, 4).center();
  sendMouse(grid, QEvent::MouseButtonPress, a, Qt::LeftButton, Qt::LeftButton);
  sendMouse(grid, QEvent::MouseButtonRelease, a, Qt::LeftButton, Qt::NoButton);
  grid->setDrawRegionMode(true);
  drag(grid, a, grid->tileRect(6, 2).center() + QPoint(2, -1), Qt::LeftButton);
  const QPoint c = grid->tileRect(12, 12).center();
  drag(grid, c, c + QPoint(40, -30), Qt::RightButton);
  const QPoint d = grid->tileRect(12, 12).center();
  QWheelEvent wheel{QPointF(d), QPointF(grid->mapToGlobal(d)), QPoint{},
                    QPoint{0, 120}, Qt::NoButton, Qt::NoModifier,
                    Qt::NoScrollPhase, false};
  QApplication::sendEvent(grid, &wheel);

  EXPECT_EQ(lines(),
            join({"gui_click fpDeviceGrid -at [gui_fp_tile_pos 3 4]",
                  "gui_drag fpDeviceGrid {*}[gui_fp_tile_pos 3 4] "
                  "{*}[gui_fp_tile_pos 6 2 -offset {2 -1}]",
                  "gui_drag fpDeviceGrid {*}[gui_fp_tile_pos 12 12] "
                  "{*}[gui_fp_tile_pos 12 12 -offset {40 -30}] -button right",
                  "gui_wheel fpDeviceGrid {*}[gui_fp_tile_pos 12 12] 1"}));
}

// The middle button and the arrow keys pan the grid. They are recorded as such,
// and replay as a pan: with Add region on, a left drag would draw a region.
TEST_F(GuiRecorderTest, MiddleButtonAndArrowKeyPansRecordAndReplay) {
  auto grid = add(new fp_v2::DeviceGridWidget, "fpDeviceGrid");
  grid->setMinimumSize(800, 800);
  grid->constructTiles(genTestDescriptor());
  grid->createNewPartition("p1");
  window.show();
  grid->zoomFit();
  grid->setDrawRegionMode(true);
  int drawn = 0;
  QObject::connect(grid, &fp_v2::DeviceGridWidget::regionDrawn,
                   [&drawn]() { ++drawn; });
  const QRect start = grid->tileRect(0, 0);
  record();

  const QPoint c = grid->tileRect(12, 12).center();
  drag(grid, c, c + QPoint(40, -30), Qt::MiddleButton);
  QTest::keyClick(grid, Qt::Key_Left);
  QTest::keyClick(grid, Qt::Key_Up, Qt::KeypadModifier);
  const QRect panned = grid->tileRect(0, 0);
  ASSERT_NE(panned, start);
  EXPECT_EQ(drawn, 0);
  const std::string recorded = lines();
  EXPECT_EQ(recorded,
            join({"gui_drag fpDeviceGrid {*}[gui_fp_tile_pos 12 12] "
                  "{*}[gui_fp_tile_pos 12 12 -offset {40 -30}] -button middle",
                  "gui_key fpDeviceGrid Left", "gui_key fpDeviceGrid Up"}));

  grid->zoomFit();
  ASSERT_EQ(grid->tileRect(0, 0), start);
  Tcl_Interp *interp = Tcl_CreateInterp();
  registerGuiTestCommands(interp);
  for (const QString &line : QString::fromStdString(recorded).split('\n'))
    EXPECT_EQ(Tcl_Eval(interp, line.toUtf8().constData()), TCL_OK)
        << line.toStdString() << ": " << Tcl_GetStringResult(interp);
  EXPECT_EQ(grid->tileRect(0, 0), panned);
  EXPECT_EQ(drawn, 0);
  Tcl_DeleteInterp(interp);
}

// Each tile's centre is rounded to a pixel, so a step measured over one tile
// drifts across the grid. A click on a far tile still names that tile.
TEST_F(GuiRecorderTest, AFarGridPointIsRecordedByItsNearestTile) {
  auto grid = add(new fp_v2::DeviceGridWidget, "fpDeviceGrid");
  grid->constructTiles(genTestDescriptor());
  window.show();
  auto oneTileStepMisnames = [&](int tile) {
    const QPoint origin = grid->tileRect(0, 0).center();
    const QPoint step = grid->tileRect(1, 1).center() - origin;
    const QPoint far = grid->tileRect(tile, tile).center() - origin;
    return step.x() && step.y() &&
           (qRound(double(far.x()) / step.x()) != tile ||
            qRound(double(far.y()) / step.y()) != tile);
  };
  bool found = false;
  for (int side = 600; side < 1000 && !found; ++side) {
    grid->setFixedSize(side, side);
    QApplication::processEvents();
    grid->zoomFit();
    found = grid->width() == side && oneTileStepMisnames(30);
  }
  ASSERT_TRUE(found) << "no size where one tile's step misnames tile 30";
  record();

  const QPoint far = grid->tileRect(30, 30).center();
  sendMouse(grid, QEvent::MouseButtonPress, far, Qt::LeftButton, Qt::LeftButton);
  sendMouse(grid, QEvent::MouseButtonRelease, far, Qt::LeftButton, Qt::NoButton);
  EXPECT_EQ(lines(), "gui_click fpDeviceGrid -at [gui_fp_tile_pos 30 30]");
}

// A touchpad turns the wheel in parts of a notch. Turns in a row are one
// gui_wheel, which zooms as far; a part of a notch left over is unrecorded.
TEST_F(GuiRecorderTest, WheelTurnsInARowAreOneGuiWheel) {
  auto grid = add(new fp_v2::DeviceGridWidget, "fpDeviceGrid");
  grid->setMinimumSize(800, 800);
  grid->constructTiles(genTestDescriptor());
  window.show();
  grid->zoomFit();
  record();

  auto turn = [&](const QPoint &at, int units) {
    QWheelEvent wheel{QPointF(at), QPointF(grid->mapToGlobal(at)), QPoint{},
                      QPoint{0, units}, Qt::NoButton, Qt::NoModifier,
                      Qt::NoScrollPhase, false};
    QApplication::sendEvent(grid, &wheel);
  };
  const QPoint d = grid->tileRect(12, 12).center();
  for (int i = 0; i < 4; ++i) turn(d, 30);
  const QRect quarters = grid->tileRect(0, 0);
  const QPoint a = grid->tileRect(3, 4).center();
  sendMouse(grid, QEvent::MouseButtonPress, a, Qt::LeftButton, Qt::LeftButton);
  sendMouse(grid, QEvent::MouseButtonRelease, a, Qt::LeftButton, Qt::NoButton);
  turn(a, 180);

  EXPECT_EQ(lines(),
            join({"gui_wheel fpDeviceGrid {*}[gui_fp_tile_pos 12 12] 1",
                  "gui_click fpDeviceGrid -at [gui_fp_tile_pos 3 4]",
                  "gui_wheel fpDeviceGrid {*}[gui_fp_tile_pos 3 4] 1",
                  "# UNRECORDED: a wheel turn of 0.5 notch on fpDeviceGrid; "
                  "gui_wheel turns whole notches"}));
  grid->zoomFit();
  turn(d, 120);
  EXPECT_EQ(grid->tileRect(0, 0), quarters)
      << "one notch zooms as far as four quarter notches";
}

// The grid zooms about the pointer, so turns at two points are two gui_wheel.
TEST_F(GuiRecorderTest, WheelTurnsAtTwoPointsAreTwoGuiWheels) {
  auto grid = add(new fp_v2::DeviceGridWidget, "fpDeviceGrid");
  grid->setMinimumSize(800, 800);
  grid->constructTiles(genTestDescriptor());
  window.show();
  grid->zoomFit();
  record();

  auto turn = [&](const QPoint &at) {
    QWheelEvent wheel{QPointF(at), QPointF(grid->mapToGlobal(at)), QPoint{},
                      QPoint{0, 120}, Qt::NoButton, Qt::NoModifier,
                      Qt::NoScrollPhase, false};
    QApplication::sendEvent(grid, &wheel);
  };
  turn(grid->tileRect(3, 4).center());
  turn(grid->tileRect(5, 5).center());

  EXPECT_EQ(lines(),
            join({"gui_wheel fpDeviceGrid {*}[gui_fp_tile_pos 3 4] 1",
                  "gui_wheel fpDeviceGrid {*}[gui_fp_tile_pos 5 5] 1"}));
}

// A click on an item's checkbox, or with Ctrl held, does more than select it.
TEST_F(GuiRecorderTest, CheckboxAndCtrlClicksOnItemsAreClicks) {
  auto tree = add(new QTreeWidget, "rtlTree");
  tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
  auto mul = new QTreeWidgetItem(tree, {"u_mul0"});
  mul->setFlags(mul->flags() | Qt::ItemIsUserCheckable);
  mul->setCheckState(0, Qt::Unchecked);
  auto mem = new QTreeWidgetItem(tree, {"u_mem"});
  window.show();
  record();

  QTest::mouseClick(tree->viewport(), Qt::LeftButton, {},
                    checkIndicatorRect(tree, tree->model()->index(0, 0)).center());
  QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::ControlModifier,
                    tree->visualItemRect(mem).center());
  EXPECT_EQ(mul->checkState(0), Qt::Checked);
  EXPECT_EQ(lines(), join({"gui_click rtlTree -item u_mul0 -check",
                           "gui_click rtlTree -item u_mem -ctrl"}));
}

// A press on a tree item's arrow expands or collapses it. After the user
// scrolls a tree, its next clicked item is scrolled to first.
TEST_F(GuiRecorderTest, ArrowClicksAndScrollingBeforeAClickAreRecorded) {
  auto tree = add(new QTreeWidget, "rtlTree");
  tree->setFixedHeight(120);
  auto top = new QTreeWidgetItem(tree, {"top"});
  for (int i = 0; i < 40; ++i) new QTreeWidgetItem(top, {QString("u_%1").arg(i)});
  window.show();
  record();

  const QModelIndex topIndex = tree->model()->index(0, 0);
  QTest::mouseClick(tree->viewport(), Qt::LeftButton, {},
                    branchIndicatorRect(tree, topIndex).center());
  ASSERT_TRUE(tree->isExpanded(topIndex));
  const QPoint middle = tree->viewport()->rect().center();
  QWheelEvent wheel{QPointF(middle), QPointF(tree->viewport()->mapToGlobal(middle)),
                    QPoint{}, QPoint{0, -1200}, Qt::NoButton, Qt::NoModifier,
                    Qt::NoScrollPhase, false};
  QApplication::sendEvent(tree->viewport(), &wheel);
  QTreeWidgetItem *shown = tree->itemAt(middle);
  ASSERT_NE(shown, nullptr);
  ASSERT_NE(shown->text(0), "u_0");
  QTest::mouseClick(tree->viewport(), Qt::LeftButton, {}, middle);
  EXPECT_EQ(lines(), join({"gui_click rtlTree -item top -expand",
                           "gui_scroll_to rtlTree " + shown->text(0),
                           "gui_select rtlTree " + shown->text(0)}));
}

// A scroll by a key is not replayed either, so the next clicked item is
// scrolled to first.
TEST_F(GuiRecorderTest, AKeyScrollBeforeAClickIsRecorded) {
  auto tree = add(new QTreeWidget, "rtlTree");
  tree->setHeaderHidden(true);
  tree->setFixedHeight(120);
  for (int i = 0; i < 40; ++i) new QTreeWidgetItem(tree, {QString("u_%1").arg(i)});
  // Without a current item, End only makes the first item current.
  tree->setCurrentItem(tree->topLevelItem(0));
  window.show();
  record();

  QTest::keyClick(tree, Qt::Key_End);
  ASSERT_GT(tree->verticalScrollBar()->value(), 0);
  const QPoint middle = tree->viewport()->rect().center();
  QTreeWidgetItem *shown = tree->itemAt(middle);
  ASSERT_NE(shown, nullptr);
  QTest::mouseClick(tree->viewport(), Qt::LeftButton, {}, middle);
  EXPECT_EQ(lines(), join({"gui_scroll_to rtlTree " + shown->text(0),
                           "gui_select rtlTree " + shown->text(0)}));
}

// A recording opens its windows at the replay's size, so the rows it sees are
// the rows a replay sees.
TEST_F(GuiRecorderTest, ARecordingHasTheReplayWindowSize) {
  QWidget other;
  other.resize(700, 500);
  GuiTestMode::fixWindowSize(&other);
  EXPECT_EQ(other.size(), QSize(700, 500));
  record();
  GuiTestMode::fixWindowSize(&other);
  EXPECT_EQ(other.size(),
            QSize(GuiTestMode::kWindowWidth, GuiTestMode::kWindowHeight));
}

// A click on the shown strip of a row whose middle is below the view scrolls
// the view to it, so the replay scrolls to it first, and the line replays.
TEST_F(GuiRecorderTest, AClickOnACutOffRowIsScrolledToFirst) {
  auto tree = add(new QTreeWidget, "rtlTree");
  tree->setHeaderHidden(true);
  for (int i = 0; i < 40; ++i) new QTreeWidgetItem(tree, {QString("u_%1").arg(i)});
  const int row = tree->visualItemRect(tree->topLevelItem(0)).height();
  tree->setFixedHeight(5 * row + row / 4 + 2 * tree->frameWidth());
  window.show();
  record();

  QTreeWidgetItem *cut = tree->topLevelItem(5);
  const QRect rect = tree->visualItemRect(cut);
  ASSERT_LT(rect.top(), tree->viewport()->height());
  ASSERT_GT(rect.center().y(), tree->viewport()->height());
  QTest::mouseClick(tree->viewport(), Qt::LeftButton, {},
                    QPoint(rect.center().x(), rect.top() + 1));
  ASSERT_EQ(tree->currentItem(), cut);
  EXPECT_EQ(lines(), join({"gui_scroll_to rtlTree u_5", "gui_select rtlTree u_5"}));

  tree->scrollToTop();
  tree->setCurrentItem(tree->topLevelItem(0));
  Tcl_Interp *interp = Tcl_CreateInterp();
  registerGuiTestCommands(interp);
  for (const char *line : {"gui_scroll_to rtlTree u_5", "gui_select rtlTree u_5"})
    EXPECT_EQ(Tcl_Eval(interp, line), TCL_OK) << line << ": " << Tcl_GetStringResult(interp);
  EXPECT_EQ(tree->currentItem(), cut);
  Tcl_DeleteInterp(interp);
}

// Return is a gui_key where it does more than finish the text: in an item
// view's in-place editor, and in a field that opts in. A shortcut is a gui_key
// on its window.
TEST_F(GuiRecorderTest, ReturnThatActsAndShortcutsAreKeys) {
  auto table = add(new QTableWidget(1, 1), "partitions");
  table->setItem(0, 0, new QTableWidgetItem("p1"));
  auto find = add(new QLineEdit, "findAtom");
  find->setProperty(kRecordReturnProperty, true);
  QShortcut save{QKeySequence::Save, &window};
  window.show();
  window.activateWindow();
  ASSERT_TRUE(QTest::qWaitForWindowActive(&window));
  record();

  table->editItem(table->item(0, 0));
  auto editor = table->findChild<QLineEdit *>();
  ASSERT_NE(editor, nullptr);
  editor->setObjectName("nameEditor");
  editor->clear();
  QTest::keyClicks(editor, "p2");
  QTest::keyClick(editor, Qt::Key_Return);
  QTest::keyClicks(find, "mult");
  QTest::keyClick(find, Qt::Key_Return);
  QTest::keyClick(find, Qt::Key_S, Qt::ControlModifier);

  EXPECT_EQ(lines(), join({"gui_set_text nameEditor p2", "gui_key nameEditor Return",
                           "gui_set_text findAtom mult", "gui_key findAtom Return",
                           "gui_key win Ctrl+S"}));
}
