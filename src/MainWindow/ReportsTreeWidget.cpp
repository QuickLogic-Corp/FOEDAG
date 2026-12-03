#include "ReportsTreeWidget.h"

#include <QGridLayout>
#include <QTreeWidget>

#include "Compiler/TaskManager.h"
#include "Compiler/WildcardFileFinder.h"
#include "Compiler/DialogUtils.h"
#include "Compiler/CompilerDefines.h"

#include "Compiler/Reports/TimingAnalysisReportManager.h"

#include "Main/Tasks.h"

#include "NewProject/ProjectManager/project.h"

namespace FOEDAG {

ReportsTreeWidget::ReportsTreeWidget(Compiler *compiler,
                                     const TaskManager &taskManager)
    : m_taskManager{taskManager}, m_compiler{compiler} {
  auto layout = new QGridLayout();
  auto treeWidget = new QTreeWidget();
  treeWidget->setObjectName("reportsTree");

  layout->addWidget(treeWidget);
  layout->setContentsMargins(0, 0, 0, 0);
  setLayout(layout);

  const auto reportManagers = m_taskManager.getReportManagerRegistry();
  treeWidget->setColumnCount(1);
  treeWidget->setHeaderLabel(tr("Task Reports"));

  auto rowIndex = 0;
  for (auto task : m_taskManager.tasks()) {
    auto taskId = m_taskManager.taskId(task);
    auto reportManager = reportManagers.getReportManager(taskId);
    if (reportManager) {
      auto taskItem = new QTreeWidgetItem({task->title()});
      for (auto reportId : reportManager->getAvailableReportIds()) {
        auto reportItem = new QTreeWidgetItem({reportId});
        // task id is needed to locate corresponding report manager in case of
        // report request
        reportItem->setData(0, Qt::UserRole, taskId);
        taskItem->addChild(reportItem);
      }
      treeWidget->insertTopLevelItem(rowIndex++, taskItem);
    }
  }
  treeWidget->expandAll();

  connect(treeWidget, &QTreeWidget::itemDoubleClicked, this,
          &ReportsTreeWidget::onReportRequested);
}

void ReportsTreeWidget::onReportRequested(const QTreeWidgetItem *item,
                                          int col) {
  if (item->childCount()) return;  // only leaf items represent reports
  auto reportId = item->text(col);
  // An open tab is reused by openReportView after the profile is chosen, as
  // from the task menu; showing it here skipped the choice.
  auto taskId = item->data(col, Qt::UserRole).toUInt();
  auto reportsManager =
      m_taskManager.getReportManagerRegistry().getReportManager(taskId);

  if (reportsManager) {
    WildcardFileFinder finder(Project::Instance()->projectPath().toStdString(), TIMING_ANALYSIS_LOG_PATTERN);
    QString profile = QString::fromStdString(finder.defaultProfile());
    if (finder.hasProfiles()) {
      TimingAnalysisReportManager* taReportManager = dynamic_cast<TimingAnalysisReportManager*>(reportsManager.get());
      if (taReportManager) {
        if (reportId == taReportManager->timingReportId()) {
          const auto selected = DialogUtils::execUserSelectionOfActiveProfile(finder.profiles());
          // Cancelled: keep the open tab on the corner it shows.
          if (!selected) return;
          profile = *selected;
        }
      }
    }
    FOEDAG::handleViewReportRequested(m_compiler, m_taskManager.task(taskId), reportId, profile,
                                      *reportsManager);
  }
}

}  // namespace FOEDAG
