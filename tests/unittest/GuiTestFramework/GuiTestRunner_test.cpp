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
#include "GuiTestFramework/GuiTestRunner.h"

#include <tcl.h>

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDialog>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QIntValidator>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTextBlock>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <functional>
#include <iostream>
#include <sstream>

#include "GuiTestFramework/GuiTestCommands.h"
#include "GuiTestFramework/GuiTestHub.h"
#include "GuiTestFramework/GuiTestScriptView.h"
#include "gtest/gtest.h"

using namespace FOEDAG;

namespace {

class KeyCounter : public QObject {
 public:
  int presses{0};

 protected:
  bool eventFilter(QObject *, QEvent *event) override {
    if (event->type() == QEvent::KeyPress) ++presses;
    return false;
  }
};

}  // namespace

// U-019
TEST(GuiTestSpaceGate, OpensOnlyOnSpaceAndSwallowsIt) {
  QPushButton button{"button"};
  button.show();
  button.setFocus();
  int clicks = 0;
  QObject::connect(&button, &QPushButton::clicked, [&clicks]() { ++clicks; });
  KeyCounter counter;
  button.installEventFilter(&counter);

  GuiTestSpaceGate gate;
  gate.arm();
  QTest::keyClick(&button, Qt::Key_A);
  EXPECT_FALSE(gate.isOpen());
  EXPECT_EQ(counter.presses, 1) << "another key reaches the widget";

  QTest::keyClick(&button, Qt::Key_Space);
  EXPECT_TRUE(gate.isOpen());
  EXPECT_EQ(counter.presses, 1) << "the Space is swallowed";

  gate.arm();
  EXPECT_FALSE(gate.isOpen());
  QTest::keyClick(&button, Qt::Key_Space);
  EXPECT_TRUE(gate.isOpen());
  EXPECT_EQ(clicks, 0);

  // Not armed: Space reaches the button again, so the checks above can fail.
  QTest::keyClick(&button, Qt::Key_Space);
  EXPECT_EQ(clicks, 1);
}

// U-019, timeout
TEST(GuiTestSpaceGate, OpensAfterTimeoutWithoutSpace) {
  // Wide margins: a busy runner may wake late from any wait.
  GuiTestSpaceGate gate{1000};
  QElapsedTimer clock;
  clock.start();
  gate.arm();
  EXPECT_FALSE(gate.isOpen());
  QTest::qWait(100);
  EXPECT_FALSE(gate.isOpen()) << "open after " << clock.elapsed() << " ms";
  while (!gate.isOpen() && clock.elapsed() < 10000) QTest::qWait(10);
  EXPECT_TRUE(gate.isOpen());
  EXPECT_GE(clock.elapsed(), 1000);
  gate.arm();
  EXPECT_FALSE(gate.isOpen()) << "each arming starts a new wait";

  GuiTestSpaceGate spaceOnly;  // default -1
  spaceOnly.arm();
  QTest::qWait(250);
  EXPECT_FALSE(spaceOnly.isOpen());

  GuiTestSpaceGate immediate{0};
  immediate.arm();
  EXPECT_TRUE(immediate.isOpen());
}

// An action waits for its widget when it exists but is not shown yet, as a
// dock opened by the previous action is; an unknown name fails at once.
TEST(GuiTestCommands, ActionWaitsForHiddenWidget) {
  QWidget window;
  auto button = new QPushButton("Late", &window);
  button->setObjectName("lateButton");
  button->hide();
  window.show();
  int clicks = 0;
  QObject::connect(button, &QPushButton::clicked, [&]() { ++clicks; });
  QTimer::singleShot(100, button, &QWidget::show);

  Tcl_Interp *interp = Tcl_CreateInterp();
  registerGuiTestCommands(interp);
  EXPECT_EQ(Tcl_Eval(interp, "gui_click lateButton"), TCL_OK)
      << Tcl_GetStringResult(interp);
  EXPECT_EQ(clicks, 1);

  QElapsedTimer elapsed;
  elapsed.start();
  EXPECT_EQ(Tcl_Eval(interp, "gui_click noSuchButton"), TCL_ERROR);
  EXPECT_LT(elapsed.elapsed(), 1000);
  Tcl_DeleteInterp(interp);
}

// A dock behind another dock's tab is hidden to a user, though Qt keeps it
// visible off screen. gui_click -tab brings it to the front, as a user does.
TEST(GuiTestCommands, DockBehindTabIsHiddenUntilItsTabIsClicked) {
  QMainWindow main;
  main.setCentralWidget(new QWidget);
  auto console = new QDockWidget("Console", &main);
  console->setObjectName("consoleDock");
  console->setWidget(new QLabel("console"));
  main.addDockWidget(Qt::BottomDockWidgetArea, console);
  auto reports = new QDockWidget("Reports", &main);
  reports->setObjectName("reportsDock");
  auto tree = new QTreeWidget;
  tree->setObjectName("reportsTree");
  new QTreeWidgetItem(tree, {"Synthesis report"});
  reports->setWidget(tree);
  main.addDockWidget(Qt::BottomDockWidgetArea, reports);
  main.tabifyDockWidget(console, reports);
  // A reopened project leaves the old dock alive, out of the layout.
  auto stale = new QDockWidget("Reports", &main);
  stale->setObjectName("reportsDock");
  main.addDockWidget(Qt::BottomDockWidgetArea, stale);
  main.removeDockWidget(stale);
  console->raise();
  main.resize(800, 600);
  main.show();
  QTest::qWait(50);
  int opened = 0;
  QObject::connect(tree, &QTreeWidget::itemDoubleClicked, [&]() { ++opened; });

  Tcl_Interp *interp = Tcl_CreateInterp();
  registerGuiTestCommands(interp);
  auto eval = [&](const char *script) {
    const int rc = Tcl_Eval(interp, script);
    return std::make_pair(rc, std::string(Tcl_GetStringResult(interp)));
  };
  ASSERT_TRUE(tree->isVisible()) << "Qt keeps the dock behind the tab visible";
  EXPECT_EQ(eval("gui_get reportsTree visible"), std::make_pair(TCL_OK, std::string("0")));

  EXPECT_EQ(eval("gui_click reportsDock -tab").first, TCL_OK);
  EXPECT_EQ(eval("gui_get reportsTree visible"), std::make_pair(TCL_OK, std::string("1")));
  EXPECT_EQ(eval("gui_click reportsTree -item {Synthesis report} -double").first, TCL_OK)
      << Tcl_GetStringResult(interp);
  EXPECT_EQ(opened, 1);

  EXPECT_EQ(eval("gui_click consoleDock -tab").first, TCL_OK);
  EXPECT_EQ(eval("gui_get reportsTree visible"), std::make_pair(TCL_OK, std::string("0")));

  EXPECT_EQ(eval("gui_click noSuchDock -tab"),
            std::make_pair(TCL_ERROR,
                           std::string("gui_click noSuchDock -tab: no dock named 'noSuchDock'")));
  EXPECT_EQ(eval("gui_click reportsDock -tab -double").first, TCL_ERROR);
  Tcl_DeleteInterp(interp);
}

// gui_get -columns lists an item view's column headers, which -items leaves out.
TEST(GuiTestCommands, GetColumnsListsHeaders) {
  QTreeWidget tree;
  tree.setObjectName("reportTable");
  tree.setHeaderLabels({"Block type", "Number of blocks"});
  new QTreeWidgetItem(&tree, {"clb", "3"});
  QLabel label{"no columns"};
  label.setObjectName("plainLabel");
  tree.show();
  label.show();

  Tcl_Interp *interp = Tcl_CreateInterp();
  registerGuiTestCommands(interp);
  ASSERT_EQ(Tcl_Eval(interp, "gui_get reportTable -columns"), TCL_OK)
      << Tcl_GetStringResult(interp);
  EXPECT_STREQ(Tcl_GetStringResult(interp), "{Block type} {Number of blocks}");
  ASSERT_EQ(Tcl_Eval(interp, "gui_get reportTable -items"), TCL_OK);
  EXPECT_STREQ(Tcl_GetStringResult(interp), "clb 3");
  EXPECT_EQ(Tcl_Eval(interp, "gui_get plainLabel -columns"), TCL_ERROR);
  EXPECT_STREQ(Tcl_GetStringResult(interp), "gui_get plainLabel: QLabel has no columns");
  Tcl_DeleteInterp(interp);
}

// A file dialog rewrites a typed path to the bare file name unless its field
// has focus. gui_set_text types with focus, as a user does, even when another
// window is active, such as the replay window after Run.
TEST(GuiTestCommands, SetTextInFileDialogKeepsPath) {
  QTemporaryDir dir;
  const QString file = dir.filePath("demo.ospr");
  QFile{file}.open(QIODevice::WriteOnly);
  QWidget other;
  other.show();
  QFileDialog dialog{nullptr, "Open", dir.path()};
  dialog.setOption(QFileDialog::DontUseNativeDialog);
  dialog.show();
  QTest::qWait(500);  // the dialog lists the directory in the background
  QApplication::setActiveWindow(&other);
  ASSERT_EQ(QApplication::activeWindow(), &other);

  Tcl_Interp *interp = Tcl_CreateInterp();
  registerGuiTestCommands(interp);
  const QByteArray command = "gui_set_text fileNameEdit " + file.toUtf8();
  EXPECT_EQ(Tcl_Eval(interp, command.constData()), TCL_OK)
      << Tcl_GetStringResult(interp);
  Tcl_DeleteInterp(interp);
}

// Each edit of the first field rebuilds the form, as the IP parameters do:
// the new fields are shown by a queued call, and the old ones deleted later.
// The next action must type into the new field, not the old one.
TEST(GuiTestCommands, SetTextFindsFieldOfRebuiltForm) {
  QWidget window;
  auto layout = new QVBoxLayout(&window);
  QLineEdit *second{nullptr};
  QWidget *form{nullptr};
  std::function<void()> build = [&]() {
    if (form) {
      layout->removeWidget(form);
      form->deleteLater();
    }
    form = new QWidget;
    auto formLayout = new QVBoxLayout(form);
    auto first = new QLineEdit;
    first->setObjectName("first");
    second = new QLineEdit;
    second->setObjectName("second");
    formLayout->addWidget(first);
    formLayout->addWidget(second);
    layout->addWidget(form);
    QObject::connect(first, &QLineEdit::editingFinished, &window,
                     [&]() { build(); });
  };
  build();
  window.show();
  QTest::qWait(50);

  Tcl_Interp *interp = Tcl_CreateInterp();
  registerGuiTestCommands(interp);
  ASSERT_EQ(Tcl_Eval(interp, "gui_set_text first 12"), TCL_OK)
      << Tcl_GetStringResult(interp);
  ASSERT_EQ(Tcl_Eval(interp, "gui_set_text second 500"), TCL_OK)
      << Tcl_GetStringResult(interp);
  EXPECT_EQ(second->text(), "500");
  Tcl_DeleteInterp(interp);
}

// Qt finishes an edit only when the validator accepts the text; a rejected
// value leaves the field invalid without editingFinished.
TEST(GuiTestCommands, SetTextFinishesOnlyAcceptableEdits) {
  QWidget window;
  auto edit = new QLineEdit(&window);
  edit->setObjectName("depth");
  edit->setValidator(new QIntValidator(4, 64, edit));
  int finished = 0;
  QObject::connect(edit, &QLineEdit::editingFinished, [&]() { ++finished; });
  window.show();

  Tcl_Interp *interp = Tcl_CreateInterp();
  registerGuiTestCommands(interp);
  ASSERT_EQ(Tcl_Eval(interp, "gui_set_text depth 1"), TCL_OK)
      << Tcl_GetStringResult(interp);
  EXPECT_EQ(finished, 0);
  ASSERT_EQ(Tcl_Eval(interp, "gui_set_text depth 16"), TCL_OK)
      << Tcl_GetStringResult(interp);
  EXPECT_EQ(finished, 1);
  Tcl_DeleteInterp(interp);
}

// A field that warns in a modal dialog when it loses focus, as the IP
// Configurator's invalid fields do.
class WarnOnFocusOut : public QObject {
 public:
  bool warn{false};
  int warnings{0};

 protected:
  bool eventFilter(QObject *, QEvent *event) override {
    if (event->type() == QEvent::FocusOut && warn) {
      ++warnings;
      QDialog box;
      QTimer::singleShot(0, &box, &QDialog::reject);
      box.exec();
    }
    return false;
  }
};

// A press moves focus before the click. A dialog the old focus widget opens on
// losing it takes the click, as it does with a real mouse.
TEST(GuiTestCommands, ClickMovesFocusAndADialogOnFocusOutTakesIt) {
  QWidget window;
  window.setLayout(new QVBoxLayout);
  auto edit = new QLineEdit;
  edit->setObjectName("depth");
  window.layout()->addWidget(edit);
  auto button = new QPushButton("Generate");
  button->setObjectName("generate");
  window.layout()->addWidget(button);
  int clicked = 0;
  QObject::connect(button, &QPushButton::clicked, [&]() { ++clicked; });
  WarnOnFocusOut field;
  edit->installEventFilter(&field);
  window.show();
  window.activateWindow();
  ASSERT_TRUE(QTest::qWaitForWindowActive(&window));

  Tcl_Interp *interp = Tcl_CreateInterp();
  registerGuiTestCommands(interp);
  edit->setFocus();
  ASSERT_EQ(Tcl_Eval(interp, "gui_click generate"), TCL_OK)
      << Tcl_GetStringResult(interp);
  EXPECT_EQ(clicked, 1);
  EXPECT_TRUE(button->hasFocus());

  edit->setFocus();
  field.warn = true;
  ASSERT_EQ(Tcl_Eval(interp, "gui_click generate"), TCL_OK)
      << Tcl_GetStringResult(interp);
  EXPECT_EQ(field.warnings, 1);
  EXPECT_EQ(clicked, 1);
  Tcl_DeleteInterp(interp);
}

// A context menu opened on press, as the Sources tree's is, needs the button
// held and the cursor on the item. It blocks the click until a later line
// picks from it; the pick closes it.
TEST(GuiTestCommands, RightClickOpensMenuThatALaterLinePicksFrom) {
  QTreeWidget tree;
  tree.setObjectName("sourcesTree");
  new QTreeWidgetItem(&tree, QStringList{"fifo"});
  tree.show();
  QAction add{"Add IP to Design", &tree};
  add.setObjectName("actionAddIpToDesign");
  int added = 0;
  QObject::connect(&add, &QAction::triggered, [&]() { ++added; });
  Qt::MouseButtons heldOnPress;
  QPoint cursorOnPress;
  QMenu *shown{nullptr};
  QObject::connect(&tree, &QTreeWidget::itemPressed, [&]() {
    heldOnPress = qApp->mouseButtons();
    cursorOnPress = QCursor::pos();
    QMenu menu{&tree};
    menu.addAction(&add);
    shown = &menu;
    menu.exec(QCursor::pos());
    shown = nullptr;
  });

  Tcl_Interp *interp = Tcl_CreateInterp();
  registerGuiTestCommands(interp);
  bool menuWasOpen{false};
  int picked = TCL_ERROR;
  QTimer pick;
  QObject::connect(&pick, &QTimer::timeout, [&]() {
    if (!shown || !shown->isVisible()) return;
    pick.stop();
    menuWasOpen = true;
    picked = Tcl_Eval(interp, "gui_trigger_action actionAddIpToDesign");
  });
  pick.start(10);
  QTimer::singleShot(5000, &tree, [&]() {
    if (shown) shown->close();
  });
  ASSERT_EQ(Tcl_Eval(interp, "gui_click sourcesTree -item fifo -button right"),
            TCL_OK)
      << Tcl_GetStringResult(interp);
  EXPECT_EQ(heldOnPress, Qt::RightButton);
  EXPECT_EQ(cursorOnPress,
            tree.viewport()->mapToGlobal(
                tree.visualItemRect(tree.topLevelItem(0)).center()));
  EXPECT_TRUE(menuWasOpen);
  EXPECT_EQ(picked, TCL_OK);
  EXPECT_EQ(added, 1);
  EXPECT_EQ(shown, nullptr) << "the pick closed the menu";
  EXPECT_EQ(qApp->mouseButtons(), Qt::NoButton);
  EXPECT_EQ(tree.currentItem(), tree.topLevelItem(0));
  Tcl_DeleteInterp(interp);
}

// A widget that asks for context menu requests gets one per right click.
TEST(GuiTestCommands, RightClickRequestsContextMenu) {
  QTreeWidget tree;
  tree.setObjectName("sourcesTree");
  new QTreeWidgetItem(&tree, QStringList{"fifo"});
  tree.setContextMenuPolicy(Qt::CustomContextMenu);
  int requests = 0;
  QObject::connect(&tree, &QWidget::customContextMenuRequested,
                   [&]() { ++requests; });
  tree.show();

  Tcl_Interp *interp = Tcl_CreateInterp();
  registerGuiTestCommands(interp);
  ASSERT_EQ(Tcl_Eval(interp, "gui_click sourcesTree -item fifo -button right"),
            TCL_OK)
      << Tcl_GetStringResult(interp);
  EXPECT_EQ(requests, 1);
  EXPECT_EQ(Tcl_Eval(interp, "gui_click sourcesTree -button right -double"),
            TCL_ERROR);
  Tcl_DeleteInterp(interp);
}

// A desktop may relabel a standard button, as GNOME does Discard.
TEST(GuiTestCommands, AStandardDialogButtonIsFoundByItsQtName) {
  QMessageBox box{QMessageBox::Warning, "Warning", "Discard the changes?",
                  QMessageBox::Discard | QMessageBox::Cancel};
  box.button(QMessageBox::Discard)->setText("Close without Saving");
  box.setModal(true);
  box.show();

  Tcl_Interp *interp = Tcl_CreateInterp();
  registerGuiTestCommands(interp);
  ASSERT_EQ(Tcl_Eval(interp, "gui_dialog button Discard"), TCL_OK)
      << Tcl_GetStringResult(interp);
  EXPECT_EQ(box.clickedButton(), box.button(QMessageBox::Discard));
  Tcl_DeleteInterp(interp);
}

// A tree item is clicked as a user can: its parents expanded with their
// arrows, and the view scrolled to it, before it is selected.
TEST(GuiTestCommands, ATreeItemMustBeExpandedAndScrolledToFirst) {
  QTreeWidget tree;
  tree.setObjectName("rtlTree");
  tree.setFixedHeight(120);
  auto top = new QTreeWidgetItem(&tree, {"top"});
  for (int i = 0; i < 40; ++i) new QTreeWidgetItem(top, {QString("u_%1").arg(i)});
  tree.show();

  Tcl_Interp *interp = Tcl_CreateInterp();
  registerGuiTestCommands(interp);
  auto run = [&](const char *command) {
    const int rc = Tcl_Eval(interp, command);
    return std::make_pair(rc, std::string(Tcl_GetStringResult(interp)));
  };
  EXPECT_EQ(run("gui_select rtlTree u_39"),
            std::make_pair(int(TCL_ERROR),
                           std::string("gui_select rtlTree: item 'u_39' is inside "
                                       "collapsed 'top'; expand it first with "
                                       "gui_click rtlTree -item top -expand")));
  EXPECT_EQ(run("gui_scroll_to rtlTree u_39").first, TCL_ERROR);
  EXPECT_FALSE(top->isExpanded()) << "gui_scroll_to expands nothing";
  ASSERT_EQ(run("gui_click rtlTree -item top -expand").first, TCL_OK)
      << Tcl_GetStringResult(interp);
  EXPECT_TRUE(top->isExpanded());
  EXPECT_EQ(run("gui_click rtlTree -item top -expand").second,
            "gui_click rtlTree: item 'top' is already expanded");
  EXPECT_EQ(run("gui_select rtlTree u_39").second,
            "gui_select rtlTree: item 'u_39' is scrolled out of view; scroll to "
            "it first with gui_scroll_to rtlTree u_39");
  ASSERT_EQ(run("gui_scroll_to rtlTree u_39").first, TCL_OK)
      << Tcl_GetStringResult(interp);
  ASSERT_EQ(run("gui_select rtlTree u_39").first, TCL_OK)
      << Tcl_GetStringResult(interp);
  EXPECT_EQ(tree.currentItem()->text(0), "u_39");
  ASSERT_EQ(run("gui_scroll_to rtlTree top").first, TCL_OK);
  ASSERT_EQ(run("gui_click rtlTree -item top -collapse").first, TCL_OK)
      << Tcl_GetStringResult(interp);
  EXPECT_FALSE(top->isExpanded());
  Tcl_DeleteInterp(interp);
}

// A filter hides rows with setRowHidden, as the Floorplanning RTL tree does.
TEST(GuiTestCommands, AHiddenTreeItemCannotBeClicked) {
  QTreeWidget tree;
  tree.setObjectName("rtlTree");
  auto top = new QTreeWidgetItem(&tree, {"top"});
  new QTreeWidgetItem(top, {"u_0"});
  new QTreeWidgetItem(top, {"u_1"});
  top->setExpanded(true);
  tree.setRowHidden(1, tree.model()->index(0, 0), true);
  tree.show();

  Tcl_Interp *interp = Tcl_CreateInterp();
  registerGuiTestCommands(interp);
  for (const char *command :
       {"gui_click rtlTree -item u_1", "gui_select rtlTree u_1",
        "gui_scroll_to rtlTree u_1"}) {
    EXPECT_EQ(Tcl_Eval(interp, command), TCL_ERROR) << command;
    const std::string verb = std::string(command).substr(0, std::string(command).find(' '));
    EXPECT_EQ(std::string(Tcl_GetStringResult(interp)),
              verb + " rtlTree: item 'u_1' is hidden");
  }
  EXPECT_EQ(tree.currentItem(), nullptr) << "nothing was clicked or selected";
  Tcl_DeleteInterp(interp);
}

// Qt names a letter key by its capital; a keyboard types it small unless
// Shift is held.
TEST(GuiTestCommands, KeyTypesASmallLetterUnlessShiftIsHeld) {
  QLineEdit field;
  field.setObjectName("field");
  field.show();
  Tcl_Interp *interp = Tcl_CreateInterp();
  registerGuiTestCommands(interp);
  for (const char *command : {"gui_key field a", "gui_key field Shift+B"})
    EXPECT_EQ(Tcl_Eval(interp, command), TCL_OK)
        << command << ": " << Tcl_GetStringResult(interp);
  EXPECT_EQ(field.text(), "aB");
  Tcl_DeleteInterp(interp);
}

// Two instances can share a name. One hidden by a filter, or inside a
// collapsed parent, must not shadow the one the user sees.
TEST(GuiTestCommands, AShownItemWinsOverAHiddenDuplicate) {
  QTreeWidget tree;
  tree.setObjectName("rtlTree");
  auto a = new QTreeWidgetItem(&tree, {"a"});
  new QTreeWidgetItem(a, {"u_0"});
  auto b = new QTreeWidgetItem(&tree, {"b"});
  auto shown = new QTreeWidgetItem(b, {"u_0"});
  a->setExpanded(true);
  b->setExpanded(true);
  tree.setRowHidden(0, tree.model()->index(0, 0), true);
  tree.show();

  Tcl_Interp *interp = Tcl_CreateInterp();
  registerGuiTestCommands(interp);
  for (const char *command :
       {"gui_click rtlTree -item u_0", "gui_select rtlTree u_0",
        "gui_scroll_to rtlTree u_0"}) {
    tree.setCurrentItem(nullptr);
    EXPECT_EQ(Tcl_Eval(interp, command), TCL_OK)
        << command << ": " << Tcl_GetStringResult(interp);
    if (std::string(command).rfind("gui_scroll_to", 0) != 0)
      EXPECT_EQ(tree.currentItem(), shown) << command;
  }

  tree.setRowHidden(0, tree.model()->index(0, 0), false);
  a->setExpanded(false);
  tree.setCurrentItem(nullptr);
  EXPECT_EQ(Tcl_Eval(interp, "gui_click rtlTree -item u_0"), TCL_OK)
      << Tcl_GetStringResult(interp);
  EXPECT_EQ(tree.currentItem(), shown) << "the one in the collapsed parent";
  Tcl_DeleteInterp(interp);
}

// A check click the item turns down must fail, not pass silently.
TEST(GuiTestCommands, ACheckClickFailsWhenTheStateDoesNotChange) {
  QTreeWidget tree;
  tree.setObjectName("rtlTree");
  auto item = new QTreeWidgetItem(&tree, {"u_0"});
  item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
  item->setCheckState(0, Qt::Unchecked);
  tree.show();

  Tcl_Interp *interp = Tcl_CreateInterp();
  registerGuiTestCommands(interp);
  ASSERT_EQ(Tcl_Eval(interp, "gui_click rtlTree -item u_0 -check"), TCL_OK)
      << Tcl_GetStringResult(interp);
  EXPECT_EQ(item->checkState(0), Qt::Checked);

  QObject::connect(&tree, &QTreeWidget::itemChanged, [](QTreeWidgetItem *i) {
    const QSignalBlocker block(i->treeWidget());
    i->setCheckState(0, Qt::Checked);
  });
  EXPECT_EQ(Tcl_Eval(interp, "gui_click rtlTree -item u_0 -check"), TCL_ERROR);
  EXPECT_EQ(std::string(Tcl_GetStringResult(interp)),
            "gui_click rtlTree: clicking the checkbox of 'u_0' did not change "
            "it");
  Tcl_DeleteInterp(interp);
}

// gui_select refuses a -column that is not a column number.
TEST(GuiTestCommands, SelectRefusesABadColumn) {
  Tcl_Interp *interp = Tcl_CreateInterp();
  registerGuiTestCommands(interp);
  for (const char *column : {"x", "-1"}) {
    const std::string command = std::string("gui_select tree item -column ") + column;
    EXPECT_EQ(Tcl_Eval(interp, command.c_str()), TCL_ERROR) << column;
    EXPECT_STREQ(Tcl_GetStringResult(interp),
                 "gui_select tree: -column expects a column number");
  }
  Tcl_DeleteInterp(interp);
}

// The commands Floorplanning scenarios use refuse bad arguments before they
// look for a widget.
TEST(GuiTestCommands, FloorplanCommandsRefuseBadArguments) {
  Tcl_Interp *interp = Tcl_CreateInterp();
  registerGuiTestCommands(interp);
  const std::pair<const char *, const char *> cases[] = {
      {"gui_fp_tile_pos 1 2 -offset {1}",
       "gui_fp_tile_pos: -offset takes {dx dy}, in pixels"},
      {"gui_fp_tile_pos 1 2 -rect -offset {1 1}",
       "usage: gui_fp_tile_pos <x> <y> [-rect | -offset {dx dy}]"},
      {"gui_fp_tile_pos a 2", "gui_fp_tile_pos: x and y must be integers"},
      {"gui_key grid NoSuchKey", "gui_key grid: 'NoSuchKey' is not one key"},
      {"gui_scroll_to tree", "usage: gui_scroll_to <objName> <itemText>"},
      {"gui_click tree -item top -expand -double",
       "gui_click tree: -expand and -collapse are for a single left click on an "
       "-item"},
      {"gui_wheel grid 1 2 x", "gui_wheel grid: x, y and steps must be integers"},
      {"gui_drag grid 1 2 3 4 -button side",
       "gui_drag grid: -button must be left, middle or right"},
      {"gui_click tree -check", "gui_click tree: -check is for a single left "
                                "click on an -item"},
  };
  for (const auto &[command, message] : cases) {
    EXPECT_EQ(Tcl_Eval(interp, command), TCL_ERROR) << command;
    EXPECT_STREQ(Tcl_GetStringResult(interp), message) << command;
  }
  Tcl_DeleteInterp(interp);
}

// gui_warn logs a false check and lets the run go on; it still fails on an
// expression it cannot evaluate, which is a script error.
TEST(GuiTestCommands, WarnLogsAFalseCheckAndDoesNotFail) {
  Tcl_Interp *interp = Tcl_CreateInterp();
  registerGuiTestCommands(interp);
  std::ostringstream out;
  std::streambuf *saved = std::cout.rdbuf(out.rdbuf());
  const int held = Tcl_Eval(interp, "gui_warn {1 == 1} \"holds\"");
  const std::string afterHeld = out.str();
  const int falseCode = Tcl_Eval(interp, "set x 2; gui_warn {$x == 1} \"known issue\"");
  std::cout.rdbuf(saved);
  EXPECT_EQ(held, TCL_OK);
  EXPECT_EQ(afterHeld, "");
  EXPECT_EQ(falseCode, TCL_OK) << Tcl_GetStringResult(interp);
  EXPECT_EQ(out.str(),
            "WARN: gui_warn {$x == 1}: false: known issue (evaluated: 2 == 1)\n");
  EXPECT_EQ(Tcl_Eval(interp, "gui_warn {$nosuch == 1}"), TCL_ERROR);
  EXPECT_EQ(Tcl_Eval(interp, "gui_assert {$x == 1}"), TCL_ERROR);
  // The failure message must not run a command of the check a second time.
  Tcl_Eval(interp, "set n 0; proc bump {} {incr ::n; return 0}");
  EXPECT_EQ(Tcl_Eval(interp, "gui_assert {[bump] == 1}"), TCL_ERROR);
  EXPECT_STREQ(Tcl_GetVar(interp, "n", TCL_GLOBAL_ONLY), "1");
  Tcl_DeleteInterp(interp);
}

// With GUI_TEST_FRAMEWORK_STRICT_WARN=1 a false gui_warn is logged as FAIL, and
// the script still goes on, so one run lists every issue still open.
TEST(GuiTestCommands, StrictWarnLogsAFalseCheckAsFail) {
  qputenv("GUI_TEST_FRAMEWORK_STRICT_WARN", "1");
  Tcl_Interp *interp = Tcl_CreateInterp();
  registerGuiTestCommands(interp);
  std::ostringstream out;
  std::streambuf *saved = std::cout.rdbuf(out.rdbuf());
  const int code = Tcl_Eval(interp, "gui_warn {1 == 2} \"known issue\"");
  std::cout.rdbuf(saved);
  qunsetenv("GUI_TEST_FRAMEWORK_STRICT_WARN");
  EXPECT_EQ(code, TCL_OK) << Tcl_GetStringResult(interp);
  EXPECT_EQ(out.str(),
            "FAIL: gui_warn {1 == 2}: false: known issue (evaluated: 1 == 2)\n");
  Tcl_DeleteInterp(interp);
}

// A wait whose condition holds inside a nested non-modal event loop can return
// only after that loop ends; when it outlives the timeout, the failure says so.
TEST(GuiTestCommandsDeathTest, WaitNamesANestedLoopThatOutlivesTheTimeout) {
  GTEST_FLAG_SET(death_test_style, "threadsafe");
  EXPECT_EXIT(
      {
        std::cout.rdbuf(std::cerr.rdbuf());
        Tcl_Interp *interp = Tcl_CreateInterp();
        registerGuiTestCommands(interp);
        Tcl_SetVar(interp, "started", "0", TCL_GLOBAL_ONLY);
        QTimer::singleShot(50, [interp]() {
          Tcl_SetVar(interp, "started", "1", TCL_GLOBAL_ONLY);
          QEventLoop inner;
          QTimer::singleShot(5000, &inner, &QEventLoop::quit);
          inner.exec();
        });
        Tcl_Eval(interp, "gui_wait_for {$::started} -timeout 300");
      },
      testing::ExitedWithCode(1),
      "the condition held, but a nested event loop did not end within 300 ms");
}

// A dialog that opens while gui_dialog waits is answered before the next line
// runs: the wait is strict, so the dialog does not let the runner go on.
TEST(GuiTestCommandsDeathTest, DialogOpeningDuringGuiDialogIsAnsweredFirst) {
  GTEST_FLAG_SET(death_test_style, "threadsafe");
  EXPECT_EXIT(
      {
        std::cout.rdbuf(std::cerr.rdbuf());
        QTemporaryDir dir;
        const QString file = dir.filePath("late.tcl");
        QFile script{file};
        script.open(QIODevice::WriteOnly);
        script.write(
            "open_later\n"
            "gui_dialog accept -timeout 2000\n"
            "if {!$::answered} {error \"the next line ran first\"}\n");
        script.close();
        Tcl_Interp *interp = Tcl_CreateInterp();
        registerGuiTestCommands(interp);
        Tcl_SetVar(interp, "answered", "0", TCL_GLOBAL_ONLY);
        Tcl_CreateCommand(
            interp, "open_later",
            [](ClientData data, Tcl_Interp *, int, const char **) {
              auto interp = static_cast<Tcl_Interp *>(data);
              QTimer::singleShot(30, [interp]() {
                QDialog dialog;
                dialog.setObjectName("late");
                QObject::connect(&dialog, &QDialog::finished, [interp]() {
                  Tcl_SetVar(interp, "answered", "1", TCL_GLOBAL_ONLY);
                });
                dialog.exec();
              });
              return TCL_OK;
            },
            interp, nullptr);
        GuiTestRunner::instance()->run(interp, file);
      },
      testing::ExitedWithCode(0), "PASS: ");
}

// The script view grays finished commands, highlights running ones (all lines
// of a command that spans several), marks the next one, lists each line's
// screenshots, and is no test target.
TEST(GuiTestScriptView, ShowsProgressByCommand) {
  const QVector<GuiTestScriptView::Span> commands{
      {2, 1}, {4, 2}, {6, 1}, {7, 1}};
  GuiTestScriptView view{"/x/demo.tcl",
                         "# gui-test: sync\na\n# note\nb {\n  c}\nd\ne",
                         commands};
  QTreeWidget *tree = view.tree();
  EXPECT_EQ(view.windowTitle().toStdString(), "Replay demo.tcl");
  EXPECT_TRUE(GuiTestHub::isInternal(tree));
  EXPECT_EQ(tree->topLevelItem(1)->text(0).toStdString(), "2  a");

  auto state = [tree](int line) -> std::string {
    const QTreeWidgetItem *item = tree->topLevelItem(line - 1);
    const QVariant fill = item->data(0, Qt::BackgroundRole);
    if (fill.isValid())
      return fill.value<QBrush>().color().name().toStdString();
    return item->data(0, Qt::ForegroundRole).isValid() ? "done" : "";
  };
  const std::string running = QColor{255, 236, 140}.name().toStdString();
  const std::string next = QColor{205, 225, 255}.name().toStdString();
  view.showProgress({1}, 2);
  EXPECT_EQ(std::vector<std::string>({state(1), state(2), state(3), state(4),
                                      state(5), state(6), state(7)}),
            std::vector<std::string>(
                {"", "done", "", running, running, next, ""}));

  view.showProgress({}, 4);
  EXPECT_EQ(std::vector<std::string>({state(2), state(4), state(5), state(6),
                                      state(7)}),
            std::vector<std::string>({"done", "done", "done", "done", "done"}));

  view.addScreenshot(6, "/out/shots/demo/01_a.png");
  view.addScreenshot(6, "/out/shots/demo/02_b.png");
  EXPECT_EQ(tree->topLevelItem(5)->text(1).toStdString(), "01_a, 02_b");
  EXPECT_EQ(view.screenshots(6), QStringList({"/out/shots/demo/01_a.png",
                                              "/out/shots/demo/02_b.png"}));
  EXPECT_TRUE(view.screenshots(2).isEmpty());
}

// A double click sets a breakpoint on the command of that line, or clears
// it; comment lines take none. Run is a button on top.
TEST(GuiTestScriptView, BreakpointsAndRun) {
  GuiTestScriptView view{"/x/demo.tcl",
                         "# gui-test: sync\na\n# note\nb {\n  c}",
                         {{2, 1}, {4, 2}}};
  QTreeWidget *tree = view.tree();
  emit tree->itemDoubleClicked(tree->topLevelItem(4), 0);  // line 5, in "b {"
  EXPECT_FALSE(view.hasBreakpoint(0));
  EXPECT_TRUE(view.hasBreakpoint(1));
  emit tree->itemDoubleClicked(tree->topLevelItem(2), 0);  // the comment
  EXPECT_FALSE(view.hasBreakpoint(0));
  EXPECT_TRUE(view.hasBreakpoint(1));
  emit tree->itemDoubleClicked(tree->topLevelItem(3), 0);
  EXPECT_FALSE(view.hasBreakpoint(1));

  QSignalSpy run{&view, &GuiTestScriptView::runRequested};
  view.runButton()->click();
  EXPECT_EQ(run.count(), 1);
}

// Selected lines copy as written, without their numbers, in script order,
// with Ctrl+C or the context menu's Copy.
TEST(GuiTestScriptView, CopiesSelectedLines) {
  GuiTestScriptView view{"/x/demo.tcl", "# gui-test: sync\na\nb {\n  c}",
                         {{2, 1}, {3, 2}}};
  QTreeWidget *tree = view.tree();
  tree->topLevelItem(3)->setSelected(true);
  tree->topLevelItem(1)->setSelected(true);
  EXPECT_EQ(view.selectedScript().toStdString(), "a\n  c}");

  QGuiApplication::clipboard()->clear();
  ASSERT_EQ(tree->actions().size(), 1);
  QAction *copy = tree->actions().first();
  EXPECT_EQ(copy->shortcut(), QKeySequence{QKeySequence::Copy});
  copy->trigger();
  EXPECT_EQ(QGuiApplication::clipboard()->text().toStdString(), "a\n  c}");
}

// At the end of a debug run the view marks the failing command red, shows
// the message, disables Run, and says when it is closed.
TEST(GuiTestScriptView, ShowsResult) {
  GuiTestScriptView view{"/x/demo.tcl", "# gui-test: sync\na\nb {\n  c}",
                         {{2, 1}, {3, 2}}};
  QTreeWidget *tree = view.tree();
  view.showResult(1, "boom");
  const QColor red{255, 170, 170};
  EXPECT_EQ(tree->topLevelItem(2)->background(0).color(), red);
  EXPECT_EQ(tree->topLevelItem(3)->background(0).color(), red);
  EXPECT_NE(tree->topLevelItem(1)->background(0).color(), red);
  EXPECT_FALSE(view.runButton()->isEnabled());
  bool shown = false;
  for (QLabel *label : view.findChildren<QLabel *>())
    shown = shown || label->text().startsWith("Failed at line 3: boom");
  EXPECT_TRUE(shown);

  QSignalSpy closed{&view, &GuiTestScriptView::closed};
  view.show();
  view.close();
  EXPECT_EQ(closed.count(), 1);
}

// Stepping holds every line; Run stops it, and a breakpoint starts it again.
TEST(GuiTestSpaceGate, RunsToBreakpoint) {
  GuiTestSpaceGate gate;
  gate.setStepping(false);
  EXPECT_FALSE(gate.arrive(false));
  EXPECT_TRUE(gate.isOpen());
  EXPECT_TRUE(gate.arrive(true));
  EXPECT_FALSE(gate.isOpen());
  EXPECT_TRUE(gate.isStepping());
  EXPECT_TRUE(gate.arrive(false));
  EXPECT_FALSE(gate.isOpen());

  gate.run();
  EXPECT_TRUE(gate.isOpen());
  EXPECT_FALSE(gate.arrive(false));
  EXPECT_TRUE(gate.isOpen());
}

// gui_menu picks an item of the open context menu by its text, as a click
// does: the menu closes, and the item and the menu report the pick.
TEST(GuiTestCommands, MenuPicksItemByText) {
  QWidget window;
  window.show();
  auto menu = new QMenu(&window);
  menu->addAction("Run");
  QAction *logs = menu->addAction("View &Logs");
  menu->addSeparator();
  menu->addAction("Disabled")->setEnabled(false);
  int picked = 0;
  QObject::connect(logs, &QAction::triggered, [&]() { ++picked; });
  QSignalSpy menuTriggered{menu, &QMenu::triggered};

  Tcl_Interp *interp = Tcl_CreateInterp();
  registerGuiTestCommands(interp);
  auto result = [interp]() { return std::string{Tcl_GetStringResult(interp)}; };
  EXPECT_EQ(Tcl_Eval(interp, "gui_menu Run -timeout 0"), TCL_ERROR);
  EXPECT_NE(result().find("no menu open"), std::string::npos) << result();

  menu->popup(window.mapToGlobal(QPoint{10, 10}));
  ASSERT_TRUE(menu->isVisible());
  EXPECT_EQ(Tcl_Eval(interp, "gui_menu Missing"), TCL_ERROR);
  EXPECT_NE(result().find("items: Run, View Logs, Disabled"), std::string::npos)
      << result();
  EXPECT_EQ(Tcl_Eval(interp, "gui_menu Disabled"), TCL_ERROR);
  EXPECT_NE(result().find("item is disabled"), std::string::npos) << result();
  EXPECT_TRUE(menu->isVisible());

  EXPECT_EQ(Tcl_Eval(interp, "gui_menu {View Logs}"), TCL_OK) << result();
  EXPECT_EQ(picked, 1);
  EXPECT_EQ(menuTriggered.count(), 1);
  EXPECT_FALSE(menu->isVisible());
  Tcl_DeleteInterp(interp);
}
