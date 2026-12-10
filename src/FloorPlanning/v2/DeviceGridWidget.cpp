#include "DeviceGridWidget.h"

#include <QElapsedTimer>
#include <QPainter>
#include <QPaintEvent>
#include <QPushButton>
#include <QCheckBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QDebug>

#include <cmath>

namespace fp_v2 {

DeviceGridWidget::DeviceGridWidget(QWidget* parent)
    : QWidget(parent)
    , m_moveAnimation(this)
{
  setObjectName("fpDeviceGrid");
  setAutoFillBackground(false);
  setMouseTracking(true);
  connect(&m_moveAnimation, &PointAnimation::pointChanged, this, &DeviceGridWidget::setWorldCenter);
}

QRect DeviceGridWidget::tileRect(int col, int row) const
{
  const QRectF world = Tile::buildRect(Tile::Index{col, row});
  return QRectF(worldToScreenCoord(world.topLeft()), worldToScreenCoord(world.bottomRight()))
      .toAlignedRect();
}

bool DeviceGridWidget::isSaveQdcAllowed() const
{
  if (m_device.hasErrors()) {
    return false;
  }
  return true;
}

void DeviceGridWidget::onPartitionSelected(int partitionId)
{
    PartitionPtr partition = m_device.partition(partitionId);
    if (partition) {
        selectPartition(partition);
        if (m_isScrollToPartitionWhenSelected) {
            scrollToPartition(partition);
        }
        update();
    }
}

void DeviceGridWidget::onPartitionRenamed(int partitionId, QString newName)
{
    PartitionPtr partition = m_device.partition(partitionId);
    if (partition) {
        partition->setName(newName.toStdString());
        reportPartitionChanges();
        update();
    }
}

void DeviceGridWidget::scrollToPartition(const PartitionPtr& partition)
{
    if (partition) {
        if (!partition->regions().empty()) {
            m_moveAnimation.start(currentWorldCenter(), partition->rect().center());
            update();
        }
    }
}

QSize DeviceGridWidget::sizeHint() const {
  return QSize(800, 600);
}

// [aurora2#1725] No floor of its own. The grid is drawn scaled to whatever room it gets, so
// there is no width below which it stops working -- and inside FloorPlanningWidget's splitter
// a floor here is width the other two panes cannot borrow, which on a low-resolution screen
// is the difference between a hierarchy pane the user can widen and one they cannot. The
// splitter keeps the pane from vanishing entirely (setChildrenCollapsible(false)) and the
// toolbar above the grid supplies what little minimum the pane has left.
QSize DeviceGridWidget::minimumSizeHint() const {
  return QSize(0, 0);
}

void DeviceGridWidget::constructTiles(const DeviceGridDescriptorPtr& descriptor)
{
    m_device.constructTiles(descriptor);
    update();
}

void DeviceGridWidget::onPartitionSelectedElementsChanged(PartitionPtr partition)
{
    if (m_selectedPartition) {
        emit partitionSelected(m_selectedPartition); // needs to update partition netlist widget
        reportPartitionChanges();
    } else {
        qCritical() << "cannot apply elemenets, because partition is not selected";
    }
}

std::pair<RegionPtr, std::optional<Region::HandlerRole>> DeviceGridWidget::regionAt(
    const QPointF& worldCoord) const
{
    RegionPtr candidate;
    for (const auto& [partitionId, partition]: m_device.partitions()) {
        for (const auto& [regionId, region]: partition->regions()) {
            if (region->rect().contains(worldCoord)) {
              if (std::optional<Region::HandlerRole> roleOpt = region->checkHandlerClick(worldCoord)) {
                // if user click on area which contains several regions,
                // the one who has intersection with handler will have more priority
                return std::make_pair(region, roleOpt);
              } else {
                candidate = region;
              }
            }
        }
    }
    return std::make_pair(candidate, std::nullopt);
}

bool DeviceGridWidget::trySelect(const QPointF& worldCoord)
{
    m_selectedRegion.reset();

    auto [region, roleOpt] = regionAt(worldCoord);
    if (region) {
      selectRegion(region);
      if (roleOpt) {
        if (roleOpt == Region::HandlerRole::REMOVE) {
          removeSelectedRegion();
        } else {
          m_regionEditRoleOpt = roleOpt;
        }
        return true;
      }
    }
    return (region != nullptr);
}

void DeviceGridWidget::setDrawRegionMode(bool on)
{
    m_isDrawRegionModeActive = on;
    if (on) {
        m_isZoomInRegionModeActive = false;
    } else {
        cancelRegionCreation();
    }
    setCursor(on ? Qt::CrossCursor : Qt::ArrowCursor);
}

bool DeviceGridWidget::isClick(const QPointF& releasePos) const
{
    const int kClickSlopPx = 4;
    return m_leftPressPos &&
           (releasePos - m_leftPressPos.value()).manhattanLength() <= kClickSlopPx;
}

void DeviceGridWidget::updateCursor(const QPointF& worldCoord)
{
    if (m_isDrawRegionModeActive || m_isZoomInRegionModeActive) {
        setCursor(Qt::CrossCursor);
        return;
    }
    const std::optional<Region::HandlerRole> role = regionAt(worldCoord).second;
    if (!role) {
        setCursor(Qt::ArrowCursor);
        return;
    }
    switch (role.value()) {
    case Region::HandlerRole::TL:
    case Region::HandlerRole::BR: setCursor(Qt::SizeFDiagCursor); break;
    case Region::HandlerRole::TR:
    case Region::HandlerRole::BL: setCursor(Qt::SizeBDiagCursor); break;
    case Region::HandlerRole::MOVE: setCursor(Qt::SizeAllCursor); break;
    case Region::HandlerRole::REMOVE: setCursor(Qt::PointingHandCursor); break;
    }
}

void DeviceGridWidget::startNewRegionSelection(const QPointF& worldCoord)
{
    if (!m_selectedPartition) {
        emit createFirstPartitionRequested();
        if (!m_selectedPartition) {
            return;
        }
    }
    m_newRegion = std::make_shared<Region>(m_device.context()->nextRegionId++, worldCoord);
    update();
}

bool DeviceGridWidget::stopRegionSelection(const QPointF& worldCoord)
{
    if (!m_selectedPartition) {
        return false;
    }

    if (!m_newRegion) {
        return false;
    }

    std::unordered_map<Tile::Index, TilePtr> tiles = m_device.findTiles(m_newRegion->rect());
    if (tiles.empty()) {
        cancelRegionCreation();
        return false;
    }

    m_newRegion->accept(worldCoord, tiles);

    if (m_newRegion->isValid()) {
        m_device.alignRegion(m_newRegion);
        m_selectedPartition->addRegion(m_newRegion);
        reportPartitionChanges();
        m_newRegion.reset();
        update();
        return true;
    }
    cancelRegionCreation();
    return false;
}

void DeviceGridWidget::selectRegion(const RegionPtr& region)
{
    unselectPartition(/*silent*/true);
    m_selectedRegion = region;
    emit unselectPartitionRequested();
    emit selectionChanged();
    update();
}

void DeviceGridWidget::selectPartition(PartitionPtr partition)
{
    if (m_selectedPartition != partition) {
        unselectRegion(/*silent*/true);
        m_selectedPartition = partition;
        emit partitionSelected(partition);
        emit selectionChanged();
        update();
    }
}

void DeviceGridWidget::cancelRegionCreation(const QString& msg)
{
    if (!m_newRegion) {
        return;
    }
    if (!msg.isEmpty()) {
        emit notify("Drawing new region was declined", msg);
    }

    m_newRegion.reset();
    update();
}

void DeviceGridWidget::keyPressEvent(QKeyEvent* event)
{
    switch (event->key()) {
    case Qt::Key_Up: {
      moveViewUp();
      break;
    }
    case Qt::Key_Down: {
      moveViewDown();
      break;
    }
    case Qt::Key_Left: {
      moveViewLeft();
      break;
    }
    case Qt::Key_Right: {
      moveViewRight();
      break;
    }    
    default: {
      QWidget::keyPressEvent(event);
      return;
    }
    }

    event->accept();
}

void DeviceGridWidget::moveViewUp()
{
  m_panPixels += QPointF(0, -moveStep);
  update();
}

void DeviceGridWidget::moveViewDown()
{
  m_panPixels += QPointF(0, moveStep);
  update();
}

void DeviceGridWidget::moveViewLeft()
{
  m_panPixels += QPointF(-moveStep, 0);
  update();
}

void DeviceGridWidget::moveViewRight()
{
  m_panPixels += QPointF(moveStep, 0);
  update();
}

void DeviceGridWidget::mousePressEvent(QMouseEvent* event)
{
    setFocus(); // needed for keyPressEvent

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const QPointF mousePos = event->position();
#else
    const QPointF mousePos = QPointF(event->pos());
#endif

    const QPointF worldCoord{screenToWorldCoord(mousePos)};
    switch(event->button()) {
    case Qt::LeftButton: {
        m_leftPressPos = mousePos;
        if (m_isZoomInRegionModeActive) {
          m_selectionBottomLeftOpt = worldCoord;
        } else if (m_isDrawRegionModeActive) {
          startNewRegionSelection(worldCoord);
        } else if (regionAt(worldCoord).second) {
          trySelect(worldCoord);
        } else {
          startPanning(mousePos);
        }
        break;
    }
    case Qt::MiddleButton:
    case Qt::RightButton: {
        startPanning(mousePos);
        break;
    }
    default: break;
    }

    m_isMousePressed = true;
}

void DeviceGridWidget::mouseReleaseEvent(QMouseEvent* event) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    QPointF mousePos = event->position();
#else
    QPointF mousePos = QPointF(event->pos());
#endif

    const QPointF worldCoord{screenToWorldCoord(mousePos)};
    switch(event->button()) {
    case Qt::LeftButton: {
        if (m_isZoomInRegionModeActive && m_selectionBottomLeftOpt && m_selectionTopRightOpt) {
          m_selectionTopRightOpt = worldCoord;
          QRectF rect(m_selectionBottomLeftOpt.value(), m_selectionTopRightOpt.value());
          zoomInRect(rect);

          m_selectionBottomLeftOpt.reset();
          m_selectionTopRightOpt.reset();

          update();
        } else if (m_newRegion) {
          if (isClick(mousePos)) {
            cancelRegionCreation();  // a stray click keeps "+" armed
          } else {
            if (stopRegionSelection(worldCoord)) {
              setDrawRegionMode(false);
              emit regionDrawn();
            }
          }
        } else if (m_isPanning) {
          stopPanning();
          if (isClick(mousePos)) {
            const bool hadSelection = hasSelectedRegion();
            if (!trySelect(worldCoord) && hadSelection) {
              emit selectionChanged();
              update();
            }
          }
        } else {
          m_device.alignRegions();
          // [aurora2#1725] was checkIssues() alone -- a resize/move drag never
          // called reportPartitionChanges(), so PartitionsListWidget's CLB/DSP/BRAM
          // columns (and anything else listening to partitionsChanged) never heard
          // about it. reportPartitionChanges() already calls checkIssues() too.
          reportPartitionChanges();
          update();

        }
        break;
    }
    case Qt::MiddleButton:
    case Qt::RightButton: {
        stopPanning();
        break;
    }
    default: break;
    }
    m_isMousePressed = false;
    m_leftPressPos.reset();
    m_regionEditRoleOpt.reset();
    updateCursor(worldCoord);
}

void DeviceGridWidget::mouseMoveEvent(QMouseEvent* event)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const QPointF mousePos = event->position();
#else
    const QPointF mousePos = QPointF(event->pos());
#endif

    const QPointF worldCoord = screenToWorldCoord(mousePos);

    if (m_isPanning) {
        QPointF delta = mousePos - m_lastMousePos;
        m_lastMousePos = mousePos;

        m_panPixels -= delta;
        update();
        return;
    }
    if (m_isZoomInRegionModeActive) {
      m_selectionTopRightOpt = worldCoord;
      update();
      return;
    }
    if (m_newRegion) {
        m_newRegion->setStopPos(worldCoord);
        update();
        return;
    }
    if (!m_isMousePressed) {
        updateCursor(worldCoord);
        return;
    }
    if (m_selectedRegion && m_regionEditRoleOpt) {
        switch (m_regionEditRoleOpt.value()) {
        case Region::HandlerRole::BL: m_selectedRegion->setBottomLeft(worldCoord); break;
        case Region::HandlerRole::BR: m_selectedRegion->setBottomRight(worldCoord); break;
        case Region::HandlerRole::TR: m_selectedRegion->setTopRight(worldCoord); break;
        case Region::HandlerRole::TL: m_selectedRegion->setTopLeft(worldCoord); break;
        case Region::HandlerRole::MOVE: m_selectedRegion->moveCenter(worldCoord); break;
        default: break;
        }

        PartitionPtr partition = m_device.partition(m_selectedRegion->partitionId());
        m_device.refreshPartition(partition);
        update();
    }
}

void DeviceGridWidget::wheelEvent(QWheelEvent* event)
{
  double delta = 0.0;

  if (!event->angleDelta().isNull()) {
    delta = event->angleDelta().y() / 120.0;
  } else if (!event->pixelDelta().isNull()) {
    delta = event->pixelDelta().y() / 100.0;
  }

#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
  QPointF cursorPos = event->position();
#else
  QPointF cursorPos = event->pos();
#endif

  zoom(cursorPos, delta);
}

void DeviceGridWidget::zoom(const QPointF& refPoint, double delta)
{
  if (delta == 0.0) {
    return;
  }

  const double zoomFactor = std::pow(1.15, delta);

  QPointF before = (refPoint + m_panPixels) / m_scale;

  m_scale = std::clamp(m_scale * zoomFactor, scaleMin, scaleMax);

  QPointF after = before * m_scale;
  m_panPixels = after - refPoint;

  update();
}

void DeviceGridWidget::zoomIn()
{
  zoom(viewPortCenter(), zoomStep);
}

void DeviceGridWidget::zoomOut()
{
  zoom(viewPortCenter(), -zoomStep);
}

void DeviceGridWidget::zoomFit()
{
  QRectF rect = m_device.rect();
  zoomInRect(rect);
}

void DeviceGridWidget::zoomInRect(QRectF& area)
{
  area = area.normalized();
  const QSizeF deviceSize = area.size();
  if ((deviceSize.width() <= 0.0) || (deviceSize.height() <= 0.0)) {
    return;
  }

  const QRect viewRect = contentsRect();

  const double wFactor = viewRect.width()  / deviceSize.width();
  const double hFactor = viewRect.height() / deviceSize.height();

  m_scale = std::min(wFactor, hFactor);

  const QSizeF scaledDeviceSize = deviceSize * m_scale;

  QPointF targetTopLeft = QPointF(viewRect.center()) - 0.5*QPointF(scaledDeviceSize.width(), scaledDeviceSize.height());
  m_panPixels = m_scale * area.topLeft() - targetTopLeft;

  update();
}

void DeviceGridWidget::startPanning(const QPointF& pos)
{
    m_isPanning = true;
    m_lastMousePos = pos;
    setCursor(Qt::ClosedHandCursor);
}

void DeviceGridWidget::stopPanning()
{
    m_isPanning = false;
}

std::unordered_set<std::string> DeviceGridWidget::existedPartitionNames() const
{
    std::unordered_set<std::string> names;
    for (const auto& [id, partition]: m_device.partitions()) {
        names.insert(partition->name());
    }
    return names;
}

void DeviceGridWidget::setQdcFilePath(const std::filesystem::path& path)
{
    m_qdcSerializer.setFilePath(path);
}

bool DeviceGridWidget::saveQdc()
{
    return m_qdcSerializer.save(m_device);
}

void DeviceGridWidget::loadQdc()
{
    unselect();
    m_qdcSerializer.load(m_device);
    emit unselectPartitionRequested();
    reportPartitionChanges();
    // A .qdc has no atom names, so the check inside reportPartitionChanges() saw zero
    // required tiles; the partitionsChanged listeners have filled them in by now.
    checkIssues();
    update();
}

void DeviceGridWidget::paintEvent(QPaintEvent* event)
{
  QElapsedTimer t;
  t.start();

  Q_UNUSED(event);

  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setRenderHint(QPainter::TextAntialiasing, true);

  p.translate(-m_panPixels);
  p.scale(m_scale, m_scale);

  m_viewPort = QRectF(
      m_panPixels.x() / m_scale,
      m_panPixels.y() / m_scale,
      width()     / m_scale,
      height()    / m_scale
      );

  m_device.markVisibleTiles(m_viewPort);

  drawTilesBatched(p);

  const bool isDrawingTilesText = m_scale > 0.5;
  if (isDrawingTilesText) {
    drawTileLabels(p);
  }

  drawPartitions(p);
  drawCurrentSelection(p);

  // debug
  // QPen pen;
  // pen.setWidthF(5.0);
  // pen.setColor(Qt::red);
  // p.setPen(pen);
  // p.setBrush(Qt::NoBrush);
  // p.drawRect(m_device.rect());
  // debug
}

void DeviceGridWidget::showEvent(QShowEvent* event)
{
  QWidget::showEvent(event);
  zoomFit();
}

void DeviceGridWidget::drawBackground(QPainter& p)
{
  p.fillRect(rect(), m_backgroundColor);
}

void DeviceGridWidget::drawTilesBatched(QPainter& p)
{
    QVector<QRectF> clbRects, ioRects, bramRects, dspRects;
    for (const auto& [index, tile]: m_device.tiles()) {
        if (!tile->isVisible()) {
            continue;
        }
        switch (tile->type()) {
        case Tile::Type::Clb:  clbRects.append(tile->rect()); break;
        case Tile::Type::Io:   ioRects.append(tile->rect()); break;
        case Tile::Type::Bram: bramRects.append(tile->rect()); break;
        case Tile::Type::Dsp:  dspRects.append(tile->rect()); break;
        default: break;
        }
    }

    p.setPen(Qt::NoPen);

    p.setBrush(Tile::color(Tile::Type::Clb));
    p.drawRects(clbRects);
    p.setBrush(Tile::color(Tile::Type::Io));
    p.drawRects(ioRects);
    p.setBrush(Tile::color(Tile::Type::Bram));
    p.drawRects(bramRects);
    p.setBrush(Tile::color(Tile::Type::Dsp));
    p.drawRects(dspRects);

    // draw conflicting overlapped tiles
    if (!m_device.overlappedConflictingIndexes().empty()) {
        QVector<QRectF> rects;
        rects.reserve(m_device.overlappedConflictingIndexes().size());
        for (const Tile::Index& index: m_device.overlappedConflictingIndexes()) {
            const TilePtr& tile = m_device.tile(index);
            rects.append(tile->rect());
        }
        p.setBrush(m_overlappedConflictingTileColor);
        p.drawRects(rects);
    }

    // draw overlapped non conflicting tiles
    if (!m_device.overlappedNonConflictingIndexes().empty()) {
      QVector<QRectF> rects;
      rects.reserve(m_device.overlappedNonConflictingIndexes().size());
      for (const Tile::Index& index: m_device.overlappedNonConflictingIndexes()) {
        const TilePtr& tile = m_device.tile(index);
        rects.append(tile->rect());
      }
      p.setBrush(m_overlappedNonConflictingTileColor);
      p.drawRects(rects);
    }
}

void DeviceGridWidget::drawCurrentSelection(QPainter& p)
{
  QPen pen(m_selectionFrameColor);
  pen.setCosmetic(true);
  pen.setWidthF(adaptiveTileLineWidthF());
  p.setPen(pen);
  p.setBrush(m_selectionBgColor);

  if (m_isZoomInRegionModeActive) {
    if (m_isMousePressed && m_selectionBottomLeftOpt && m_selectionTopRightOpt) {
      QRectF selectionRect(m_selectionBottomLeftOpt.value(), m_selectionTopRightOpt.value());
      selectionRect = selectionRect.normalized();
      p.drawRect(selectionRect);
    }
  } else {
    if (m_newRegion) {
      if (m_newRegion->isClosed()) {
        p.drawRect(m_newRegion->rect());
      }
    }
  }
}

void DeviceGridWidget::drawPartitions(QPainter& p)
{
    QPen pen(m_partitionColor);
    pen.setCosmetic(true);
    pen.setWidthF(adaptiveTileLineWidthF());
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);

    // draw partitions (excluding selected)
    for (const auto& [partitionId, partition]: m_device.partitions()) {
        if (m_selectedPartition && (partition->id() == m_selectedPartition->id())) {
            continue;
        }
        pen.setColor(partition->color());
        p.setPen(pen);
        for (const auto& [regionId, region]: partition->regions()) {
            p.drawRect(region->rect());
            highLightTilesInRegion(p, *region);
        }
    }

    // selected partition
    if (m_selectedPartition) {
        for (const auto& [regionId, region]: m_selectedPartition->regions()) {
          drawRegion(p, region, m_editPartitionColor);
        }
    }

    if (m_selectedRegion) {
      drawRegion(p, m_selectedRegion, m_editPartitionColor);
    }

    // draw partition labels (id etc)
    const int padding = 2;
    const int radius = 4;
    const int flags = Qt::AlignHCenter | Qt::AlignBottom;

    const int selectedPartitionId = m_selectedPartition? m_selectedPartition->id() : -1;

    QFont font;
    const double minFontSize = 4.0;
    const double baseFontSize = 12.0;
    const double shadowOffsetMin = 0.5;
    const double shadowOffsetMax = 5.0;

    const double shadowOffset = std::clamp(1.0/m_scale, shadowOffsetMin, shadowOffsetMax);
    font.setPointSize(std::max(minFontSize, baseFontSize / m_scale));
    p.setFont(font);
    for (const auto& [partitionId, partition]: m_device.partitions()) {
        QString text = QString::fromStdString(partition->name());
        for (const auto& [regionId, region]: partition->regions()) {
            const QRectF rect = region->rect().translated(0, -10);

            const bool isRegionSelected = (partitionId == selectedPartitionId) ||
                                          (m_selectedRegion && (m_selectedRegion->id() == regionId) && (partitionId == m_selectedRegion->partitionId()));

            // pass 0: draw text (to determine rendered text rectangle stored in textBoundRect)
            if (isRegionSelected) {
                p.setPen(Qt::black);
            } else {
                p.setPen(Qt::white);
            }
            p.setBrush(Qt::NoBrush);
            QRectF textBoundRect = p.boundingRect(rect, flags, text);
            p.drawText(textBoundRect, flags, text);

            // pass 1: draw background
            p.setPen(Qt::NoPen);
            if (isRegionSelected) {
                p.setBrush(m_editPartitionTransparentColor);
            } else {
                p.setBrush(partition->colorTransparent());
            }
            p.drawRoundedRect(textBoundRect.adjusted(-padding, -padding, padding, padding), radius, radius);

            // pass 2: draw text (second time on the top of background)
            if (isRegionSelected) {
                p.setPen(Qt::white);
            } else {
                p.setPen(Qt::black);
            }
            p.setBrush(Qt::NoBrush);
            p.drawText(textBoundRect.translated(shadowOffset, -shadowOffset), flags, text);

            // Note: in pass 0 and pass 2 text are drawn in opposite colors and shifted with some offset in order to imitate font shadow, for better readability
        }
    }
    //
}

void DeviceGridWidget::drawRegion(QPainter& p, const RegionPtr& region, const QColor& color)
{
  region->rebuildHandles(1.0/m_scale);
  p.setBrush(Qt::NoBrush);

  QPen pen(color);
  pen.setCosmetic(true);
  pen.setWidthF(adaptiveTileLineWidthF());

  p.setPen(pen);
  p.drawRect(region->rect());
  highLightTilesInRegion(p, *region);

  p.setPen(Qt::NoPen);

  for (const auto& [role, rect]: region->handles) {
    if (role == Region::HandlerRole::REMOVE) {
      p.setBrush(m_removeHandlerColor);
    } else {
      p.setBrush(m_editPartitionTransparentColor);
    }
    p.drawRect(rect);
  }
}

void DeviceGridWidget::highLightTilesInRegion(QPainter& p, const Region& region) const {
    if (!region.isValid()) {
        return;
    }

    for (const auto& [index, tile]: region.tiles()) {
        p.drawRect(tile->rect());
    }
}

void DeviceGridWidget::drawTileLabels(QPainter& p)
{
    p.setPen(m_textColor);
    QFont font;
    font.setPointSize(4);
    p.setFont(font);

    for (const auto& [index, tile]: m_device.tiles()) {
        if (!tile->isVisible()) {
            continue;
        }
        p.drawText(tile->rect(), Qt::AlignCenter | Qt::AlignCenter, tile->name());
    }
}

QPointF DeviceGridWidget::screenToWorldCoord(const QPointF& screenCoord) const
{
    return (screenCoord + m_panPixels) / m_scale;
}

QPointF DeviceGridWidget::worldToScreenCoord(const QPointF& worldCoord) const
{
    return worldCoord * m_scale - m_panPixels;
}

QPointF DeviceGridWidget::viewPortCenter() const
{
  return 0.5f*QPointF(width(), height());
}

QPointF DeviceGridWidget::currentWorldCenter() const
{
  return (viewPortCenter() + m_panPixels) / m_scale;
}

void DeviceGridWidget::setWorldCenter(const QPointF& worldCenter)
{
  m_panPixels = worldCenter * m_scale - viewPortCenter();
  update();
}

void DeviceGridWidget::createNewPartition(const std::string& partitionName)
{
    PartitionPtr partition = std::make_shared<Partition>(m_device.context(), partitionName);
    m_device.addPartition(partition);
    reportPartitionChanges();
    selectPartition(partition); // automatically select
}

void DeviceGridWidget::removeSelected()
{
  if (m_selectedPartition) {
    removeSelectedPartition();
  }
  if (m_selectedRegion) {
    removeSelectedRegion();
  }
}

void DeviceGridWidget::removePartitionById(int id)
{
    const auto& partitions = m_device.partitions();
    const auto found = partitions.find(id);
    if (found == partitions.end()) return;

    // Clear the selection when it is the partition being removed, so the grid does not keep
    // a dangling pointer to it; a selection on some other partition is left alone.
    if (m_selectedPartition && (m_selectedPartition->id() == id)) {
        unselect();
    }
    m_device.removePartition(found->second);
    reportPartitionChanges();
    update();
}

void DeviceGridWidget::removeSelectedPartition()
{
    if (m_selectedPartition) {
        m_device.removePartition(m_selectedPartition);
        unselect();
        reportPartitionChanges();
        update();
    }
}

void DeviceGridWidget::removeSelectedRegion()
{
  if (m_selectedRegion) {
    m_device.removeRegion(m_selectedRegion);
    unselect();
    reportPartitionChanges();
    update();
  }
}

void DeviceGridWidget::clearPartitions() {
    m_device.clearPartitions();
    m_selectedRegion.reset();
    m_newRegion.reset();
    unselect();
    reportPartitionChanges();
    update();
}

void DeviceGridWidget::unselect()
{
  if (m_selectedPartition) {
    unselectPartition();
  }
  if (m_selectedRegion || m_regionEditRoleOpt) {
    unselectRegion();
  }
}

void DeviceGridWidget::unselectPartition(bool silent) {
  m_selectedPartition.reset();
  if (!silent) {
    emit unselectPartitionRequested();
    emit selectionChanged();
  }
  update();
}

void DeviceGridWidget::unselectRegion(bool silent)
{
  m_selectedRegion.reset();
  m_regionEditRoleOpt.reset();
  if (!silent) {
    emit selectionChanged();
  }
  update();
}

void DeviceGridWidget::checkIssues()
{
    DeviceGrid::IssuesPtr issues = m_device.checkIssues();
    emit checkIssuesFinished(issues);
}

void DeviceGridWidget::reportPartitionChanges()
{
  // [aurora2#1725] Refresh every region's tile set before anything downstream reads
  // it: a region's tiles are computed lazily (findTiles() against its current rect,
  // see refreshPartition()), not kept live as the rect changes, so a caller that
  // moved/resized a region or loaded one from a .qdc (QdcSerializer only restores
  // geometry, never tiles) would otherwise report clb/dsp/bram *AvailableCount() as
  // 0 -- correct for the rect it forgot to look at, wrong for the one it's actually
  // sitting on. Doing it here, once, means every reportPartitionChanges() call site
  // gets this for free instead of each one having to remember to.
  m_device.refreshPartitions();
  checkIssues();
  emit partitionsChanged(m_device.partitions());
}

} // namespace fp_v2
