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
#include "GuiTestCommands.h"

extern "C" {
#include <tcl.h>
}

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QAbstractSpinBox>
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QCursor>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QFile>
#include <QEventLoop>
#include <QFileInfo>
#include <QGroupBox>
#include <QHash>
#include <QHeaderView>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QMap>
#include <QMenu>
#include <QMessageBox>
#include <QMetaEnum>
#include <QMetaProperty>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPointer>
#include <QSet>
#include <QStyle>
#include <QStyleHints>
#include <QStyleOptionViewItem>
#include <QTabBar>
#include <QTabWidget>
#include <QTableView>
#include <QTextEdit>
#include <QThread>
#include <QTimer>
#include <QTreeView>
#include <QWheelEvent>
#include <QWindow>
#include <functional>
#include <iostream>
#include <optional>
#include <utility>

#include "GuiRecorder.h"
#include "GuiScreenshot.h"
#include "GuiTestHub.h"
#include "GuiTestMode.h"
#include "GuiTestRunner.h"

// Exported by QtGui for QTest: delivers mouse input as the window system does.
QT_BEGIN_NAMESPACE
Q_GUI_EXPORT void qt_handleMouseEvent(QWindow *window, const QPointF &local,
                                      const QPointF &global,
                                      Qt::MouseButtons state,
                                      Qt::MouseButton button,
                                      QEvent::Type type,
                                      Qt::KeyboardModifiers mods,
                                      int timestamp);
// Exported by QtGui for QTest: a key press as the window system delivers it,
// shortcuts included.
Q_GUI_EXPORT void qt_handleKeyEvent(QWindow *window, QEvent::Type t, int k,
                                    Qt::KeyboardModifiers mods,
                                    const QString &text, bool autorep,
                                    ushort count);
QT_END_NAMESPACE

namespace FOEDAG {

namespace {

constexpr int kDefaultTimeoutMs = 30000;
constexpr int kPollMs = 20;

// Every gui_* action: the snapshot gui_wait_event counts from, and one
// recorder frame, so the recorder writes it as a user's action.
struct GuiTestAction {
  explicit GuiTestAction(QObject *target) : frame(target) {
    GuiTestHub::instance()->takeSnapshot();
  }
  GuiRecorder::Frame frame;
};

int fail(Tcl_Interp *interp, const QString &message) {
  Tcl_SetObjResult(interp, Tcl_NewStringObj(message.toUtf8().constData(), -1));
  return TCL_ERROR;
}

int succeed(Tcl_Interp *interp, const QString &result = {}) {
  Tcl_SetObjResult(interp, Tcl_NewStringObj(result.toUtf8().constData(), -1));
  return TCL_OK;
}

QString plain(QString text) { return text.remove('&'); }

QString describe(const QObject *o) {
  return QString("%1 '%2'").arg(o->metaObject()->className(), o->objectName());
}

struct Options {
  QStringList positional;
  QHash<QString, QString> values;
  QSet<QString> flags;
};

// Options may appear anywhere after the command name.
bool parseOptions(int argc, const char *argv[], const QSet<QString> &valueOpts,
                  const QSet<QString> &flagOpts, Options *out,
                  QString *error) {
  for (int i = 1; i < argc; ++i) {
    const QString arg = QString::fromUtf8(argv[i]);
    if (valueOpts.contains(arg)) {
      if (i + 1 >= argc) {
        *error = QString("option %1 needs a value").arg(arg);
        return false;
      }
      out->values.insert(arg, QString::fromUtf8(argv[++i]));
    } else if (flagOpts.contains(arg)) {
      out->flags.insert(arg);
    } else {
      out->positional.append(arg);
    }
  }
  return true;
}

bool timeoutOption(const Options &options, int *timeoutMs, QString *error) {
  *timeoutMs = kDefaultTimeoutMs;
  if (!options.values.contains("-timeout")) return true;
  bool ok{false};
  *timeoutMs = options.values.value("-timeout").toInt(&ok);
  if (!ok || *timeoutMs < 0) {
    *error = "-timeout expects milliseconds";
    return false;
  }
  return true;
}

QList<QAction *> allActions() {
  QSet<QAction *> actions;
  for (QWidget *w : QApplication::allWidgets()) {
    for (QAction *a : w->actions()) actions.insert(a);
    for (QAction *a : w->findChildren<QAction *>(Qt::FindDirectChildrenOnly))
      actions.insert(a);
  }
  return actions.values();
}

// Qt keeps a dock behind another dock's tab visible but moves it off screen;
// QDockWidget::visibilityChanged tests the same way.
bool behindDockTab(const QWidget *w) {
  for (; w; w = w->parentWidget()) {
    auto dock = qobject_cast<const QDockWidget *>(w);
    if (dock && !dock->isFloating() &&
        (dock->geometry().right() < 0 || dock->geometry().bottom() < 0))
      return true;
  }
  return false;
}

bool shown(const QWidget *w) { return w->isVisible() && !behindDockTab(w); }

// Exactly one visible widget with this objectName (and class) must exist.
QWidget *findWidget(const QString &name, const QString &className,
                    QString *error) {
  QList<QWidget *> visible;
  int hidden = 0;
  for (QWidget *w : QApplication::allWidgets()) {
    if (w->objectName() != name) continue;
    if (!className.isEmpty() && !w->inherits(className.toUtf8().constData()))
      continue;
    (shown(w) ? visible.append(w) : void(++hidden));
  }
  if (visible.size() == 1) return visible.first();
  if (visible.isEmpty()) {
    *error = QString("no visible widget named '%1'").arg(name);
    if (hidden) *error += QString(" (%1 hidden)").arg(hidden);
  } else {
    QStringList classes;
    for (QWidget *w : visible) classes << w->metaObject()->className();
    *error = QString("%1 visible widgets named '%2' (%3)")
                 .arg(visible.size())
                 .arg(name, classes.join(", "));
  }
  return nullptr;
}

QAction *findAction(const QString &name, QString *error) {
  QList<QAction *> found;
  for (QAction *a : allActions())
    if (a->objectName() == name) found.append(a);
  // Views rebuilt on reopen leave their old, hidden copies alive.
  if (found.size() > 1) {
    QList<QAction *> live;
    for (QAction *a : found) {
      auto parent = qobject_cast<QWidget *>(a->parent());
      if (!parent || parent->isVisible()) live.append(a);
    }
    if (!live.isEmpty()) found = live;
  }
  if (found.size() == 1) return found.first();
  *error = found.isEmpty()
               ? QString("no action named '%1'").arg(name)
               : QString("%1 actions named '%2'").arg(found.size()).arg(name);
  return nullptr;
}

// For reading only: a hidden widget can still be checked, for example that it
// is hidden. Used when no visible widget has the name and one hidden one does.
QWidget *findHiddenWidget(const QString &name) {
  QWidget *found{nullptr};
  for (QWidget *w : QApplication::allWidgets()) {
    if (w->objectName() != name || shown(w)) continue;
    if (found) return nullptr;
    found = w;
  }
  return found;
}

QObject *findObject(const QString &name, QString *error) {
  QString widgetError;
  if (QWidget *w = findWidget(name, {}, &widgetError)) return w;
  if (widgetError.endsWith("(1 hidden)")) return findHiddenWidget(name);
  QString actionError;
  if (QAction *a = findAction(name, &actionError)) return a;
  const bool noAction = actionError.startsWith("no action");
  *error = noAction ? widgetError + " and no action of that name" : actionError;
  return nullptr;
}

// Polls the condition until it holds or the timeout expires. A modal dialog
// opened above the wait blocks its return until the dialog closes; if it is
// still open at the timeout, the run is ended from inside its loop. A strict
// wait does not let the next script line answer such a dialog.
bool waitUntil(const std::function<bool()> &condition, int timeoutMs,
               const QString &what, bool strict) {
  std::optional<GuiTestRunner::StrictWait> guard;
  if (strict) guard.emplace();
  GuiTestHub::instance()->pollBusy();
  if (condition()) return true;

  QElapsedTimer elapsed;
  elapsed.start();
  QEventLoop loop;
  const int level = QThread::currentThread()->loopLevel() + 1;
  bool satisfied{false};
  QTimer poll;
  poll.setInterval(kPollMs);
  QObject::connect(&poll, &QTimer::timeout, &loop, [&]() {
    GuiTestHub::instance()->pollBusy();
    const bool nested = QThread::currentThread()->loopLevel() > level;
    if (!satisfied) satisfied = condition();
    if (satisfied) {
      loop.quit();
      if (!nested) return;
    }
    if (elapsed.elapsed() < timeoutMs) return;
    if (nested) {
      // This wait returns only after the loop running inside it ends.
      QWidget *modal = QApplication::activeModalWidget();
      const QString inner =
          modal ? QString("dialog '%1' (%2)")
                      .arg(modal->windowTitle(), modal->objectName())
                : QString("a nested event loop");
      GuiTestRunner::instance()->fail(
          satisfied ? QString("%1: the condition held, but %2 did not end "
                              "within %3 ms")
                          .arg(what, inner)
                          .arg(timeoutMs)
                    : QString("%1: timed out after %2 ms while %3 is open")
                          .arg(what)
                          .arg(timeoutMs)
                          .arg(inner));
    }
    loop.quit();
  });
  poll.start();
  loop.exec();
  return satisfied;
}

// The widget an action works on. A widget that exists but is hidden is waited
// for: a dock opened by the previous action is shown a few event-loop turns
// after that action returns, and no milestone marks it.
QWidget *findWidgetToAct(const QString &name, QString *error) {
  // A form rebuilt by the previous action, such as the IP parameters, shows
  // its new fields through queued calls and deletes the old ones later. Both
  // happen before a user's next input, so the old fields must not be found.
  QCoreApplication::sendPostedEvents();
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  if (QWidget *w = findWidget(name, {}, error)) return w;
  if (!error->endsWith(" hidden)")) return nullptr;
  QString ignored;
  waitUntil([&]() { return findWidget(name, {}, &ignored) != nullptr; },
            kDefaultTimeoutMs, "waiting for '" + name + "' to be shown", true);
  return findWidget(name, {}, error);
}

// A dialog left open is the usual reason a wait never ends.
QString openDialogNote() {
  QWidget *modal = QApplication::activeModalWidget();
  if (!modal) return {};
  return QString(" (dialog '%1' (%2) is open)")
      .arg(modal->windowTitle(), modal->objectName());
}

QWidget *mouseTarget(QWidget *w) {
  if (auto area = qobject_cast<QAbstractScrollArea *>(w)) return area->viewport();
  return w;
}

void sendMouse(QWidget *w, QEvent::Type type, const QPoint &pos,
               Qt::MouseButton button, Qt::MouseButtons buttons,
               Qt::KeyboardModifiers mods = Qt::NoModifier) {
  const QPointF local{pos};
  QMouseEvent event{type,   local,   QPointF{w->mapToGlobal(pos)},
                    button, buttons, mods};
  QCoreApplication::sendEvent(w, &event);
}

// A right click as the window system delivers it, so the application sees the
// button held (QGuiApplication::mouseButtons) and the cursor on the widget, as
// a context menu opened on press expects. That menu blocks this call until a
// later line picks from it.
class ContextMenuSeen : public QObject {
 public:
  bool seen{false};

 protected:
  bool eventFilter(QObject *, QEvent *event) override {
    if (event->type() == QEvent::ContextMenu) seen = true;
    return false;
  }
};

class DialogSeen : public QObject {
 public:
  bool seen{false};

 protected:
  bool eventFilter(QObject *watched, QEvent *event) override {
    auto w = qobject_cast<QWidget *>(watched);
    if (event->type() == QEvent::Show && w && w->isWindow() && w->isModal())
      seen = true;
    return false;
  }
};

void rightClick(QWidget *w, const QPoint &pos) {
  // Far enough apart that two clicks never make a double click.
  static int timestamp = 0;
  QPointer<QWidget> target = w;
  ContextMenuSeen contextMenu;
  w->installEventFilter(&contextMenu);
  QWidget *window = w->window();
  const QPointF global{w->mapToGlobal(pos)};
  const QPointF local{window->mapFromGlobal(w->mapToGlobal(pos))};
  QCursor::setPos(global.toPoint());
  QPointer<QWindow> handle = window->windowHandle();
  timestamp += QGuiApplication::styleHints()->mouseDoubleClickInterval() + 1;
  qt_handleMouseEvent(handle, local, global, Qt::RightButton, Qt::RightButton,
                      QEvent::MouseButtonPress, Qt::NoModifier, timestamp);
  QCoreApplication::processEvents();
  if (handle) {
    qt_handleMouseEvent(handle, local, global, Qt::NoButton, Qt::RightButton,
                        QEvent::MouseButtonRelease, Qt::NoModifier,
                        ++timestamp);
    QCoreApplication::processEvents();
  }
  if (!target) return;
  target->removeEventFilter(&contextMenu);
  // In tests Qt 6.9 made none for an item view; a widget may still want one.
  if (!contextMenu.seen) {
    QContextMenuEvent event{QContextMenuEvent::Mouse, pos,
                            global.toPoint()};
    QCoreApplication::sendEvent(target, &event);
  }
}

// The view itself, or the only item view inside a composite widget such as
// the Pin Planner's Errors view.
QAbstractItemView *itemViewOf(QWidget *w) {
  if (auto view = qobject_cast<QAbstractItemView *>(w)) return view;
  QAbstractItemView *found{nullptr};
  for (auto view : w->findChildren<QAbstractItemView *>()) {
    if (qobject_cast<QHeaderView *>(view)) continue;
    if (found) return nullptr;
    found = view;
  }
  return found;
}

// Every cell of `model` under `parent`, row by row. In a tree, children follow
// their row; other views are flat, whatever their model says about children.
// With `shownIn`, the rows that tree hides are left out. `found` gets every
// cell whose text is `wanted`.
void collectCells(const QAbstractItemModel *model, const QModelIndex &parent,
                  bool tree, QStringList *cells, QModelIndexList *found = nullptr,
                  const QString &wanted = {}, int role = Qt::DisplayRole,
                  const QTreeView *shownIn = nullptr) {
  for (int r = 0; r < model->rowCount(parent); ++r) {
    if (shownIn && shownIn->isRowHidden(r, parent)) continue;
    for (int c = 0; c < model->columnCount(parent); ++c) {
      const QModelIndex index = model->index(r, c, parent);
      const QString text = index.data().toString();
      if (found && text == wanted) found->append(index);
      cells->append(role == Qt::DisplayRole ? text : index.data(role).toString());
    }
    const QModelIndex first = model->index(r, 0, parent);
    if (tree && model->hasChildren(first))
      collectCells(model, first, tree, cells, found, wanted, role, shownIn);
  }
}

QMetaProperty textProperty(const QObject *o) {
  const QMetaObject *meta = o->metaObject();
  const int index = meta->indexOfProperty("text");
  return index < 0 ? QMetaProperty{} : meta->property(index);
}

QString displayedText(QObject *o, bool *ok) {
  *ok = true;
  if (auto w = qobject_cast<QLabel *>(o)) return w->text();
  if (auto w = qobject_cast<QLineEdit *>(o)) return w->text();
  if (auto w = qobject_cast<QAbstractButton *>(o)) return plain(w->text());
  if (auto w = qobject_cast<QComboBox *>(o)) return w->currentText();
  if (auto w = qobject_cast<QPlainTextEdit *>(o)) return w->toPlainText();
  if (auto w = qobject_cast<QTextEdit *>(o)) return w->toPlainText();
  if (auto w = qobject_cast<QAbstractSpinBox *>(o)) return w->text();
  if (auto w = qobject_cast<QTabWidget *>(o))
    return plain(w->tabText(w->currentIndex()));
  if (auto w = qobject_cast<QTabBar *>(o))
    return plain(w->tabText(w->currentIndex()));
  if (auto w = qobject_cast<QAbstractItemView *>(o))
    return w->currentIndex().data().toString();
  if (auto w = qobject_cast<QGroupBox *>(o)) return w->title();
  if (auto w = qobject_cast<QProgressBar *>(o)) return w->text();
  if (auto a = qobject_cast<QAction *>(o)) return plain(a->text());
  // A custom widget, such as the QScintilla editor wrapper, opts in with a
  // `text` Q_PROPERTY.
  if (const QMetaProperty p = textProperty(o); p.isReadable())
    return p.read(o).toString();
  if (auto w = qobject_cast<QWidget *>(o); w && w->isWindow())
    return w->windowTitle();
  *ok = false;
  return {};
}

// A standard button by its Qt name first: the label of one, such as Discard,
// depends on the desktop.
QAbstractButton *dialogButton(QWidget *dialog, const QString &text) {
  const auto buttons = dialog->findChildren<QAbstractButton *>();
  for (QAbstractButton *b : buttons)
    if (b->isVisible() && standardButtonName(b) == text) return b;
  for (QAbstractButton *b : buttons)
    if (b->isVisible() && plain(b->text()) == text) return b;
  return nullptr;
}

QAbstractButton *roleButton(QWidget *dialog, bool accept) {
  const QSet<QDialogButtonBox::ButtonRole> roles =
      accept ? QSet{QDialogButtonBox::AcceptRole, QDialogButtonBox::YesRole}
             : QSet{QDialogButtonBox::RejectRole, QDialogButtonBox::NoRole};
  for (auto box : dialog->findChildren<QDialogButtonBox *>())
    for (QAbstractButton *b : box->buttons())
      if (b->isVisible() && b->isEnabled() && roles.contains(box->buttonRole(b)))
        return b;
  return nullptr;
}

// Answers the active modal dialog. Returns an error message, or empty.
QString answerDialog(QWidget *modal, const QString &how, const QString &text) {
  const GuiTestAction act{modal};
  if (how == "button") {
    QAbstractButton *b = dialogButton(modal, text);
    if (!b) return QString("dialog '%1' has no button '%2'")
                   .arg(modal->windowTitle(), text);
    if (!b->isEnabled()) return QString("button '%1' is disabled").arg(text);
    b->click();
    return {};
  }
  const bool accept = how == "accept";
  if (QAbstractButton *b = roleButton(modal, accept)) {
    b->click();
    return {};
  }
  if (auto box = qobject_cast<QMessageBox *>(modal); box && !accept &&
                                                      box->escapeButton()) {
    box->escapeButton()->click();
    return {};
  }
  auto dialog = qobject_cast<QDialog *>(modal);
  if (!dialog) return QString("%1 is not a dialog").arg(describe(modal));
  accept ? dialog->accept() : dialog->reject();
  return {};
}

int guiFind(void *, Tcl_Interp *interp, int argc, const char *argv[]) {
  Options o;
  QString error;
  if (!parseOptions(argc, argv, {"-class"}, {}, &o, &error) ||
      o.positional.size() != 1)
    return fail(interp, "usage: gui_find <objName> [-class <QClass>]" +
                            (error.isEmpty() ? "" : ": " + error));
  const QString name = o.positional.first();
  if (!findWidget(name, o.values.value("-class"), &error))
    return fail(interp, QString("gui_find %1: %2").arg(name, error));
  return succeed(interp, name);
}

// The visible tab of the main window's dock tab bars that shows `dock`.
bool dockTab(QDockWidget *dock, QTabBar **bar, int *index) {
  auto window = qobject_cast<QMainWindow *>(dock->parentWidget());
  if (!window) return false;
  for (QTabBar *b : window->findChildren<QTabBar *>(Qt::FindDirectChildrenOnly)) {
    if (!b->isVisible()) continue;
    for (int i = 0; i < b->count(); ++i) {
      if (dockOfTab(b, i) == dock) {
        *bar = b;
        *index = i;
        return true;
      }
    }
  }
  return false;
}

int clickDockTab(Tcl_Interp *interp, const QString &name) {
  const QString what = QString("gui_click %1 -tab").arg(name);
  auto named = [&]() {
    QList<QDockWidget *> docks;
    for (QWidget *w : QApplication::allWidgets())
      if (auto dock = qobject_cast<QDockWidget *>(w);
          dock && w->objectName() == name)
        docks << dock;
    return docks;
  };
  if (named().isEmpty())
    return fail(interp, QString("%1: no dock named '%2'").arg(what, name));
  // A reopened project leaves the old docks alive but out of the layout, so
  // only one dock of that name has a tab. A dock shown by the previous action
  // gets its tab a few event-loop turns later, as findWidgetToAct waits.
  QTabBar *bar{nullptr};
  int index{-1};
  int withTab{0};
  auto found = [&]() {
    withTab = 0;
    for (QDockWidget *dock : named()) {
      QTabBar *b{nullptr};
      int i{-1};
      if (dockTab(dock, &b, &i)) {
        ++withTab;
        bar = b;
        index = i;
      }
    }
    return withTab == 1;
  };
  if (!found())
    waitUntil(found, kDefaultTimeoutMs, "waiting for the tab of '" + name + "'",
              true);
  if (withTab != 1)
    return fail(interp,
                withTab ? QString("%1: %2 docks named '%3' have a tab")
                              .arg(what).arg(withTab).arg(name)
                        : what + ": the dock has no tab (closed, floating, or "
                                 "alone in its area)");
  const GuiTestAction act{bar};
  emit bar->tabBarClicked(index);  // a real click emits it; the recorder uses it
  bar->setCurrentIndex(index);
  return succeed(interp);
}

}  // namespace

QString standardButtonName(QAbstractButton *button) {
  auto box = qobject_cast<QDialogButtonBox *>(button->parentWidget());
  const QDialogButtonBox::StandardButton which =
      box ? box->standardButton(button) : QDialogButtonBox::NoButton;
  if (which == QDialogButtonBox::NoButton) return {};
  return QMetaEnum::fromType<QDialogButtonBox::StandardButtons>().valueToKey(
      which);
}

QRect checkIndicatorRect(QAbstractItemView *view, const QModelIndex &index) {
  QStyleOptionViewItem option;
  option.initFrom(view);
  option.rect = view->visualRect(index);
  option.features |= QStyleOptionViewItem::HasCheckIndicator;
  option.checkState = index.data(Qt::CheckStateRole).value<Qt::CheckState>();
  return view->style()->subElementRect(QStyle::SE_ItemViewItemCheckIndicator,
                                       &option, view);
}

QRect branchIndicatorRect(const QTreeView *view, const QModelIndex &index) {
  const QRect item = view->visualRect(index.siblingAtColumn(0));
  return {item.left() - view->indentation(), item.top(), view->indentation(),
          item.height()};
}

// Why `index` is hidden inside a collapsed parent, or empty. It names the
// outermost one, the next to expand.
static QString inCollapsed(QAbstractItemView *view, const QModelIndex &index,
                           const QString &command, const QString &name) {
  QString collapsed;
  if (auto tree = qobject_cast<QTreeView *>(view))
    for (QModelIndex p = index.parent(); p.isValid(); p = p.parent())
      if (!tree->isExpanded(p)) collapsed = p.data().toString();
  if (collapsed.isEmpty()) return {};
  return QString("%1 %2: item '%3' is inside collapsed '%4'; expand it first "
                 "with gui_click %2 -item %4 -expand")
      .arg(command, name, index.data().toString(), collapsed);
}

// Why a user could not click `index` now, or empty: a collapsed parent hides
// it, the row is hidden, or it is scrolled out of the view.
static QString itemNotShown(QAbstractItemView *view, const QModelIndex &index,
                            const QString &command, const QString &name) {
  const QString item = index.data().toString();
  if (QString why = inCollapsed(view, index, command, name); !why.isEmpty())
    return why;
  // A hidden row's rect is empty, and its centre (0,0) is inside the view.
  if (view->visualRect(index).isEmpty())
    return QString("%1 %2: item '%3' is hidden").arg(command, name, item);
  if (!view->viewport()->rect().contains(view->visualRect(index).center()))
    return QString("%1 %2: item '%3' is scrolled out of view; scroll to it "
                   "first with gui_scroll_to %2 %3")
        .arg(command, name, item);
  return {};
}

// Of the items that match, the one a user can best reach: on screen, then
// scrolled out of view, then hidden or inside a collapsed parent. Among equals,
// the first. So a hidden duplicate does not shadow the item the user sees.
static QModelIndex bestShown(QAbstractItemView *view,
                             const QModelIndexList &hits) {
  QModelIndex best;
  int bestRank = 3;
  for (const QModelIndex &index : hits) {
    const QRect rect = view->visualRect(index);
    int rank = 0;
    if (!inCollapsed(view, index, {}, {}).isEmpty() || rect.isEmpty())
      rank = 2;
    else if (!view->viewport()->rect().contains(rect.center()))
      rank = 1;
    if (rank < bestRank) {
      best = index;
      bestRank = rank;
    }
  }
  return best;
}

namespace {

int guiClick(void *, Tcl_Interp *interp, int argc, const char *argv[]) {
  Options o;
  QString error;
  if (!parseOptions(argc, argv, {"-button", "-item", "-at"},
                    {"-double", "-tab", "-check", "-ctrl", "-expand",
                     "-collapse"},
                    &o, &error) ||
      o.positional.size() != 1)
    return fail(interp,
                "usage: gui_click <objName> [-item <text> [-check | -expand | "
                "-collapse]] [-at {x y}] [-button left|middle|right] [-double] [-ctrl] "
                "| gui_click <dock> -tab");
  const QString name = o.positional.first();
  if (o.flags.contains("-tab")) {
    if (o.values.size() || o.flags.size() > 1)
      return fail(interp, QString("gui_click %1: -tab takes no other option")
                              .arg(name));
    return clickDockTab(interp, name);
  }
  const QString button = o.values.value("-button", "left");
  if (button != "left" && button != "middle" && button != "right")
    return fail(interp,
                QString("gui_click %1: -button must be left, middle or right")
                    .arg(name));
  if (button != "left" && o.flags.contains("-double"))
    return fail(interp,
                QString("gui_click %1: -double is for the left button only")
                    .arg(name));
  const bool check = o.flags.contains("-check");
  const bool expand = o.flags.contains("-expand");
  const bool collapse = o.flags.contains("-collapse");
  if ((expand || collapse) &&
      (!o.values.contains("-item") || o.values.contains("-button") ||
       o.flags.size() > 1))
    return fail(interp, QString("gui_click %1: -expand and -collapse are for "
                                "a single left click on an -item")
                            .arg(name));
  if (check && (!o.values.contains("-item") || button != "left" ||
                o.flags.contains("-double")))
    return fail(interp, QString("gui_click %1: -check is for a single left "
                                "click on an -item")
                            .arg(name));
  QWidget *w = findWidgetToAct(name, &error);
  if (!w) return fail(interp, QString("gui_click %1: %2").arg(name, error));
  if (!w->isEnabled())
    return fail(interp, QString("gui_click %1: widget is disabled").arg(name));

  QWidget *target = mouseTarget(w);
  QPoint pos = target->rect().center();
  QPersistentModelIndex checked;
  QVariant checkedBefore;
  if (o.values.contains("-at")) {
    const QStringList xy =
        o.values.value("-at").split(' ', Qt::SkipEmptyParts);
    bool okX{false};
    bool okY{false};
    if (xy.size() == 2) pos = {xy.at(0).toInt(&okX), xy.at(1).toInt(&okY)};
    if (!okX || !okY || o.values.contains("-item"))
      return fail(interp, QString("gui_click %1: -at takes {x y}, without -item")
                              .arg(name));
  }
  if (o.values.contains("-item")) {
    const QString item = o.values.value("-item");
    QAbstractItemView *view = itemViewOf(w);
    if (!view || !view->model())
      return fail(interp, QString("gui_click %1: %2 has no items")
                              .arg(name, w->metaObject()->className()));
    QStringList cells;
    QModelIndexList hits;
    collectCells(view->model(), view->rootIndex(),
                 qobject_cast<QTreeView *>(view), &cells, &hits, item);
    const QModelIndex index = bestShown(view, hits);
    if (!index.isValid())
      return fail(interp, QString("gui_click %1: no item '%2' (items: %3)")
                              .arg(name, item, cells.mid(0, 10).join(", ")));
    if (const QString why = itemNotShown(view, index, "gui_click", name);
        !why.isEmpty())
      return fail(interp, why);
    target = view->viewport();
    pos = view->visualRect(index).center();
    if (expand || collapse) {
      auto tree = qobject_cast<QTreeView *>(view);
      if (!tree || !view->model()->hasChildren(index.siblingAtColumn(0)))
        return fail(interp, QString("gui_click %1: item '%2' has nothing to "
                                    "expand")
                                .arg(name, item));
      if (tree->isExpanded(index.siblingAtColumn(0)) == expand)
        return fail(interp, QString("gui_click %1: item '%2' is already %3")
                                .arg(name, item,
                                     expand ? "expanded" : "collapsed"));
      const GuiTestAction act{w};
      pos = branchIndicatorRect(tree, index).center();
      sendMouse(target, QEvent::MouseButtonPress, pos, Qt::LeftButton,
                Qt::LeftButton);
      sendMouse(target, QEvent::MouseButtonRelease, pos, Qt::LeftButton,
                Qt::NoButton);
      if (tree->isExpanded(index.siblingAtColumn(0)) != expand)
        return fail(interp, QString("gui_click %1: clicking the arrow of '%2' "
                                    "did not %3 it")
                                .arg(name, item, expand ? "expand" : "collapse"));
      return succeed(interp);
    }
    if (check) {
      if (!(index.flags() & Qt::ItemIsUserCheckable))
        return fail(interp, QString("gui_click %1: item '%2' has no checkbox")
                                .arg(name, item));
      pos = checkIndicatorRect(view, index).center();
      checked = index;
      checkedBefore = index.data(Qt::CheckStateRole);
    }
  }

  const GuiTestAction act{w};
  const bool dbl = o.flags.contains("-double");
  const Qt::KeyboardModifiers mods =
      o.flags.contains("-ctrl") ? Qt::ControlModifier : Qt::NoModifier;
  auto pushButton = qobject_cast<QAbstractButton *>(w);
  if (pushButton && button == "left" && !dbl && mods == Qt::NoModifier) {
    if (GuiRecorder::isActive())
      GuiRecorder::instance()->aboutToClick(pushButton);
    // A press moves focus first. A dialog the old focus widget opens on losing
    // it takes the rest of the click, so the button never fires.
    if (pushButton->focusPolicy() & Qt::ClickFocus) {
      QPointer<QAbstractButton> target = pushButton;
      DialogSeen dialog;
      qApp->installEventFilter(&dialog);
      pushButton->setFocus(Qt::MouseFocusReason);
      qApp->removeEventFilter(&dialog);
      if (dialog.seen || !target) return succeed(interp);
    }
    pushButton->click();
    return succeed(interp);
  }
  if (button == "right") {
    rightClick(target, pos);
    return succeed(interp);
  }
  const Qt::MouseButton pressed =
      button == "middle" ? Qt::MiddleButton : Qt::LeftButton;
  sendMouse(target, QEvent::MouseButtonPress, pos, pressed, pressed, mods);
  sendMouse(target, QEvent::MouseButtonRelease, pos, pressed, Qt::NoButton,
            mods);
  if (dbl) {
    sendMouse(target, QEvent::MouseButtonDblClick, pos, Qt::LeftButton,
              Qt::LeftButton);
    sendMouse(target, QEvent::MouseButtonRelease, pos, Qt::LeftButton,
              Qt::NoButton);
  }
  if (checked.isValid() && checked.data(Qt::CheckStateRole) == checkedBefore)
    return fail(interp, QString("gui_click %1: clicking the checkbox of '%2' "
                                "did not change it")
                            .arg(name, o.values.value("-item")));
  return succeed(interp);
}

// A user clicks into a field before typing, and some widgets depend on it: a
// file dialog rewrites a typed path to the bare file name unless its field has
// focus. A window that is not active (it has just opened, or another window
// was clicked) is activated first: activateWindow() asks the window manager,
// which takes effect later, if at all (not on offscreen), so Qt is also told
// at once.
void focusForTyping(QWidget *w) {
  QWidget *window = w->window();
  if (!window->isActiveWindow()) {
    window->activateWindow();
    QT_WARNING_PUSH
    QT_WARNING_DISABLE_DEPRECATED
    QApplication::setActiveWindow(window);
    QT_WARNING_POP
  }
  w->setFocus(Qt::OtherFocusReason);
}

int guiSetText(void *, Tcl_Interp *interp, int argc, const char *argv[]) {
  if (argc != 3) return fail(interp, "usage: gui_set_text <objName> <text>");
  const QString name = QString::fromUtf8(argv[1]);
  const QString text = QString::fromUtf8(argv[2]);
  QString error;
  QWidget *w = findWidgetToAct(name, &error);
  if (!w) return fail(interp, QString("gui_set_text %1: %2").arg(name, error));
  if (!w->isEnabled())
    return fail(interp,
                QString("gui_set_text %1: widget is disabled").arg(name));

  const GuiTestAction act{w};
  auto typeInto = [&](QLineEdit *edit) -> int {
    if (edit->isReadOnly())
      return fail(interp,
                  QString("gui_set_text %1: widget is read-only").arg(name));
    focusForTyping(edit);
    // insert() goes through the validator and emits textEdited like typing.
    edit->selectAll();
    edit->insert(text);
    if (edit->text() != text)
      return fail(interp, QString("gui_set_text %1: expected '%2', got '%3'")
                              .arg(name, text, edit->text()));
    // Qt does not finish an edit its validator rejects; the field stays red.
    if (edit->hasAcceptableInput()) emit edit->editingFinished();
    return succeed(interp);
  };
  if (w->inherits("QConsole")) {
    // The console reads a command typed at its prompt and run on Return. A
    // multiline command, as the recorder writes it, has a Return per line.
    for (const QChar c : text) {
      QKeyEvent key = c == '\n'
                          ? QKeyEvent{QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier}
                          : QKeyEvent{QEvent::KeyPress, 0, Qt::NoModifier, QString{c}};
      QCoreApplication::sendEvent(w, &key);
    }
    QKeyEvent enter{QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier};
    QCoreApplication::sendEvent(w, &enter);
    return succeed(interp);
  }
  if (auto edit = qobject_cast<QLineEdit *>(w)) return typeInto(edit);
  if (auto combo = qobject_cast<QComboBox *>(w); combo && combo->lineEdit())
    return typeInto(combo->lineEdit());
  if (auto spin = qobject_cast<QAbstractSpinBox *>(w)) {
    auto edit = spin->findChild<QLineEdit *>();
    if (!edit) return fail(interp, QString("gui_set_text %1: no editor").arg(name));
    edit->selectAll();
    edit->insert(text);
    spin->interpretText();
    emit spin->editingFinished();
    return succeed(interp);
  }
  if (auto edit = qobject_cast<QPlainTextEdit *>(w); edit && !edit->isReadOnly()) {
    edit->setPlainText(text);
    return succeed(interp);
  }
  if (auto edit = qobject_cast<QTextEdit *>(w); edit && !edit->isReadOnly()) {
    edit->setPlainText(text);
    return succeed(interp);
  }
  if (const QMetaProperty p = textProperty(w); p.isWritable()) {
    p.write(w, text);
    return succeed(interp);
  }
  return fail(interp, QString("gui_set_text %1: %2 does not take text")
                          .arg(name, w->metaObject()->className()));
}

int guiSelect(void *, Tcl_Interp *interp, int argc, const char *argv[]) {
  Options o;
  QString error;
  if (!parseOptions(argc, argv, {"-column"}, {}, &o, &error) ||
      o.positional.size() != 2)
    return fail(interp, "usage: gui_select <objName> <itemText> [-column n]");
  const QString name = o.positional.at(0);
  const QString item = o.positional.at(1);
  bool columnOk{false};
  const int column = o.values.value("-column", "0").toInt(&columnOk);
  if (!columnOk || column < 0)
    return fail(interp, QString("gui_select %1: -column expects a column number")
                            .arg(name));
  QWidget *w = findWidgetToAct(name, &error);
  if (!w) return fail(interp, QString("gui_select %1: %2").arg(name, error));
  if (!w->isEnabled())
    return fail(interp, QString("gui_select %1: widget is disabled").arg(name));

  const GuiTestAction act{w};
  auto notFound = [&](const QStringList &items) {
    return fail(interp, QString("gui_select %1: no item '%2' (items: %3)")
                            .arg(name, item, items.mid(0, 10).join(", ")));
  };
  if (auto combo = qobject_cast<QComboBox *>(w)) {
    const int index = combo->findText(item, Qt::MatchExactly);
    if (index < 0) {
      QStringList items;
      for (int i = 0; i < combo->count(); ++i) items << combo->itemText(i);
      return notFound(items);
    }
    // Picking the current item again resets an editable combo's text to it,
    // as QComboBox does for a click in the popup.
    if (index == combo->currentIndex() && combo->lineEdit())
      combo->lineEdit()->setText(item);
    else
      combo->setCurrentIndex(index);
    emit combo->activated(index);
    emit combo->textActivated(item);
    return succeed(interp);
  }
  QTabBar *bar = qobject_cast<QTabBar *>(w);
  if (auto tabs = qobject_cast<QTabWidget *>(w)) bar = tabs->tabBar();
  if (bar) {
    QStringList items;
    for (int i = 0; i < bar->count(); ++i) {
      if (plain(bar->tabText(i)) == item) {
        emit bar->tabBarClicked(i);  // a real click emits it; the recorder uses it
        bar->setCurrentIndex(i);
        return succeed(interp);
      }
      items << plain(bar->tabText(i));
    }
    return notFound(items);
  }
  if (auto view = qobject_cast<QAbstractItemView *>(w); view && view->model()) {
    QAbstractItemModel *model = view->model();
    const QModelIndexList hits =
        model->match(model->index(0, column, view->rootIndex()),
                     Qt::DisplayRole, item, -1,
                     Qt::MatchExactly | Qt::MatchRecursive | Qt::MatchWrap);
    if (hits.isEmpty()) {
      QStringList items;
      for (int r = 0; r < model->rowCount(view->rootIndex()); ++r)
        items << model->index(r, column, view->rootIndex()).data().toString();
      return notFound(items);
    }
    const QModelIndex index = bestShown(view, hits);
    if (const QString why = itemNotShown(view, index, "gui_select", name);
        !why.isEmpty())
      return fail(interp, why);
    view->setCurrentIndex(index);
    emit view->clicked(index);
    return succeed(interp);
  }
  return fail(interp, QString("gui_select %1: %2 has no items")
                          .arg(name, w->metaObject()->className()));
}

int guiTriggerAction(void *, Tcl_Interp *interp, int argc, const char *argv[]) {
  if (argc != 2) return fail(interp, "usage: gui_trigger_action <objName>");
  const QString name = QString::fromUtf8(argv[1]);
  QString error;
  QAction *action = findAction(name, &error);
  if (!action)
    return fail(interp, QString("gui_trigger_action %1: %2").arg(name, error));
  if (!action->isEnabled())
    return fail(interp,
                QString("gui_trigger_action %1: action is disabled").arg(name));
  const GuiTestAction act{action};
  // From an open menu, picked as a user does, so the menu closes.
  if (auto menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
      menu && menu->actions().contains(action)) {
    menu->setActiveAction(action);
    QKeyEvent enter{QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier};
    QCoreApplication::sendEvent(menu, &enter);
    return succeed(interp);
  }
  action->trigger();
  return succeed(interp);
}

int guiGet(void *, Tcl_Interp *interp, int argc, const char *argv[]) {
  if (argc != 3)
    return fail(interp,
                "usage: gui_get <objName> "
                "<property>|-text|-items|-shown|-tooltips|-columns");
  const QString name = QString::fromUtf8(argv[1]);
  const QString what = QString::fromUtf8(argv[2]);
  QString error;
  QObject *o = findObject(name, &error);
  if (!o) return fail(interp, QString("gui_get %1: %2").arg(name, error));
  if (what == "-columns") {
    QAbstractItemView *view =
        o->isWidgetType() ? itemViewOf(static_cast<QWidget *>(o)) : nullptr;
    if (!view || !view->model())
      return fail(interp, QString("gui_get %1: %2 has no columns")
                              .arg(name, o->metaObject()->className()));
    QAbstractItemModel *model = view->model();
    Tcl_Obj *list = Tcl_NewListObj(0, nullptr);
    for (int c = 0; c < model->columnCount(view->rootIndex()); ++c)
      Tcl_ListObjAppendElement(
          interp, list,
          Tcl_NewStringObj(
              model->headerData(c, Qt::Horizontal).toString().toUtf8().constData(),
              -1));
    Tcl_SetObjResult(interp, list);
    return TCL_OK;
  }
  if (what == "-items" || what == "-shown" || what == "-tooltips") {
    const int role = what == "-tooltips" ? Qt::ToolTipRole : Qt::DisplayRole;
    QStringList items;
    if (auto combo = qobject_cast<QComboBox *>(o); combo && role == Qt::DisplayRole) {
      for (int i = 0; i < combo->count(); ++i) items << combo->itemText(i);
    } else if (QAbstractItemView *view =
                   o->isWidgetType() ? itemViewOf(static_cast<QWidget *>(o))
                                     : nullptr;
               view && view->model()) {
      auto tree = qobject_cast<QTreeView *>(view);
      collectCells(view->model(), view->rootIndex(), tree, &items, nullptr, {},
                   role, what == "-shown" ? tree : nullptr);
    } else {
      return fail(interp, QString("gui_get %1: %2 has no items")
                              .arg(name, o->metaObject()->className()));
    }
    Tcl_Obj *list = Tcl_NewListObj(0, nullptr);
    for (const QString &s : items)
      Tcl_ListObjAppendElement(interp, list,
                               Tcl_NewStringObj(s.toUtf8().constData(), -1));
    Tcl_SetObjResult(interp, list);
    return TCL_OK;
  }
  if (what == "-text") {
    bool ok{false};
    const QString text = displayedText(o, &ok);
    if (!ok)
      return fail(interp, QString("gui_get %1: %2 shows no text")
                              .arg(name, o->metaObject()->className()));
    return succeed(interp, text);
  }
  if (what == "visible" && o->isWidgetType())
    return succeed(interp, shown(static_cast<QWidget *>(o)) ? "1" : "0");
  const QVariant value = o->property(what.toUtf8().constData());
  if (!value.isValid())
    return fail(interp, QString("gui_get %1: %2 has no property '%3'")
                            .arg(name, o->metaObject()->className(), what));
  if (value.typeId() == QMetaType::Bool)
    return succeed(interp, value.toBool() ? "1" : "0");
  if (value.typeId() == QMetaType::QStringList) {
    Tcl_Obj *list = Tcl_NewListObj(0, nullptr);
    for (const QString &s : value.toStringList())
      Tcl_ListObjAppendElement(
          interp, list, Tcl_NewStringObj(s.toUtf8().constData(), -1));
    Tcl_SetObjResult(interp, list);
    return TCL_OK;
  }
  return succeed(interp, value.toString());
}

int guiDrag(void *, Tcl_Interp *interp, int argc, const char *argv[]) {
  Options o;
  QString error;
  if (!parseOptions(argc, argv, {"-button"}, {}, &o, &error) ||
      o.positional.size() != 5)
    return fail(interp, "usage: gui_drag <objName> <x1> <y1> <x2> <y2> "
                        "[-button left|middle|right]");
  const QString name = o.positional.first();
  const QString buttonName = o.values.value("-button", "left");
  const QMap<QString, Qt::MouseButton> buttons{{"left", Qt::LeftButton},
                                               {"middle", Qt::MiddleButton},
                                               {"right", Qt::RightButton}};
  if (!buttons.contains(buttonName))
    return fail(interp,
                QString("gui_drag %1: -button must be left, middle or right")
                    .arg(name));
  const Qt::MouseButton button = buttons.value(buttonName);
  int c[4];
  for (int i = 0; i < 4; ++i) {
    bool ok{false};
    c[i] = o.positional.at(i + 1).toInt(&ok);
    if (!ok)
      return fail(interp, QString("gui_drag %1: coordinates must be integers")
                              .arg(name));
  }
  QWidget *w = findWidgetToAct(name, &error);
  if (!w) return fail(interp, QString("gui_drag %1: %2").arg(name, error));
  if (!w->isEnabled())
    return fail(interp, QString("gui_drag %1: widget is disabled").arg(name));

  const GuiTestAction act{w};
  QWidget *target = mouseTarget(w);
  const QPoint from{c[0], c[1]};
  const QPoint to{c[2], c[3]};
  sendMouse(target, QEvent::MouseButtonPress, from, button, button);
  constexpr int kSteps = 5;
  for (int i = 1; i <= kSteps; ++i)
    sendMouse(target, QEvent::MouseMove, from + (to - from) * i / kSteps,
              Qt::NoButton, button);
  sendMouse(target, QEvent::MouseButtonRelease, to, button, Qt::NoButton);
  return succeed(interp);
}

// Scrolls an item view, as a user does with the wheel or the scroll bar,
// until the item is in view. It expands nothing.
int guiScrollTo(void *, Tcl_Interp *interp, int argc, const char *argv[]) {
  if (argc != 3) return fail(interp, "usage: gui_scroll_to <objName> <itemText>");
  const QString name = QString::fromUtf8(argv[1]);
  const QString item = QString::fromUtf8(argv[2]);
  QString error;
  QWidget *w = findWidgetToAct(name, &error);
  if (!w) return fail(interp, QString("gui_scroll_to %1: %2").arg(name, error));
  QAbstractItemView *view = itemViewOf(w);
  if (!view || !view->model())
    return fail(interp, QString("gui_scroll_to %1: %2 has no items")
                            .arg(name, w->metaObject()->className()));
  QStringList cells;
  QModelIndexList hits;
  collectCells(view->model(), view->rootIndex(),
               qobject_cast<QTreeView *>(view), &cells, &hits, item);
  const QModelIndex index = bestShown(view, hits);
  if (!index.isValid())
    return fail(interp, QString("gui_scroll_to %1: no item '%2' (items: %3)")
                            .arg(name, item, cells.mid(0, 10).join(", ")));
  if (const QString why = inCollapsed(view, index, "gui_scroll_to", name);
      !why.isEmpty())
    return fail(interp, why);
  const GuiTestAction act{w};
  if (GuiRecorder::isActive()) GuiRecorder::instance()->scrolledTo(view, item);
  view->scrollTo(index);
  if (const QString why = itemNotShown(view, index, "gui_scroll_to", name);
      !why.isEmpty())
    return fail(interp, why);
  return succeed(interp);
}

int guiWheel(void *, Tcl_Interp *interp, int argc, const char *argv[]) {
  if (argc != 5)
    return fail(interp, "usage: gui_wheel <objName> <x> <y> <steps>");
  const QString name = QString::fromUtf8(argv[1]);
  int c[3];
  for (int i = 0; i < 3; ++i) {
    bool ok{false};
    c[i] = QString::fromUtf8(argv[i + 2]).toInt(&ok);
    if (!ok)
      return fail(interp, QString("gui_wheel %1: x, y and steps must be integers")
                              .arg(name));
  }
  QString error;
  QWidget *w = findWidgetToAct(name, &error);
  if (!w) return fail(interp, QString("gui_wheel %1: %2").arg(name, error));
  if (!w->isEnabled())
    return fail(interp, QString("gui_wheel %1: widget is disabled").arg(name));

  const GuiTestAction act{w};
  QWidget *target = mouseTarget(w);
  const QPointF pos{QPoint{c[0], c[1]}};
  // One step is one notch of a mouse wheel: 15 degrees, 120 units.
  QWheelEvent event{pos,
                    QPointF{target->mapToGlobal(pos.toPoint())},
                    QPoint{},
                    QPoint{0, c[2] * 120},
                    Qt::NoButton,
                    Qt::NoModifier,
                    Qt::NoScrollPhase,
                    false};
  QCoreApplication::sendEvent(target, &event);
  return succeed(interp);
}

int guiKey(void *, Tcl_Interp *interp, int argc, const char *argv[]) {
  if (argc != 3)
    return fail(interp, "usage: gui_key <objName> <key>, such as Return or Ctrl+S");
  const QString name = QString::fromUtf8(argv[1]);
  const QKeySequence sequence{QString::fromUtf8(argv[2])};
  if (sequence.count() != 1 || sequence[0].key() == Qt::Key_unknown)
    return fail(interp, QString("gui_key %1: '%2' is not one key")
                            .arg(name, QString::fromUtf8(argv[2])));
  QString error;
  QWidget *w = findWidgetToAct(name, &error);
  if (!w) return fail(interp, QString("gui_key %1: %2").arg(name, error));
  if (!w->isEnabled())
    return fail(interp, QString("gui_key %1: widget is disabled").arg(name));

  const GuiTestAction act{w};
  focusForTyping(w);
  const Qt::Key key = sequence[0].key();
  const Qt::KeyboardModifiers mods = sequence[0].keyboardModifiers();
  // Qt names a letter key by its capital, so without Shift it types the small
  // letter, as a keyboard does.
  QString text;
  if (!(mods & ~Qt::ShiftModifier) && key < Qt::Key_Escape) {
    text = QChar(int(key));
    if (!(mods & Qt::ShiftModifier)) text = text.toLower();
  }
  // Through the window, as typed: a shortcut such as Ctrl+S fires, and the
  // key goes to the focused widget otherwise.
  QPointer<QWindow> window = w->window()->windowHandle();
  qt_handleKeyEvent(window, QEvent::KeyPress, key, mods, text, false, 1);
  if (window)
    qt_handleKeyEvent(window, QEvent::KeyRelease, key, mods, text, false, 1);
  return succeed(interp);
}

// The pixel position of a Floorplanning grid tile, at the current zoom and pan.
int guiFpTilePos(void *, Tcl_Interp *interp, int argc, const char *argv[]) {
  Options o;
  QString error;
  if (!parseOptions(argc, argv, {"-offset"}, {"-rect"}, &o, &error) ||
      o.positional.size() != 2 ||
      (o.flags.contains("-rect") && o.values.contains("-offset")))
    return fail(interp,
                "usage: gui_fp_tile_pos <x> <y> [-rect | -offset {dx dy}]");
  QPoint offset;
  if (o.values.contains("-offset")) {
    const QStringList d = o.values.value("-offset").split(' ', Qt::SkipEmptyParts);
    bool okX{false};
    bool okY{false};
    if (d.size() == 2) offset = {d.at(0).toInt(&okX), d.at(1).toInt(&okY)};
    if (!okX || !okY)
      return fail(interp, "gui_fp_tile_pos: -offset takes {dx dy}, in pixels");
  }
  bool okX{false};
  bool okY{false};
  const int x = o.positional.at(0).toInt(&okX);
  const int y = o.positional.at(1).toInt(&okY);
  if (!okX || !okY)
    return fail(interp, "gui_fp_tile_pos: x and y must be integers");
  const QString grid{"fpDeviceGrid"};
  QWidget *w = findWidgetToAct(grid, &error);
  if (!w) return fail(interp, QString("gui_fp_tile_pos: %1").arg(error));
  QRect rect;
  if (!QMetaObject::invokeMethod(w, "tileRect", Q_RETURN_ARG(QRect, rect),
                                 Q_ARG(int, x), Q_ARG(int, y)))
    return fail(interp, QString("gui_fp_tile_pos: %1 has no tileRect")
                            .arg(describe(w)));
  const QList<int> values =
      o.flags.contains("-rect")
          ? QList<int>{rect.x(), rect.y(), rect.width(), rect.height()}
          : QList<int>{rect.center().x() + offset.x(),
                       rect.center().y() + offset.y()};
  Tcl_Obj *list = Tcl_NewListObj(0, nullptr);
  for (int v : values) Tcl_ListObjAppendElement(interp, list, Tcl_NewIntObj(v));
  Tcl_SetObjResult(interp, list);
  return TCL_OK;
}

int guiWaitFor(void *, Tcl_Interp *interp, int argc, const char *argv[]) {
  Options o;
  QString error;
  int timeoutMs{0};
  if (!parseOptions(argc, argv, {"-timeout", "-message"}, {}, &o, &error) ||
      o.positional.size() != 1 || !timeoutOption(o, &timeoutMs, &error))
    return fail(interp,
                "usage: gui_wait_for <expr> [-timeout ms] [-message text]" +
                    (error.isEmpty() ? "" : ": " + error));
  const QByteArray expr = o.positional.first().toUtf8();
  QString lastError;
  auto holds = [&]() {
    int result{0};
    if (Tcl_ExprBoolean(interp, expr.constData(), &result) != TCL_OK) {
      lastError = Tcl_GetStringResult(interp);
      return false;
    }
    lastError.clear();
    return result != 0;
  };
  const QString what = QString("gui_wait_for {%1}").arg(o.positional.first());
  if (waitUntil(holds, timeoutMs, what, true)) return succeed(interp);
  QString message = QString("%1: timed out after %2 ms").arg(what).arg(timeoutMs);
  if (o.values.contains("-message")) message += ": " + o.values.value("-message");
  if (!lastError.isEmpty()) message += " (last error: " + lastError + ")";
  return fail(interp, message + openDialogNote());
}

// gui_assert and gui_warn: TCL_ERROR when <expr> cannot be evaluated;
// otherwise *message says why it is false, or is empty when it holds.
int check(Tcl_Interp *interp, const char *name, int argc, const char *argv[],
          QString *message) {
  if (argc != 2 && argc != 3)
    return fail(interp, QString("usage: %1 <expr> [message]").arg(name));
  const QString what = QString("%1 {%2}").arg(name, QString::fromUtf8(argv[1]));
  int result{0};
  if (Tcl_ExprBoolean(interp, argv[1], &result) != TCL_OK)
    return fail(interp, what + ": " + Tcl_GetStringResult(interp));
  if (result) return succeed(interp);
  *message = what + ": false";
  if (argc == 3) *message += ": " + QString::fromUtf8(argv[2]);
  Tcl_Obj *source = Tcl_NewStringObj(argv[1], -1);
  Tcl_IncrRefCount(source);
  // Variables only: substituting [...] would run commands such as gui_click again.
  if (Tcl_Obj *values = Tcl_SubstObj(interp, source, TCL_SUBST_VARIABLES)) {
    Tcl_IncrRefCount(values);
    *message += QString(" (evaluated: %1)").arg(Tcl_GetString(values));
    Tcl_DecrRefCount(values);
  }
  Tcl_DecrRefCount(source);
  return succeed(interp);
}

int guiAssert(void *, Tcl_Interp *interp, int argc, const char *argv[]) {
  QString message;
  if (check(interp, "gui_assert", argc, argv, &message) != TCL_OK)
    return TCL_ERROR;
  return message.isEmpty() ? TCL_OK : fail(interp, message);
}

// A check on a known defect that must not fail the run until it is fixed.
int guiWarn(void *, Tcl_Interp *interp, int argc, const char *argv[]) {
  QString message;
  if (check(interp, "gui_warn", argc, argv, &message) != TCL_OK)
    return TCL_ERROR;
  if (!message.isEmpty()) GuiTestRunner::instance()->warn(message);
  return TCL_OK;
}

int guiDialog(void *, Tcl_Interp *interp, int argc, const char *argv[]) {
  Options o;
  QString error;
  int timeoutMs{0};
  const char *usage =
      "usage: gui_dialog accept|reject|button <text> [-timeout ms]";
  if (!parseOptions(argc, argv, {"-timeout"}, {}, &o, &error) ||
      o.positional.isEmpty() || !timeoutOption(o, &timeoutMs, &error))
    return fail(interp, usage);
  const QString how = o.positional.first();
  const bool byButton = how == "button";
  if (!(how == "accept" || how == "reject" || byButton) ||
      o.positional.size() != (byButton ? 2 : 1))
    return fail(interp, usage);
  const QString text = byButton ? o.positional.at(1) : QString{};
  const QString what = QString("gui_dialog %1").arg(o.positional.join(' '));

  // Answered from inside the poll, so a dialog that opens while waiting is
  // reached from within its own event loop.
  QString answerError;
  auto answered = [&]() {
    QWidget *modal = QApplication::activeModalWidget();
    if (!modal) return false;
    answerError = answerDialog(modal, how, text);
    return true;
  };
  if (!waitUntil(answered, timeoutMs, what, true))
    return fail(interp, QString("%1: no modal dialog within %2 ms")
                            .arg(what)
                            .arg(timeoutMs));
  if (!answerError.isEmpty())
    return fail(interp, QString("%1: %2").arg(what, answerError));
  return succeed(interp);
}

QMenu *openMenu() {
  return qobject_cast<QMenu *>(QApplication::activePopupWidget());
}

int guiMenu(void *, Tcl_Interp *interp, int argc, const char *argv[]) {
  Options o;
  QString error;
  int timeoutMs{0};
  if (!parseOptions(argc, argv, {"-timeout"}, {}, &o, &error) ||
      o.positional.size() != 1 || !timeoutOption(o, &timeoutMs, &error))
    return fail(interp, "usage: gui_menu <itemText> [-timeout ms]");
  const QString item = o.positional.first();
  const QString what = "gui_menu " + item;

  if (!waitUntil([]() { return openMenu() != nullptr; }, timeoutMs, what,
                 true))
    return fail(interp,
                QString("%1: no menu open within %2 ms").arg(what).arg(timeoutMs));
  QMenu *menu = openMenu();
  QAction *found{nullptr};
  QStringList items;
  for (QAction *a : menu->actions()) {
    if (a->isSeparator() || !a->isVisible()) continue;
    items << plain(a->text());
    if (!found && plain(a->text()) == item) found = a;
  }
  if (!found)
    return fail(interp, QString("%1: no item '%2' (items: %3)")
                            .arg(what, item, items.join(", ")));
  if (!found->isEnabled())
    return fail(interp, QString("%1: item is disabled").arg(what));

  // On a real display the menu gets its final size a moment after it opens,
  // and a click outside it only closes it.
  QPointer<QMenu> shown = menu;
  if (!waitUntil(
          [&]() {
            if (!shown) return true;
            return shown->rect().contains(
                shown->actionGeometry(found).center());
          },
          timeoutMs, what, false) ||
      !shown)
    return fail(interp,
                QString("%1: the menu did not take its size within %2 ms")
                    .arg(what)
                    .arg(timeoutMs));

  // A click, so the menu closes and triggers the item in Qt's own order.
  bool triggered{false};
  const QMetaObject::Connection seen = QObject::connect(
      found, &QAction::triggered, [&triggered]() { triggered = true; });
  const GuiTestAction act{menu};
  const QPoint pos = menu->actionGeometry(found).center();
  sendMouse(menu, QEvent::MouseButtonPress, pos, Qt::LeftButton,
            Qt::LeftButton);
  sendMouse(menu, QEvent::MouseButtonRelease, pos, Qt::LeftButton,
            Qt::NoButton);
  QObject::disconnect(seen);
  if (!triggered)
    return fail(interp, what + ": the click did not trigger the item");
  return succeed(interp);
}

int guiWaitEvent(void *, Tcl_Interp *interp, int argc, const char *argv[]) {
  Options o;
  QString error;
  int timeoutMs{0};
  if (!parseOptions(argc, argv, {"-timeout"}, {}, &o, &error) ||
      o.positional.isEmpty() || o.positional.size() > 2 ||
      !timeoutOption(o, &timeoutMs, &error))
    return fail(interp, "usage: gui_wait_event <name> [arg] [-timeout ms]");
  const QString name = o.positional.at(0);
  const QString arg = o.positional.value(1);
  if (!waitForMilestone(name, arg, timeoutMs, &error))
    return fail(interp, error);
  return succeed(interp);
}

QWidget *mainWindow() {
  for (QWidget *w : QApplication::topLevelWidgets())
    if (w->isVisible() && w->inherits("QMainWindow")) return w;
  return nullptr;
}

bool writeImage(const QImage &image, const QString &path) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  return image.save(path, "PNG");
}

int guiScreenshot(void *, Tcl_Interp *interp, int argc, const char *argv[]) {
  const char *usage =
      "usage: gui_screenshot [<folder>/...]<scenario>/<step> [-widget objName | -dialog] "
      "[-mask objName [-keep-columns n | -keep-lines regexp] ...]";
  QString id;
  QString widgetName;
  bool dialog{false};
  struct MaskArg {
    QString name;
    int keepColumns{0};
    QString keepLines;
  };
  QList<MaskArg> maskArgs;
  for (int i = 1; i < argc; ++i) {
    const QString arg = QString::fromUtf8(argv[i]);
    if (arg == "-dialog") {
      dialog = true;
    } else if (arg == "-widget" || arg == "-mask" || arg == "-keep-columns" ||
               arg == "-keep-lines") {
      if (i + 1 >= argc) return fail(interp, usage);
      const QString value = QString::fromUtf8(argv[++i]);
      if (arg == "-widget") {
        widgetName = value;
      } else if (arg == "-mask") {
        maskArgs.append({value});
      } else if (maskArgs.isEmpty() || maskArgs.last().keepColumns ||
                 !maskArgs.last().keepLines.isEmpty()) {
        return fail(interp, usage);
      } else if (arg == "-keep-lines") {
        if (value.isEmpty() || !QRegularExpression{value}.isValid())
          return fail(interp, usage);
        maskArgs.last().keepLines = value;
      } else {
        bool ok{false};
        const int keep = value.toInt(&ok);
        if (!ok || keep < 1) return fail(interp, usage);
        maskArgs.last().keepColumns = keep;
      }
    } else if (id.isEmpty()) {
      id = arg;
    } else {
      return fail(interp, usage);
    }
  }
  const QStringList parts = id.split('/');
  if (parts.size() < 2 || parts.contains(QString{}) ||
      id.contains("..") || (dialog && !widgetName.isEmpty()))
    return fail(interp, usage);
  const QString what = "gui_screenshot " + id;

  QString error;
  // A message box from a static QMessageBox call has no objectName to give -widget.
  QWidget *target = dialog                ? QApplication::activeModalWidget()
                    : widgetName.isEmpty() ? mainWindow()
                                           : findWidget(widgetName, {}, &error);
  if (dialog && !target) return fail(interp, what + ": no modal dialog shown");
  if (!target)
    return fail(interp, QString("%1: %2").arg(what, widgetName.isEmpty()
                                                        ? "no main window shown"
                                                        : error));
  QList<GuiScreenshot::Mask> masks;
  for (const MaskArg &m : maskArgs) {
    QWidget *mask = findWidget(m.name, {}, &error);
    if (!mask) return fail(interp, QString("%1: mask %2").arg(what, error));
    if (mask != target && !target->isAncestorOf(mask))
      return fail(interp, QString("%1: mask %2 is not inside the captured widget")
                              .arg(what, m.name));
    if (mask == target && !m.keepColumns && m.keepLines.isEmpty())
      return fail(interp, QString("%1: mask %2 is the captured widget, so the "
                                  "check could never fail")
                              .arg(what, m.name));
    if (m.keepColumns && !qobject_cast<QTableView *>(mask) &&
        !qobject_cast<QTreeView *>(mask))
      return fail(interp, QString("%1: mask %2: -keep-columns needs a table or tree")
                              .arg(what, m.name));
    if (!m.keepLines.isEmpty() && !qobject_cast<QAbstractItemView *>(mask))
      return fail(interp, QString("%1: mask %2: -keep-lines needs an item view")
                              .arg(what, m.name));
    masks.append({mask, m.keepColumns, QRegularExpression{m.keepLines}});
  }

  const QString goldenRoot =
      qEnvironmentVariable("GUI_TEST_FRAMEWORK_GOLDEN_DIR");
  if (qEnvironmentVariable("GUI_TEST_FRAMEWORK_SCREENSHOTS") == "off") {
    if (!goldenRoot.isEmpty())
      return fail(interp, what + ": GUI_TEST_FRAMEWORK_SCREENSHOTS=off, but "
                                 "GUI_TEST_FRAMEWORK_GOLDEN_DIR is set");
    // The capture's wait runs pending events; the next step sees that state.
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCoreApplication::processEvents();
    std::cout << "SKIP " << id.toStdString() << ": screenshots are off"
              << std::endl;
    return succeed(interp);
  }
  const QString golden = QString("%1/%2/%3.png")
                             .arg(goldenRoot, GuiScreenshot::platformDir(), id);
  GuiScreenshot::Sidecar sidecar;
  if (!goldenRoot.isEmpty()) {
    sidecar = GuiScreenshot::readSidecar(
        golden.chopped(4) + ".json", &error);
    if (!error.isEmpty()) return fail(interp, what + ": " + error);
  }

  QImage image;
  if (!GuiScreenshot::settle(target, masks, sidecar.masks,
                             GuiScreenshot::kDefaultSettleMs, &image)) {
    if (image.isNull())
      return fail(interp, what + ": the widget or a mask was closed while settling");
    return fail(interp, QString("%1: unstable: the image still changed after "
                                "%2 ms")
                            .arg(what)
                            .arg(GuiScreenshot::kDefaultSettleMs));
  }
  QString artifacts = qEnvironmentVariable("GUI_TEST_FRAMEWORK_ARTIFACT_DIR");
  if (artifacts.isEmpty()) artifacts = QDir::currentPath() + "/screenshots";
  const QString capture = QString("%1/%2.png").arg(artifacts, id);
  if (!writeImage(image, capture))
    return fail(interp, QString("%1: cannot write %2").arg(what, capture));
  GuiTestRunner::instance()->screenshotTaken(capture);

  const bool display = GuiTestMode::isDisplayMode();
  auto report = [&](const QString &line) {
    std::cout << line.toStdString() << std::endl;
    return succeed(interp);
  };
  if (goldenRoot.isEmpty())
    return report(QString("SKIP %1: GUI_TEST_FRAMEWORK_GOLDEN_DIR is not set")
                      .arg(id));
  const QString diff = QString("%1/%2.diff.png").arg(artifacts, id);
  if (GuiTestMode::isGenGoldensMode()) {
    // The gate stops a scenario at its first mismatch, so only this run can
    // show the reviewer every golden that changes.
    const QImage previous{golden};
    if (!writeImage(image, golden))
      return fail(interp, QString("%1: cannot write %2").arg(what, golden));
    if (!previous.isNull() &&
        GuiScreenshot::countDifferences(previous, image, 0) != 0)
      writeImage(GuiScreenshot::triptych(previous, image), diff);
    return report("GENERATED " + id);
  }
#ifdef __APPLE__
  return report(QString("SKIP %1: no macOS goldens yet").arg(id));
#endif
  const QImage reference{golden};
  if (reference.isNull()) {
    if (display) return report("MISSING " + id);
    return fail(interp, QString("%1: missing golden %2").arg(what, golden));
  }
  const int differing =
      GuiScreenshot::countDifferences(reference, image, sidecar.tolerance);
  // A report-only step is listed on every run, so it is never forgotten.
  if (differing >= 0 && differing <= sidecar.maxDiffPixels) {
    if (display) return report("MATCH " + id);
    return sidecar.reportOnly ? report("REPORT-ONLY MATCH " + id)
                              : succeed(interp);
  }

  writeImage(GuiScreenshot::triptych(reference, image), diff);
  const QString detail =
      differing < 0
          ? QString("size differs: golden %1x%2, capture %3x%4")
                .arg(reference.width())
                .arg(reference.height())
                .arg(image.width())
                .arg(image.height())
          : QString("%1 px").arg(differing);
  if (display) return report(QString("MISMATCH %1 (%2)").arg(id, detail));
  if (sidecar.reportOnly)
    return report(QString("REPORT-ONLY MISMATCH %1 (%2)").arg(id, detail));
  return fail(interp, QString("%1: mismatch: %2, %3 allowed; triptych %4")
                          .arg(what, detail)
                          .arg(sidecar.maxDiffPixels)
                          .arg(diff));
}

int guiTestCheckpoint(void *, Tcl_Interp *interp, int argc,
                      const char *argv[]) {
  if (argc != 2) return fail(interp, "usage: gui_test_checkpoint <objName>");
  const QString name = QString::fromUtf8(argv[1]);
  QString error;
  QWidget *w = findWidget(name, {}, &error);
  if (!w)
    return fail(interp, QString("gui_test_checkpoint %1: %2").arg(name, error));
  if (GuiRecorder::isActive()) GuiRecorder::instance()->checkpoint(w);
  return succeed(interp);
}

int guiTestRun(void *, Tcl_Interp *interp, int argc, const char *argv[]) {
  if (argc != 2) return fail(interp, "usage: gui_test_run <script>");
  GuiTestRunner::instance()->run(interp, QString::fromUtf8(argv[1]));
}

}  // namespace

QString guiDisplayedText(QObject *object, bool *ok) {
  return displayedText(object, ok);
}

QDockWidget *dockOfTab(QTabBar *bar, int index) {
  auto window = qobject_cast<QMainWindow *>(bar ? bar->parentWidget() : nullptr);
  if (!window || index < 0 || index >= bar->count()) return nullptr;
  QDockWidget *found{nullptr};
  for (QDockWidget *dock :
       window->findChildren<QDockWidget *>(Qt::FindDirectChildrenOnly)) {
    if (dock->isHidden() || dock->windowTitle() != bar->tabText(index)) continue;
    if (found) return nullptr;
    found = dock;
  }
  return found;
}

bool waitForMilestone(const QString &name, const QString &arg, int timeoutMs,
                      QString *error) {
  const QString awaited = arg.isEmpty() ? name : name + " " + arg;
  const QString what = "gui_wait_event " + awaited;
  GuiTestHub *hub = GuiTestHub::instance();
  if (waitUntil([&]() { return hub->reachedSinceSnapshot(name, arg); },
                timeoutMs, what, true))
    return true;
  *error = QString("%1: timed out after %2 ms; last milestones: %3")
               .arg(what)
               .arg(timeoutMs)
               .arg(hub->recent().isEmpty() ? "none"
                                            : hub->recent().join(", ")) +
           openDialogNote();
  return false;
}

// GUI_TEST_FRAMEWORK_TRACE=<file> gets each user action as it ran, before it
// runs, since an action that opens a modal dialog returns after the next one.
static int traced(ClientData proc, Tcl_Interp *interp, int argc,
                  const char *argv[]) {
  static const QString path = qEnvironmentVariable("GUI_TEST_FRAMEWORK_TRACE");
  if (!path.isEmpty()) {
    QFile file{path};
    if (file.open(QIODevice::Append | QIODevice::Text))
      file.write((traceLine(argc, argv) + "\n").toUtf8());
  }
  return reinterpret_cast<Tcl_CmdProc *>(proc)(nullptr, interp, argc, argv);
}

void registerGuiTestCommands(Tcl_Interp *interp) {
  static const QSet<QString> actions{"gui_click",  "gui_set_text",
                                     "gui_select", "gui_trigger_action",
                                     "gui_drag",   "gui_dialog",
                                     "gui_menu",   "gui_wheel",
                                     "gui_key",    "gui_scroll_to"};
  const std::pair<const char *, Tcl_CmdProc *> commands[] = {
      {"gui_find", guiFind},
      {"gui_click", guiClick},
      {"gui_set_text", guiSetText},
      {"gui_select", guiSelect},
      {"gui_trigger_action", guiTriggerAction},
      {"gui_get", guiGet},
      {"gui_drag", guiDrag},
      {"gui_wheel", guiWheel},
      {"gui_scroll_to", guiScrollTo},
      {"gui_key", guiKey},
      {"gui_fp_tile_pos", guiFpTilePos},
      {"gui_wait_for", guiWaitFor},
      {"gui_assert", guiAssert},
      {"gui_warn", guiWarn},
      {"gui_dialog", guiDialog},
      {"gui_menu", guiMenu},
      {"gui_wait_event", guiWaitEvent},
      {"gui_screenshot", guiScreenshot},
      {"gui_test_run", guiTestRun},
      {"gui_test_checkpoint", guiTestCheckpoint},
  };
  for (const auto &[name, proc] : commands) {
    if (actions.contains(name))
      Tcl_CreateCommand(interp, name, traced,
                        reinterpret_cast<ClientData>(proc), nullptr);
    else
      Tcl_CreateCommand(interp, name, proc, nullptr, nullptr);
  }
}

}  // namespace FOEDAG
