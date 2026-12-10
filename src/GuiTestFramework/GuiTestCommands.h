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
#pragma once

#include <QString>

class QAbstractButton;
class QAbstractItemView;
class QDockWidget;
class QModelIndex;
class QObject;
class QRect;
class QTabBar;
class QTreeView;
struct Tcl_Interp;

namespace FOEDAG {

// The gui_* commands; registered only when aurora runs with --replay.
void registerGuiTestCommands(Tcl_Interp *interp);

// The text gui_get -text reports for a widget or action; ok is false when it
// shows none.
QString guiDisplayedText(QObject *object, bool *ok);

// Where a click toggles the checkbox of `index`, in `view`'s viewport.
QRect checkIndicatorRect(QAbstractItemView *view, const QModelIndex &index);

// The Qt name of a standard dialog button, such as Discard, whatever the
// platform labels it; empty for any other button.
QString standardButtonName(QAbstractButton *button);

// Where a click expands or collapses `index`, in `view`'s viewport.
QRect branchIndicatorRect(const QTreeView *view, const QModelIndex &index);

// The dock that tab `index` of a main window's dock tab bar shows, matched by
// title; nullptr when `bar` is not such a bar or the title is not unique.
QDockWidget *dockOfTab(QTabBar *bar, int index);

// Waits for a milestone raised after the last gui_* action (REQ-030).
bool waitForMilestone(const QString &name, const QString &arg, int timeoutMs,
                      QString *error);

}  // namespace FOEDAG
