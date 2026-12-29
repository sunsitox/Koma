#include "ImageView.h"

#include "core/Document.h"

#include <QLineF>
#include <QMouseEvent>
#include <QPainter>
#include <QSettings>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>

namespace {

constexpr double kMinZoom = 0.2;
constexpr double kMaxZoom = 24.0;
constexpr double kHandleSize = 9.0;
constexpr double kRotateHandleDistance = 22.0;

double pointSegmentDistance(const QPointF &point, const QPointF &a, const QPointF &b)
{
    const QPointF ab = b - a;
    const double length2 = ab.x() * ab.x() + ab.y() * ab.y();
    if (length2 <= 0.0)
        return std::hypot(point.x() - a.x(), point.y() - a.y());
    const double t = std::clamp(((point.x() - a.x()) * ab.x()
                                 + (point.y() - a.y()) * ab.y()) / length2, 0.0, 1.0);
    const QPointF projected = a + ab * t;
    return std::hypot(point.x() - projected.x(), point.y() - projected.y());
}

void reduceLasso(const QPolygonF &points, int first, int last, double tolerance,
                 QPolygonF *result)
{
    if (last <= first + 1)
        return;
    double farthest = -1.0;
    int split = -1;
    for (int i = first + 1; i < last; ++i) {
        const double distance = pointSegmentDistance(points.at(i), points.at(first), points.at(last));
        if (distance > farthest) {
            farthest = distance;
            split = i;
        }
    }
    if (farthest > tolerance && split > first) {
        reduceLasso(points, first, split, tolerance, result);
        result->append(points.at(split));
        reduceLasso(points, split, last, tolerance, result);
    }
}

/// El lazo libre se guarda como contorno, no como su rectángulo. Se quitan
/// puntos casi repetidos y el temblor del pulso, conservando las esquinas.
QPolygonF simplifiedLasso(const QPolygonF &input)
{
    QPolygonF points;
    for (const QPointF &point : input) {
        if (points.isEmpty() || QLineF(points.constLast(), point).length() >= 0.5)
            points.append(point);
    }
    while (points.size() > 2 && QLineF(points.first(), points.constLast()).length() < 1.5)
        points.removeLast();
    if (points.size() < 3)
        return QPolygonF();
    const QRectF box = points.boundingRect();
    const double tolerance = std::clamp(std::max(box.width(), box.height()) * 0.004, 1.0, 4.0);
    QPolygonF result;
    result.append(points.first());
    reduceLasso(points, 0, static_cast<int>(points.size()) - 1, tolerance, &result);
    result.append(points.constLast());
    return result.size() >= 3 ? result : QPolygonF();
}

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
    setTool(enabled ? Tool::Rectangle : Tool::Pointer);
}

void ImageView::setTool(Tool tool)
{
    m_tool = tool;
    m_drawMode = (tool != Tool::Pointer);
        m_drag = DragMode::None;
    m_pendingRect = QRectF();
    m_lassoPoints.clear();
    m_lassoHoverActive = false;
    setCursor(m_drawMode ? Qt::CrossCursor : Qt::ArrowCursor);
    update();
    emit toolChanged(static_cast<int>(tool));
}

void ImageView::setConstrainShape(bool enabled)
{
    m_constrainShape = enabled;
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
    int count = static_cast<int>(polygon.size());
    if (count > 1 && polygon.first() == polygon.last())
        --count;
    widgetPolygon.reserve(count);
    for (int i = 0; i < count; ++i)
        widgetPolygon.append(m_offset + polygon.at(i) * m_scale);
    return widgetPolygon;
}

/// Marco de cuatro esquinas para los tiradores. Un bloque en escalones no
/// tiene una esquina giratoria propia: los tiradores van en su rectángulo.
QPolygonF ImageView::blockFrameWidget(const et::TextBlock &block) const
{
    const et::OrientedBox frame = et::orientedBox(block.rect, block.polygon);
    const QPolygonF quad = frame.isValid()
        ? et::orientedQuad(frame.center, frame.width, frame.height, frame.angle)
        : et::rectToPolygon(block.rect.normalized());
    QPolygonF widgetPolygon;
    const int count = std::min(4, static_cast<int>(quad.size()));
    widgetPolygon.reserve(count);
    for (int i = 0; i < count; ++i)
        widgetPolygon.append(m_offset + quad.at(i) * m_scale);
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
        if (block.polygon.size() >= 3) {
            const QPolygonF widgetPolygon = blockPolygonWidget(block);
            if (widgetPolygon.size() >= 3) {
                if (widgetPolygon.containsPoint(widgetPoint, Qt::OddEvenFill))
                    return i;
                // El rectángulo solo envuelve al polígono: sus esquinas no son
                // parte del texto y no deben robar la selección a otro bloque.
                continue;
            }
        }
        if (toWidget(block.rect).contains(widgetPoint))
            return i;
    }
    return -1;
}

void ImageView::paintEvent(QPaintEvent *)
{
    const bool dark = QSettings().value(QStringLiteral("ui/style"), QStringLiteral("light")).toString()
                      == QStringLiteral("dark");
    QPainter painter(this);
    painter.fillRect(rect(), dark ? QColor(28, 30, 34) : QColor(236, 239, 245));

    if (!m_document || !m_document->hasImage()) {
        QFont titleFont = font();
        titleFont.setPixelSize(19);
        titleFont.setBold(true);
        painter.setFont(titleFont);
        painter.setPen(dark ? QColor(208, 214, 226) : QColor(60, 66, 78));
        painter.drawText(rect().adjusted(0, -26, 0, 0), Qt::AlignCenter,
                         tr("Arrastra una imagen aquí"));

        QFont hintFont = font();
        hintFont.setPixelSize(13);
        painter.setFont(hintFont);
        painter.setPen(dark ? QColor(146, 154, 170) : QColor(110, 118, 132));
        painter.drawText(rect().adjusted(0, 26, 0, 0), Qt::AlignCenter,
                         tr("o usa Archivo → Abrir imagen · PNG, JPG, WebP"));
        return;
    }

    const QImage &image = m_document->image();
    const QRectF target(QPointF(m_offset), QSizeF(image.width() * m_scale, image.height() * m_scale));
    painter.setRenderHint(QPainter::SmoothPixmapTransform, m_scale < 1.0);
    painter.drawImage(target, image);

        const auto &blocks = m_document->blocks();
    for (int i = 0; i < blocks.size(); ++i) {
        const QRectF widgetRect = toWidget(blocks.at(i).rect);
        const bool selected = i == m_selected;
        const QColor color = statusColor(blocks.at(i).status, selected);

        const QPolygonF widgetPolygon = blockPolygonWidget(blocks.at(i));
        const QPolygonF widgetFrame = blockFrameWidget(blocks.at(i));
        // El bloque elegido se rellena un poco: sobre dibujo con mucho detalle
        // el borde solo no basta para ver qué zona se está leyendo.
        if (selected) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(255, 196, 0, 20));
            if (widgetPolygon.size() >= 3)
                painter.drawPolygon(widgetPolygon);
            else
                painter.drawRect(widgetRect);
        }

        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(selected ? color : QColor(color.red(), color.green(), color.blue(), 190),
                            selected ? 2.0 : 1.2));
        // El bloque guarda el polígono que sigue la inclinación del texto. Si
        // se dibujara el rectángulo, un rótulo ladeado quedaría con una caja
        // torcida respecto a su contenido.
        if (widgetPolygon.size() >= 3)
            painter.drawPolygon(widgetPolygon);
        else
            painter.drawRect(widgetRect);

                // El número se adapta al zoom: más grande al alejar, más pequeño al acercar.
        // Límite superior bajo para que no tape la imagen al alejar mucho.
        const double zoomFactor = std::clamp(1.15 / std::pow(std::max(0.2, m_zoom), 0.35), 0.85, 1.25);
        const double badgeW = 22.0 * zoomFactor;
        const double badgeH = 18.0 * zoomFactor;
        QFont badgeFont = font();
        badgeFont.setPixelSize(std::max(8, static_cast<int>(std::round(12.0 * zoomFactor))));
        badgeFont.setBold(true);
        painter.setFont(badgeFont);
                const QString label = QString::number(i + 1);
        const QPointF badgeAnchor = widgetPolygon.size() >= 3 ? widgetPolygon.at(0)
                                                              : widgetRect.topLeft();
        const QRectF badge(badgeAnchor - QPointF(0, badgeH), QSizeF(badgeW, badgeH));
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        painter.drawRoundedRect(badge, 3, 3);
        painter.setPen(QColor(24, 28, 36));
        painter.drawText(badge, Qt::AlignCenter, label);

        if (selected && widgetFrame.size() >= 4) {
            // Tirador de tamaño en la esquina inferior derecha del marco girado
            // y tirador de giro separado del lado superior.
            const QPointF resizeCorner = widgetFrame.at(2);
            painter.setPen(QPen(color, 1.5));
            painter.setBrush(QColor(255, 255, 255));
            painter.drawRect(QRectF(resizeCorner - QPointF(4, 4), QSizeF(8, 8)));

            const QPointF topMiddle = (widgetFrame.at(0) + widgetFrame.at(1)) / 2.0;
            const QPointF rotateHandle = rotateHandleWidget(widgetFrame);
            painter.setPen(QPen(color, 1.5));
            painter.drawLine(topMiddle, rotateHandle);
            painter.setBrush(color);
            painter.drawEllipse(rotateHandle, 5.0, 5.0);
            painter.setPen(QColor(24, 28, 36));
            painter.drawEllipse(rotateHandle, 1.7, 1.7);
        }
    }

        if (m_drag == DragMode::Draw && !m_pendingRect.isEmpty()) {
        if (m_tool == Tool::LassoFreehand) {
            QPolygonF preview;
            preview.reserve(m_lassoPoints.size());
            for (const QPointF &point : m_lassoPoints)
                preview.append(m_offset + point * m_scale);
            if (preview.size() >= 2) {
                QPen pen(QColor(255, 196, 0), 1.4, Qt::CustomDashLine);
                pen.setDashPattern({4.0, 3.0});
                painter.setPen(pen);
                painter.setBrush(QColor(255, 196, 0, 14));
                if (preview.size() >= 3)
                    painter.drawPolygon(preview);
                else
                    painter.drawPolyline(preview);
                painter.setPen(Qt::NoPen);
                painter.setBrush(QColor(255, 120, 80));
                painter.drawEllipse(preview.first(), 3.0, 3.0);
            }
        } else {
            // Rectángulo de selección: solo borde con líneas recortadas, sin relleno.
            QPen pen(QColor(255, 196, 0), 1.5, Qt::CustomDashLine);
            pen.setDashPattern({4.0, 3.0});
            painter.setPen(pen);
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(toWidget(m_pendingRect));
        }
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
        m_lassoPoints.clear();
        if (m_tool == Tool::LassoFreehand)
            m_lassoPoints << m_dragStart;
        return;
    }

    int hit = -1;
    if (m_selected >= 0) {
        const et::TextBlock *selectedBlock = m_document->blockAt(m_selected);
        if (selectedBlock) {
            const QPolygonF widgetFrame = blockFrameWidget(*selectedBlock);
            if (nearRotateHandle(widgetFrame, position)
                || nearResizeHandle(widgetFrame, position))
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
    const QPolygonF widgetFrame = blockFrameWidget(*block);
    if (nearRotateHandle(widgetFrame, position)) {
        m_drag = DragMode::Rotate;
        m_rotateStartPointer =
            std::atan2(m_dragStart.y() - m_originalCenter.y(),
                       m_dragStart.x() - m_originalCenter.x())
            * 180.0 / M_PI;
    } else if (nearResizeHandle(widgetFrame, position)) {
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
        if (m_tool == Tool::LassoFreehand) {
            // Añade puntos solo si el ratón se movió un poco, para no guardar ruido.
            if (m_lassoPoints.isEmpty()
                || QLineF(m_lassoPoints.constLast(), current).length() >= 2.0) {
                m_lassoPoints << current;
            }
            m_pendingRect = m_lassoPoints.boundingRect();
        } else {
            QPointF end = current;
            if (m_constrainShape) {
                const double dx = current.x() - m_dragStart.x();
                const double dy = current.y() - m_dragStart.y();
                const double side = std::max(std::abs(dx), std::abs(dy));
                end = QPointF(m_dragStart.x() + (dx < 0 ? -side : side),
                              m_dragStart.y() + (dy < 0 ? -side : side));
            }
            m_pendingRect = QRectF(m_dragStart, end).normalized();
        }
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
            const QPolygonF widgetFrame = blockFrameWidget(*block);
            if (nearRotateHandle(widgetFrame, position))
                setCursor(Qt::CrossCursor);
            else if (nearResizeHandle(widgetFrame, position))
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
        QRectF rect;
        QPolygonF lasso;
        const bool wasLasso = m_tool == Tool::LassoFreehand;
        if (wasLasso) {
            rect = m_lassoPoints.boundingRect().normalized();
            lasso = simplifiedLasso(m_lassoPoints);
        } else {
            rect = m_pendingRect.normalized();
        }
        m_pendingRect = QRectF();
        m_lassoPoints.clear();
        double twiceArea = 0.0;
        for (int i = 0; i < lasso.size(); ++i) {
            const QPointF &a = lasso.at(i);
            const QPointF &b = lasso.at((i + 1) % lasso.size());
            twiceArea += a.x() * b.y() - b.x() * a.y();
        }
        const bool validLasso = lasso.size() >= 3 && std::abs(twiceArea) / 2.0 >= 16.0;
        if (wasLasso && validLasso) {
            emit polygonRegionCreated(lasso);
            setDrawMode(false);
        } else if (!wasLasso && rect.width() >= 4.0 && rect.height() >= 4.0) {
            emit regionCreated(rect);
            setDrawMode(false);
        } else if (wasLasso) {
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

void ImageView::mouseDoubleClickEvent(QMouseEvent *event)
{
    QWidget::mouseDoubleClickEvent(event);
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
