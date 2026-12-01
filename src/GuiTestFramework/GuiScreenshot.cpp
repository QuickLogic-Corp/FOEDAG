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
#include "GuiScreenshot.h"

#include <QAbstractItemView>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QRegion>
#include <QScrollBar>
#include <QStyledItemDelegate>
#include <QTableView>
#include <QTextLayout>
#include <QTimer>
#include <QTreeView>
#include <QWidget>
#include <algorithm>
#include <cstdlib>
#include <functional>

namespace FOEDAG::GuiScreenshot {

namespace {

constexpr int kSettlePollMs = 50;
constexpr int kDiffGain = 8;

void wait(int ms) {
  QEventLoop loop;
  QTimer::singleShot(ms, &loop, &QEventLoop::quit);
  loop.exec();
}

}  // namespace

Sidecar readSidecar(const QString &path, QString *error) {
  Sidecar sidecar;
  QFile file{path};
  if (!file.exists()) return sidecar;
  if (!file.open(QIODevice::ReadOnly)) {
    *error = QString("cannot read %1").arg(path);
    return sidecar;
  }
  QJsonParseError parse;
  const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parse);
  if (!doc.isObject()) {
    *error = QString("%1: %2").arg(path, parse.errorString());
    return sidecar;
  }
  const QJsonObject json = doc.object();
  sidecar.tolerance = json.value("tol").toInt(0);
  sidecar.maxDiffPixels = json.value("max_diff_pixels").toInt(0);
  sidecar.reportOnly = json.value("report_only").toBool(false);
  for (const QJsonValue &mask : json.value("masks").toArray()) {
    const QJsonArray r = mask.toArray();
    if (r.size() != 4) {
      *error = QString("%1: a mask is [x, y, w, h]").arg(path);
      return sidecar;
    }
    sidecar.masks << QRect(r[0].toInt(), r[1].toInt(), r[2].toInt(),
                           r[3].toInt());
  }
  return sidecar;
}

// The part of `mask` to fill, in `widget`'s coordinates: the whole widget, or
// on a table or tree from column keepColumns rightwards, header included.
QRect maskRect(QWidget *widget, const Mask &mask) {
  QWidget *w = mask.widget;
  QRect rect{w->mapTo(widget, QPoint{0, 0}), w->size()};
  if (mask.keepColumns <= 0) return rect;
  QHeaderView *header{nullptr};
  if (auto table = qobject_cast<QTableView *>(w)) header = table->horizontalHeader();
  if (auto tree = qobject_cast<QTreeView *>(w)) header = tree->header();
  if (!header || mask.keepColumns >= header->count()) return {};
  const int x = header->viewport()
                    ->mapTo(widget, QPoint{header->sectionViewportPosition(
                                               mask.keepColumns),
                                           0})
                    .x();
  rect.setLeft(std::max(rect.left(), x));
  return rect;
}

namespace {

// Exposes the option the default delegate builds for an index.
class OptionDelegate : public QStyledItemDelegate {
 public:
  using QStyledItemDelegate::initStyleOption;
};

// A text line's rows and the x just past its text.
struct LineBand {
  int top;
  int bottom;
  int textEnd;
};

// A cell's text lines, in the view's viewport coordinates, laid out as
// QCommonStyle draws an item's text.
QList<LineBand> lineBands(QAbstractItemView *view, const QModelIndex &index,
                          const QRect &cell) {
  QStyleOptionViewItem opt;
  opt.initFrom(view);
  opt.rect = cell;
  opt.font = view->font();
  opt.fontMetrics = QFontMetrics{opt.font};
  opt.displayAlignment = Qt::AlignLeft | Qt::AlignVCenter;
  opt.decorationPosition = QStyleOptionViewItem::Left;
  const int iconSize =
      view->style()->pixelMetric(QStyle::PM_SmallIconSize, nullptr, view);
  opt.decorationSize =
      view->iconSize().isValid() ? view->iconSize() : QSize{iconSize, iconSize};
  opt.textElideMode = view->textElideMode();
  OptionDelegate{}.initStyleOption(&opt, index);

  QStyle *style = view->style();
  const int margin =
      style->pixelMetric(QStyle::PM_FocusFrameHMargin, nullptr, view) + 1;
  const QRect textRect =
      style->subElementRect(QStyle::SE_ItemViewItemText, &opt, view)
          .adjusted(margin, 0, -margin, 0);
  QTextOption textOption;
  textOption.setWrapMode(opt.features & QStyleOptionViewItem::WrapText
                             ? QTextOption::WordWrap
                             : QTextOption::ManualWrap);
  textOption.setTextDirection(opt.direction);
  QTextLayout layout{opt.text, opt.font};
  layout.setTextOption(textOption);
  struct Line {
    qreal top;
    qreal height;
    qreal width;
  };
  QList<Line> lines;
  qreal height{0};
  layout.beginLayout();
  for (QTextLine line = layout.createLine(); line.isValid();
       line = layout.createLine()) {
    line.setLineWidth(textRect.width());
    line.setPosition(QPointF{0, height});
    lines.append({height, line.height(), line.naturalTextWidth()});
    height += line.height();
  }
  layout.endLayout();
  const QRect layoutRect = QStyle::alignedRect(
      opt.direction, opt.displayAlignment,
      QSize{textRect.width(), int(height)}, textRect);
  QList<LineBand> bands;
  for (const Line &line : lines)
    bands.append({layoutRect.top() + qRound(line.top),
                  layoutRect.top() + qRound(line.top + line.height),
                  layoutRect.left() + qCeil(line.width)});
  return bands;
}

// Fills, across the whole viewport width, the band of each text line that is
// not empty and does not match keepLines, in each visible cell; a kept line's
// band is filled from the end of its text. Below a tree's first expanded item,
// one block fills the rest of the viewport, and the vertical scroll bar is
// filled whole: column widths, the number of children, and so where every
// later row lands and the thumb's size, depend on the content. Widgets the
// view lays over its rows, such as its own buttons, stay visible.
void fillLines(QPainter &painter, QWidget *widget, QAbstractItemView *view,
               const QRegularExpression &keepLines) {
  QAbstractItemModel *model = view->model();
  if (!model) return;
  auto *tree = qobject_cast<QTreeView *>(view);
  const QRect viewport = view->viewport()->rect();
  const QPoint offset = view->viewport()->mapTo(widget, QPoint{0, 0});
  QRegion clip{viewport.translated(offset)};
  for (QWidget *child : view->findChildren<QWidget *>(
           QString{}, Qt::FindDirectChildrenOnly)) {
    if (!child->isVisible() || child == view->viewport() ||
        child->isAncestorOf(view->verticalScrollBar()) ||
        child->isAncestorOf(view->horizontalScrollBar()))
      continue;
    clip -= QRect{child->mapTo(widget, QPoint{0, 0}), child->size()};
  }
  painter.save();
  painter.setClipRegion(clip);
  bool done = false;
  std::function<void(const QModelIndex &)> visit =
      [&](const QModelIndex &parent) {
        for (int row = 0; row < model->rowCount(parent) && !done; ++row) {
          for (int column = 0; column < model->columnCount(parent); ++column) {
            const QModelIndex index = model->index(row, column, parent);
            const QRect cell = view->visualRect(index);
            if (cell.isEmpty() || !cell.intersects(viewport)) continue;
            const QStringList text =
                index.data(Qt::DisplayRole).toString().split('\n');
            const QList<LineBand> rows = lineBands(view, index, cell);
            if (rows.size() != text.size()) {
              const QRect band{viewport.left(), cell.top(), viewport.width(),
                               cell.height()};
              painter.fillRect(band.intersected(viewport).translated(offset),
                               kMaskColor);
              continue;
            }
            for (int i = 0; i < text.size(); ++i) {
              if (text[i].isEmpty()) continue;
              const int left = keepLines.match(text[i]).hasMatch()
                                   ? rows[i].textEnd
                                   : viewport.left();
              const QRect band{QPoint{left, rows[i].top},
                               QPoint{viewport.right(), rows[i].bottom - 1}};
              painter.fillRect(band.intersected(viewport).translated(offset),
                               kMaskColor);
            }
          }
          const QModelIndex first = model->index(row, 0, parent);
          if (tree && tree->isExpanded(first) && model->rowCount(first) > 0) {
            QRect rest = viewport;
            rest.setTop(tree->visualRect(model->index(0, 0, first)).top());
            painter.fillRect(rest.intersected(viewport).translated(offset),
                             kMaskColor);
            done = true;
          }
        }
      };
  visit(view->rootIndex());
  painter.restore();
  if (QScrollBar *bar = view->verticalScrollBar(); bar->isVisible())
    painter.fillRect(QRect{bar->mapTo(widget, QPoint{0, 0}), bar->size()},
                     kMaskColor);
}

}  // namespace

QImage capture(QWidget *widget, const QList<Mask> &maskWidgets,
               const QList<QRect> &maskRects) {
  QImage image = widget->grab().toImage().convertToFormat(
      QImage::Format_ARGB32);
  QPainter painter{&image};
  painter.setCompositionMode(QPainter::CompositionMode_Source);
  // grab() renders at the device pixel ratio; masks are in widget pixels.
  painter.scale(image.devicePixelRatio(), image.devicePixelRatio());
  for (const Mask &mask : maskWidgets) {
    if (!mask.widget->isVisible()) continue;
    if (auto view = qobject_cast<QAbstractItemView *>(mask.widget.data());
        view && !mask.keepLines.pattern().isEmpty()) {
      fillLines(painter, widget, view, mask.keepLines);
      continue;
    }
    painter.fillRect(maskRect(widget, mask), kMaskColor);
  }
  for (const QRect &rect : maskRects) painter.fillRect(rect, kMaskColor);
  painter.end();
  image.setDevicePixelRatio(1);
  return image;
}

static bool settling(QWidget *widget) {
  QList<QWidget *> widgets = widget->findChildren<QWidget *>();
  widgets.append(widget);
  return std::any_of(widgets.begin(), widgets.end(), [](QWidget *w) {
    return w->isVisible() && w->property("guiTestSettling").toBool();
  });
}

bool settle(QWidget *widget, const QList<Mask> &maskWidgets,
            const QList<QRect> &maskRects, int timeoutMs, QImage *image) {
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  QCoreApplication::processEvents();
  // The event loops below can delete a dock or dialog that is being grabbed.
  const QPointer<QWidget> target{widget};
  auto gone = [&]() {
    return !target || std::any_of(maskWidgets.begin(), maskWidgets.end(),
                                  [](const Mask &m) { return !m.widget; });
  };
  if (gone()) {
    *image = {};
    return false;
  }
  QElapsedTimer elapsed;
  elapsed.start();
  QImage previous = capture(widget, maskWidgets, maskRects);
  while (true) {
    wait(kSettlePollMs);
    if (gone()) {
      *image = {};
      return false;
    }
    QImage current = capture(widget, maskWidgets, maskRects);
    if (current == previous && !settling(widget)) {
      *image = current;
      return true;
    }
    if (elapsed.elapsed() >= timeoutMs) {
      *image = current;
      return false;
    }
    previous = current;
  }
}

int countDifferences(const QImage &golden, const QImage &current,
                     int tolerance) {
  if (golden.size() != current.size()) return -1;
  const QImage a = golden.convertToFormat(QImage::Format_ARGB32);
  const QImage b = current.convertToFormat(QImage::Format_ARGB32);
  int differing = 0;
  for (int y = 0; y < a.height(); ++y) {
    auto pa = reinterpret_cast<const QRgb *>(a.constScanLine(y));
    auto pb = reinterpret_cast<const QRgb *>(b.constScanLine(y));
    for (int x = 0; x < a.width(); ++x) {
      const int d = std::max({std::abs(qRed(pa[x]) - qRed(pb[x])),
                              std::abs(qGreen(pa[x]) - qGreen(pb[x])),
                              std::abs(qBlue(pa[x]) - qBlue(pb[x])),
                              std::abs(qAlpha(pa[x]) - qAlpha(pb[x]))});
      if (d > tolerance) ++differing;
    }
  }
  return differing;
}

QImage triptych(const QImage &golden, const QImage &current) {
  const QImage a = golden.convertToFormat(QImage::Format_ARGB32);
  const QImage b = current.convertToFormat(QImage::Format_ARGB32);
  const int w = std::max(a.width(), b.width());
  const int h = std::max(a.height(), b.height());
  QImage diff{w, h, QImage::Format_ARGB32};
  diff.fill(Qt::black);
  for (int y = 0; y < h; ++y) {
    auto out = reinterpret_cast<QRgb *>(diff.scanLine(y));
    for (int x = 0; x < w; ++x) {
      const bool inA = x < a.width() && y < a.height();
      const bool inB = x < b.width() && y < b.height();
      if (!inA || !inB) {
        out[x] = qRgb(255, 255, 255);  // only one image covers it
        continue;
      }
      const QRgb pa = a.pixel(x, y);
      const QRgb pb = b.pixel(x, y);
      auto amplify = [](int c1, int c2) {
        return std::min(255, std::abs(c1 - c2) * kDiffGain);
      };
      out[x] = qRgb(amplify(qRed(pa), qRed(pb)),
                    amplify(qGreen(pa), qGreen(pb)),
                    amplify(qBlue(pa), qBlue(pb)));
    }
  }
  QImage result{3 * w, h, QImage::Format_ARGB32};
  result.fill(Qt::white);
  QPainter painter{&result};
  painter.drawImage(0, 0, a);
  painter.drawImage(w, 0, b);
  painter.drawImage(2 * w, 0, diff);
  return result;
}

QString platformDir() {
#if defined(_WIN32)
  return "windows";
#elif defined(__APPLE__)
  return "darwin";
#else
  return "linux";
#endif
}

}  // namespace FOEDAG::GuiScreenshot
