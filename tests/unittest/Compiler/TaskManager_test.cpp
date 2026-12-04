/*
Copyright 2026 QuickLogic team

GPL License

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

#include "Compiler/TaskManager.h"

#include <map>
#include <memory>
#include <vector>

#include "Compiler/Compiler.h"
#include "Compiler/CompilerDefines.h"
#include "Compiler/Task.h"
#include "gtest/gtest.h"

using namespace FOEDAG;

namespace {

class QuietCompiler : public Compiler {
 public:
  void Message(const std::string&) const override {}
  void ErrorMessage(const std::string&, bool = true) const override {}
};

// Each task's command only counts its triggers, standing in for the "synth",
// "packing", ... commands the GUI binds. A test then plays the status changes
// a worker thread makes around a compile task (Compiler::Compile).
class TaskManagerRunTest : public ::testing::Test {
 protected:
  void SetUp() override {
    m_tasks = std::make_unique<TaskManager>(&m_compiler);
    for (uint id : {IP_GENERATE, SYNTHESIS, PACKING, PLACEMENT, ROUTING,
                    TIMING_SIGN_OFF, POWER, BITSTREAM}) {
      m_tasks->bindTaskCommand(id, [this, id]() { ++m_triggered[id]; });
    }
    QObject::connect(m_tasks.get(), &TaskManager::done, [this]() { ++m_done; });
    QObject::connect(m_tasks.get(), &TaskManager::taskDone,
                     [this](uint id, TaskStatus) { m_finished.push_back(id); });
  }

  void begin(uint id) {
    m_tasks->task(id)->setStatus(TaskStatus::InProgress);
  }
  void finish(uint id, bool ok) {
    m_tasks->task(id)->setStatus(ok ? TaskStatus::Success : TaskStatus::Fail);
  }

  QuietCompiler m_compiler;
  std::unique_ptr<TaskManager> m_tasks;
  std::map<uint, int> m_triggered;
  std::vector<uint> m_finished;
  int m_done{0};
};

// aurora --project replays each IP's configure_ip/ipgenerate and then runs the
// flow; the ipgenerate worker reports after synthesis has started.
TEST_F(TaskManagerRunTest,
       a_task_outside_the_sequence_does_not_start_it_again) {
  m_tasks->startAll();
  begin(SYNTHESIS);
  begin(IP_GENERATE);
  finish(IP_GENERATE, true);
  EXPECT_EQ(m_triggered[SYNTHESIS], 1);
  EXPECT_EQ(m_triggered[PACKING], 0);
  EXPECT_EQ(m_done, 0);

  finish(SYNTHESIS, true);
  EXPECT_EQ(m_triggered[SYNTHESIS], 1);
  EXPECT_EQ(m_triggered[PACKING], 1);
}

TEST_F(TaskManagerRunTest, a_failure_outside_the_sequence_does_not_end_it) {
  m_tasks->startAll();
  begin(SYNTHESIS);
  begin(IP_GENERATE);
  finish(IP_GENERATE, false);
  EXPECT_EQ(m_done, 0);

  finish(SYNTHESIS, true);
  EXPECT_EQ(m_triggered[PACKING], 1);
}

TEST_F(TaskManagerRunTest, a_task_outside_the_sequence_still_reports_done) {
  m_tasks->startAll();
  begin(SYNTHESIS);
  begin(IP_GENERATE);
  finish(IP_GENERATE, true);
  EXPECT_EQ(m_finished, std::vector<uint>{IP_GENERATE});
}

// A task already running (started from the console) is waited for, not run a
// second time next to itself.
TEST_F(TaskManagerRunTest, a_running_task_is_not_started_again) {
  begin(SYNTHESIS);
  m_tasks->startTask(SYNTHESIS);
  EXPECT_EQ(m_triggered[SYNTHESIS], 0);

  finish(SYNTHESIS, true);
  EXPECT_EQ(m_done, 1);
}

// With no sequence running, as when a Tcl script drives the tasks, every task
// still counts toward progress and done.
TEST_F(TaskManagerRunTest, without_a_sequence_every_task_reports) {
  int steps{0};
  QObject::connect(m_tasks.get(), &TaskManager::progress,
                   [&steps](int, int, const QString&) { ++steps; });
  m_tasks->setTaskCount(2);
  begin(SYNTHESIS);
  finish(SYNTHESIS, true);
  begin(PACKING);
  finish(PACKING, true);
  EXPECT_EQ(m_done, 2);
  EXPECT_GE(steps, 2);
  EXPECT_EQ(m_triggered[SYNTHESIS], 0);
  EXPECT_EQ(m_triggered[PACKING], 0);
}

}  // namespace
