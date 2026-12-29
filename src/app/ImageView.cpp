#include "ImageView.h"

#include "core/Document.h"

#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>

namespace {

constexpr double kMinZoom = 0.2;
constexpr double kMaxZoom = 24.0;
constexpr double kHandleSize = 9.0;
constexpr double kRotateHandleDistance = 22.0;

QColor statusColor(et::BlockStatus status, bool selected)
{
    if (selected)
        return QColor(255, 196, 0);
    switch (status) {
    case et::BlockStatus::Reviewed:
        return QColor(76, 201, 122);
    case et::BlockStatus::Skipped:
        return QColor(140, 140, 140);
    case et::BlockStatus::Pending:
        break;
    }
    return QColor(76, 156, 255);
}

} // namespace

ImageView::ImageView(QWidget *parent)
    : QWidget(parent)
{
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setMinimumSize(240, 150);
    setAutoFillBackground(true);
}

void ImageView::setDocument(et::Document *document)
{
    m_document = document;
    m_selected = -1;
    m_zoom = 1.0;
    m_drag = DragMode::None;
    recalcPlacement();
    update();
}

void ImageView::setSelectedIndex(int index)
{
    if (m_selected == index)
        return;
    m_selected = index;
    update();
}

void ImageView::setDrawMode(bool enabled)
{
    m_drawMode = enabled;
    setCursor(enabled ? Qt::CrossCursor : Qt::ArrowCursor);
}

double ImageView::zoomPercent() const
{
    return m_zoom * 100.0;
}

void ImageView::recalcPlacement()
{
    if (!m_document || !m_document->hasImage() || m_document->imageSize().isEmpty()) {
        m_scale = 1.0;
        m_offset = QPointF(0, 0);
        return;
    }
    const QSize imageSize = m_document->imageSize();
    const double fit = std::min(static_cast<double>(width()) / imageSize.width(),
                                static_cast<double>(height()) / imageSize.height());
    m_scale = std::max(0.01, fit * m_zoom);
    clampOffset();
}

void ImageView::clampOffset()
{
    if (!m_document || !m_document->hasImage())
        return;
    const QSize imageSize = m_document->imageSize();
    const QSizeF shown(imageSize.width() * m_scale, imageSize.height() * m_scale);

    if (shown.width() <= width())
        m_offset.setX((width() - shown.width()) / 2.0);
    else
        m_offset.setX(std::clamp(m_offset.x(), width() - shown.width(), 0.0));

    if (shown.height() <= height())
        m_offset.setY((height() - shown.height()) / 2.0);
    else
        m_offset.setY(std::clamp(m_offset.y(), height() - shown.height(), 0.0));
}

QPointF ImageView::toImage(const QPointF &widgetPoint) const
{
    if (m_scale <= 0.0)
        return {};
    return (widgetPoint - m_offset) / m_scale;
}

QRectF ImageView::toWidget(const QRectF &imageRect) const
{
    return QRectF(m_offset + imageRect.topLeft() * m_scale,
                  QSizeF(imageRect.width() * m_scale, imageRect.height() * m_scale));
}

QPolygonF ImageView::blockPolygonWidget(const et::TextBlock &block) const
{
    QPolygonF widgetPolygon;
    const QPolygonF &polygon = block.polygon.size() >= 3 ? block.polygon : et::rectToPolygon(block.rect);
    const int count = std::min(4, polygon.size() == 5 && polygon.first() == polygon.last()
                                    ? 4
                                    : static_cast<int>(polygon.size()));
    widgetPolygon.reserve(count);
    for (int i = 0; i < count; ++i)
        widgetPolygon.append(m_offset + polygon.at(i) * m_scale);
    return widgetPolygon;
}

bool ImageView::nearResizeHandle(const QPolygonF &widgetPolygon, const QPointF &point) const
{
    if (widgetPolygon.size() < 4)
        return false;
    const QPointF corner = widgetPolygon.at(2);
    const QRectF handle(corner - QPointF(kHandleSize, kHandleSize),
                        QSizeF(kHandleSize * 2, kHandleSize * 2));
    return handle.contains(point);
}

QPointF ImageView::rotateHandleWidget(const QPolygonF &widgetPolygon) const
{
    if (widgetPolygon.size() < 4)
        return {};
    const QPointF topMiddle = (widgetPolygon.at(0) + widgetPolygon.at(1)) / 2.0;
    const QPointF bottomMiddle = (widgetPolygon.at(2) + widgetPolygon.at(3)) / 2.0;
    QPointF direction = topMiddle - bottomMiddle;
    const double length = std::hypot(direction.x(), direction.y());
    if (length < 0.01)
        return topMiddle;
    direction /= length;
    return topMiddle + direction * kRotateHandleDistance;
}

bool ImageView::nearRotateHandle(const QPolygonF &widgetPolygon, const QPointF &point) const
{
    if (widgetPolygon.size() < 4)
        return false;
    const QPointF handle = rotateHandleWidget(widgetPolygon);
    return std::hypot(point.x() - handle.x(), point.y() - handle.y()) <= kHandleSize;
}

int ImageView::hitTest(const QPointF &widgetPoint) const
{
    if (!m_document)
        return -1;
    const auto &blocks = m_document->blocks();
    for (int i = blocks.size() - 1; i >= 0; --i) {
        const et::TextBlock &block = blocks.at(i);
        if (block.polygon.size() >= 4) {
            const QPolygonF widgetPolygon = blockPolygonWidget(block);
            if (widgetPolygon.size() >= 4
                && widgetPolygon.containsPoint(widgetPoint, Qt::OddEvenFill))
                return i;
        }
        if (toWidget(block.rect).contains(widgetPoint))
            return i;
    }
    return -1;
}

void ImageView::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.fillRect(rect(), QColor(28, 30, 34));

    if (!m_document || !m_document->hasImage()) {
        QFont titleFont = font();
        titleFont.setPixelSize(19);
        titleFont.setBold(true);
        painter.setFont(titleFont);
        painter.setPen(QColor(208, 214, 226));
        painter.drawText(rect().adjusted(0, -26, 0, 0), Qt::AlignCenter,
                         tr("Arrastra una imagen aquí"));

        QFont hintFont = font();
        hintFont.setPixelSize(13);
        painter.setFont(hintFont);
        painter.setPen(QColor(146, 154, 170));
        painter.drawText(rect().adjusted(0, 26, 0, 0), Qt::AlignCenter,
                         tr("o usa Archivo → Abrir imagen · PNG, JPG, WebP"));
        return;
    }

    const QImage &image = m_document->image();
    const QRectF target(QPointF(m_offset), QSizeF(image.width() * m_scale, image.height() * m_scale));
    painter.setRenderHint(QPainter::SmoothPixmapTransform, m_scale < 1.0);
    painter.drawImage(target, image);

    QFont labelFont = font();
    labelFont.setPixelSize(12);
    labelFont.setBold(true);
    painter.setFont(labelFont);

    const auto &blocks = m_document->blocks();
    for (int i = 0; i < blocks.size(); ++i) {
        const QRectF widgetRect = toWidget(blocks.at(i).rect);
        const bool selected = i == m_selected;
        const QColor color = statusColor(blocks.at(i).status, selected);

        const QPolygonF widgetPolygon = blockPolygonWidget(blocks.at(i));
        // El bloque elegido se rellena un poco: sobre dibujo con mucho detalle
        // el borde solo no basta para ver qué zona se está leyendo.
        if (selected) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(255, 196, 0, 36));
            if (widgetPolygon.size() >= 3)
                painter.drawPolygon(widgetPolygon);
            else
                painter.drawRect(widgetRect);
        }

        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(color, selected ? 2.5 : 1.5));
        // El bloque guarda el polígono que sigue la inclinación del texto. Si
        // se dibujara el rectángulo, un rótulo ladeado quedaría con una caja
        // torcida respecto a su contenido.
        if (widgetPolygon.size() >= 3)
            painter.drawPolygon(widgetPolygon);
        else
            painter.drawRect(widgetRect);

        const QString label = QString::number(i + 1);
        const QRectF badge(widgetRect.topLeft() - QPointF(0, 18), QSizeF(22, 18));
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        painter.drawRoundedRect(badge, 3, 3);
        painter.setPen(QColor(24, 28, 36));
        painter.drawText(badge, Qt::AlignCenter, label);

        if (selected && widgetPolygon.size() >= 4) {
            // Tirador de tamaño en la esquina inferior derecha del marco girado
            // y tirador de giro separado del lado superior.
            const QPointF resizeCorner = widgetPolygon.at(2);
            painter.setPen(QPen(color, 1.5));
            painter.setBrush(QColor(255, 255, 255));
            painter.drawRect(QRectF(resizeCorner - QPointF(4, 4), QSizeF(8, 8)));

            const QPointF topMiddle = (widgetPolygon.at(0) + widgetPolygon.at(1)) / 2.0;
            const QPointF rotateHandle = rotateHandleWidget(widgetPolygon);
            painter.setPen(QPen(color, 1.5));
            painter.drawLine(topMiddle, rotateHandle);
            painter.setBrush(color);
            painter.drawEllipse(rotateHandle, 5.0, 5.0);
            painter.setPen(QColor(24, 28, 36));
            painter.drawEllipse(rotateHandle, 1.7, 1.7);
        }
    }

    if (m_drag == DragMode::Draw && !m_pendingRect.isEmpty()) {
        painter.setPen(QPen(QColor(255, 196, 0), 1.5, Qt::DashLine));
        painter.setBrush(QColor(255, 196, 0, 40));
        painter.drawRect(toWidget(m_pendingRect));
    }
}

void ImageView::mousePressEvent(QMouseEvent *event)
{
    if (!m_document || !m_document->hasImage())
        return;

    const QPointF position = event->position();

    if (event->button() == Qt::MiddleButton) {
        m_drag = DragMode::Pan;
        m_dragLast = position;
        setCursor(Qt::ClosedHandCursor);
        return;
    }

    if (event->button() != Qt::LeftButton)
        return;

    if (m_drawMode) {
        m_drag = DragMode::Draw;
        m_dragStart = toImage(position);
        m_pendingRect = QRectF(m_dragStart, m_dragStart);
        return;
    }

    int hit = -1;
    if (m_selected >= 0) {
        const et::TextBlock *selectedBlock = m_document->blockAt(m_selected);
        if (selectedBlock) {
            const QPolygonF widgetPolygon = blockPolygonWidget(*selectedBlock);
            if (nearRotateHandle(widgetPolygon, position)
                || nearResizeHandle(widgetPolygon, position))
                hit = m_selected;
        }
    }
    if (hit < 0)
        hit = hitTest(position);
    if (hit < 0) {
        if (m_selected != -1) {
            m_selected = -1;
            emit blockSelected(-1);
            update();
        }
        return;
    }

    if (hit != m_selected) {
        m_selected = hit;
        emit blockSelected(hit);
    }

    const et::TextBlock *block = m_document->blockAt(hit);
    if (!block)
        return;
    m_originalRect = block->rect;
    emit geometryEditStarted();
    const et::OrientedBox frame = et::orientedBox(block->rect, block->polygon);
    m_originalCenter = frame.center;
    m_originalWidth = frame.width;
    m_originalHeight = frame.height;
    m_originalAngle = frame.angle;
    m_dragStart = toImage(position);
    m_dragLast = m_dragStart;
    const QPolygonF widgetPolygon = blockPolygonWidget(*block);
    if (nearRotateHandle(widgetPolygon, position)) {
        m_drag = DragMode::Rotate;
        m_rotateStartPointer =
            std::atan2(m_dragStart.y() - m_originalCenter.y(),
                       m_dragStart.x() - m_originalCenter.x())
            * 180.0 / M_PI;
    } else if (nearResizeHandle(widgetPolygon, position)) {
        m_drag = DragMode::Resize;
    } else {
        m_drag = DragMode::Move;
    }
    update();
}

void ImageView::mouseMoveEvent(QMouseEvent *event)
{
    const QPointF position = event->position();

    if (m_drag == DragMode::Pan) {
        m_offset += position - m_dragLast;
        m_dragLast = position;
        clampOffset();
        update();
        return;
    }

    if (!m_document)
        return;

    if (m_drag == DragMode::Draw) {
        const QPointF current = toImage(position);
        m_pendingRect = QRectF(m_dragStart, current).normalized();
        update();
        return;
    }

    if (m_drag == DragMode::Move || m_drag == DragMode::Resize || m_drag == DragMode::Rotate) {
        const QPointF current = toImage(position);
        if (m_drag == DragMode::Move) {
            QRectF rect = m_originalRect;
            rect.translate(current - m_dragStart);
            m_document->setBlockRect(m_selected, rect, true);
        } else if (m_drag == DragMode::Resize) {
            // El tirador está en la esquina inferior derecha del marco girado:
            // el arrastre se mide en los ejes del bloque para conservar el
            // ángulo y dejar fija la esquina superior izquierda.
            const double radians = m_originalAngle * M_PI / 180.0;
            const double c = std::cos(radians);
            const double s = std::sin(radians);
            const QPointF delta = current - m_dragStart;
            const double alongWidth = delta.x() * c + delta.y() * s;
            const double alongHeight = -delta.x() * s + delta.y() * c;
            const double width = std::max(4.0, m_originalWidth + alongWidth);
            const double height = std::max(4.0, m_originalHeight + alongHeight);
            const QPointF center = m_originalCenter
                + QPointF(c, s) * ((width - m_originalWidth) / 2.0)
                + QPointF(-s, c) * ((height - m_originalHeight) / 2.0);
            m_document->setBlockFrame(m_selected, center, width, height, m_originalAngle, true);
        } else {
            const double pointer =
                std::atan2(current.y() - m_originalCenter.y(),
                           current.x() - m_originalCenter.x())
                * 180.0 / M_PI;
            double angle = m_originalAngle + (pointer - m_rotateStartPointer);
            if (event->modifiers() & Qt::ShiftModifier)
                angle = std::round(angle / 5.0) * 5.0;
            m_document->setBlockFrame(m_selected, m_originalCenter, m_originalWidth,
                                      m_originalHeight, angle, true);
        }
        emit blockGeometryChanged(m_selected);
        update();
        return;
    }

    if (m_drawMode) {
        setCursor(Qt::CrossCursor);
        return;
    }

    if (m_selected >= 0) {
        const et::TextBlock *block = m_document->blockAt(m_selected);
        if (block) {
            const QPolygonF widgetPolygon = blockPolygonWidget(*block);
            if (nearRotateHandle(widgetPolygon, position))
                setCursor(Qt::CrossCursor);
            else if (nearResizeHandle(widgetPolygon, position))
                setCursor(Qt::SizeFDiagCursor);
            else
                setCursor(Qt::ArrowCursor);
            return;
        }
    }
    setCursor(Qt::ArrowCursor);
}

void ImageView::mouseReleaseEvent(QMouseEvent *event)
{
    if (m_drag == DragMode::Pan) {
        m_drag = DragMode::None;
        setCursor(m_drawMode ? Qt::CrossCursor : Qt::ArrowCursor);
        return;
    }

    if (m_drag == DragMode::Draw) {
        m_drag = DragMode::None;
        const QRectF rect = m_pendingRect.normalized();
        m_pendingRect = QRectF();
        if (rect.width() >= 4.0 && rect.height() >= 4.0) {
            emit regionCreated(rect);
            setDrawMode(false);
        }
        update();
        return;
    }

    if (m_drag == DragMode::Move || m_drag == DragMode::Resize
        || m_drag == DragMode::Rotate) {
        m_drag = DragMode::None;
        emit blockGeometryChanged(m_selected);
        emit geometryEditFinished();
        update();
        return;
    }

    QWidget::mouseReleaseEvent(event);
}

void ImageView::wheelEvent(QWheelEvent *event)
{
    if (!m_document || !m_document->hasImage()) {
        QWidget::wheelEvent(event);
        return;
    }

    const double steps = event->angleDelta().y() / 120.0;
    if (qFuzzyIsNull(steps))
        return;

    const QPointF cursor = event->position();
    const QPointF anchorImage = toImage(cursor);

    m_zoom = std::clamp(m_zoom * std::pow(1.15, steps), kMinZoom, kMaxZoom);
    recalcPlacement();
    m_offset = cursor - anchorImage * m_scale;
    clampOffset();

    update();
    emit zoomChanged(zoomPercent());
}

void ImageView::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    recalcPlacement();
    update();
}
