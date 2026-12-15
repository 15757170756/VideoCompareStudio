#include "ui/ui_text.h"
#include "ui/inspector_panel.h"

#include <QCheckBox>
#include <QColor>
#include <QAbstractItemView>
#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QSignalBlocker>
#include <QStandardItemModel>
#include <QTabWidget>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QHeaderView>
#include <QVBoxLayout>

extern "C" {
#include <libavutil/pixfmt.h>
}
#include <QHBoxLayout>

namespace vcs {

InspectorPanel::InspectorPanel(QWidget* parent)
    : QWidget(parent)
{
    // Do not force a wide inspector: it is hosted in a scroll area so small
    // logical desktops (high DPI scaling) can still reach the timeline.
    setMinimumWidth(180);
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(8, 8, 8, 8);
    root->setSpacing(6);

    auto* heading = new QLabel(uiText("INSPECTOR"), this);
    heading->setStyleSheet("font-weight: 700; color: #d8dee9; letter-spacing: 1px;");
    root->addWidget(heading);

    sourceCountLabel_ = new QLabel(uiText("0 / 8 sources loaded"), this);
    sourceCountLabel_->setStyleSheet("color: #9aa5b5;");
    root->addWidget(sourceCountLabel_);

    auto* tabs = new QTabWidget(this);
    root->addWidget(tabs, 1);

    // Compare tab
    auto* compareTab = new QWidget(tabs);
    auto* compareLayout = new QVBoxLayout(compareTab);
    auto* compareForm = new QFormLayout();
    compareMode_ = new QComboBox(compareTab);
    compareMode_->addItems({
        uiText("Grid"), uiText("Split"), uiText("Wipe"), uiText("Overlay"), uiText("Blink"), uiText("Difference (preview)")
    });
    referenceSource_ = new QComboBox(compareTab);
    targetSource_ = new QComboBox(compareTab);
    for (int i = 0; i < 8; ++i) {
        const QString label = QString(QChar(static_cast<ushort>('A' + i)));
        referenceSource_->addItem(label, i);
        targetSource_->addItem(label, i);
    }
    targetSource_->setCurrentIndex(1);
    compareForm->addRow(uiText("Display mode"), compareMode_);
    compareForm->addRow(uiText("Reference"), referenceSource_);
    compareForm->addRow(uiText("Candidate"), targetSource_);
    compareLayout->addLayout(compareForm);

    abFlickerCheck_ = new QCheckBox(
        uiText("A/B Flicker (hold Shift)"), compareTab);
    abFlickerCheck_->setChecked(true);
    abFlickerCheck_->setToolTip(
        uiText("While Shift is held, the Reference tile temporarily displays the Candidate "
        "source at the same master-clock time. Releasing Shift restores the Reference."));
    compareLayout->addWidget(abFlickerCheck_);

    abPreviewCheck_ = new QCheckBox(
        uiText("Show Candidate in Reference (persistent)"), compareTab);
    abPreviewCheck_->setToolTip(
        uiText("Keyboard-free alternative to holding Shift: while checked, the Reference tile "
        "shows the Candidate frame. Used for accessibility and automated verification."));
    connect(abPreviewCheck_, &QCheckBox::toggled,
            this, &InspectorPanel::abPreviewChanged);
    compareLayout->addWidget(abPreviewCheck_);

    auto* wipeLabel = new QLabel(uiText("Wipe position · 50%"), compareTab);
    wipeSlider_ = new QSlider(Qt::Horizontal, compareTab);
    wipeSlider_->setRange(0, 100);
    wipeSlider_->setValue(50);
    compareLayout->addWidget(wipeLabel);
    compareLayout->addWidget(wipeSlider_);

    auto* opacityLabel = new QLabel(uiText("Overlay opacity · 50%"), compareTab);
    opacitySlider_ = new QSlider(Qt::Horizontal, compareTab);
    opacitySlider_->setRange(0, 100);
    opacitySlider_->setValue(50);
    compareLayout->addWidget(opacityLabel);
    compareLayout->addWidget(opacitySlider_);

    auto* compareNote = new QLabel(
        uiText("Wipe / Overlay / Blink / Difference compare the selected candidate against "
        "the reference. Difference subtracts in linear light and reports MAE/PSNR, "
        "but it is computed from the 8-bit SDR preview, not a bit-depth-accurate "
        "HDR measurement. HDR input is tone-mapped to SDR BT.709 for this preview."),
        compareTab);
    compareNote->setWordWrap(true);
    compareNote->setStyleSheet("color: #8491a3; font-size: 10px;");
    compareLayout->addWidget(compareNote);
    compareLayout->addStretch(1);
    tabs->addTab(compareTab, uiText("Compare"));

    // Per-source start frame controls
    auto* syncTab = new QWidget(tabs);
    auto* syncLayout = new QVBoxLayout(syncTab);
    auto* syncHelp = new QLabel(
        uiText("Set the display-order frame at which each source should begin. "
        "The application scans decoded frames, so this also works for VFR sources."),
        syncTab);
    syncHelp->setWordWrap(true);
    syncHelp->setStyleSheet("color: #9aa5b5; font-size: 10px;");
    syncLayout->addWidget(syncHelp);

    auto* frameTable = new QTableWidget(8, 2, syncTab);
    frameTable->setHorizontalHeaderLabels({uiText("Source"), uiText("Start frame")});
    frameTable->verticalHeader()->setVisible(false);
    frameTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    frameTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    frameTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    frameTable->setSelectionMode(QAbstractItemView::NoSelection);
    startFrameSpins_.reserve(8);
    for (int i = 0; i < 8; ++i) {
        auto* sourceLabel = new QLabel(QString(QChar(static_cast<ushort>('A' + i))), frameTable);
        sourceLabel->setAlignment(Qt::AlignCenter);
        frameTable->setCellWidget(i, 0, sourceLabel);
        auto* spin = new QSpinBox(frameTable);
        spin->setRange(0, 100000000);
        spin->setValue(0);
        spin->setSuffix(uiText(" fr"));
        spin->setKeyboardTracking(false);
        frameTable->setCellWidget(i, 1, spin);
        startFrameSpins_.append(spin);
    }
    syncLayout->addWidget(frameTable, 1);
    auto* applyFrames = new QPushButton(uiText("Apply start frames"), syncTab);
    syncLayout->addWidget(applyFrames);
    tabs->addTab(syncTab, uiText("Sync"));

    // View transform controls
    auto* viewTab = new QWidget(tabs);
    auto* viewLayout = new QVBoxLayout(viewTab);
    linkViewsCheck_ = new QCheckBox(uiText("Link zoom and pan across all sources"), viewTab);
    linkViewsCheck_->setChecked(true);
    viewLayout->addWidget(linkViewsCheck_);
    auto* viewHelp = new QLabel(
        uiText("Mouse wheel: zoom the source under the pointer. Drag while zoomed: pan. "
        "When Link is enabled, the same normalized view is applied to all eight "
        "sources. Turn it off to independently align each source (for example, "
        "move every crop to the same face). Right-click a video to reset that view."),
        viewTab);
    viewHelp->setWordWrap(true);
    viewHelp->setStyleSheet("color: #9aa5b5; font-size: 10px;");
    viewLayout->addWidget(viewHelp);
    auto* nativeRoi = new QCheckBox(uiText("Full-resolution ROI preview"), viewTab);
    nativeRoi->setToolTip(uiText("Keep source pixels when zooming software previews and the selected comparison pair. Costs more memory and conversion time."));
    viewLayout->addWidget(nativeRoi);
    connect(nativeRoi, &QCheckBox::toggled, this, &InspectorPanel::fullResolutionRoiChanged);
    auto* resetViews = new QPushButton(uiText("Reset all views"), viewTab);
    viewLayout->addWidget(resetViews);
    viewLayout->addStretch(1);
    tabs->addTab(viewTab, uiText("View"));

    // HDR / color control panel. HDR PQ/HLG preview is tone-mapped to SDR BT.709
    // by the media layer (FFmpeg libplacebo). The controls below are preferences
    // only: HDR output, target peak and Dolby Vision / CUVA processing are not
    // implemented yet.
    auto* colorTab = new QWidget(tabs);
    auto* colorLayout = new QVBoxLayout(colorTab);
    displayHdrLabel_ = new QLabel(uiText("Display: probing…"), colorTab);
    displayHdrLabel_->setWordWrap(true);
    displayHdrLabel_->setStyleSheet("color: #9aa5b5; font-size: 10px;");
    colorLayout->addWidget(displayHdrLabel_);
    auto* colorForm = new QFormLayout();
    hdrOutput_ = new QComboBox(colorTab);
    hdrOutput_->addItems({uiText("Auto (monitor)"), "SDR BT.709", "HDR scRGB FP16", "HDR10 PQ"});
    toneMap_ = new QComboBox(colorTab);
    toneMap_->addItems({uiText("Auto / metadata-aware"), "BT.2390", uiText("BT.2446 Method A"), "Hable", "Mobius",
                       uiText("DJI Dolby Vision · PotPlayer SDR reference")});
    toneMap_->setItemData(5, uiText("BT.2446 Method A and mpv-equivalent gamma and saturation on the native D3D11 P8.4 HLG base layer."),
                          Qt::ToolTipRole);
    targetPeak_ = new QSpinBox(colorTab);
    targetPeak_->setRange(80, 10000);
    targetPeak_->setValue(600);
    targetPeak_->setSuffix(uiText(" nits"));
    colorForm->addRow(uiText("Output mode"), hdrOutput_);
    colorForm->addRow(uiText("Tone mapping"), toneMap_);
    colorForm->addRow(uiText("Target peak"), targetPeak_);
    colorLayout->addLayout(colorForm);
    auto* inputHeading = new QLabel(uiText("INPUT SIGNALS"), colorTab);
    inputHeading->setStyleSheet("font-weight: 700; color: #cbd5e1; margin-top: 8px;");
    colorLayout->addWidget(inputHeading);
    colorSourceTable_ = new QTableWidget(8, 5, colorTab);
    colorSourceTable_->setHorizontalHeaderLabels({uiText("Src"), uiText("Signal"), uiText("Transfer"), uiText("Primaries"), uiText("Format")});
    colorSourceTable_->verticalHeader()->setVisible(false);
    colorSourceTable_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    colorSourceTable_->horizontalHeader()->setStretchLastSection(true);
    colorSourceTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    colorSourceTable_->setSelectionMode(QAbstractItemView::NoSelection);
    // Scroll by pixel: the old item-based mode jumped a whole row/column and
    // made the horizontal scrollbar feel like a coarse left/right toggle.
    colorSourceTable_->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    colorSourceTable_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    colorSourceTable_->setWordWrap(false);
    colorSourceTable_->setMaximumHeight(230);
    colorLayout->addWidget(colorSourceTable_);
    hdrStatusLabel_ = new QLabel(
        uiText("SDR preview maps HDR (PQ/HLG) to BT.709. The DJI reference preset uses the "
        "P8.4 HLG base layer without Dolby Vision RPU on native D3D11 SDR preview."),
        colorTab);
    hdrStatusLabel_->setWordWrap(true);
    hdrStatusLabel_->setStyleSheet("color: #e0b66b; font-size: 10px;");
    colorLayout->addWidget(hdrStatusLabel_);
    colorLayout->addStretch(1);
    tabs->addTab(colorTab, uiText("Color"));

    connect(compareMode_, &QComboBox::currentIndexChanged, this, [this] { emitCompareSettings(); });
    connect(referenceSource_, &QComboBox::currentIndexChanged, this, [this] { emitCompareSettings(); });
    connect(targetSource_, &QComboBox::currentIndexChanged, this, [this] { emitCompareSettings(); });
    connect(abFlickerCheck_, &QCheckBox::toggled,
            this, &InspectorPanel::abFlickerEnabledChanged);
    connect(wipeSlider_, &QSlider::valueChanged, this, [this, wipeLabel](int value) {
        wipeLabel->setText(uiText("Wipe position · %1%").arg(value));
        emitCompareSettings();
    });
    connect(opacitySlider_, &QSlider::valueChanged, this, [this, opacityLabel](int value) {
        opacityLabel->setText(uiText("Overlay opacity · %1%").arg(value));
        emitCompareSettings();
    });
    connect(applyFrames, &QPushButton::clicked, this, [this] {
        emit startFramesApplyRequested(startFrameValues());
    });
    connect(linkViewsCheck_, &QCheckBox::toggled, this, &InspectorPanel::linkViewsChanged);
    connect(resetViews, &QPushButton::clicked, this, &InspectorPanel::resetViewsRequested);
    connect(hdrOutput_, &QComboBox::currentIndexChanged, this, [this] { emitHdrSettings(); });
    connect(toneMap_, &QComboBox::currentIndexChanged, this, [this] { emitHdrSettings(); });
    connect(targetPeak_, &QSpinBox::valueChanged, this, [this] { emitHdrSettings(); });

    emitCompareSettings();
    emitHdrSettings();
}

void InspectorPanel::setSourceCount(int count)
{
    sourceCountLabel_->setText(uiText("%1 / 8 sources loaded").arg(count));
    if (abFlickerCheck_) {
        abFlickerCheck_->setEnabled(count >= 2);
    }
}

void InspectorPanel::setLinkViews(bool linked)
{
    if (!linkViewsCheck_) {
        return;
    }
    const QSignalBlocker blocker(linkViewsCheck_);
    linkViewsCheck_->setChecked(linked);
}

void InspectorPanel::setDisplayHdrInfo(const QString& text, bool hdrAvailable)
{
    if (displayHdrLabel_) {
        displayHdrLabel_->setText(text);
    }
    if (!hdrOutput_) {
        return;
    }
    if (auto* model = qobject_cast<QStandardItemModel*>(hdrOutput_->model())) {
        for (int row = 2; row < model->rowCount(); ++row) {
            if (QStandardItem* item = model->item(row)) {
                item->setEnabled(hdrAvailable);
            }
        }
    }
}

void InspectorPanel::setSlotMedia(
    const std::array<MediaMetadata, 8>& media,
    const std::array<bool, 8>& loaded)
{
    int loadedCount = 0;
    for (bool isLoaded : loaded) {
        if (isLoaded) ++loadedCount;
    }
    setSourceCount(loadedCount);

    for (int row = 0; row < 8; ++row) {
        for (int column = 0; column < 5; ++column) {
            delete colorSourceTable_->takeItem(row, column);
        }
        if (!loaded[static_cast<std::size_t>(row)]) {
            startFrameSpins_[row]->setEnabled(false);
            startFrameSpins_[row]->setToolTip(QString());
            continue;
        }

        startFrameSpins_[row]->setEnabled(true);
        const MediaMetadata& item = media[static_cast<std::size_t>(row)];
        startFrameSpins_[row]->setToolTip(item.fileName);
        const QString slot = QString(QChar(static_cast<ushort>('A' + row)));
        QString signal;
        QString signalTip;
        if (item.isHdr) {
            signal = QStringLiteral("HDR");
            signalTip = QStringLiteral("HDR transfer function detected in the stream.");
        } else if (item.colorTransfer == AVCOL_TRC_BT709
                   || item.colorTransfer == AVCOL_TRC_IEC61966_2_1) {
            signal = QStringLiteral("SDR · BT.709");
            signalTip = QStringLiteral("Standard dynamic range with a BT.709/sRGB transfer tag.");
        } else if (item.colorTransfer == AVCOL_TRC_UNSPECIFIED) {
            signal = QStringLiteral("SDR · tag missing");
            signalTip = QStringLiteral(
                "No colour-transfer tag in the stream; treated as SDR. "
                "This is not an error, just missing metadata.");
        } else {
            signal = QStringLiteral("SDR");
            signalTip = QStringLiteral("Standard dynamic range.");
        }
        QString trc = QStringLiteral("TRC #%1").arg(item.colorTransfer);
        switch (static_cast<AVColorTransferCharacteristic>(item.colorTransfer)) {
        case AVCOL_TRC_BT709: trc = QStringLiteral("BT.709"); break;
        case AVCOL_TRC_SMPTE2084: trc = QStringLiteral("PQ / ST2084"); break;
        case AVCOL_TRC_ARIB_STD_B67: trc = QStringLiteral("HLG"); break;
        case AVCOL_TRC_IEC61966_2_1: trc = QStringLiteral("sRGB"); break;
        default: break;
        }
        if (item.isHdr) {
            signal = QStringLiteral("HDR · %1").arg(trc);
        }
        if (item.dvProfile > 0) {
            signal += QStringLiteral(" · DV P%1").arg(item.dvProfile);
            signalTip += QStringLiteral(
                " Dolby Vision profile %1, level %2, EL %3, compatibility id %4.")
                .arg(item.dvProfile)
                .arg(item.dvLevel)
                .arg(item.dvElPresent ? QStringLiteral("present") : QStringLiteral("absent"))
                .arg(item.dvCompatibilityId);
        }
        QString primaries = QStringLiteral("Primaries #%1").arg(item.colorPrimaries);
        switch (static_cast<AVColorPrimaries>(item.colorPrimaries)) {
        case AVCOL_PRI_BT709: primaries = QStringLiteral("BT.709"); break;
        case AVCOL_PRI_BT2020: primaries = QStringLiteral("BT.2020"); break;
        case AVCOL_PRI_SMPTE432: primaries = QStringLiteral("P3-D65"); break;
        default: break;
        }
        const QString format = QStringLiteral("%1-bit %2")
            .arg(item.bitDepth).arg(item.chromaSubsampling.isEmpty()
                ? QStringLiteral("chroma?") : item.chromaSubsampling);
        const QString values[] = {slot, signal, trc, primaries, format};
        for (int column = 0; column < 5; ++column) {
            auto* cell = new QTableWidgetItem(values[column]);
            if (column == 1) {
                cell->setToolTip(signalTip);
                if (item.isHdr) {
                    cell->setForeground(QColor("#8fc7ff"));
                }
            }
            colorSourceTable_->setItem(row, column, cell);
        }
    }
}

void InspectorPanel::resetStartFrameValues()
{
    for (auto* spin : startFrameSpins_) {
        const QSignalBlocker blocker(spin);
        spin->setValue(0);
    }
}

void InspectorPanel::setCompareSlots(int reference, int target)
{
    const QSignalBlocker r(referenceSource_), t(targetSource_);
    referenceSource_->setCurrentIndex(referenceSource_->findData(reference));
    targetSource_->setCurrentIndex(targetSource_->findData(target));
}

QVector<qint64> InspectorPanel::startFrameValues() const
{
    QVector<qint64> values;
    values.reserve(startFrameSpins_.size());
    for (const auto* spin : startFrameSpins_) {
        values.append(spin->value());
    }
    return values;
}

void InspectorPanel::emitCompareSettings()
{
    emit compareSettingsChanged(
        compareMode_->currentIndex(),
        referenceSource_->currentData().toInt(),
        targetSource_->currentData().toInt(),
        static_cast<double>(wipeSlider_->value()) / 100.0,
        static_cast<double>(opacitySlider_->value()) / 100.0);
}

void InspectorPanel::emitHdrSettings()
{
    emit hdrSettingsChanged(
        hdrOutput_->currentIndex(),
        targetPeak_->value(),
        toneMap_->currentIndex());
}

} // namespace vcs
