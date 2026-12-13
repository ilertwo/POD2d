#include "pixelcanvas.h"
#include "painttools.h"
#include "textdialog.h"

#include <QMouseEvent>
#include <QFocusEvent>
#include <QElapsedTimer>
#include <QInputDialog>
#include <QLineEdit>

constexpr int OVERSHOOT_MARGIN = 10;

PixelCanvas::PixelCanvas(QWidget *parent) : QWidget(parent) {
    scaleFactor = 5.0;
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
}

void PixelCanvas::setModel(ProjectModel *model) {
    m_model = model;
}

void PixelCanvas::mouseMoveEvent(QMouseEvent *event) {
    const QPoint prevMousePos = currentMousePos;
    currentMousePos = event->pos();
    isMouseOnCanvas = true;

    int x = (event->pos().x() - offset.x()) / scaleFactor;
    int y = (event->pos().y() - offset.y()) / scaleFactor;
    QPoint currentPoint(x, y);
    emit cursorPositionChanged(x, y);

    const QPoint prevPoint = lastPoint;

    if (!isDrawing) {
        if (currentTool == DrawTool::Brush ||
            currentTool == DrawTool::Eraser ||
            currentTool == DrawTool::Lighten) {
            const int cursorRad = qCeil((brushSize * scaleFactor) / 2.0) + 4;
            QRect cursorDirty = QRect(prevMousePos, currentMousePos)
                                    .normalized()
                                    .adjusted(-cursorRad, -cursorRad, cursorRad, cursorRad);
            update(cursorDirty);
        }
        return;
    }

    if (currentTool == DrawTool::Pan) {
        offset += (event->pos() - lastPanPoint);
        clampOffset();
        lastPanPoint = event->pos();
        update();
        return;
    }

    if (isRotating) {
        QPoint center = selectionRect.center();
        double radians = qAtan2(currentPoint.y() - center.y(), currentPoint.x() - center.x());
        double degrees = qRadiansToDegrees(radians) + 90.0;
        QTransform transform;
        transform.rotate(degrees);
        floatingImage = originalFloatingImage.transformed(transform, Qt::FastTransformation);

        selectionRect.setWidth(floatingImage.width());
        selectionRect.setHeight(floatingImage.height());
        selectionRect.moveCenter(center);

        update();
        return;
    }

    if (currentTool == DrawTool::Select && activeHandle != HandleType::None) {
        QPoint currentPos(x, y);

        if (activeHandle == HandleType::Move) {
            QPoint offsetMove = currentPos - dragStartMousePos;
            selectionRect = dragStartRect.translated(offsetMove);

            if (!dragStartPath.isEmpty()) {
                QTransform t;
                t.translate(offsetMove.x(), offsetMove.y());
                selectionPath = t.map(dragStartPath);
            }
        } else {
            QRect newRect = dragStartRect;
            int dx = currentPos.x() - dragStartMousePos.x();
            int dy = currentPos.y() - dragStartMousePos.y();

            switch (activeHandle) {
            case HandleType::TopLeft:     newRect.setTopLeft(newRect.topLeft() + QPoint(dx, dy)); break;
            case HandleType::TopRight:    newRect.setTopRight(newRect.topRight() + QPoint(dx, dy)); break;
            case HandleType::BottomLeft:  newRect.setBottomLeft(newRect.bottomLeft() + QPoint(dx, dy)); break;
            case HandleType::BottomRight: newRect.setBottomRight(newRect.bottomRight() + QPoint(dx, dy)); break;
            default: break;
            }

            bool flipH = newRect.width() < 0;
            bool flipV = newRect.height() < 0;
            selectionRect = newRect.normalized();

            if (!dragStartPath.isEmpty() && dragStartRect.width() != 0 && dragStartRect.height() != 0) {
                QTransform t;
                t.translate(selectionRect.x(), selectionRect.y());
                t.scale(selectionRect.width() / (double)dragStartRect.width(),
                        selectionRect.height() / (double)dragStartRect.height());
                t.translate(-dragStartRect.x(), -dragStartRect.y());
                selectionPath = t.map(dragStartPath);
            }

            if (isFloating) {
                int newW = qMax(1, selectionRect.width());
                int newH = qMax(1, selectionRect.height());
                QImage scaled = originalFloatingImage.scaled(newW, newH, Qt::IgnoreAspectRatio, Qt::FastTransformation);
                floatingImage = (flipH || flipV) ? scaled.mirrored(flipH, flipV) : scaled;
            }
        }
        update();
        return;
    }

    if (currentTool == DrawTool::Pipette && (event->buttons() & (Qt::LeftButton | Qt::RightButton))) {
        if (m_model && x >= 0 && x < canvasWidth && y >= 0 && y < canvasHeight) {
            QColor picked = m_model->getActiveLayerImage().pixelColor(x, y);

            if (!m_model->getIsRGB() && picked == Qt::white) {
                picked = m_monoColor;
            }
            if (event->buttons() & Qt::LeftButton) {
                primaryColor = picked;
                emit colorPicked(picked, true);
            } else {
                secondaryColor = picked;
                emit colorPicked(picked, false);
            }
        }
        return;
    }

    if (m_pipetteOnRightClick && (event->buttons() & Qt::RightButton)) {
        if (m_model && x >= 0 && x < canvasWidth && y >= 0 && y < canvasHeight) {
            QColor picked = m_model->getActiveLayerImage().pixelColor(x, y);
            if (!m_model->getIsRGB() && picked == Qt::white) {
                picked = m_monoColor;
            }
            primaryColor = picked;
            emit colorPicked(picked, true);
        }
        return;
    }

    if (isDrawing && currentTool == DrawTool::LassoSelect) {
        selectionPath.lineTo(currentPoint);
        update();
        return;
    }

    if (isDrawing && currentTool == DrawTool::ShapeSelect) {
        selectionPath = QPainterPath();

        int left = qMin(startPoint.x(), currentPoint.x());
        int right = qMax(startPoint.x(), currentPoint.x());
        int top = qMin(startPoint.y(), currentPoint.y());
        int bottom = qMax(startPoint.y(), currentPoint.y());

        QRect rect(left, top, right - left + 1, bottom - top + 1);
        selectionPath.addEllipse(rect);

        update();
        return;
    }

    if (!m_model) return;

    x = qBound(-OVERSHOOT_MARGIN, x, canvasWidth + OVERSHOOT_MARGIN);
    y = qBound(-OVERSHOOT_MARGIN, y, canvasHeight + OVERSHOOT_MARGIN);

    currentPoint = QPoint(x, y);

    QColor drawColor;

    if (currentTool == DrawTool::Eraser) {
        drawColor = Qt::transparent;
    } else {
        if (event->buttons() & Qt::LeftButton) {
            drawColor = primaryColor;
        } else if (event->buttons() & Qt::RightButton) {
            if (m_eraserOnRightClick) {
                drawColor = Qt::transparent;
            } else {
                drawColor = secondaryColor;
            }
        } else {
            return;
        }
    }

    QImage &layerImg = m_model->getActiveLayerImage();

    if (!m_model->getIsRGB()) {
        if (drawColor == m_monoColor) {
            drawColor = Qt::white;
        } else if (drawColor == Qt::black) {
            drawColor = Qt::transparent;
        }
    }

    if (event->modifiers() & Qt::ShiftModifier) {
        int dx = currentPoint.x() - startPoint.x();
        int dy = currentPoint.y() - startPoint.y();

        if (currentTool == DrawTool::Rectangle || currentTool == DrawTool::Circle) {
            int size = qMax(qAbs(dx), qAbs(dy));
            currentPoint.setX(startPoint.x() + (dx >= 0 ? size : -size));
            currentPoint.setY(startPoint.y() + (dy >= 0 ? size : -size));
        }
        else if (currentTool == DrawTool::Line) {
            if (qAbs(dx) > qAbs(dy) * 2) {
                currentPoint.setY(startPoint.y());
            } else if (qAbs(dy) > qAbs(dx) * 2) {
                currentPoint.setX(startPoint.x());
            } else {
                int size = qMin(qAbs(dx), qAbs(dy));
                currentPoint.setX(startPoint.x() + (dx >= 0 ? size : -size));
                currentPoint.setY(startPoint.y() + (dy >= 0 ? size : -size));
            }
        }
    }

    const bool isLargeCanvas = (qint64(canvasWidth) * canvasHeight > 65536);
    QRect strokeBounds(prevPoint, currentPoint);

    auto drawBresenhamSegment = [&](QPoint p0, QPoint p1, auto &&stampFunc) {
        int x0 = p0.x();
        int y0 = p0.y();
        int x1 = p1.x();
        int y1 = p1.y();

        int dx = std::abs(x1 - x0);
        int dy = std::abs(y1 - y0);
        int sx = (x0 < x1) ? 1 : -1;
        int sy = (y0 < y1) ? 1 : -1;
        int err = dx - dy;

        const int step = isLargeCanvas ? qMax(1, brushSize / 4) : 1;
        int counter = 0;

        while (true) {
            if (counter == 0 || (x0 == x1 && y0 == y1)) {
                stampFunc(x0, y0);
            }
            counter = (counter + 1) % step;

            if (x0 == x1 && y0 == y1) break;
            int e2 = 2 * err;
            if (e2 > -dy) { err -= dy; x0 += sx; }
            if (e2 < dx) { err += dx; y0 += sy; }
        }
    };

    auto applySmoothStroke = [&](auto &&stampFunc) {
        if (isLargeCanvas) {
            const QPointF p0 = m_smoothMidPoint;
            const QPointF p1 = lastPoint;
            const QPointF p2 = (QPointF(lastPoint) + QPointF(currentPoint)) * 0.5;

            strokeBounds = strokeBounds.united(QRect(p0.toPoint(), p2.toPoint()).normalized());

            constexpr int segments = 8;
            QPoint prevSeg = p0.toPoint();
            for (int i = 1; i <= segments; ++i) {
                const double t = double(i) / segments;
                const double invT = 1.0 - t;
                const QPointF pt = (invT * invT * p0) + (2.0 * invT * t * p1) + (t * t * p2);
                const QPoint curSeg = pt.toPoint();
                drawBresenhamSegment(prevSeg, curSeg, stampFunc);
                prevSeg = curSeg;
            }
            m_smoothMidPoint = p2;
        } else {
            drawBresenhamSegment(lastPoint, currentPoint, stampFunc);
        }
    };

    switch (currentTool) {
    case DrawTool::Pen:
        break;

    case DrawTool::Eraser:
    case DrawTool::Brush: {
        if (lastPoint == currentPoint) break;

        applySmoothStroke([&](int px, int py) {
            PaintTools::drawBrush(layerImg, px, py, brushSize, drawColor);
            if (m_verticalMirror) {
                PaintTools::drawBrush(layerImg, canvasWidth - 1 - px, py, brushSize, drawColor);
            }
        });

        lastPoint = currentPoint;
        break;
    }

    case DrawTool::Lighten: {
        if (lastPoint == currentPoint) break;

        const bool isRightClick = (event->buttons() & Qt::RightButton);
        applySmoothStroke([&](int px, int py) {
            PaintTools::lightenBrush(layerImg, px, py, brushSize, isRightClick);
            if (m_verticalMirror) {
                PaintTools::lightenBrush(layerImg, canvasWidth - 1 - px, py, brushSize, isRightClick);
            }
        });

        lastPoint = currentPoint;
        break;
    }

    case DrawTool::BrokenLine:
        if (m_curveStage == 1) {
            m_curveP3 = currentPoint;
            m_curveP1 = m_curveP0;
            m_curveP2 = m_curveP3;
        } else if (m_curveStage == 2) {
            m_curveP1 = currentPoint;
            m_curveP2 = currentPoint;
        } else if (m_curveStage == 3) {
            m_curveP2 = currentPoint;
        }
        break;

    case DrawTool::Line:
    case DrawTool::Rectangle:
    case DrawTool::Circle:
        m_previewEndPoint = currentPoint;
        break;

    default:
        break;
    }

    if (currentTool == DrawTool::Brush || currentTool == DrawTool::Eraser || currentTool == DrawTool::Lighten) {
        const int margin = brushSize + 2;
        QRect dirtyCanvas = strokeBounds.normalized().adjusted(-margin, -margin, margin, margin);

        if (m_verticalMirror) {
            QRect mirrorCanvas(canvasWidth - 1 - dirtyCanvas.right(), dirtyCanvas.top(), dirtyCanvas.width(), dirtyCanvas.height());
            dirtyCanvas = dirtyCanvas.united(mirrorCanvas);
        }

        QRect dirtyScreen(
            qFloor(dirtyCanvas.left() * scaleFactor + offset.x()) - 4,
            qFloor(dirtyCanvas.top()  * scaleFactor + offset.y()) - 4,
            qCeil(dirtyCanvas.width() * scaleFactor) + 8,
            qCeil(dirtyCanvas.height() * scaleFactor) + 8
            );

        const int cursorRad = qCeil((brushSize * scaleFactor) / 2.0) + 4;
        QRect cursorDirty = QRect(prevMousePos, currentMousePos).normalized().adjusted(-cursorRad, -cursorRad, cursorRad, cursorRad);

        update(dirtyScreen.united(cursorDirty));
    } else {
        update();
    }

    if (!m_isPreviewingShape) {
        m_model->notifyImageChanged();
    }
}

void PixelCanvas::mousePressEvent(QMouseEvent *event) {
    if (currentTool == DrawTool::Pan) {
        lastPanPoint = event->pos();
        isDrawing = true;
        setCursor(Qt::ClosedHandCursor);
        return;
    }

    int x = (event->pos().x() - offset.x()) / scaleFactor;
    int y = (event->pos().y() - offset.y()) / scaleFactor;
    QPoint currentPos(x, y);

    if (currentTool == DrawTool::Pipette) {
        if (m_model && x >= 0 && x < canvasWidth && y >= 0 && y < canvasHeight) {
            QColor picked = m_model->getActiveLayerImage().pixelColor(x, y);
            if (!m_model->getIsRGB() && picked == Qt::white) {
                picked = m_monoColor;
            }
            if (event->buttons() & Qt::LeftButton) {
                primaryColor = picked;
                emit colorPicked(picked, true);
            } else if (event->buttons() & Qt::RightButton) {
                secondaryColor = picked;
                emit colorPicked(picked, false);
            }
        }
        return;
    }

    if (m_pipetteOnRightClick && (event->buttons() & Qt::RightButton)) {
        if (m_model && x >= 0 && x < canvasWidth && y >= 0 && y < canvasHeight) {
            QColor picked = m_model->getActiveLayerImage().pixelColor(x, y);
            if (!m_model->getIsRGB() && picked == Qt::white) {
                picked = m_monoColor;
            }
            primaryColor = picked;
            emit colorPicked(picked, true);
        }
        isDrawing = true;
        return;
    }

    if (currentTool == DrawTool::Select) {
        if (isRotationHandleAtScreen(event->pos())) {
            isRotating = true;
            isDrawing = true;
            if (originalFloatingImage.isNull()) {
                originalFloatingImage = floatingImage;
            }
            return;
        }

        activeHandle = getHandleAtScreen(event->pos());
        if (activeHandle != HandleType::None) {
            if (!isFloating) {
                liftSelectionToFloating();
            }
            dragStartMousePos = currentPos;
            dragStartRect = selectionRect;
            dragStartPath = selectionPath;
            isDrawing = true;
        } else {
            if (isFloating) {
                commitFloatingImage();
                hasSelection = false;
                selectionRect = QRect();
                selectionPath = QPainterPath();
                isDrawing = false;
                update();
                return;
            }
            hasSelection = true;
            isFloating = false;
            selectionRect = QRect(currentPos, QSize(1, 1));
            selectionPath = QPainterPath();
            dragStartMousePos = currentPos;
            dragStartRect = selectionRect;
            activeHandle = HandleType::BottomRight;
            isDrawing = true;
            update();
        }
        return;
    }

    if (currentTool == DrawTool::LassoSelect || currentTool == DrawTool::ShapeSelect) {
        if (isFloating) commitFloatingImage();
        hasSelection = false;
        selectionPath = QPainterPath();

        if (currentTool == DrawTool::LassoSelect) {
            selectionPath.moveTo(currentPos);
        }
        startPoint = currentPos;
        isDrawing = true;
        return;
    }

    if (!m_model) return;

    if (currentTool != DrawTool::BrokenLine || m_curveStage == 0) {
        tempState = m_model->getActiveLayerImage().copy();
    }
    startPoint = currentPos;
    isDrawing = true;

    QImage &layerImg = m_model->getActiveLayerImage();
    QColor replacementColor;

    if (currentTool == DrawTool::Eraser) {
        replacementColor = Qt::transparent;
    } else {
        if (event->buttons() & Qt::LeftButton) {
            replacementColor = primaryColor;
        } else if (event->buttons() & Qt::RightButton) {
            if (m_eraserOnRightClick) {
                replacementColor = Qt::transparent;
            } else {
                replacementColor = secondaryColor;
            }
        } else {
            return;
        }
    }

    if (!m_model->getIsRGB()) {
        if (replacementColor == m_monoColor) {
            replacementColor = Qt::white;
        } else if (replacementColor == Qt::black) {
            replacementColor = Qt::transparent;
        }
    }

    if (currentTool == DrawTool::Fill || currentTool == DrawTool::Dithering) {
        if (x >= 0 && x < layerImg.width() && y >= 0 && y < layerImg.height()) {
            QColor targetColor = layerImg.pixelColor(x, y);

            if (targetColor != replacementColor) {
                if (currentTool == DrawTool::Fill) {
                    PaintTools::floodFill(layerImg, x, y, targetColor, replacementColor);
                } else {
                    PaintTools::floodFillDithering(layerImg, x, y, targetColor, replacementColor, brushSize);
                }

                if (m_verticalMirror) {
                    int mx = canvasWidth - 1 - x;
                    if (mx >= 0 && mx < layerImg.width() && y >= 0 && y < layerImg.height()) {
                        QColor mirrorTarget = layerImg.pixelColor(mx, y);
                        if (mirrorTarget != replacementColor) {
                            if (currentTool == DrawTool::Fill) PaintTools::floodFill(layerImg, mx, y, mirrorTarget, replacementColor);
                            else PaintTools::floodFillDithering(layerImg, mx, y, mirrorTarget, replacementColor, brushSize);
                        }
                    }
                }
                m_model->saveHistoryStep(tempState);
                m_model->notifyImageChanged();
                update();
            }
        }
        return;
    }

    if (currentTool == DrawTool::BrokenLine) {
        m_activeDrawColor = replacementColor;

        if (m_curveStage == 0) {
            tempState = m_model->getActiveLayerImage().copy();
            m_curveP0 = currentPos;
            m_curveP1 = currentPos;
            m_curveP2 = currentPos;
            m_curveP3 = currentPos;
            m_curveStage = 1;
            m_isPreviewingShape = true;
            isDrawing = true;
        } else if (m_curveStage == 2) {
            m_curveP1 = currentPos;
            m_curveP2 = currentPos;
            isDrawing = true;
        } else if (m_curveStage == 3) {
            m_curveP2 = currentPos;
            isDrawing = true;
        }
        update();
        return;
    }

    if (currentTool == DrawTool::Text) {
        TextDialog dialog(this);
        if (dialog.exec() == QDialog::Accepted) {
            QString text = dialog.getText();
            if (!text.isEmpty()) {
                QPainter p(&layerImg);
                p.setRenderHint(QPainter::TextAntialiasing, false);
                p.setRenderHint(QPainter::Antialiasing, false);

                QFont pixelFont = dialog.getFont();
                p.setPen(replacementColor);
                p.setFont(pixelFont);

                QFontMetrics fm(pixelFont);
                p.drawText(x, y + fm.ascent(), text);

                m_model->saveHistoryStep(tempState);
                m_model->notifyImageChanged();
                update();
            }
        }
        isDrawing = false;
        return;
    }

    if (currentTool == DrawTool::Brush || currentTool == DrawTool::Eraser) {
        lastPoint = currentPos;
        m_smoothMidPoint = currentPos;

        PaintTools::drawBrush(layerImg, currentPos.x(), currentPos.y(), brushSize, replacementColor);
        if (m_verticalMirror) {
            PaintTools::drawBrush(layerImg, canvasWidth - 1 - currentPos.x(), currentPos.y(), brushSize, replacementColor);
        }

        m_model->notifyImageChanged();
        update();
        return;
    }

    if (currentTool == DrawTool::Lighten) {
        lastPoint = currentPos;
        m_smoothMidPoint = currentPos;
        bool isRightClick = (event->buttons() & Qt::RightButton);

        PaintTools::lightenBrush(layerImg, currentPos.x(), currentPos.y(), brushSize, isRightClick);
        if (m_verticalMirror) {
            PaintTools::lightenBrush(layerImg, canvasWidth - 1 - currentPos.x(), currentPos.y(), brushSize, isRightClick);
        }

        m_model->notifyImageChanged();
        update();
        return;
    }

    lastPoint = currentPos;

    if (currentTool == DrawTool::Line || currentTool == DrawTool::Rectangle || currentTool == DrawTool::Circle) {
        m_activeDrawColor = replacementColor;
        m_previewEndPoint = currentPos;
        m_isPreviewingShape = true;
        lastPoint = currentPos;
        update();
        return;
    }
}

void PixelCanvas::mouseReleaseEvent(QMouseEvent *event) {
    if (isRotating) {
        isRotating = false;
        return;
    }

    if (!isDrawing) return;

    if (currentTool == DrawTool::Pan) {
        setCursor(Qt::OpenHandCursor);
        isDrawing = false;
        return;
    }

    if (m_pipetteOnRightClick && (event->button() == Qt::RightButton)) {
        isDrawing = false;
        return;
    }

    if (currentTool == DrawTool::Select) {
        activeHandle = HandleType::None;
        isDrawing = false;

        selectionRect = selectionRect.normalized();
        if (selectionRect.width() <= 1 && selectionRect.height() <= 1 &&
            QPoint((event->pos().x() - offset.x()) / scaleFactor,
                   (event->pos().y() - offset.y()) / scaleFactor) == dragStartMousePos) {
            hasSelection = false;
            selectionRect = QRect();
        } else if (!isFloating) {
            liftSelectionToFloating();
        }
        update();
        return;
    }

    if (currentTool == DrawTool::LassoSelect || currentTool == DrawTool::ShapeSelect) {
        if (currentTool == DrawTool::LassoSelect) {
            selectionPath.closeSubpath();
        }

        selectionRect = selectionPath.boundingRect().toRect();

        if (selectionRect.width() == 0) selectionRect.setWidth(1);
        if (selectionRect.height() == 0) selectionRect.setHeight(1);

        hasSelection = !selectionRect.isEmpty();
        isDrawing = false;

        if (hasSelection) {
            m_returnSelectionTool = currentTool;
            m_hasReturnSelectionTool = true;
            setTool(DrawTool::Select);
            liftSelectionToFloating();
        }
        update();
        return;
    }

    if (currentTool == DrawTool::BrokenLine) {
        isDrawing = false;
        if (m_curveStage == 1) {
            m_curveStage = 2;
            update();
        } else if (m_curveStage == 2) {
            m_curveStage = 3;
            update();
        } else if (m_curveStage == 3) {
            commitCurve();
        }
        return;
    }

    if (m_model) {
        if (m_isPreviewingShape) {
            QImage &layerImg = m_model->getActiveLayerImage();
            if (currentTool == DrawTool::Line) {
                PaintTools::drawLine(layerImg, startPoint, m_previewEndPoint, m_activeDrawColor, brushSize);
                if (m_verticalMirror) {
                    PaintTools::drawLine(layerImg, getMirroredPoint(startPoint), getMirroredPoint(m_previewEndPoint), m_activeDrawColor, brushSize);
                }
            } else if (currentTool == DrawTool::Rectangle) {
                PaintTools::drawRect(layerImg, startPoint, m_previewEndPoint, m_activeDrawColor, brushSize);
                if (m_verticalMirror) {
                    PaintTools::drawRect(layerImg, getMirroredPoint(startPoint), getMirroredPoint(m_previewEndPoint), m_activeDrawColor, brushSize);
                }
            } else if (currentTool == DrawTool::Circle) {
                PaintTools::drawCircle(layerImg, startPoint, m_previewEndPoint, m_activeDrawColor, brushSize);
                if (m_verticalMirror) {
                    PaintTools::drawCircle(layerImg, getMirroredPoint(startPoint), getMirroredPoint(m_previewEndPoint), m_activeDrawColor, brushSize);
                }
            }
            m_isPreviewingShape = false;
        }

        if ((currentTool == DrawTool::Brush || currentTool == DrawTool::Eraser || currentTool == DrawTool::Lighten) &&
            (qint64(canvasWidth) * canvasHeight > 65536)) {
            QImage &layerImg = m_model->getActiveLayerImage();
            QPoint p0 = m_smoothMidPoint.toPoint();
            QPoint p1 = lastPoint;

            int dx = std::abs(p1.x() - p0.x());
            int dy = std::abs(p1.y() - p0.y());
            int sx = (p0.x() < p1.x()) ? 1 : -1;
            int sy = (p0.y() < p1.y()) ? 1 : -1;
            int err = dx - dy;

            const int step = qMax(1, brushSize / 4);
            int counter = 0;

            QColor drawColor = (currentTool == DrawTool::Eraser) ? Qt::transparent
                                                                 : ((event->button() == Qt::RightButton && !m_eraserOnRightClick) ? secondaryColor : primaryColor);
            if (!m_model->getIsRGB()) {
                if (drawColor == m_monoColor) drawColor = Qt::white;
                else if (drawColor == Qt::black) drawColor = Qt::transparent;
            }
            const bool isRightClick = (event->button() == Qt::RightButton);

            while (true) {
                if (counter == 0 || p0 == p1) {
                    if (currentTool == DrawTool::Lighten) {
                        PaintTools::lightenBrush(layerImg, p0.x(), p0.y(), brushSize, isRightClick);
                        if (m_verticalMirror) PaintTools::lightenBrush(layerImg, canvasWidth - 1 - p0.x(), p0.y(), brushSize, isRightClick);
                    } else {
                        PaintTools::drawBrush(layerImg, p0.x(), p0.y(), brushSize, drawColor);
                        if (m_verticalMirror) PaintTools::drawBrush(layerImg, canvasWidth - 1 - p0.x(), p0.y(), brushSize, drawColor);
                    }
                }
                counter = (counter + 1) % step;
                if (p0 == p1) break;
                int e2 = 2 * err;
                if (e2 > -dy) { err -= dy; p0.rx() += sx; }
                if (e2 < dx)  { err += dx; p0.ry() += sy; }
            }
        }

        switch (currentTool) {
        case DrawTool::Pen:
        case DrawTool::Eraser:
        case DrawTool::Brush:
        case DrawTool::Lighten:
        case DrawTool::Line:
        case DrawTool::Rectangle:
        case DrawTool::Circle:
            m_model->saveHistoryStep(tempState);
            break;

        default:
            break;
        }
    }

    isDrawing = false;
    update();
    if (m_model) {
        m_model->notifyImageChanged();
    }
}

void PixelCanvas::resizeEvent(QResizeEvent *event) {
    QWidget::resizeEvent(event);

    QSize oldSize = event->oldSize();
    QSize newSize = event->size();

    if (!oldSize.isValid()) {
        fitToScreen();
        return;
    }

    int deltaW = newSize.width() - oldSize.width();
    int deltaH = newSize.height() - oldSize.height();

    offset.setX(offset.x() + deltaW / 2.0);
    offset.setY(offset.y() + deltaH / 2.0);

    clampOffset();

    if (isViewCentered) {
        fitToScreen();
    }
}

void PixelCanvas::paintEvent(QPaintEvent *event) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, false);

    painter.save();
    painter.translate(offset);
    painter.scale(scaleFactor, scaleFactor);

    const QRect dirty = event->rect();
    const QRectF dirtyCanvas((dirty.left() - offset.x()) / scaleFactor,
                             (dirty.top()  - offset.y()) / scaleFactor,
                             dirty.width()  / scaleFactor,
                             dirty.height() / scaleFactor);
    const QRect visible = dirtyCanvas.toAlignedRect()
                              .adjusted(-1, -1, 1, 1)
                              .intersected(QRect(0, 0, canvasWidth, canvasHeight));

    if (!visible.isEmpty()) {
        if (m_bgStyle == "Solid Black") {
            painter.fillRect(visible, Qt::black);
        } else if (m_bgStyle == "Solid White") {
            painter.fillRect(visible, Qt::white);
        } else {
            if (scaleFactor >= 2.0) {
                static const QBrush canvasCheckerBrush = []() {
                    constexpr int cell = 4;
                    QPixmap tile(cell * 2, cell * 2);
                    tile.fill(QColor(100, 100, 100));
                    QPainter q(&tile);
                    q.fillRect(0,    0,    cell, cell, QColor(150, 150, 150));
                    q.fillRect(cell, cell, cell, cell, QColor(150, 150, 150));
                    return QBrush(tile);
                }();
                painter.fillRect(visible, canvasCheckerBrush);
            } else {
                static const QBrush screenCheckerBrush = []() {
                    constexpr int cell = 8;
                    QPixmap tile(cell * 2, cell * 2);
                    tile.fill(QColor(100, 100, 100));
                    QPainter q(&tile);
                    q.fillRect(0,    0,    cell, cell, QColor(150, 150, 150));
                    q.fillRect(cell, cell, cell, cell, QColor(150, 150, 150));
                    return QBrush(tile);
                }();

                const QRectF screenVisible(
                    visible.left()   * scaleFactor + offset.x(),
                    visible.top()    * scaleFactor + offset.y(),
                    visible.width()  * scaleFactor,
                    visible.height() * scaleFactor
                    );

                painter.save();
                painter.resetTransform();
                painter.setBrushOrigin(QPointF(offset.x(), offset.y()));
                painter.fillRect(screenVisible, screenCheckerBrush);
                painter.restore();
            }
        }

        if (m_model) {
            const QList<QImage> &currentLayers = m_model->getCurrentLayers();
            const int activeIdx = m_model->getCurrentLayerIndex();
            const bool recolorMono = !m_model->getIsRGB() && m_monoColor != Qt::white;

            for (int i = 0; i < currentLayers.size(); ++i) {
                if (i < activeIdx) {
                    const int distance = activeIdx - i;
                    painter.setOpacity(qMax(0.1, 1.0 - (distance * 0.3)));
                } else if (i == activeIdx) {
                    painter.setOpacity(1.0);
                } else {
                    continue;
                }

                const QImage &src = currentLayers[i];
                const QRect srcRect = visible.intersected(src.rect());
                if (srcRect.isEmpty()) continue;

                if (recolorMono) {
                    const QRgb whiteRgb  = qRgba(255, 255, 255, 255);
                    const QRgb targetRgb = m_monoColor.rgba();
                    const bool zoomedOut = scaleFactor < 1.0;

                    QImage part;
                    if (zoomedOut) {
                        const QSize dst(qMax(1, qRound(srcRect.width()  * scaleFactor)),
                                        qMax(1, qRound(srcRect.height() * scaleFactor)));
                        part = QImage(dst, QImage::Format_ARGB32);
                        part.fill(Qt::transparent);
                        QPainter sp(&part);
                        sp.drawImage(QRect(QPoint(0, 0), dst), src, srcRect);
                        sp.end();
                    } else {
                        part = src.copy(srcRect).convertToFormat(QImage::Format_ARGB32);
                    }

                    for (int y = 0; y < part.height(); ++y) {
                        QRgb *line = reinterpret_cast<QRgb*>(part.scanLine(y));
                        for (int x = 0; x < part.width(); ++x) {
                            if (line[x] == whiteRgb) line[x] = targetRgb;
                        }
                    }

                    if (zoomedOut) painter.drawImage(QRect(srcRect.topLeft(), srcRect.size()), part);
                    else           painter.drawImage(srcRect.topLeft(), part);
                } else {
                    painter.drawImage(srcRect.topLeft(), src, srcRect);
                }
            }
        }
    }

    if (m_isPreviewingShape && !visible.isEmpty()) {
        QColor previewColor = m_activeDrawColor;
        if (m_model && !m_model->getIsRGB() && previewColor == Qt::white) {
            previewColor = m_monoColor;
        }

        painter.save();
        painter.setClipRect(0, 0, canvasWidth, canvasHeight);

        QPen previewPen(previewColor, brushSize, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        painter.setPen(previewPen);
        painter.setBrush(Qt::NoBrush);

        auto drawShapePreview = [&](bool mirrored) {
            auto mapPt = [&](const QPoint &pt) -> QPointF {
                const QPoint p = mirrored ? getMirroredPoint(pt) : pt;
                return QPointF(p.x() + 0.5, p.y() + 0.5);
            };

            if (currentTool == DrawTool::BrokenLine && m_curveStage > 0) {
                QPainterPath path;
                path.moveTo(mapPt(m_curveP0));
                path.cubicTo(mapPt(m_curveP1), mapPt(m_curveP2), mapPt(m_curveP3));
                painter.drawPath(path);
            } else if (currentTool == DrawTool::Line) {
                painter.drawLine(mapPt(startPoint), mapPt(m_previewEndPoint));
            } else if (currentTool == DrawTool::Rectangle) {
                QRectF r(mapPt(startPoint), mapPt(m_previewEndPoint));
                painter.drawRect(r.normalized());
            } else if (currentTool == DrawTool::Circle) {
                QRectF r(mapPt(startPoint), mapPt(m_previewEndPoint));
                painter.drawEllipse(r.normalized());
            }
        };

        drawShapePreview(false);
        if (m_verticalMirror) {
            drawShapePreview(true);
        }

        painter.restore();
    }

    painter.setOpacity(1.0);

    if (hasSelection && (!selectionRect.isEmpty() || !selectionPath.isEmpty())) {
        painter.setClipRect(0, 0, canvasWidth, canvasHeight);

        if (isFloating && !floatingImage.isNull()) {
            QImage floatingToDraw = floatingImage;

            if (m_model && !m_model->getIsRGB() && m_monoColor != Qt::white) {
                floatingToDraw = floatingToDraw.convertToFormat(QImage::Format_ARGB32);
                const QRgb whiteRgb = qRgba(255, 255, 255, 255);
                const QRgb targetRgb = m_monoColor.rgba();

                for (int y = 0; y < floatingToDraw.height(); ++y) {
                    QRgb *line = reinterpret_cast<QRgb*>(floatingToDraw.scanLine(y));
                    for (int x = 0; x < floatingToDraw.width(); ++x) {
                        if (line[x] == whiteRgb) {
                            line[x] = targetRgb;
                        }
                    }
                }
            }

            painter.drawImage(selectionRect.topLeft(), floatingToDraw);
        }

        QVector<qreal> dashes;
        dashes << 3 << 3;

        QPen selPen(Qt::white, 2);
        selPen.setDashPattern(dashes);
        selPen.setCosmetic(true);

        painter.setCompositionMode(QPainter::RasterOp_SourceXorDestination);
        painter.setPen(selPen);

        if (!selectionPath.isEmpty()) {
            painter.drawPath(selectionPath);
        } else {
            painter.drawRect(selectionRect);
        }

        painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
        painter.setClipping(false);
    }

    if (m_showGrid && scaleFactor >= 4.0 && !visible.isEmpty()) {
        QPen gridPen(m_gridColor);
        gridPen.setCosmetic(true);
        painter.setPen(gridPen);

        const int left   = visible.left();
        const int top    = visible.top();
        const int right  = visible.right()  + 1;
        const int bottom = visible.bottom() + 1;

        QVector<QLine> gridLines;
        gridLines.reserve((right - left + 1) + (bottom - top + 1));
        for (int i = left; i <= right; ++i)  gridLines.append(QLine(i, top, i, bottom));
        for (int j = top;  j <= bottom; ++j) gridLines.append(QLine(left, j, right, j));

        painter.drawLines(gridLines);
    }

    painter.restore();

    if (hasSelection && !selectionRect.isEmpty()) {
        auto toScreen = [this](const QPointF &pt) {
            return QPointF(pt.x() * scaleFactor + offset.x(),
                           pt.y() * scaleFactor + offset.y());
        };

        const QRectF scrRect(toScreen(selectionRect.topLeft()),
                             toScreen(selectionRect.bottomRight() + QPoint(1, 1)));

        const int halfSize = 4;
        const QPointF corners[4] = {
            scrRect.topLeft(), scrRect.topRight(),
            scrRect.bottomLeft(), scrRect.bottomRight()
        };

        for (const QPointF &c : corners) {
            QRect r(qRound(c.x()) - halfSize, qRound(c.y()) - halfSize,
                    halfSize * 2 + 1, halfSize * 2 + 1);
            painter.fillRect(r, QColor(180, 0, 0));
            painter.setPen(Qt::white);
            painter.drawRect(r);
        }

        if (isFloating) {
            const int cx = qRound(scrRect.center().x());
            const int topY = qRound(scrRect.top());
            const int rotY = topY - 18;

            painter.setPen(QPen(QColor(180, 0, 0), 2));
            painter.drawLine(cx, topY, cx, rotY);

            QRect rotR(cx - halfSize, rotY - halfSize,
                       halfSize * 2 + 1, halfSize * 2 + 1);
            painter.fillRect(rotR, QColor(180, 0, 0));
            painter.setPen(Qt::white);
            painter.drawRect(rotR);
        }
    }

    if (isMouseOnCanvas &&
        (currentTool == DrawTool::Brush || currentTool == DrawTool::Eraser || currentTool == DrawTool::Lighten) &&
        brushSize > 0) {
        painter.setRenderHint(QPainter::Antialiasing, true);

        if (currentTool == DrawTool::Lighten) {
            painter.setPen(QPen(QColor(160, 140, 0, 180), 1, Qt::DashLine));
        } else if (currentTool == DrawTool::Eraser) {
            painter.setPen(QPen(QColor(160, 60, 60, 180), 1));
        } else {
            painter.setPen(QPen(QColor(180, 180, 180), 1));
        }

        painter.setBrush(Qt::NoBrush);

        const float radius = (brushSize * scaleFactor) / 2.0f;
        painter.drawEllipse(currentMousePos, qRound(radius), qRound(radius));
    }
}

void PixelCanvas::wheelEvent(QWheelEvent *event) {
    if (event->modifiers() & Qt::ControlModifier) {
        constexpr double zoomStep = 1.15;
        const double oldScale = scaleFactor;

        if (event->angleDelta().y() > 0) {
            scaleFactor *= zoomStep;
        } else if (event->angleDelta().y() < 0) {
            scaleFactor /= zoomStep;
        }

        scaleFactor = qBound(minimumScale(), scaleFactor, 40.0);

        if (qFuzzyCompare(scaleFactor, oldScale)) return;

        const QPointF mousePos = event->position();
        const QPointF worldPos = (mousePos - offset) / oldScale;
        offset = mousePos - worldPos * scaleFactor;

        clampOffset();
        update();
        emit zoomChanged(scaleFactor);
    }
    else {
        const QPoint numPixels = event->pixelDelta();
        const QPoint numDegrees = event->angleDelta() / 8;

        if (!numPixels.isNull()) {
            offset += numPixels;
        } else if (!numDegrees.isNull()) {
            offset += numDegrees * 3;
        }

        clampOffset();
        update();
    }

    event->accept();
}

void PixelCanvas::setZoom(double newScale) {
    double clampedScale = qBound(minimumScale(), newScale, 40.0);

    if (qAbs(clampedScale - scaleFactor) < 1e-9) return;

    QPointF screenCenter = rect().center();
    QPointF canvasCenter = (screenCenter - offset) / scaleFactor;

    scaleFactor = clampedScale;
    offset = screenCenter - (canvasCenter * scaleFactor);

    clampOffset();
    update();
    emit zoomChanged(scaleFactor);
}

void PixelCanvas::clampOffset() {
    const double currentWidth = canvasWidth * scaleFactor;
    const double currentHeight = canvasHeight * scaleFactor;

    const double marginX = currentWidth * 0.2;
    const double marginY = currentHeight * 0.2;

    const double minX = -currentWidth + marginX;
    const double minY = -currentHeight + marginY;

    const double maxX = width() - marginX;
    const double maxY = height() - marginY;

    offset.setX(qBound(minX, offset.x(), maxX));
    offset.setY(qBound(minY, offset.y(), maxY));
}

double PixelCanvas::minimumScale() const {
    if (canvasWidth <= 0 || canvasHeight <= 0 || width() <= 0 || height() <= 0)
        return 1.0;

    const double fit = qMin(double(width())  / canvasWidth,
                            double(height()) / canvasHeight);
    return qBound(0.0005, fit * 0.8, 1.0);
}

void PixelCanvas::setTool(DrawTool tool) {
    if (currentTool == DrawTool::BrokenLine && tool != DrawTool::BrokenLine && m_curveStage > 0) {
        commitCurve();
    }

    if (currentTool == DrawTool::Select && tool != DrawTool::Select) {
        if (isFloating) {
            commitFloatingImage();
        }
        hasSelection = false;
    }

    currentTool = tool;

    if (tool != DrawTool::BrokenLine) {
        lastPoint = QPoint(-1, -1);
    }

    if (tool != DrawTool::Select) {
        selectionRect = QRect();
        selectionPath = QPainterPath();
        hasSelection = false;
    }

    //this->setCursor(QCursor(QPixmap(":/image/pen_cursor.png").scaled(16, 16)));
    switch (currentTool) {
    case DrawTool::Pan:
        this->setCursor(Qt::OpenHandCursor);
        break;
    case DrawTool::Text:
        this->setCursor(Qt::IBeamCursor);
        break;
    case DrawTool::Brush:
    case DrawTool::Eraser:
    case DrawTool::Line:
    case DrawTool::Rectangle:
    case DrawTool::Circle:
    case DrawTool::Fill:
    case DrawTool::Pipette:
    case DrawTool::Dithering:
    case DrawTool::BrokenLine:
    case DrawTool::Select:
    case DrawTool::LassoSelect:
    case DrawTool::ShapeSelect:
    case DrawTool::Lighten:
        this->setCursor(Qt::CrossCursor);
        break;
    default:
        this->setCursor(Qt::ArrowCursor);
        break;
    }

    update();
}

void PixelCanvas::commitFloatingImage() {
    if (!isFloating || !m_model) return;

    QImage &activeLayer = m_model->getActiveLayerImage();
    QImage stateBeforeOperation = m_liftedFromCurrentLayer ? m_preLiftLayerState : activeLayer.copy();

    QPainter p(&activeLayer);
    p.drawImage(selectionRect.topLeft(), floatingImage);
    p.end();

    m_model->saveHistoryStep(stateBeforeOperation);

    isFloating = false;
    hasSelection = false;
    m_liftedFromCurrentLayer = false;
    m_preLiftLayerState = QImage();
    selectionRect = QRect();
    selectionPath = QPainterPath();
    originalFloatingImage = QImage();
    floatingImage = QImage();

    /*if (m_returnSelectionTool != DrawTool::Select) {
        DrawTool prevTool = m_returnSelectionTool;
        m_returnSelectionTool = DrawTool::Select;
        currentTool = prevTool;
    }*/
    if (m_hasReturnSelectionTool) {
        m_hasReturnSelectionTool = false;
        currentTool = m_returnSelectionTool;
    }
    update();
    m_model->notifyImageChanged();
    emit floatingStateChanged(false);
}

void PixelCanvas::setPrimaryColor(const QColor &color) {
    primaryColor = color;
}

void PixelCanvas::setSecondaryColor(const QColor &color) {
    secondaryColor = color;
}

QColor PixelCanvas::getPrimaryColor() const { return primaryColor; }

QColor PixelCanvas::getSecondaryColor() const { return secondaryColor; }

void PixelCanvas::setShowGrid(bool show) {
    m_showGrid = show;
    update();
}

void PixelCanvas::setGridColor(const QColor &color) {
    m_gridColor = color;
    update();
}

void PixelCanvas::setBackgroundStyle(const QString &style) {
    m_bgStyle = style;
    update();
}

void PixelCanvas::setMonoDisplayColor(const QColor &color) {
    m_monoColor = color;
    update();
}

QColor PixelCanvas::getMonoDisplayColor() const {
    return m_monoColor;
}

void PixelCanvas::rotateFloatingImage() {
    if (!isFloating || floatingImage.isNull()) return;

    QTransform transform;
    transform.rotate(90);
    floatingImage = floatingImage.transformed(transform, Qt::FastTransformation);

    originalFloatingImage = floatingImage;

    int cx = selectionRect.center().x();
    int cy = selectionRect.center().y();
    int newW = floatingImage.width();
    int newH = floatingImage.height();

    selectionRect = QRect(cx - newW / 2, cy - newH / 2, newW, newH);
    dragStartRect = selectionRect;

    update();
}

HandleType PixelCanvas::getHandleAt(const QPoint& pos) {
    if (!hasSelection) return HandleType::None;

    const int tol = 3;
    const QRect r = selectionRect;

    if ((pos - r.topLeft()).manhattanLength() <= tol) return HandleType::TopLeft;
    if ((pos - r.topRight()).manhattanLength() <= tol) return HandleType::TopRight;
    if ((pos - r.bottomLeft()).manhattanLength() <= tol) return HandleType::BottomLeft;
    if ((pos - r.bottomRight()).manhattanLength() <= tol) return HandleType::BottomRight;

    if (r.contains(pos)) return HandleType::Move;

    return HandleType::None;
}

void PixelCanvas::leaveEvent(QEvent *event) {
    isMouseOnCanvas = false;
    update();
    QWidget::leaveEvent(event);

    emit cursorPositionChanged(-1, -1);
}

void PixelCanvas::focusOutEvent(QFocusEvent *event) {
    isMouseOnCanvas = false;
    if (m_curveStage > 0) {
        isDrawing = false;
        commitCurve();
    } else if (isDrawing) {
        isDrawing = false;
        m_isPreviewingShape = false;
        if (m_model && (currentTool == DrawTool::Pen ||
                        currentTool == DrawTool::Eraser ||
                        currentTool == DrawTool::Brush ||
                        currentTool == DrawTool::Lighten)) {
            m_model->saveHistoryStep(tempState);
            m_model->notifyImageChanged();
        }
    }
    update();
    QWidget::focusOutEvent(event);
}

void PixelCanvas::pasteToLayer() {
    if (!m_model) return;

    QImage clip = m_model->getClipboardImage();
    if (clip.isNull()) return;

    if (isFloating) {
        commitFloatingImage();
    }

    setTool(DrawTool::Select);

    floatingImage = clip.convertToFormat(QImage::Format_ARGB32);
    originalFloatingImage = floatingImage.copy();
    isFloating = true;
    m_liftedFromCurrentLayer = false;
    m_preLiftLayerState = QImage();
    hasSelection = true;
    isRotating = false;
    activeHandle = HandleType::None;

    selectionPath = QPainterPath();
    selectionRect = QRect(0, 0, floatingImage.width(), floatingImage.height());
    dragStartRect = selectionRect;

    update();
    emit floatingStateChanged(true);
}

void PixelCanvas::copyLayer() {
    if (!m_model || !hasSelection || selectionRect.isEmpty()) {
        return;
    }

    if (isFloating && !floatingImage.isNull()) {
        m_model->setClipboardImage(floatingImage.copy());
        return;
    }

    const QImage &layer = m_model->getActiveLayerImage();

    QImage clip(selectionRect.size(), QImage::Format_ARGB32);
    clip.fill(Qt::transparent);

    QPainter painter(&clip);
    painter.setRenderHint(QPainter::Antialiasing, false);

    if (!selectionPath.isEmpty()) {
        QPainterPath shiftedPath = selectionPath;
        shiftedPath.translate(-selectionRect.topLeft());
        painter.setClipPath(shiftedPath);
    }

    painter.drawImage(0, 0, layer, selectionRect.x(), selectionRect.y(), selectionRect.width(), selectionRect.height());
    painter.end();

    m_model->setClipboardImage(clip);
}

void PixelCanvas::cutLayer() {
    if (!m_model || !hasSelection || selectionRect.isEmpty()) return;

    copyLayer();

    if (isFloating) {
        if (m_liftedFromCurrentLayer && !m_preLiftLayerState.isNull()) {
            m_model->saveHistoryStep(m_preLiftLayerState);
        }
        isFloating = false;
        hasSelection = false;
        m_liftedFromCurrentLayer = false;
        m_preLiftLayerState = QImage();
        selectionRect = QRect();
        selectionPath = QPainterPath();
        floatingImage = QImage();
        originalFloatingImage = QImage();
        if (m_hasReturnSelectionTool) {
            m_hasReturnSelectionTool = false;
            currentTool = m_returnSelectionTool;
        }
        m_model->notifyImageChanged();
        update();
        emit floatingStateChanged(false);
        return;
    }

    QImage previousState = m_model->getActiveLayerImage().copy();

    QImage &layer = m_model->getActiveLayerImage();
    QPainter p(&layer);
    p.setRenderHint(QPainter::Antialiasing, false);
    p.setCompositionMode(QPainter::CompositionMode_Source);

    if (!selectionPath.isEmpty()) {
        p.fillPath(selectionPath, Qt::transparent);
    } else {
        p.fillRect(selectionRect, Qt::transparent);
    }
    p.end();
    if (m_hasReturnSelectionTool) {
        m_hasReturnSelectionTool = false;
        currentTool = m_returnSelectionTool;
    }
    hasSelection = false;
    selectionRect = QRect();
    selectionPath = QPainterPath();

    m_model->saveHistoryStep(previousState);
    m_model->notifyImageChanged();
    update();
}

void PixelCanvas::setBrushSize(int size) {
    brushSize = qMax(1, size);
    update();
}

int PixelCanvas::getBrushSize() const {
    return brushSize;
}

QRect PixelCanvas::getRotationHandleRect() const {
    if (!isFloating) return QRect();

    const int hs = 1;
    const int distance = 6;

    int cx = selectionRect.x() + selectionRect.width() / 2;
    int cy = selectionRect.top() - distance;

    return QRect(cx - hs, cy - hs, hs * 2 + 1, hs * 2 + 1);
}

DrawTool PixelCanvas::getCurrentTool() const {
    return currentTool;
}

void PixelCanvas::liftSelectionToFloating() {
    if (!m_model || !hasSelection || selectionRect.isEmpty() || isFloating) return;

    QRect boundedRect = selectionRect.intersected(QRect(0, 0, canvasWidth, canvasHeight));
    if (boundedRect.isEmpty()) {
        hasSelection = false;
        selectionRect = QRect();
        selectionPath = QPainterPath();
        return;
    }

    QImage &layer = m_model->getActiveLayerImage();
    m_preLiftLayerState = layer.copy();
    m_liftedFromCurrentLayer = true;
    //QImage previousState = layer.copy();

    QImage lifted(boundedRect.size(), QImage::Format_ARGB32);
    lifted.fill(Qt::transparent);

    QPainter painter(&lifted);
    painter.setRenderHint(QPainter::Antialiasing, false);

    if (!selectionPath.isEmpty()) {
        QPainterPath shiftedPath = selectionPath;
        shiftedPath.translate(-boundedRect.topLeft());
        painter.setClipPath(shiftedPath);
    }

    painter.drawImage(0, 0, layer, boundedRect.x(), boundedRect.y(), boundedRect.width(), boundedRect.height());
    painter.end();

    QPainter clearPainter(&layer);
    clearPainter.setRenderHint(QPainter::Antialiasing, false);
    clearPainter.setCompositionMode(QPainter::CompositionMode_Source);
    if (!selectionPath.isEmpty()) {
        clearPainter.fillPath(selectionPath, Qt::transparent);
    } else {
        clearPainter.fillRect(boundedRect, Qt::transparent);
    }
    clearPainter.end();

    //m_model->saveHistoryStep(previousState);

    selectionRect = boundedRect;
    floatingImage = lifted;
    originalFloatingImage = lifted.copy();
    isFloating = true;

    m_model->notifyImageChanged();
    update();
    emit floatingStateChanged(true);
}

bool PixelCanvas::hasActiveSelection() const {
    return hasSelection;
}

void PixelCanvas::setEraserOnRightClick(bool rightEraser) {
    m_eraserOnRightClick = rightEraser;
}

void PixelCanvas::setPipetteOnRightClick(bool rightPipette) {
    m_pipetteOnRightClick = rightPipette;
}

void PixelCanvas::resetLastPoint() {
    lastPoint = QPoint(-1, -1);
}

bool PixelCanvas::hasFloatingImage() const {
    return isFloating;
}

void PixelCanvas::clearSelectionContent() {
    if (!m_model || !hasSelection) return;

    if (isFloating) {
        if (m_liftedFromCurrentLayer && !m_preLiftLayerState.isNull()) {
            m_model->saveHistoryStep(m_preLiftLayerState);
        }
        isFloating = false;
        hasSelection = false;
        m_liftedFromCurrentLayer = false;
        m_preLiftLayerState = QImage();
        selectionRect = QRect();
        selectionPath = QPainterPath();
        floatingImage = QImage();
        originalFloatingImage = QImage();
        if (m_hasReturnSelectionTool) {
            m_hasReturnSelectionTool = false;
            currentTool = m_returnSelectionTool;
        }
        m_model->notifyImageChanged();
        update();
        emit floatingStateChanged(false);
        return;
    }

    if (selectionRect.isEmpty()) return;

    QImage previousState = m_model->getActiveLayerImage().copy();
    QImage &layer = m_model->getActiveLayerImage();
    QPainter p(&layer);
    p.setCompositionMode(QPainter::CompositionMode_Clear);

    if (!selectionPath.isEmpty()) {
        p.fillPath(selectionPath, Qt::transparent);
    } else {
        p.fillRect(selectionRect, Qt::transparent);
    }
    p.end();
    if (m_hasReturnSelectionTool) {
        m_hasReturnSelectionTool = false;
        currentTool = m_returnSelectionTool;
    }

    m_model->saveHistoryStep(previousState);
    m_model->notifyImageChanged();
    update();
}

void PixelCanvas::cancelFloatingSelection() {
    if (!isFloating || !m_model) return;

    if (m_liftedFromCurrentLayer && !m_preLiftLayerState.isNull()) {
        m_model->getActiveLayerImage() = m_preLiftLayerState.copy();
        m_model->notifyImageChanged();
    }
    if (m_hasReturnSelectionTool) {
        m_hasReturnSelectionTool = false;
        currentTool = m_returnSelectionTool;
    }
    isFloating = false;
    hasSelection = false;
    m_liftedFromCurrentLayer = false;
    m_preLiftLayerState = QImage();
    selectionRect = QRect();
    selectionPath = QPainterPath();
    originalFloatingImage = QImage();
    floatingImage = QImage();
    update();
    emit floatingStateChanged(false);
}

void PixelCanvas::fitToScreen() {
    double canvasWidthDouble = canvasWidth;
    double canvasHeightDouble = canvasHeight;
    double scaleX = (this->width() * 0.85) / canvasWidthDouble;
    double scaleY = (this->height() * 0.85) / canvasHeightDouble;

    scaleFactor = qBound(minimumScale(), qMin(scaleX, scaleY), 40.0);

    const double canvasPhysicalWidth = canvasWidthDouble * scaleFactor;
    const double canvasPhysicalHeight = canvasHeightDouble * scaleFactor;

    double offsetX = (this->width() - canvasPhysicalWidth) / 2.0;
    double offsetY = (this->height() - canvasPhysicalHeight) / 2.0;

    offset = QPointF(offsetX, offsetY);

    update();
    emit zoomChanged(scaleFactor);
}

void PixelCanvas::resetToolState() {
    lastPoint = QPoint(-1, -1);

    m_curveStage = 0;
    m_isPreviewingShape = false;
    hasSelection = false;
    isFloating = false;
    m_liftedFromCurrentLayer = false;
    m_preLiftLayerState = QImage();
    originalFloatingImage = QImage();
    selectionRect = QRect();
    selectionPath = QPainterPath();
    floatingImage = QImage();
    m_hasReturnSelectionTool = false;
    emit floatingStateChanged(false);
}

void PixelCanvas::setCanvasSize(int width, int height) {
    canvasWidth = width;
    canvasHeight = height;

    update();
}

void PixelCanvas::setVerticalMirror(bool enabled) {
    m_verticalMirror = enabled;
    update();
}

QPoint PixelCanvas::getMirroredPoint(const QPoint &pt) const {
    return QPoint(canvasWidth - 1 - pt.x(), pt.y());
}

void PixelCanvas::toggleCenterView() {
    if (isViewCentered) {
        offset = savedOffset;
        scaleFactor = savedScaleFactor;
        isViewCentered = false;
        emit zoomChanged(scaleFactor);
    } else {
        savedOffset = offset;
        savedScaleFactor = scaleFactor;

        fitToScreen();

        isViewCentered = true;
    }
    update();
}

HandleType PixelCanvas::getHandleAtScreen(const QPoint &screenPos) const {
    if (!hasSelection || selectionRect.isEmpty()) return HandleType::None;

    auto toScreen = [this](const QPointF &pt) {
        return QPoint(qRound(pt.x() * scaleFactor + offset.x()),
                      qRound(pt.y() * scaleFactor + offset.y()));
    };

    const QRect scrRect(toScreen(selectionRect.topLeft()),
                        toScreen(selectionRect.bottomRight() + QPoint(1, 1)));
    const int tol = 7;

    if ((screenPos - scrRect.topLeft()).manhattanLength() <= tol)     return HandleType::TopLeft;
    if ((screenPos - scrRect.topRight()).manhattanLength() <= tol)    return HandleType::TopRight;
    if ((screenPos - scrRect.bottomLeft()).manhattanLength() <= tol)  return HandleType::BottomLeft;
    if ((screenPos - scrRect.bottomRight()).manhattanLength() <= tol) return HandleType::BottomRight;

    if (scrRect.contains(screenPos)) return HandleType::Move;

    return HandleType::None;
}

bool PixelCanvas::isRotationHandleAtScreen(const QPoint &screenPos) const {
    if (!isFloating || selectionRect.isEmpty()) return false;

    const int cx = qRound((selectionRect.left() + (selectionRect.width()) / 2.0) * scaleFactor + offset.x());
    const int rotY = qRound(selectionRect.top() * scaleFactor + offset.y()) - 18;

    return (screenPos - QPoint(cx, rotY)).manhattanLength() <= 8;
}

void PixelCanvas::drawBezierCurve(QImage &target, QPoint p0, QPoint p1, QPoint p2, QPoint p3, const QColor &color, int size) {
    const double approxLen = QLineF(p0, p1).length() + QLineF(p1, p2).length() + QLineF(p2, p3).length();
    const int stride = qMax(1, size / 4);
    const int steps = qBound(16, int(approxLen / stride), 1500);

    QPoint prevPt = p0;
    for (int i = 1; i <= steps; ++i) {
        const double t = double(i) / steps;
        const double u = 1.0 - t;
        const double tt = t * t;
        const double uu = u * u;
        const double uuu = uu * u;
        const double ttt = tt * t;

        const double x = uuu * p0.x() + 3.0 * uu * t * p1.x() + 3.0 * u * tt * p2.x() + ttt * p3.x();
        const double y = uuu * p0.y() + 3.0 * uu * t * p1.y() + 3.0 * u * tt * p2.y() + ttt * p3.y();
        const QPoint curPt(qRound(x), qRound(y));

        if (curPt != prevPt) {
            PaintTools::drawLine(target, prevPt, curPt, color, size);
            prevPt = curPt;
        }
    }
}

void PixelCanvas::commitCurve() {
    if (m_curveStage == 0 || !m_model) return;

    QImage &layerImg = m_model->getActiveLayerImage();
    drawBezierCurve(layerImg, m_curveP0, m_curveP1, m_curveP2, m_curveP3, m_activeDrawColor, brushSize);
    if (m_verticalMirror) {
        drawBezierCurve(layerImg,
                        getMirroredPoint(m_curveP0),
                        getMirroredPoint(m_curveP1),
                        getMirroredPoint(m_curveP2),
                        getMirroredPoint(m_curveP3),
                        m_activeDrawColor, brushSize);
    }

    m_model->saveHistoryStep(tempState);
    m_curveStage = 0;
    m_isPreviewingShape = false;
    m_model->notifyImageChanged();
    update();
}
