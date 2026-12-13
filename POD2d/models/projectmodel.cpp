#include "projectmodel.h"
#include "settingsmanager.h"

#include <QPainter>
#include <QImage>
#include <QTimer>
#include <QtGlobal>
#include <QIODevice>
#include <QDataStream>
#include <cstring>

namespace {
constexpr qint64 kLargeImagePixels = 1000000;
constexpr int    kPreviewMaxSide   = 512;

QRect changedBounds(const QImage &a, const QImage &b) {
    const int w = a.width(), h = a.height();
    const int bytesPerLine = w * 4;
    int top = -1, bottom = -1, left = w, right = -1;
    for (int y = 0; y < h; ++y) {
        const uchar *la = a.constScanLine(y);
        const uchar *lb = b.constScanLine(y);
        if (std::memcmp(la, lb, size_t(bytesPerLine)) == 0) continue;
        if (top < 0) top = y;
        bottom = y;
        const QRgb *pa = reinterpret_cast<const QRgb *>(la);
        const QRgb *pb = reinterpret_cast<const QRgb *>(lb);
        int x0 = 0;      while (pa[x0] == pb[x0]) ++x0;
        int x1 = w - 1;  while (pa[x1] == pb[x1]) --x1;
        left  = qMin(left, x0);
        right = qMax(right, x1);
    }
    if (top < 0) return QRect();
    return QRect(QPoint(left, top), QPoint(right, bottom));
}
}

ProjectModel::ProjectModel(QObject *parent)
    : QObject(parent),
    currentFrameIndex(0),
    playTimer(new QTimer(this))
{
    connect(playTimer, &QTimer::timeout, this, &ProjectModel::onPlayTimerTick);

    //initDefaultProject();
}

void ProjectModel::initDefaultProject(int width, int height, bool isRGBMode) {
    frames.clear();
    history.clear();
    historyIndex = -1;

    isRGB = isRGBMode;

    Frame firstFrame;
    QImage baseLayer(width, height, QImage::Format_ARGB32);
    baseLayer.fill(Qt::transparent);

    firstFrame.layers.append(baseLayer);
    firstFrame.layerVisibility.append(true);
    firstFrame.activeLayerIndex = 0;
    firstFrame.visible = true;

    frames.append(firstFrame);
    currentFrameIndex = 0;
    frames[currentFrameIndex].activeLayerIndex = 0;

    loadSettings();

    emit canUndoChanged(historyIndex >= 0);
    emit canRedoChanged(historyIndex + 1 < history.size());
}

void ProjectModel::loadSettings() {
    setMaxHistorySteps(SettingsManager::getUndoLimit());
    maxFrames = SettingsManager::getMaxFrames();
    maxLayers = SettingsManager::getMaxLayers();
}

// ==========================================
// 1. FRAME MANAGEMENT
// ==========================================
void ProjectModel::addFrame() {
    if (frames.size() >= maxFrames) return;

    QList<Frame> backupFrames = frames;
    int backupIndex = currentFrameIndex;

    frames.append(createDefaultFrame());

    currentFrameIndex = frames.size() - 1;
    frames[currentFrameIndex].activeLayerIndex = 0;

    saveStructuralHistoryStep(backupFrames, backupIndex);

    emit framesListChanged();
    emit frameChanged(currentFrameIndex);
    notifyImageChanged();
}

Frame ProjectModel::createDefaultFrame() const {
    Frame frame;
    QImage baseLayer(CANVAS_WIDTH, CANVAS_HEIGHT, QImage::Format_ARGB32);
    baseLayer.fill(Qt::transparent);

    frame.layers.append(baseLayer);
    frame.layerVisibility.append(true);
    frame.activeLayerIndex = 0;
    frame.visible = true;

    return frame;
}

QImage ProjectModel::applyTint(const QImage &source) const {
    if (isRGB || m_monoColor == Qt::white || source.isNull()) {
        return source;
    }

    QImage result = source.convertToFormat(QImage::Format_ARGB32);
    const QRgb whiteRgb = qRgba(255, 255, 255, 255);
    const QRgb targetRgb = m_monoColor.rgba();

    for (int y = 0; y < result.height(); ++y) {
        QRgb *line = reinterpret_cast<QRgb*>(result.scanLine(y));
        for (int x = 0; x < result.width(); ++x) {
            if (line[x] == whiteRgb) {
                line[x] = targetRgb;
            }
        }
    }
    return result;
}

void ProjectModel::deleteCurrentFrame() {
    if (frames.size() <= 1) return;

    QList<Frame> backupFrames = frames;
    int backupIndex = currentFrameIndex;

    const int indexToDelete = currentFrameIndex;
    frames.removeAt(indexToDelete);

    if (currentFrameIndex >= frames.size()) {
        currentFrameIndex = frames.size() - 1;
    }

    if (frames[currentFrameIndex].activeLayerIndex >= frames[currentFrameIndex].layers.size()) {
        frames[currentFrameIndex].activeLayerIndex = frames[currentFrameIndex].layers.size() - 1;
    }

    saveStructuralHistoryStep(backupFrames, backupIndex);

    emit framesListChanged();
    emit frameChanged(currentFrameIndex);
    emit imageChanged(getPreviewImage());
    emit layersListChanged();
    emit activeLayerChanged(getCurrentLayerIndex());
}

void ProjectModel::setCurrentFrame(int index) {
    if (index < 0 || index >= frames.size() || index == currentFrameIndex) {
        return;
    }

    emit aboutToChangeContext();

    currentFrameIndex = index;
    frames[currentFrameIndex].activeLayerIndex = frames[currentFrameIndex].activeLayerIndex;

    const int maxLayer = frames[currentFrameIndex].layers.size() - 1;
    if (getCurrentLayerIndex() > maxLayer) {
        frames[currentFrameIndex].activeLayerIndex = maxLayer;
        frames[currentFrameIndex].activeLayerIndex = maxLayer;
    }

    emit frameChanged(currentFrameIndex);
    emit imageChanged(getPreviewImage());
    emit layersListChanged();
    emit activeLayerChanged(getCurrentLayerIndex());
}

int ProjectModel::getFrameCount() const {
    return frames.size();
}

int ProjectModel::getCurrentFrameIndex() const {
    return currentFrameIndex;
}

void ProjectModel::duplicateCurrentFrame() {
    if (frames.size() >= maxFrames) return;

    QList<Frame> backupFrames = frames;
    int backupIndex = currentFrameIndex;

    const Frame &srcFrame = frames[currentFrameIndex];
    Frame newFrame;

    for (const QImage &img : srcFrame.layers) {
        newFrame.layers.append(img.copy());
    }
    newFrame.layerVisibility = srcFrame.layerVisibility;
    newFrame.activeLayerIndex = srcFrame.activeLayerIndex;

    bool addEmptyLayer = SettingsManager::getAddEmptyLayerOnDuplicate();

    if (addEmptyLayer && newFrame.layers.size() < maxLayers) {
        QImage newEmptyLayer(CANVAS_WIDTH, CANVAS_HEIGHT, QImage::Format_ARGB32);
        newEmptyLayer.fill(Qt::transparent);

        newFrame.layers.append(newEmptyLayer);
        newFrame.layerVisibility.append(true);
        newFrame.activeLayerIndex = newFrame.layers.size() - 1;
    }

    frames.insert(currentFrameIndex + 1, newFrame);
    currentFrameIndex++;
    saveStructuralHistoryStep(backupFrames, backupIndex);
    syncUIAfterHistoryStep();
}

void ProjectModel::moveFrame(int fromIndex, int toIndex) {
    if (fromIndex < 0 || fromIndex >= frames.size() || toIndex < 0 || toIndex >= frames.size() || fromIndex == toIndex) return;

    QList<Frame> backupFrames = frames;
    int backupIndex = currentFrameIndex;

    frames.move(fromIndex, toIndex);
    currentFrameIndex = toIndex;

    saveStructuralHistoryStep(backupFrames, backupIndex);
    syncUIAfterHistoryStep();
}

void ProjectModel::toggleFrameVisibility(int index) {
    if (index >= 0 && index < frames.size()) {
        frames[index].visible = !frames[index].visible;
        emit framesListChanged();
    }
}

bool ProjectModel::isFrameVisible(int index) const {
    if (index >= 0 && index < frames.size()) {
        return frames[index].visible;
    }
    return false;
}

bool ProjectModel::isLayerVisible(int index) const {
    if (!frames.isEmpty() && index >= 0 && index < frames[currentFrameIndex].layerVisibility.size()) {
        return frames[currentFrameIndex].layerVisibility[index];
    }
    return false;
}

void ProjectModel::mergeLayerDown() {
    if (frames.isEmpty()) return;

    int currentIndex = getCurrentLayerIndex();

    if (currentIndex <= 0 || currentIndex >= frames[currentFrameIndex].layers.size()) {
        return;
    }

    QList<Frame> backupFrames = frames;
    int backupIndex = currentFrameIndex;

    QImage &bottomLayer = frames[currentFrameIndex].layers[currentIndex - 1];
    const QImage &topLayer = frames[currentFrameIndex].layers[currentIndex];

    QPainter painter(&bottomLayer);
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
    painter.drawImage(0, 0, topLayer);
    painter.end();

    frames[currentFrameIndex].layers.removeAt(currentIndex);
    frames[currentFrameIndex].layerVisibility.removeAt(currentIndex);

    frames[currentFrameIndex].activeLayerIndex = currentIndex - 1;

    saveStructuralHistoryStep(backupFrames, backupIndex);
    syncUIAfterHistoryStep();
}

void ProjectModel::duplicateLayer(int index) {
    if (frames.isEmpty() || frames[currentFrameIndex].layers.size() >= maxLayers) return;
    if (index < 0 || index >= frames[currentFrameIndex].layers.size()) return;

    QList<Frame> backupFrames = frames;
    int backupIndex = currentFrameIndex;

    QImage clonedLayer = frames[currentFrameIndex].layers[index].copy();
    bool isVis = frames[currentFrameIndex].layerVisibility[index];

    frames[currentFrameIndex].layers.insert(index + 1, clonedLayer);
    frames[currentFrameIndex].layerVisibility.insert(index + 1, isVis);
    frames[currentFrameIndex].activeLayerIndex = index + 1;

    saveStructuralHistoryStep(backupFrames, backupIndex);
    syncUIAfterHistoryStep();
}

void ProjectModel::setFrameDelay(int msecs) {
    if (msecs < 10) msecs = 10;

    if (playTimer) {
        playTimer->setInterval(msecs);
    }
}

// ==========================================
// 2. LAYER MANAGEMENT
// ==========================================
void ProjectModel::addLayer() {
    if (frames.isEmpty() || frames[currentFrameIndex].layers.size() >= maxLayers) return;

    QList<Frame> backupFrames = frames;
    int backupIndex = currentFrameIndex;

    QList<QImage>& currentLayers = frames[currentFrameIndex].layers;

    QImage newLayer(CANVAS_WIDTH, CANVAS_HEIGHT, QImage::Format_ARGB32);
    newLayer.fill(Qt::transparent);

    currentLayers.append(newLayer);
    frames[currentFrameIndex].layerVisibility.append(true);
    frames[currentFrameIndex].activeLayerIndex = currentLayers.size() - 1;

    saveStructuralHistoryStep(backupFrames, backupIndex);

    emit layersListChanged();
    emit activeLayerChanged(getCurrentLayerIndex());
    emit imageChanged(getPreviewImage());
}

void ProjectModel::deleteCurrentLayer() {
    if (frames.isEmpty() || frames[currentFrameIndex].layers.size() <= 1) return;

    QList<Frame> backupFrames = frames;
    int backupIndex = currentFrameIndex;

    QList<QImage>& currentLayers = frames[currentFrameIndex].layers;

    int indexToDelete = frames[currentFrameIndex].activeLayerIndex;

    currentLayers.removeAt(indexToDelete);

    if (frames[currentFrameIndex].activeLayerIndex >= currentLayers.size()) {
        frames[currentFrameIndex].activeLayerIndex = currentLayers.size() - 1;
    }

    saveStructuralHistoryStep(backupFrames, backupIndex);

    emit layersListChanged();
    emit activeLayerChanged(getCurrentLayerIndex());
    emit imageChanged(getPreviewImage());
}

int ProjectModel::getCurrentLayerIndex() const {
    if (frames.isEmpty()) return 0;
    return frames[currentFrameIndex].activeLayerIndex;
}

void ProjectModel::setCurrentLayer(int index) {
    if (frames.isEmpty() || index < 0 || index >= frames[currentFrameIndex].layers.size() || index == getCurrentLayerIndex()) {
        return;
    }

    emit aboutToChangeContext();

    frames[currentFrameIndex].activeLayerIndex = index;

    emit activeLayerChanged(index);
}

int ProjectModel::getLayerCount() const {
    if (frames.isEmpty()) return 0;
    return frames[currentFrameIndex].layers.size();
}

void ProjectModel::moveLayer(int fromIndex, int toIndex) {
    if (frames.isEmpty() || fromIndex < 0 || fromIndex >= frames[currentFrameIndex].layers.size() || toIndex < 0 || toIndex >= frames[currentFrameIndex].layers.size() || fromIndex == toIndex) return;

    QList<Frame> backupFrames = frames;
    int backupIndex = currentFrameIndex;

    frames[currentFrameIndex].layers.move(fromIndex, toIndex);
    frames[currentFrameIndex].layerVisibility.move(fromIndex, toIndex);
    frames[currentFrameIndex].activeLayerIndex = toIndex;

    saveStructuralHistoryStep(backupFrames, backupIndex);
    syncUIAfterHistoryStep();
}

void ProjectModel::toggleLayerVisibility(int index) {
    if (!frames.isEmpty() && index >= 0 && index < frames[currentFrameIndex].layerVisibility.size()) {
        frames[currentFrameIndex].layerVisibility[index] = !frames[currentFrameIndex].layerVisibility[index];
        emit layersListChanged();
        emit imageChanged(getPreviewImage());
    }
}

// ==========================================
// 3. DATA ACCESS (Images)
// ==========================================
bool ProjectModel::getIsRGB() const {
    return isRGB;
}

QImage& ProjectModel::getActiveLayerImage() {
    Q_ASSERT_X(!frames.isEmpty(), "getActiveLayerImage", "Critical error: frame array is empty!");

    return frames[currentFrameIndex].layers[getCurrentLayerIndex()];
}

const QList<QImage>& ProjectModel::getCurrentLayers() const {
    Q_ASSERT_X(!frames.isEmpty(), "getCurrentLayers", "Critical error: frame array is empty!");

    return frames[currentFrameIndex].layers;
}

QImage ProjectModel::getFlattenedImage() const {
    QImage result(CANVAS_WIDTH, CANVAS_HEIGHT, QImage::Format_ARGB32);
    result.fill(Qt::transparent);

    if (!frames.isEmpty()) {
        QPainter painter(&result);
        for (int i = 0; i < frames[currentFrameIndex].layers.size(); ++i) {
            if (frames[currentFrameIndex].layerVisibility[i]) {
                painter.drawImage(0, 0, frames[currentFrameIndex].layers[i]);
            }
        }
    }
    return applyTint(result);
}

QImage ProjectModel::getFlattenedFrame(int index) const {
    QImage result(CANVAS_WIDTH, CANVAS_HEIGHT, QImage::Format_ARGB32);
    result.fill(Qt::transparent);

    if (index >= 0 && index < frames.size()) {
        QPainter painter(&result);
        for (int i = 0; i < frames[index].layers.size(); ++i) {
            if (frames[index].layerVisibility[i]) {
                painter.drawImage(0, 0, frames[index].layers[i]);
            }
        }
    }
    return applyTint(result);
}

bool ProjectModel::isLargeImage() const {
    return qint64(CANVAS_WIDTH) * CANVAS_HEIGHT > kLargeImagePixels;
}

QImage ProjectModel::flattenScaled(int frameIndex, const QSize &maxSize, int onlyLayer) const {
    QSize target = QSize(CANVAS_WIDTH, CANVAS_HEIGHT).scaled(maxSize, Qt::KeepAspectRatio);
    target = target.expandedTo(QSize(1, 1));

    QImage result(target, QImage::Format_ARGB32);
    result.fill(Qt::transparent);
    if (frameIndex < 0 || frameIndex >= frames.size()) return result;

    QPainter painter(&result);
    const Frame &f = frames[frameIndex];
    for (int i = 0; i < f.layers.size(); ++i) {
        if (onlyLayer >= 0) {
            if (i != onlyLayer) continue;
        } else if (!f.layerVisibility[i]) {
            continue;
        }
        painter.drawImage(QRect(QPoint(0, 0), target), f.layers[i]);
    }
    painter.end();
    return result;
}

QImage ProjectModel::getPreviewImage() const {
    if (!isLargeImage()) return getFlattenedImage();
    return applyTint(flattenScaled(currentFrameIndex, QSize(kPreviewMaxSide, kPreviewMaxSide)));
}

QImage ProjectModel::getFrameThumbnail(int index) const {
    if (isLargeImage()) {
        return applyBackground(applyTint(flattenScaled(index, QSize(kPreviewMaxSide, kPreviewMaxSide))));
    }
    return applyBackground(getFlattenedFrame(index));
}

QImage ProjectModel::getLayerThumbnail(int index) const {
    if (isLargeImage()) {
        return applyBackground(applyTint(
            flattenScaled(currentFrameIndex, QSize(kPreviewMaxSide, kPreviewMaxSide), index)));
    }

    QImage result(CANVAS_WIDTH, CANVAS_HEIGHT, QImage::Format_ARGB32);
    result.fill(Qt::transparent);

    if (frames.isEmpty() || index < 0 || index >= frames[currentFrameIndex].layers.size()) {
        return applyBackground(result);
    }

    QPainter painter(&result);
    painter.drawImage(0, 0, frames[currentFrameIndex].layers[index]);

    return applyBackground(applyTint(result));
}

QImage ProjectModel::getCurrentLayerImage() const {
    if (frames.isEmpty()) {
        return QImage();
    }

    int layerIndex = getCurrentLayerIndex();
    if (layerIndex >= 0 && layerIndex < frames[currentFrameIndex].layers.size()) {
        return frames[currentFrameIndex].layers[layerIndex];
    }

    return QImage();
}

QImage ProjectModel::applyBackground(const QImage &source) const {
    if (source.isNull()) return source;

    QImage result(source.size(), QImage::Format_ARGB32);
    QString bgStyle = SettingsManager::getBgStyle();

    QPainter p(&result);
    if (bgStyle == "Solid Black") {
        p.fillRect(result.rect(), Qt::black);
    } else if (bgStyle == "Solid White") {
        p.fillRect(result.rect(), Qt::white);
    } else {
        const int checkerSize = 4;
        for (int y = 0; y < result.height(); y += checkerSize) {
            for (int x = 0; x < result.width(); x += checkerSize) {
                QColor color = ((x / checkerSize + y / checkerSize) % 2 == 0)
                ? QColor(150, 150, 150) : QColor(100, 100, 100);
                int w = qMin(checkerSize, result.width() - x);
                int h = qMin(checkerSize, result.height() - y);
                p.fillRect(x, y, w, h, color);
            }
        }
    }
    p.drawImage(0, 0, source);
    return result;
}

void ProjectModel::setMonoColor(const QColor &color) {
    if (m_monoColor == color) return;

    m_monoColor = color;
    notifyImageChanged();

    emit framesListChanged();
    emit layersListChanged();
}

// ==========================================
// 4. CLIPBOARD AND EDITING
// ==========================================
void ProjectModel::setCanvasSize(int width, int height) {
    CANVAS_WIDTH = width;
    CANVAS_HEIGHT = height;
}

void ProjectModel::setClipboardImage(const QImage &img) {
    internalClipboard = img;
}

QImage ProjectModel::getClipboardImage() const {
    return internalClipboard;
}

void ProjectModel::commitImageToCurrentLayer(const QPoint &pos, const QImage &image) {
    if (frames.isEmpty() || image.isNull()) return;

    QImage &activeLayer = getActiveLayerImage();
    QImage previousState = activeLayer.copy();
    QPainter p(&activeLayer);
    p.drawImage(pos, image);

    saveHistoryStep(previousState);
    emit imageChanged(getPreviewImage());
}

void ProjectModel::clearRectOnCurrentLayer(const QRect &rect) {
    if (rect.isEmpty() || frames.isEmpty()) return;

    QImage &activeLayer = getActiveLayerImage();

    QImage previousState = activeLayer.copy();

    QPainter p(&activeLayer);
    p.setCompositionMode(QPainter::CompositionMode_Source);

    //const QColor clearColor = (getCurrentLayerIndex() == 0) ? Qt::black : Qt::transparent;
    p.fillRect(rect, Qt::transparent);

    saveHistoryStep(previousState);

    notifyImageChanged();
}

void ProjectModel::clearCanvas() {
    if (frames.isEmpty()) return;

    QImage &activeLayer = getActiveLayerImage();
    QImage previousState = activeLayer;

    activeLayer.fill(Qt::transparent);

    saveHistoryStep(previousState);
    notifyImageChanged();
}

// ==========================================
// 5. UNDO / REDO / SERIALIZATION
// ==========================================
void ProjectModel::setMaxHistorySteps(int limit){
    maxHistorySteps = limit;

    while (history.size() > maxHistorySteps) {
        history.removeFirst();
        historyIndex--;
    }
}

void ProjectModel::saveHistoryStep(const QImage &previousState) {
    QImage currentState = getActiveLayerImage();
    QRect dirty;
    if (isLargeImage()
        && previousState.size() == currentState.size()
        && previousState.depth() == 32 && currentState.depth() == 32) {
        dirty = changedBounds(previousState, currentState);
        if (dirty.isNull()) return;
    } else if (previousState == currentState) {
        return;
    }

    if (historyIndex + 1 < history.size()) {
        history.erase(history.begin() + historyIndex + 1, history.end());
    }

    HistoryStep step;
    step.isStructuralChange = false;
    step.frameIndex = currentFrameIndex;
    step.layerIndex = getCurrentLayerIndex();
    step.dirty = dirty;
    step.previousState = dirty.isValid() ? previousState.copy(dirty) : previousState;
    step.newState      = dirty.isValid() ? currentState.copy(dirty)  : currentState;

    history.append(step);
    historyIndex++;

    if (history.size() > maxHistorySteps) {
        history.removeFirst();
        historyIndex--;
    }

    emit canUndoChanged(historyIndex >= 0);
    emit canRedoChanged(historyIndex + 1 < history.size());

    emit projectModified();
}

void ProjectModel::saveStructuralHistoryStep(const QList<Frame>& oldFrames, int oldFrameIdx) {
    if (historyIndex + 1 < history.size()) {
        history.erase(history.begin() + historyIndex + 1, history.end());
    }

    HistoryStep step;
    step.isStructuralChange = true;
    step.oldFrames = oldFrames;
    step.newFrames = frames;
    step.oldCurrentFrame = oldFrameIdx;
    step.newCurrentFrame = currentFrameIndex;

    history.append(step);
    historyIndex++;

    if (history.size() > maxHistorySteps) {
        history.removeFirst();
        historyIndex--;
    }

    emit canUndoChanged(historyIndex >= 0);
    emit canRedoChanged(historyIndex + 1 < history.size());

    emit projectModified();
}

void ProjectModel::undo() {
    if (historyIndex < 0) return;

    const HistoryStep &step = history[historyIndex];

    if (step.isStructuralChange) {
        frames = step.oldFrames;
        currentFrameIndex = step.oldCurrentFrame;
    } else {
        QImage &layer = frames[step.frameIndex].layers[step.layerIndex];
        if (step.dirty.isValid()) {
            QPainter p(&layer);
            p.setCompositionMode(QPainter::CompositionMode_Source);
            p.drawImage(step.dirty.topLeft(), step.previousState);
        } else {
            layer = step.previousState;
        }
        currentFrameIndex = step.frameIndex;
        frames[currentFrameIndex].activeLayerIndex = step.layerIndex;
    }

    historyIndex--;

    syncUIAfterHistoryStep();

    emit canUndoChanged(historyIndex >= 0);
    emit canRedoChanged(historyIndex + 1 < history.size());
}

void ProjectModel::redo() {
    if (historyIndex + 1 >= history.size()) return;

    historyIndex++;
    const HistoryStep &step = history[historyIndex];

    if (step.isStructuralChange) {
        frames = step.newFrames;
        currentFrameIndex = step.newCurrentFrame;
    } else {
        QImage &layer = frames[step.frameIndex].layers[step.layerIndex];
        if (step.dirty.isValid()) {
            QPainter p(&layer);
            p.setCompositionMode(QPainter::CompositionMode_Source);
            p.drawImage(step.dirty.topLeft(), step.newState);
        } else {
            layer = step.newState;
        }
        currentFrameIndex = step.frameIndex;
        frames[currentFrameIndex].activeLayerIndex = step.layerIndex;
    }

    syncUIAfterHistoryStep();

    emit canUndoChanged(historyIndex >= 0);
    emit canRedoChanged(historyIndex + 1 < history.size());
}

bool ProjectModel::decodeProjectData(const QByteArray &data, bool &isRGBOut, QList<QList<QImage>> &framesOut) {
    QDataStream stream(data);

    QString header;
    stream >> header;

    if (header == "POD2D_V2") {
        stream >> isRGBOut;
    } else {
        isRGBOut = false;
        stream.device()->seek(0);
    }

    stream >> framesOut;
    return stream.status() == QDataStream::Ok && !framesOut.isEmpty();
}

bool ProjectModel::applyLoadedData(bool isRGBIn, const QList<QList<QImage>> &loadedFramesData) {
    if (loadedFramesData.isEmpty()) return false;

    isRGB = isRGBIn;

    frames.clear();
    frames.reserve(loadedFramesData.size());

    for (const QList<QImage> &layers : loadedFramesData) {
        Frame f;
        f.layers = layers;
        f.layerVisibility.fill(true, layers.size());
        f.activeLayerIndex = 0;
        f.visible = true;
        frames.append(f);
    }

    currentFrameIndex = 0;
    if (!frames.isEmpty() && !frames[0].layers.isEmpty()) {
        frames[0].activeLayerIndex = 0;
        CANVAS_WIDTH  = frames[0].layers[0].width();
        CANVAS_HEIGHT = frames[0].layers[0].height();
    }

    history.clear();
    historyIndex = -1;

    loadSettings();

    emit imageChanged(getPreviewImage());
    emit frameChanged(currentFrameIndex);
    emit layersListChanged();
    emit activeLayerChanged(getCurrentLayerIndex());
    emit framesListChanged();
    emit canUndoChanged(historyIndex >= 0);
    emit canRedoChanged(historyIndex + 1 < history.size());

    return true;
}

bool ProjectModel::canUndo() const {
    return historyIndex >= 0;
}

bool ProjectModel::loadProjectData(const QByteArray &data) {
    bool rgb = false;
    QList<QList<QImage>> loaded;
    if (!decodeProjectData(data, rgb, loaded)) return false;
    return applyLoadedData(rgb, loaded);
}

QByteArray ProjectModel::saveProjectData() const {
    QByteArray data;
    QDataStream stream(&data, QIODevice::WriteOnly);

    QList<QList<QImage>> framesData;
    framesData.reserve(frames.size());
    for (const Frame &f : frames) {
        framesData.append(f.layers);
    }

    stream << QString("POD2D_V2");
    stream << isRGB;
    stream << framesData;

    return data;
}

// ==========================================
// 6. ANIMATION AND UI
// ==========================================
bool ProjectModel::isPlaying() const {
    return playTimer && playTimer->isActive();
}

void ProjectModel::togglePlay() {
    if (playTimer->isActive()) {
        playTimer->stop();
        emit isPlayingChanged(false);
    } else {
        if (frames.size() <= 1) return;

        playTimer->start();

        emit isPlayingChanged(true);
    }
}

void ProjectModel::onPlayTimerTick() {
    int nextFrame = currentFrameIndex;
    int attempts = 0;
    do {
        nextFrame = (nextFrame + 1) % frames.size();
        attempts++;
    } while (!frames[nextFrame].visible && attempts < frames.size());
    setCurrentFrame(nextFrame);
}

void ProjectModel::notifyImageChanged() {
    emit imageChanged(getPreviewImage());
    emit layerThumbnailUpdated(getCurrentLayerIndex());
}

void ProjectModel::syncUIAfterHistoryStep() {
    emit framesListChanged();
    emit forceUIFrameSelection(currentFrameIndex);
    emit forceUILayerSelection(getCurrentLayerIndex());
    emit imageChanged(getPreviewImage());
    emit frameChanged(currentFrameIndex);
    emit activeLayerChanged(getCurrentLayerIndex());
    emit layersListChanged();
}
