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
#include "GuiTestFramework/GuiScreenshot.h"

extern "C" {
#include <tcl.h>
}

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QMessageBox>
#include <QHeaderView>
#include <QPainter>
#include <QPushButton>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QTest>
#include <QTimer>
#include <iostream>
#include <sstream>

#include "GuiTestFramework/GuiTestCommands.h"
#include "GuiTestFramework/GuiTestRunner.h"
#include "gtest/gtest.h"
#include "scope_guard/scope_guard.hpp"

using namespace FOEDAG;
using namespace FOEDAG::GuiScreenshot;

namespace {

// The GUI_TEST_FRAMEWORK_* variables these tests set. Tests clear them from a
// scope guard, so a failed ASSERT cannot leave them to the tests after it.
void clearFrameworkEnv() {
  for (const char *name :
       {"GUI_TEST_FRAMEWORK_GOLDEN", "GUI_TEST_FRAMEWORK_GOLDEN_DIR",
        "GUI_TEST_FRAMEWORK_ARTIFACT_DIR", "GUI_TEST_FRAMEWORK_SHOW",
        "GUI_TEST_FRAMEWORK_SCREENSHOTS"})
    qunsetenv(name);
}

QImage render(const QString &text) {
  QLabel label{text};
  label.setFixedSize(120, 30);
  label.show();
  return capture(&label, {}, {});
}

// Paints a different colour on every timer tick while it runs.
class Flicker : public QWidget {
 public:
  explicit Flicker(int stopAfterMs) {
    setFixedSize(40, 40);
    connect(&m_timer, &QTimer::timeout, this, [this, stopAfterMs]() {
      if (stopAfterMs >= 0 && m_clock.elapsed() >= stopAfterMs) {
        m_timer.stop();
        return;
      }
      ++m_frame;
      update();
    });
    m_clock.start();
    m_timer.start(20);
  }

 protected:
  void paintEvent(QPaintEvent *) override {
    QPainter{this}.fillRect(rect(), QColor::fromHsv((m_frame * 37) % 360,
                                                    255, 255));
  }

 private:
  QTimer m_timer;
  QElapsedTimer m_clock;
  int m_frame{0};
};

}  // namespace

// U-004: the comparator fails every unmasked alteration (REQ-019).
TEST(GuiScreenshot, ComparatorSelfTest) {
  const QImage reference = render("Gui 123");
  ASSERT_FALSE(reference.isNull());
  EXPECT_EQ(countDifferences(reference, reference, 0), 0);

  QImage recolour = reference.copy();
  QPainter{&recolour}.fillRect(QRect{4, 4, 5, 5}, Qt::red);
  EXPECT_GT(countDifferences(reference, recolour, 0), 0);

  QImage shifted{reference.size(), reference.format()};
  shifted.fill(Qt::white);
  QPainter{&shifted}.drawImage(1, 0, reference);
  EXPECT_GT(countDifferences(reference, shifted, 0), 0);

  QImage erased = reference.copy();
  QPainter{&erased}.fillRect(QRect{2, 2, 10, 10}, Qt::white);
  EXPECT_GT(countDifferences(reference, erased, 0), 0);

  const QImage glyph = render("Gui 128");
  EXPECT_GT(countDifferences(reference, glyph, 0), 0);

  // The same glyph change, under a mask covering the digits, passes.
  QLabel a{"Gui 123"}, b{"Gui 128"};
  for (QLabel *l : {&a, &b}) {
    l->setFixedSize(120, 30);
    l->show();
  }
  const QList<QRect> mask{QRect{20, 0, 100, 30}};
  EXPECT_EQ(countDifferences(capture(&a, {}, mask), capture(&b, {}, mask), 0),
            0);
}

// -keep-columns 1 fills a table from its second column on, header included,
// and leaves the first column, its header cell and the row numbers visible.
TEST(GuiScreenshot, MaskKeepsFirstColumns) {
  QTableWidget table{3, 2};
  table.setObjectName("maskedTable");
  table.setHorizontalHeaderLabels({"Statistics", "Value"});
  for (int r = 0; r < 3; ++r) {
    table.setItem(r, 0, new QTableWidgetItem(QString("name %1").arg(r)));
    table.setItem(r, 1, new QTableWidgetItem(QString::number(r * 7)));
  }
  table.resize(300, 160);
  table.show();
  QTest::qWait(50);

  auto cell = [&](int row, int column) {
    return table.viewport()->mapTo(
        &table, table.visualRect(table.model()->index(row, column)).center());
  };
  auto headerCell = [&](int column) {
    QHeaderView *h = table.horizontalHeader();
    return h->mapTo(&table, QPoint{h->sectionViewportPosition(column) +
                                       h->sectionSize(column) / 2,
                                   h->height() / 2});
  };
  const QPoint rowNumber = table.verticalHeader()->mapTo(
      &table, QPoint{table.verticalHeader()->width() / 2,
                     table.verticalHeader()->sectionViewportPosition(1) +
                         table.horizontalHeader()->height() + 5});

  const QImage kept = capture(&table, {{&table, 1}}, {});
  EXPECT_EQ(QColor{kept.pixel(cell(1, 1))}, kMaskColor);
  EXPECT_EQ(QColor{kept.pixel(headerCell(1))}, kMaskColor);
  EXPECT_NE(QColor{kept.pixel(cell(1, 0))}, kMaskColor);
  EXPECT_NE(QColor{kept.pixel(headerCell(0))}, kMaskColor);
  EXPECT_NE(QColor{kept.pixel(rowNumber)}, kMaskColor);

  const QImage whole = capture(&table, {{&table, 0}}, {});
  EXPECT_EQ(QColor{whole.pixel(cell(1, 0))}, kMaskColor);

  QLabel label{"not a table", &table};
  label.setObjectName("plainLabel");
  label.show();
  QLabel outside{"another window"};
  outside.setObjectName("outsideLabel");
  outside.show();
  Tcl_Interp *interp = Tcl_CreateInterp();
  registerGuiTestCommands(interp);
  EXPECT_EQ(Tcl_Eval(interp, "gui_screenshot s/x -widget maskedTable -keep-columns 1"),
            TCL_ERROR);
  EXPECT_EQ(Tcl_Eval(interp, "gui_screenshot s/x -widget maskedTable -mask plainLabel "
                             "-keep-columns 1"),
            TCL_ERROR);
  EXPECT_STREQ(Tcl_GetStringResult(interp),
               "gui_screenshot s/x: mask plainLabel: -keep-columns needs a table or tree");
  EXPECT_EQ(Tcl_Eval(interp, "gui_screenshot s/x -widget maskedTable -mask outsideLabel"),
            TCL_ERROR);
  EXPECT_STREQ(Tcl_GetStringResult(interp),
               "gui_screenshot s/x: mask outsideLabel is not inside the captured widget");
  Tcl_DeleteInterp(interp);
}

// -keep-lines fills each non-empty line that does not match, in every visible
// cell, and everything below the first expanded item: a change on a filled
// line, descenders included, or in the number of segments leaves the capture
// unchanged, a change on a kept line does not.
TEST(GuiScreenshot, MaskKeepsMatchingLines) {
  QTreeWidget tree;
  tree.setObjectName("maskedTree");
  tree.setColumnCount(2);
  tree.setHeaderLabels({"Path", "Time"});
  auto path = new QTreeWidgetItem(&tree);
  auto segment = new QTreeWidgetItem(path);
  auto fill = [&](const QString &label, const QString &node, const QString &time) {
    path->setText(0, QString("%1\nStartpoint: in(%2) gjpqy\nEndpoint: out(%2)")
                         .arg(label, node));
    path->setText(1, QString("\n%1\n%1").arg(time));
    segment->setText(0, QString("ffre at (18, 2, 0) tnode(%1) clocked by clock0\n"
                                "inpad[0] tnode(%1) gjpqy")
                            .arg(node));
  };
  fill("#Path 1", "22", "0.457");
  tree.expandAll();
  tree.resize(500, 220);
  tree.show();
  QTest::qWait(50);

  const QList<Mask> masks{{&tree, 0, QRegularExpression{"^#"}}};
  const QImage before = capture(&tree, masks, {});
  fill("#Path 1", "93", "0.551");
  QTest::qWait(50);
  EXPECT_EQ(capture(&tree, masks, {}), before);
  auto extra = new QTreeWidgetItem(path);
  extra->setText(0, "lut[3] tnode(7)");
  QTest::qWait(50);
  EXPECT_EQ(capture(&tree, masks, {}), before);
  delete extra;
  fill("#Path 2", "93", "0.551");
  QTest::qWait(50);
  EXPECT_NE(capture(&tree, masks, {}), before);
  EXPECT_NE(capture(&tree, {}, {}), capture(&tree, masks, {}));

  QLabel label{"not a view", &tree};
  label.setObjectName("plainLabel");
  label.show();
  Tcl_Interp *interp = Tcl_CreateInterp();
  registerGuiTestCommands(interp);
  EXPECT_EQ(Tcl_Eval(interp, "gui_screenshot s/x -widget maskedTree -mask plainLabel "
                             "-keep-lines ^#"),
            TCL_ERROR);
  EXPECT_STREQ(Tcl_GetStringResult(interp),
               "gui_screenshot s/x: mask plainLabel: -keep-lines needs an item view");
  EXPECT_EQ(Tcl_Eval(interp, "gui_screenshot s/x -widget maskedTree -mask maskedTree "
                             "-keep-lines {(}"),
            TCL_ERROR);
  EXPECT_EQ(Tcl_Eval(interp, "gui_screenshot s/x -widget maskedTree -mask maskedTree "
                             "-keep-columns 1 -keep-lines ^#"),
            TCL_ERROR);
  EXPECT_EQ(Tcl_Eval(interp, "gui_screenshot s/x -widget maskedTree -mask maskedTree"),
            TCL_ERROR);
  EXPECT_STREQ(Tcl_GetStringResult(interp),
               "gui_screenshot s/x: mask maskedTree is the captured widget, so the "
               "check could never fail");
  EXPECT_EQ(Tcl_Eval(interp, "gui_screenshot s/x -widget maskedTree -mask maskedTree "
                             "-keep-lines ^#"),
            TCL_OK)
      << Tcl_GetStringResult(interp);
  Tcl_DeleteInterp(interp);
}

// -keep-lines bands span the viewport and the vertical scroll bar is filled:
// a column that sizes to longer node text, or more rows moving the thumb,
// leave the capture unchanged.
TEST(GuiScreenshot, MaskKeepLinesIgnoresColumnWidthAndScrollBar) {
  QTreeWidget tree;
  tree.setColumnCount(2);
  tree.setHeaderHidden(true);
  tree.header()->setStretchLastSection(false);
  tree.header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
  tree.setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
  auto path = new QTreeWidgetItem(&tree);
  path->setText(0, "#Path 1\nStartpoint: in(22)");
  for (int i = 0; i < 20; ++i)
    new QTreeWidgetItem(&tree, QStringList{QString("#Path %1\nStartpoint: in(22)").arg(i + 2)});
  tree.resize(500, 220);
  tree.show();
  QTest::qWait(50);

  const QList<Mask> masks{{&tree, 0, QRegularExpression{"^#"}}};
  const QImage before = capture(&tree, masks, {});
  path->setText(0, "#Path 1\nStartpoint: in(22) a much longer timing-graph node name");
  QTest::qWait(50);
  EXPECT_EQ(capture(&tree, masks, {}), before);
  for (int i = 0; i < 40; ++i)
    new QTreeWidgetItem(&tree, QStringList{QString("#Path %1\nStartpoint: in(22)").arg(i + 22)});
  QTest::qWait(50);
  EXPECT_EQ(capture(&tree, masks, {}), before);

  // A button the view lays over its rows is not filled.
  QPushButton button{"X", &tree};
  button.setGeometry(400, 2, 24, 40);
  button.show();
  QTest::qWait(50);
  const QImage withButton = capture(&tree, masks, {});
  button.setText("Y");
  QTest::qWait(50);
  EXPECT_NE(capture(&tree, masks, {}), withButton);
}

// U-005: tolerance and the differing-pixel budget.
TEST(GuiScreenshot, Tolerance) {
  const QImage reference = render("Gui 123");
  QImage nudged = reference.copy();
  for (int x = 0; x < 5; ++x) {
    const QRgb p = nudged.pixel(x, 0);
    nudged.setPixel(x, 0, qRgb(std::min(qRed(p) + 2, 255),
                               std::max(qGreen(p) - 2, 0), qBlue(p)));
  }
  const int strict = countDifferences(reference, nudged, 0);
  EXPECT_EQ(strict, 5);
  EXPECT_GT(strict, 0) << "fails at the 0/0 default";
  EXPECT_EQ(countDifferences(reference, nudged, 2), 0)
      << "a change of 2 is within tol=2";
  EXPECT_EQ(countDifferences(reference, reference.copy(0, 0, 10, 10), 0), -1)
      << "a size difference is reported apart";
}

// U-017: settle waits for the widget to stop changing (REQ-031).
TEST(GuiScreenshot, Settle) {
  Flicker settles{300};
  settles.show();
  QElapsedTimer timer;
  timer.start();
  QImage image;
  EXPECT_TRUE(settle(&settles, {}, {}, kDefaultSettleMs, &image));
  EXPECT_GE(timer.elapsed(), 300);
  EXPECT_EQ(countDifferences(image, capture(&settles, {}, {}), 0), 0);

  Flicker never{-1};
  never.show();
  EXPECT_FALSE(settle(&never, {}, {}, 500, &image)) << "reported as unstable";

  // A still widget that reports a pending update is not settled until the
  // update is done.
  QLabel pending{"pending"};
  pending.setProperty("guiTestSettling", true);
  pending.show();
  QTimer::singleShot(300, &pending, [&pending]() {
    pending.setProperty("guiTestSettling", false);
  });
  timer.restart();
  EXPECT_TRUE(settle(&pending, {}, {}, kDefaultSettleMs, &image));
  EXPECT_GE(timer.elapsed(), 300);

  pending.setProperty("guiTestSettling", true);
  EXPECT_FALSE(settle(&pending, {}, {}, 500, &image)) << "reported as unstable";
}

// A widget or mask deleted while settle waits ends it with a null image,
// not a grab of freed memory.
TEST(GuiScreenshot, SettleStopsWhenAWidgetIsDeleted) {
  QImage image;
  auto target = new Flicker{-1};
  target->show();
  QTimer::singleShot(150, target, [target]() { target->deleteLater(); });
  EXPECT_FALSE(settle(target, {}, {}, kDefaultSettleMs, &image));
  EXPECT_TRUE(image.isNull());

  Flicker parent{-1};
  auto mask = new QLabel{"mask", &parent};
  parent.show();
  QTimer::singleShot(150, mask, [mask]() { mask->deleteLater(); });
  EXPECT_FALSE(settle(&parent, {{mask, 0}}, {}, kDefaultSettleMs, &image));
  EXPECT_TRUE(image.isNull());
}

// U-020: display mode reports a mismatch without failing; gen-goldens mode is
// refused.
TEST(GuiScreenshot, DisplayModeReportsOnly) {
  QTemporaryDir dir;
  ASSERT_TRUE(dir.isValid());
  QLabel label{"Gui 123"};
  label.setObjectName("u020Label");
  label.setFixedSize(120, 30);
  label.show();
  QImage golden = capture(&label, {}, {});
  golden.setPixel(0, 0, golden.pixel(0, 0) ^ 0x00ffffff);
  const QString goldenPath =
      dir.path() + "/golden/" + platformDir() + "/u020/step.png";
  QDir().mkpath(QFileInfo(goldenPath).absolutePath());
  ASSERT_TRUE(golden.save(goldenPath));

  auto clearEnv = sg::make_scope_guard([] { clearFrameworkEnv(); });
  qputenv("GUI_TEST_FRAMEWORK_GOLDEN_DIR", (dir.path() + "/golden").toUtf8());
  qputenv("GUI_TEST_FRAMEWORK_ARTIFACT_DIR", (dir.path() + "/out").toUtf8());
  qputenv("GUI_TEST_FRAMEWORK_SHOW", "1");
  Tcl_Interp *interp = Tcl_CreateInterp();
  registerGuiTestCommands(interp);
  std::ostringstream out;
  std::streambuf *old = std::cout.rdbuf(out.rdbuf());
  const int code =
      Tcl_Eval(interp, "gui_screenshot u020/step -widget u020Label");
  std::cout.rdbuf(old);
  EXPECT_EQ(code, TCL_OK) << Tcl_GetStringResult(interp);
  EXPECT_NE(out.str().find("MISMATCH u020/step (1 px)"), std::string::npos)
      << out.str();
  EXPECT_TRUE(QFile::exists(dir.path() + "/out/u020/step.diff.png"));

  qunsetenv("GUI_TEST_FRAMEWORK_SHOW");
  EXPECT_EQ(Tcl_Eval(interp, "gui_screenshot u020/step -widget u020Label"),
            TCL_ERROR)
      << "outside display mode the same mismatch fails";

  qputenv("GUI_TEST_FRAMEWORK_SHOW", "1");
  qputenv("GUI_TEST_FRAMEWORK_GOLDEN", "update");
  EXPECT_FALSE(GuiTestRunner::startupError().isEmpty());
  qunsetenv("GUI_TEST_FRAMEWORK_SHOW");
  EXPECT_TRUE(GuiTestRunner::startupError().isEmpty());

  Tcl_DeleteInterp(interp);
}

// U-024: with screenshots off, gui_screenshot still checks the widget, but takes
// no picture: no wait for a screen that keeps changing, and no PNG (REQ-011).
TEST(GuiScreenshot, OffChecksTheWidgetButTakesNoPicture) {
  QTemporaryDir dir;
  ASSERT_TRUE(dir.isValid());
  Flicker flicker{-1};
  flicker.setObjectName("u024Flicker");
  flicker.show();

  auto clearEnv = sg::make_scope_guard([] { clearFrameworkEnv(); });
  qputenv("GUI_TEST_FRAMEWORK_SCREENSHOTS", "off");
  qputenv("GUI_TEST_FRAMEWORK_ARTIFACT_DIR", (dir.path() + "/out").toUtf8());
  Tcl_Interp *interp = Tcl_CreateInterp();
  registerGuiTestCommands(interp);
  std::ostringstream out;
  std::streambuf *old = std::cout.rdbuf(out.rdbuf());
  QElapsedTimer clock;
  clock.start();
  const int code =
      Tcl_Eval(interp, "gui_screenshot u024/step -widget u024Flicker");
  const qint64 ms = clock.elapsed();
  std::cout.rdbuf(old);
  EXPECT_EQ(code, TCL_OK) << Tcl_GetStringResult(interp);
  EXPECT_LT(ms, kDefaultSettleMs / 2) << "it waited for the screen to settle";
  EXPECT_NE(out.str().find("SKIP u024/step: screenshots are off"),
            std::string::npos)
      << out.str();
  EXPECT_FALSE(QFile::exists(dir.path() + "/out/u024/step.png"));

  EXPECT_EQ(Tcl_Eval(interp, "gui_screenshot u024/step -widget u024Missing"),
            TCL_ERROR)
      << "a missing widget still fails";
  EXPECT_EQ(Tcl_Eval(interp,
                     "gui_screenshot u024/step -widget u024Flicker -mask u024Missing"),
            TCL_ERROR)
      << "a missing mask still fails";

  qputenv("GUI_TEST_FRAMEWORK_GOLDEN_DIR", (dir.path() + "/golden").toUtf8());
  EXPECT_EQ(Tcl_Eval(interp, "gui_screenshot u024/step -widget u024Flicker"),
            TCL_ERROR)
      << "screenshots off and a golden dir contradict each other";
  Tcl_DeleteInterp(interp);
}

// U-023: a report-only step prints its mismatch, writes the triptych and does
// not fail; when it matches it is still printed (REQ-046).
TEST(GuiScreenshot, ReportOnly) {
  QTemporaryDir dir;
  ASSERT_TRUE(dir.isValid());
  QLabel label{"Gui 123"};
  label.setObjectName("u023Label");
  label.setFixedSize(120, 30);
  label.show();
  const QImage image = capture(&label, {}, {});
  QImage golden = image;
  golden.setPixel(0, 0, golden.pixel(0, 0) ^ 0x00ffffff);
  const QString goldenPath =
      dir.path() + "/golden/" + platformDir() + "/u023/step.png";
  QDir().mkpath(QFileInfo(goldenPath).absolutePath());
  ASSERT_TRUE(golden.save(goldenPath));
  QFile sidecar{goldenPath.chopped(4) + ".json"};
  ASSERT_TRUE(sidecar.open(QIODevice::WriteOnly));
  sidecar.write(R"({"report_only": true})");
  sidecar.close();

  auto clearEnv = sg::make_scope_guard([] { clearFrameworkEnv(); });
  qputenv("GUI_TEST_FRAMEWORK_GOLDEN_DIR", (dir.path() + "/golden").toUtf8());
  qputenv("GUI_TEST_FRAMEWORK_ARTIFACT_DIR", (dir.path() + "/out").toUtf8());
  Tcl_Interp *interp = Tcl_CreateInterp();
  registerGuiTestCommands(interp);
  auto run = [&](std::string *printed) {
    std::ostringstream out;
    std::streambuf *old = std::cout.rdbuf(out.rdbuf());
    const int code =
        Tcl_Eval(interp, "gui_screenshot u023/step -widget u023Label");
    std::cout.rdbuf(old);
    *printed = out.str();
    return code;
  };
  std::string printed;
  EXPECT_EQ(run(&printed), TCL_OK) << Tcl_GetStringResult(interp);
  EXPECT_NE(printed.find("REPORT-ONLY MISMATCH u023/step (1 px)"),
            std::string::npos)
      << printed;
  EXPECT_TRUE(QFile::exists(dir.path() + "/out/u023/step.diff.png"));

  ASSERT_TRUE(image.save(goldenPath));
  EXPECT_EQ(run(&printed), TCL_OK) << Tcl_GetStringResult(interp);
  EXPECT_NE(printed.find("REPORT-ONLY MATCH u023/step"), std::string::npos)
      << printed;

  Tcl_DeleteInterp(interp);
}

// U-021: a golden written twice has the same bytes, with no time or text
// chunk (REQ-041).
TEST(GuiScreenshot, RepeatableBytes) {
  QTemporaryDir dir;
  ASSERT_TRUE(dir.isValid());
  QLabel label{"Gui 123"};
  label.setObjectName("u021Label");
  label.setFixedSize(120, 30);
  label.show();
  auto clearEnv = sg::make_scope_guard([] { clearFrameworkEnv(); });
  qputenv("GUI_TEST_FRAMEWORK_GOLDEN_DIR", (dir.path() + "/golden").toUtf8());
  qputenv("GUI_TEST_FRAMEWORK_ARTIFACT_DIR", (dir.path() + "/out").toUtf8());
  qputenv("GUI_TEST_FRAMEWORK_GOLDEN", "update");
  Tcl_Interp *interp = Tcl_CreateInterp();
  registerGuiTestCommands(interp);
  const QString golden =
      dir.path() + "/golden/" + platformDir() + "/u021/step.png";
  QList<QByteArray> writes;
  for (int i = 0; i < 2; ++i) {
    ASSERT_EQ(Tcl_Eval(interp, "gui_screenshot u021/step -widget u021Label"),
              TCL_OK)
        << Tcl_GetStringResult(interp);
    QFile file{golden};
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    writes << file.readAll();
  }
  EXPECT_EQ(writes[0], writes[1]);
  for (const char *chunk : {"tIME", "tEXt", "zTXt", "iTXt"})
    EXPECT_FALSE(writes[0].contains(chunk)) << chunk;

  Tcl_DeleteInterp(interp);
}

// U-026: folders before <scenario>/<step> become folders of the golden.
TEST(GuiScreenshot, NestedFolders) {
  QTemporaryDir dir;
  ASSERT_TRUE(dir.isValid());
  auto clearEnv = sg::make_scope_guard([] { clearFrameworkEnv(); });
  qputenv("GUI_TEST_FRAMEWORK_GOLDEN_DIR", (dir.path() + "/golden").toUtf8());
  qputenv("GUI_TEST_FRAMEWORK_ARTIFACT_DIR", (dir.path() + "/out").toUtf8());
  qputenv("GUI_TEST_FRAMEWORK_GOLDEN", "update");
  Tcl_Interp *interp = Tcl_CreateInterp();
  registerGuiTestCommands(interp);
  QLabel label{"nested"};
  label.setObjectName("u026Label");
  label.setFixedSize(120, 30);
  label.show();
  ASSERT_TRUE(QTest::qWaitForWindowExposed(&label));

  ASSERT_EQ(Tcl_Eval(interp, "gui_screenshot a/v2/s/x -widget u026Label"), TCL_OK)
      << Tcl_GetStringResult(interp);
  EXPECT_TRUE(QFile::exists(dir.path() + "/golden/" + platformDir() + "/a/v2/s/x.png"));
  qunsetenv("GUI_TEST_FRAMEWORK_GOLDEN");
  EXPECT_EQ(Tcl_Eval(interp, "gui_screenshot a/v2/s/x -widget u026Label"), TCL_OK)
      << Tcl_GetStringResult(interp);

  for (const char *id : {"x", "/s/x", "a//x", "s/x/", "a/../x"}) {
    const std::string command = std::string{"gui_screenshot "} + id + " -widget u026Label";
    EXPECT_EQ(Tcl_Eval(interp, command.c_str()), TCL_ERROR) << id;
  }

  Tcl_DeleteInterp(interp);
}

// -dialog shoots the whole modal dialog, which a static QMessageBox leaves unnamed.
TEST(GuiScreenshot, ModalDialog) {
  QTemporaryDir dir;
  ASSERT_TRUE(dir.isValid());
  auto clearEnv = sg::make_scope_guard([] { clearFrameworkEnv(); });
  qputenv("GUI_TEST_FRAMEWORK_GOLDEN_DIR", (dir.path() + "/golden").toUtf8());
  qputenv("GUI_TEST_FRAMEWORK_ARTIFACT_DIR", (dir.path() + "/out").toUtf8());
  qputenv("GUI_TEST_FRAMEWORK_GOLDEN", "update");
  Tcl_Interp *interp = Tcl_CreateInterp();
  registerGuiTestCommands(interp);
  EXPECT_EQ(Tcl_Eval(interp, "gui_screenshot s/x -dialog"), TCL_ERROR);
  EXPECT_STREQ(Tcl_GetStringResult(interp), "gui_screenshot s/x: no modal dialog shown");

  QMessageBox box{QMessageBox::Information, "Information", "Please specify a project name",
                  QMessageBox::Ok};
  box.setWindowModality(Qt::ApplicationModal);
  box.show();
  ASSERT_TRUE(QTest::qWaitForWindowExposed(&box));
  EXPECT_EQ(Tcl_Eval(interp, "gui_screenshot s/x -dialog -widget other"), TCL_ERROR);
  ASSERT_EQ(Tcl_Eval(interp, "gui_screenshot s/x -dialog"), TCL_OK)
      << Tcl_GetStringResult(interp);
  const QImage shot{dir.path() + "/golden/" + platformDir() + "/s/x.png"};
  EXPECT_EQ(shot.size(), box.size() * box.devicePixelRatioF());

  Tcl_DeleteInterp(interp);
}
