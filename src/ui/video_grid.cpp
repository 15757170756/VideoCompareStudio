#include "ui/video_grid.h"
#include "ui/video_tile.h"

#include "render/d3d11_context.h"

#include <QGridLayout>

namespace vcs {

VideoGrid::VideoGrid(D3D11Context* context, QWidget* parent)
    : QWidget(parent)
{
    auto* grid = new QGridLayout(this);
    grid->setContentsMargins(4, 4, 4, 4);
    grid->setSpacing(6);

    for (int index = 0; index < 8; ++index) {
        auto* tile = new VideoTile(index, context, this);
        tile->setViewTransformCallback([this](int slotIndex, const ViewTransform& transform) {
            onTileViewTransformChanged(slotIndex, transform);
        });
        tiles_.append(tile);
        grid->addWidget(tile, index / 4, index % 4);
        grid->setRowStretch(index / 4, 1);
        grid->setColumnStretch(index % 4, 1);
    }
}

void VideoGrid::setMediaItems(const QVector<MediaMetadata>& items)
{
    clear();
    const int count = qMin(items.size(), tiles_.size());
    for (int index = 0; index < count; ++index) {
        tiles_[index]->setMedia(items[index]);
    }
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

void VideoGrid::clearComparisonImages()
{
    for (int i = 0; i < tiles_.size(); ++i) {
        comparisonImages_[static_cast<std::size_t>(i)] = {};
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

void VideoGrid::onTileViewTransformChanged(int slotIndex, const ViewTransform& transform)
{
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
