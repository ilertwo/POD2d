#ifndef PIXELCANVAS_H
#define PIXELCANVAS_H

#include <QWidget>
#include <QImage>
#include <QRect>
#include <QPoint>
#include <QPointF>
#include <QPainterPath>
#include <QtMath>
#include "projectmodel.h"

// Enum
enum class DrawTool { Pen, Line, Rectangle, Circle, Fill, BrokenLine, Text, Select, Pan, Brush, Dithering, Eraser, Pipette, LassoSelect, ShapeSelect, Lighten};

enum class HandleType { None, TopLeft, TopRight, BottomLeft, BottomRight, Move };

class PixelCanvas : public QWidget {
    Q_OBJECT

public:
    explicit PixelCanvas(QWidget *parent = nullptr);

    // Interacting with the model
    void setModel(ProjectModel *model);

    // Tool settings
    void setTool(DrawTool tool);
    void setBrushSize(int size);
    void setZoom(double scale);
    double getZoom() const { return scaleFactor; }
    void setCanvasSize(int width, int height);
    int getBrushSize() const;
    QRect getRotationHandleRect() const;
    void setEraserOnRightClick(bool rightEraser);
    void setPipetteOnRightClick(bool rightPipette);
    bool isDrawingActive() const { return isDrawing; }
    DrawTool getCurrentTool() const;
    void liftSelectionToFloating();
    bool hasActiveSelection() const;
    void clearSelectionContent();
    void cancelFloatingSelection();
    void resetLastPoint();
    bool hasFloatingImage() const;

    // Methods for setting colors
    void setPrimaryColor(const QColor &color);
    void setSecondaryColor(const QColor &color);
    QColor getPrimaryColor() const;
    QColor getSecondaryColor() const;
    void setShowGrid(bool show);
    void setGridColor(const QColor &color);
    void setBackgroundStyle(const QString &style);
    void setMonoDisplayColor(const QColor &color);
    QColor getMonoDisplayColor() const;

    // Public actions (invoked from MainWindow, for example, via menus or hotkeys)
    void rotateFloatingImage();
    void commitFloatingImage();
    void copyLayer();
    void cutLayer();
    void pasteToLayer();
    void fitToScreen();
    void resetToolState();
    void setVerticalMirror(bool enabled);
    void toggleCenterView();

    HandleType getHandleAtScreen(const QPoint &screenPos) const;
    bool isRotationHandleAtScreen(const QPoint &screenPos) const;

signals:
    void colorPicked(const QColor &color, bool isPrimary);
    void cursorPositionChanged(int x, int y);
    void zoomChanged(double scale);
    void floatingStateChanged(bool floating);

protected:
    // Qt Events
    void resizeEvent(QResizeEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;

private:
    // Internal helpers (hidden from other classes)
    HandleType getHandleAt(const QPoint& pos);
    void clampOffset();
    double minimumScale() const;

    // State data
    ProjectModel *m_model = nullptr;
    DrawTool currentTool = DrawTool::Pen;

    QColor primaryColor = Qt::white;
    QColor secondaryColor = Qt::black;
    QColor m_monoColor = Qt::white;
    int canvasWidth = 128;
    int canvasHeight = 64;
    int brushSize = 1;
    double scaleFactor = 5.0;
    QPointF offset;
    QPoint currentMousePos;
    bool isMouseOnCanvas = false;
    bool isRotating = false;

    bool m_eraserOnRightClick = false;
    bool m_pipetteOnRightClick = false;
    bool m_showGrid = true;
    QColor m_gridColor = QColor(50, 50, 50);
    QString m_bgStyle = "Checkerboard";

    QPointF savedOffset;
    double savedScaleFactor = 1.0;
    bool isViewCentered = false;

    // Drawing supplies
    QPoint startPoint;
    QPoint lastPoint;
    bool isDrawing = false;
    QImage tempState;
    QPainterPath selectionPath;
    QPainterPath dragStartPath;
    bool m_verticalMirror = false;
    QPoint getMirroredPoint(const QPoint &pt) const;
    QPointF m_smoothMidPoint;

    // Variables for highlighting
    QRect selectionRect;
    bool hasSelection = false;
    bool isFloating = false;
    QImage floatingImage;
    QImage originalFloatingImage;
    HandleType activeHandle = HandleType::None;
    QPoint dragStartMousePos;
    QRect dragStartRect;
    QPoint lastPanPoint;

    QImage m_preLiftLayerState;
    bool m_liftedFromCurrentLayer = false;
    DrawTool m_returnSelectionTool = DrawTool::Select;
    bool m_hasReturnSelectionTool = false;

    int m_curveStage = 0;
    QPoint m_curveP0;
    QPoint m_curveP1;
    QPoint m_curveP2;
    QPoint m_curveP3;
    QColor m_activeDrawColor;

    bool m_isPreviewingShape = false;
    QPoint m_previewEndPoint;

    void drawBezierCurve(QImage &target, QPoint p0, QPoint p1, QPoint p2, QPoint p3, const QColor &color, int size);
    void commitCurve();
};

#endif // PIXELCANVAS_H
