#pragma once

#include "core/Types.h"

#include <QPolygonF>
#include <QRectF>
#include <QWidget>

namespace et {
class Document;
}

/// Visor de la imagen con los bloques numerados.
///
/// Permite seleccionar, mover, redimensionar y crear regiones. Todas las
/// coordenadas que emite están en píxeles de la imagen original.
class ImageView : public QWidget
{
    Q_OBJECT
public:
    enum class Tool { Pointer, Rectangle, LassoFreehand };

    explicit ImageView(QWidget *parent = nullptr);

    void setDocument(et::Document *document);
    int selectedIndex() const { return m_selected; }
    void setSelectedIndex(int index);
    void setDrawMode(bool enabled);
    void setTool(Tool tool);
    Tool tool() const { return m_tool; }
    void setConstrainShape(bool enabled);
    bool constrainShape() const { return m_constrainShape; }
    double zoomPercent() const;

    QSize sizeHint() const override { return {720, 520}; }

signals:
    void blockSelected(int index);
    void blockGeometryChanged(int index);
    void geometryEditStarted();
    void geometryEditFinished();
    void regionCreated(const QRectF &imageRect);
    void polygonRegionCreated(const QPolygonF &imagePolygon);
    void zoomChanged(double percent);
    void toolChanged(int tool);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    enum class DragMode { None, Move, Resize, Rotate, Draw, Pan };

    void recalcPlacement();
    void clampOffset();

    QPointF toImage(const QPointF &widgetPoint) const;
    QRectF toWidget(const QRectF &imageRect) const;
    QPolygonF blockPolygonWidget(const et::TextBlock &block) const;
    QPolygonF blockFrameWidget(const et::TextBlock &block) const;
    int hitTest(const QPointF &widgetPoint) const;
    bool nearResizeHandle(const QPolygonF &widgetPolygon, const QPointF &point) const;
    bool nearRotateHandle(const QPolygonF &widgetPolygon, const QPointF &point) const;
    QPointF rotateHandleWidget(const QPolygonF &widgetPolygon) const;

    et::Document *m_document = nullptr;
    int m_selected = -1;
    bool m_drawMode = false;
    Tool m_tool = Tool::Pointer;
    bool m_constrainShape = false;
    double m_zoom = 1.0;
    double m_scale = 1.0;
    QPointF m_offset;

    DragMode m_drag = DragMode::None;
    QPointF m_dragStart;
    QPointF m_dragLast;
    QRectF m_originalRect;
    QRectF m_pendingRect;
    QPolygonF m_lassoPoints;
    QPointF m_lassoHover;
    bool m_lassoHoverActive = false;
    QPointF m_originalCenter;
    double m_originalWidth = 0.0;
    double m_originalHeight = 0.0;
    double m_originalAngle = 0.0;
    double m_rotateStartPointer = 0.0;
};
