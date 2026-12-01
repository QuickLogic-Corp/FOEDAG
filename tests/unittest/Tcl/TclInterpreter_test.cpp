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

#include <QDir>
#include <QTemporaryDir>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

#include "Tcl/TclInterpreter.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"

using ::testing::ElementsAre;

namespace FOEDAG {
namespace {
TEST(TclInterpreter, HelloWorld) {
  TclInterpreter interpreter;
  std::string result =
      interpreter.evalCmd("puts \"Hello Foedag, you have Tcl\"");
  EXPECT_EQ(result, "");
}

// The script path reaches the runner as one word, whatever it holds.
TEST(TclInterpreter, GuiTestFilePathWithBraceAndSpace) {
  QTemporaryDir dir;
  QDir{dir.path()}.mkpath("a b");
  for (const char *header : {"# gui-test: sync\n", "gui_click x\n"}) {
    const std::string path = dir.filePath("a b/c{d.tcl").toStdString();
    std::ofstream{path} << header;
    TclInterpreter interpreter;
    EXPECT_EQ(interpreter.evalGuiTestFile(path), "");
    interpreter.evalCmd(
        "proc gui_test_run {f} {return $f}; proc test_harness {f} {return $f}");
    EXPECT_EQ(interpreter.evalCmd("call_test"), path) << header;
  }
}

TEST(TclInterpreter, TestTclError) {
  TclInterpreter interpreter;
  std::string result =
      interpreter.evalCmd("putsss \"Hello Foedag, you have Tcl\"");
  std::string expected =
      R"(invalid command name "putsss"
    while executing
"putsss "Hello Foedag, you have Tcl"")";
  EXPECT_EQ(result, expected);
}

}  // namespace
}  // namespace FOEDAG
