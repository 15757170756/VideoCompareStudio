#include "ui/video_grid.h"
#include "ui/video_tile.h"

#include "render/d3d11_context.h"

#include <QGridLayout>

namespace vcs {

VideoGrid::VideoGrid(D3D11Context* context, QWidget* parent)
    : QWidget(parent)
{
    auto* grid = new QGridLayout(this);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setSpacing(0);

    for (int index = 0; index < 8; ++index) {
        auto* tile = new VideoTile(index, context, this);
        tile->setClickCallback([this, index] { emit tileClicked(index); });
        tile->setPointerHoverCallback([this, index](const QPointF& position, bool inside) {
            if (pointerHoverCallback_) pointerHoverCallback_(inside ? index : -1, position, inside);
        });
        tile->setViewTransformCallback([this](int slotIndex, const ViewTransform& transform) {
            onTileViewTransformChanged(slotIndex, transform);
        });
        tile->setFileDropCallback([this](int slotIndex, const QString& path) {
            emit fileDropped(slotIndex, path);
        });
        tiles_.append(tile);
    }
    setActiveTileCount(2);
}

void VideoGrid::setPointerHoverCallback(std::function<void(int, const QPointF&, bool)> callback)
{
    pointerHoverCallback_ = std::move(callback);
}

bool VideoGrid::sourcePixelAt(int slotIndex, const QPointF& position, int* sourceX, int* sourceY) const
{
    if (slotIndex < 0 || slotIndex >= tiles_.size()) return false;
    return tiles_[slotIndex]->sourcePixelAt(position, sourceX, sourceY);
}

void VideoGrid::setCompareSelection(int first, int second)
{
    for (int slot = 0; slot < tiles_.size(); ++slot) {
        tiles_[slot]->setCompareSelected(slot == first || slot == second);
    }
}

void VideoGrid::setSoloTile(int slot)
{
    soloTile_ = slot;
    setActiveTileCount(activeTileCount_);
}

void VideoGrid::setFullscreen(bool fullscreen)
{
    fullscreen_ = fullscreen;
    for (auto* tile : tiles_) {
        tile->setBorderless(fullscreen_ || fillMode_);
    }
}

void VideoGrid::releasePresentation()
{
    sourceFrames_.fill({});
    clearComparisonImages();
    for (auto* tile : tiles_) tile->releasePresentation();
}

QRect VideoGrid::tileRect(int slot) const
{
    if (slot < 0 || slot >= activeTileCount_ || !tiles_[slot]->isVisible()) return {};
    return tiles_[slot]->geometry();
}

void VideoGrid::setActiveTileCount(int count)
{
    activeTileCount_ = qBound(1, count, 8);
    auto* grid = qobject_cast<QGridLayout*>(layout());
    if (!grid) {
        return;
    }

    const bool solo = soloTile_ >= 0 && soloTile_ < activeTileCount_;
    int rows = 1;
    int columns = 1;
    if (solo || activeTileCount_ == 1) {
        rows = 1; columns = 1;
    } else if (activeTileCount_ == 2) {
        rows = 1; columns = 2;
    } else if (activeTileCount_ == 3) {
        rows = 1; columns = 3;
    } else if (activeTileCount_ == 4) {
        rows = 2; columns = 2;
    } else if (activeTileCount_ <= 6) {
        rows = 2; columns = 3;
    } else {
        rows = 2; columns = 4;
    }

    for (int row = 0; row < 2; ++row) {
        grid->setRowStretch(row, row < rows ? 1 : 0);
    }
    for (int column = 0; column < 4; ++column) {
        grid->setColumnStretch(column, column < columns ? 1 : 0);
    }

    // Re-adding an existing widget moves it to the new cell; do not remove it
    // first, otherwise accessibility trees can accumulate stale duplicates.
    for (int index = 0; index < tiles_.size(); ++index) {
        if (solo ? index == soloTile_ : index < activeTileCount_) {
            grid->addWidget(tiles_[index], solo ? 0 : index / columns, solo ? 0 : index % columns);
            tiles_[index]->show();
        } else {
            tiles_[index]->hide();
        }
    }
}

int VideoGrid::activeTileCount() const
{
    return activeTileCount_;
}

void VideoGrid::setTileMedia(int slotIndex, const MediaMetadata& metadata)
{
    if (slotIndex < 0 || slotIndex >= tiles_.size()) {
        return;
    }
    tiles_[slotIndex]->setMedia(metadata);
}

void VideoGrid::clearTile(int slotIndex)
{
    if (slotIndex < 0 || slotIndex >= tiles_.size()) {
        return;
    }
    sourceFrames_[static_cast<std::size_t>(slotIndex)].reset();
    comparisonImages_[static_cast<std::size_t>(slotIndex)] = {};
    tiles_[slotIndex]->clear();
    tiles_[slotIndex]->clearComparisonImage();
}

void VideoGrid::setFrame(int slotIndex, const DecodedFramePtr& frame)
{
    if (slotIndex < 0 || slotIndex >= tiles_.size()) {
        return;
    }

    sourceFrames_[static_cast<std::size_t>(slotIndex)] = frame;
    refreshTileDisplay(slotIndex);

    // While Shift is held, every newly decoded candidate frame is also presented
    // in the reference tile. No decoder seek, frame copy or re-decode is needed.
    if (abSwapActive_ && slotIndex == abCandidateSlot_) {
        refreshTileDisplay(abReferenceSlot_);
    }
}

void VideoGrid::setPlaybackStatus(int slotIndex, const QString& status)
{
    if (slotIndex >= 0 && slotIndex < tiles_.size()) {
        tiles_[slotIndex]->setPlaybackStatus(status);
    }
}

void VideoGrid::setComparisonImage(int slotIndex, const QImage& image)
{
    if (slotIndex < 0 || slotIndex >= tiles_.size()) {
        return;
    }
    comparisonImages_[static_cast<std::size_t>(slotIndex)] = image;
    refreshTileDisplay(slotIndex);
}

void VideoGrid::setComparisonPair(
    int slotIndex, const QImage& reference, const QImage& candidate,
    int mode, double wipePosition, double overlayOpacity, bool blinkShowCandidate,
    ViewTransform referenceView, ViewTransform candidateView)
{
    comparisonReferenceTransform_ = referenceView;
    comparisonCandidateTransform_ = candidateView;
    if (slotIndex < 0 || slotIndex >= tiles_.size()) {
        return;
    }
    gpuComparisonActive_ = true;
    gpuComparisonSlot_ = slotIndex;
    gpuComparisonReference_ = reference;
    gpuComparisonCandidate_ = candidate;
    gpuComparisonWipe_ = wipePosition;
    gpuComparisonMode_ = mode;
    gpuComparisonOpacity_ = overlayOpacity;
    gpuComparisonBlink_ = blinkShowCandidate;
    comparisonImages_[static_cast<std::size_t>(slotIndex)] = {};
    tiles_[slotIndex]->setComparisonPair(
        reference, candidate, mode, wipePosition, overlayOpacity, blinkShowCandidate, referenceView, candidateView);
}

void VideoGrid::clearComparisonImages()
{
    gpuComparisonActive_ = false;
    gpuComparisonSlot_ = -1;
    gpuComparisonReference_ = {};
    gpuComparisonCandidate_ = {};
    for (int i = 0; i < tiles_.size(); ++i) {
        comparisonImages_[static_cast<std::size_t>(i)] = {};
        tiles_[i]->clearComparisonPair();
        refreshTileDisplay(i);
    }
}

void VideoGrid::setABComparePair(int referenceSlot, int candidateSlot)
{
    if (referenceSlot == abReferenceSlot_ && candidateSlot == abCandidateSlot_) {
        return;
    }
    const int previousReference = abReferenceSlot_;
    if (abSwapActive_) {
        setABSwapActive(false);
        refreshTileDisplay(previousReference);
    }

    abReferenceSlot_ = referenceSlot;
    abCandidateSlot_ = candidateSlot;
    if (abReferenceSlot_ < 0 || abReferenceSlot_ >= tiles_.size()
        || abCandidateSlot_ < 0 || abCandidateSlot_ >= tiles_.size()
        || abReferenceSlot_ == abCandidateSlot_) {
        abSwapActive_ = false;
    }
    refreshTileDisplay(abReferenceSlot_);
    if (abCandidateSlot_ != abReferenceSlot_) {
        refreshTileDisplay(abCandidateSlot_);
    }
}

void VideoGrid::setABSwapActive(bool active)
{
    const bool canSwap = abReferenceSlot_ >= 0 && abReferenceSlot_ < tiles_.size()
        && abCandidateSlot_ >= 0 && abCandidateSlot_ < tiles_.size()
        && abReferenceSlot_ != abCandidateSlot_;
    const bool next = active && canSwap;
    if (abSwapActive_ == next) {
        return;
    }

    if (next) {
        // In independent-view mode, the Reference tile temporarily adopts the
        // Candidate's crop/pan so the A/B flicker compares the same aligned ROI.
        // The Reference's own transform is restored on key release.
        if (!linkedViews_) {
            abSavedReferenceView_ = tiles_[abReferenceSlot_]->viewTransform();
            abSavedReferenceViewValid_ = true;
            tiles_[abReferenceSlot_]->setViewTransform(
                tiles_[abCandidateSlot_]->viewTransform());
        }
        abSwapActive_ = true;
    } else {
        abSwapActive_ = false;
        if (!linkedViews_ && abSavedReferenceViewValid_) {
            tiles_[abReferenceSlot_]->setViewTransform(abSavedReferenceView_);
        }
        abSavedReferenceViewValid_ = false;
    }
    refreshTileDisplay(abReferenceSlot_);
}

bool VideoGrid::abSwapActive() const
{
    return abSwapActive_;
}

void VideoGrid::refreshTileDisplay(int slotIndex)
{
    if (slotIndex < 0 || slotIndex >= tiles_.size()) {
        return;
    }

    if (abSwapActive_ && slotIndex == abReferenceSlot_) {
        const auto& candidateFrame = sourceFrames_[static_cast<std::size_t>(abCandidateSlot_)];
        if (candidateFrame) {
            // The temporary A/B image takes precedence over Wipe/Overlay output
            // while the modifier key is held.
            tiles_[slotIndex]->clearComparisonImage();
            tiles_[slotIndex]->setFrame(candidateFrame);
            return;
        }
    }

    tiles_[slotIndex]->setFrame(sourceFrames_[static_cast<std::size_t>(slotIndex)]);
    if (gpuComparisonActive_ && slotIndex == gpuComparisonSlot_) {
        tiles_[slotIndex]->setComparisonPair(
            gpuComparisonReference_, gpuComparisonCandidate_, gpuComparisonMode_,
            gpuComparisonWipe_, gpuComparisonOpacity_, gpuComparisonBlink_, comparisonReferenceTransform_, comparisonCandidateTransform_);
        return;
    }
    const QImage& comparison = comparisonImages_[static_cast<std::size_t>(slotIndex)];
    if (!comparison.isNull()) {
        tiles_[slotIndex]->setComparisonImage(comparison);
    } else {
        tiles_[slotIndex]->clearComparisonImage();
    }
}

void VideoGrid::setLinkedViews(bool linked)
{
    linkedViews_ = linked;
    if (linkedViews_) {
        // Once views are re-linked, retain the common transform when A/B ends
        // instead of restoring a stale pre-link Reference crop.
        abSavedReferenceViewValid_ = false;
        for (auto* tile : tiles_) {
            tile->setViewTransform(lastLinkedTransform_);
        }
    }
}

bool VideoGrid::linkedViews() const
{
    return linkedViews_;
}

void VideoGrid::resetAllViews()
{
    lastLinkedTransform_ = {};
    for (auto* tile : tiles_) {
        tile->setViewTransform(ViewTransform{});
    }
}

void VideoGrid::setViewTransform(int slotIndex, const ViewTransform& transform)
{
    if (slotIndex >= 0 && slotIndex < tiles_.size()) {
        tiles_[slotIndex]->setViewTransform(transform);
        if (linkedViews_) {
            lastLinkedTransform_ = transform;
            for (int i = 0; i < tiles_.size(); ++i) {
                if (i != slotIndex) {
                    tiles_[i]->setViewTransform(transform);
                }
            }
        }
    }
}

ViewTransform VideoGrid::viewTransform(int slotIndex) const
{
    if (slotIndex < 0 || slotIndex >= tiles_.size()) {
        return {};
    }
    return tiles_[slotIndex]->viewTransform();
}

void VideoGrid::setTileHdrOutputPreference(int slotIndex, int mode)
{
    if (slotIndex >= 0 && slotIndex < tiles_.size() && tiles_[slotIndex]) {
        tiles_[slotIndex]->setHdrOutputPreference(mode);
    }
}

qint64 VideoGrid::frameCount() const
{
    qint64 total = 0;
    for (VideoTile* tile : tiles_) {
        if (tile) total += tile->frameCount();
    }
    return total;
}

QSize VideoGrid::previewContentSize(int slotIndex) const
{
    if (slotIndex < 0 || slotIndex >= tiles_.size()) return {};
    return tiles_[slotIndex]->previewContentSize();
}

void VideoGrid::presentImmediately(int slotIndex)
{
    if (slotIndex >= 0 && slotIndex < tiles_.size()) tiles_[slotIndex]->presentImmediately();
}

void VideoGrid::setTileDisplayName(int slotIndex, const QString& name)
{
    if (slotIndex >= 0 && slotIndex < tiles_.size()) tiles_[slotIndex]->setDisplayName(name);
}

VideoHudText VideoGrid::tileHudText(int slotIndex) const
{
    return slotIndex >= 0 && slotIndex < tiles_.size() ? tiles_[slotIndex]->hudText() : VideoHudText{};
}

int VideoGrid::hdrActiveCount() const
{
    int count = 0;
    for (VideoTile* tile : tiles_) {
        if (tile && tile->hdrOutputActive()) {
            ++count;
        }
    }
    return count;
}

bool VideoGrid::anyHdrOutputRejected() const
{
    for (VideoTile* tile : tiles_) {
        if (tile && tile->hdrOutputRejected()) return true;
    }
    return false;
}

void VideoGrid::setFillMode(bool fill)
{
    if (fillMode_ == fill) return;
    fillMode_ = fill;
    for (VideoTile* tile : tiles_) {
        if (tile) {
            tile->setBorderless(fullscreen_ || fillMode_);
            tile->setFillMode(fill);
        }
    }
}

void VideoGrid::setOverlayEnabled(bool enabled)
{
    overlayEnabled_ = enabled;
    for (VideoTile* tile : tiles_) {
        if (tile) tile->setOverlayEnabled(enabled);
    }
}

void VideoGrid::setPlaybackActive(int slotIndex, bool active)
{
    if (slotIndex >= 0 && slotIndex < tiles_.size()) tiles_[slotIndex]->setPlaybackActive(active);
}

void VideoGrid::onTileViewTransformChanged(int slotIndex, const ViewTransform& transform)
{
    const QString readout = slotIndex >= 0 && slotIndex < tiles_.size()
        ? tiles_[slotIndex]->scaleReadout() : QString();
    if (!readout.isEmpty()) {
        emit viewTransformReadout(readout);
    }
    lastLinkedTransform_ = transform;
    if (abSwapActive_ && !linkedViews_) {
        if (slotIndex == abReferenceSlot_) {
            // The Reference tile is temporarily showing Candidate, so edits made
            // there belong to Candidate's independent view.
            tiles_[abCandidateSlot_]->setViewTransform(transform);
        } else if (slotIndex == abCandidateSlot_) {
            // Also mirror Candidate-tile edits into the temporary A/B display.
            tiles_[abReferenceSlot_]->setViewTransform(transform);
        }
    }
    if (!linkedViews_) {
        return;
    }
    for (auto* tile : tiles_) {
        // The source tile already has this transform; applying it again is harmless.
        tile->setViewTransform(transform);
    }
}

void VideoGrid::clear()
{
    abSwapActive_ = false;
    abSavedReferenceViewValid_ = false;
    for (std::size_t i = 0; i < sourceFrames_.size(); ++i) {
        sourceFrames_[i].reset();
        comparisonImages_[i] = {};
    }
    for (auto* tile : tiles_) {
        tile->clear();
        tile->clearComparisonImage();
    }
    resetAllViews();
}

} // namespace vcs
