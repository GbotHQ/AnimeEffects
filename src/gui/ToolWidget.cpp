#include "gui/ToolWidget.h"

#include "gui/KeyCommandMap.h"
#include "gui/QmlHost.h"
#include "gui/qml/FilterNames.h"
#include "gui/qml/QmlTheme.h"
#include "gui/qml/ToolViewModel.h"
#include "gui/theme/Colors.h"

#include "core/MaskKey.h"
#include "core/TimeKeyExpans.h"
#include "ctrl/TimeLineUtil.h"

#include <QQuickWidget>
#include <QQmlContext>
#include <QSettings>
#include <QUrl>
#include <QVBoxLayout>
#include <cmath>

namespace gui {

namespace {
// 236 fits the toolbox's seven 26px buttons on ONE row (7*26 + 6*2 = 194 of the 212 the
// 12px margins leave), where the widget dock's 172 wrapped the seventh onto a line of its
// own - the measured "mask brush sits alone at (22,156)". The scene adapts to any width it
// is given; the hint is what the dock opens at, and the minimum is where the row grid
// still holds (76px label + a slider + a 58px field).
const int kToolDockMinWidth = 200;
} // namespace

ToolWidget::ToolWidget(ViaPoint& aViaPoint,
                       KeyCommandMap& aKeyCommandMap,
                       const LocaleParam& aLocale,
                       const QSize& aSizeHint,
                       QWidget* aParent):
    QWidget(aParent),
    mViaPoint(aViaPoint),
    mSizeHint(aSizeHint),
    mDriver(),
    mDriverTool(ctrl::ToolType_TERM),
    meshFromFunction(false),
    mModel(),
    mTheme(),
    mQuick() {
    setFocusPolicy(Qt::NoFocus);
    setObjectName("toolWidget"); // the dock surface's QSS id
    setMinimumWidth(kToolDockMinWidth);
    setSizePolicy(QSizePolicy::MinimumExpanding, QSizePolicy::MinimumExpanding);

    mModel = new ToolViewModel(this);
    mAutoKeySlot = mViaPoint.onAutoKeyChanged.connect([this]() { pushParam(); });
    // Ctrl+I with the Mask tool in hand asks for the matte's edit; the properties dock owns it
    mModel->onInvertMaskRequested.connect([this]() { onInvertMaskRequested(); });
    mTheme = new QmlTheme(this);

    // The dock SPEAKS the user's bindings: the view strip's rotation tooltips and the
    // hint under the brush rows name the keys that are actually bound, and every one of
    // them is rebindable.
    ToolKeyHints hints;
    const auto text = [&aKeyCommandMap](const char* aName) {
        auto* key = aKeyCommandMap.get(QString::fromLatin1(aName));
        return key ? key->binding.text() : QString();
    };
    hints.brushSizeDecrease = text("BrushSizeDecrease");
    hints.brushSizeIncrease = text("BrushSizeIncrease");
    hints.brushHardnessDecrease = text("BrushHardnessDecrease");
    hints.brushHardnessIncrease = text("BrushHardnessIncrease");
    hints.swapMaskValue = text("SwapMaskValue");
    mModel->setKeyHints(hints);

    // ---- the scene -----------------------------------------------------------
    mQuick = new KeyForwardingQuickWidget(this);
    mQuick->setResizeMode(QQuickWidget::SizeRootObjectToView);
    mQuick->rootContext()->setContextProperty(QStringLiteral("toolModel"), mModel);
    mQuick->rootContext()->setContextProperty(QStringLiteral("theme"), mTheme);
    // QML's Qt.application.font is the PROCESS font; the dock's face comes from
    // LocaleParam and is applied to widgets through standard.ssa, so the scene needs it
    // explicitly to match 8pt Geist (or the locale override).
    mQuick->rootContext()->setContextProperty(QStringLiteral("uiFont"), qmlUiFont(aLocale));
    mQuick->setClearColor(theme::Colors::current().base);
    mQuick->setSource(QUrl(QStringLiteral("qrc:/AnimeEffects/Dialogs/qml/ToolsPanel.qml")));
    connect(mQuick, &QQuickWidget::statusChanged, this, [this](QQuickWidget::Status aStatus) {
        if (aStatus == QQuickWidget::Error) {
            for (const QQmlError& error : mQuick->errors())
                qWarning().noquote() << error.toString();
        }
    });

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(mQuick);

    // ---- the model's two-way wiring -----------------------------------------
    connect(mModel, &ToolViewModel::toolChanged, this, &ToolWidget::onModelToolChanged);
    // the mask editor's TARGET can move without the tool moving (a filter card's Paint switches a
    // Mask tool that is already up), so the "already painting this matte" state has its own signal
    connect(mModel, &ToolViewModel::maskChanged, this, [this]() { onMaskTargetChanged(); });
    connect(mModel, &ToolViewModel::changed, this, &ToolWidget::onParamUpdated);
    connect(mModel, &ToolViewModel::clearMaskRequested, this, [this]() {
        if (mDriver)
            mDriver->clearMask();
    });
    connect(mModel, &ToolViewModel::weightsActionRequested, this, &ToolWidget::onWeightsAction);
    connect(mModel, &ToolViewModel::ffdResetSelectedRequested, this, [this]() {
        if (mDriver && mDriver->ffdResetSelectedPoints()) {
            syncFFDState();
            onVisualUpdated();
        }
    });
    connect(mModel, &ToolViewModel::ffdResetDeformationRequested, this, [this]() {
        if (mDriver && mDriver->ffdResetDeformation()) {
            syncFFDState();
            onVisualUpdated();
        }
    });
    connect(mModel, &ToolViewModel::ffdSelectAllRequested, this, [this]() {
        if (mDriver && mDriver->ffdSelectAllPoints()) {
            syncFFDState();
            onVisualUpdated();
        }
    });
    connect(mModel, &ToolViewModel::ffdClearSelectionRequested, this, [this]() {
        if (mDriver && mDriver->ffdClearPointSelection()) {
            syncFFDState();
            onVisualUpdated();
        }
    });
    connect(mModel, &ToolViewModel::ffdSpacingRequested, this, [this](int aSpacing) {
        if (mDriver && mDriver->ffdSetImageSpacing(aSpacing)) {
            syncFFDState();
            onVisualUpdated();
        }
    });
    connect(mModel, &ToolViewModel::boneSelectRequested, this, [this](int aBoneId, bool aAdditive) {
        if (mDriver)
            mDriver->selectBone(aBoneId, aAdditive);
    });
    connect(mModel, &ToolViewModel::boneSelectRangeRequested, this, [this](int aBoneId, bool aAdditive) {
        if (mDriver)
            mDriver->selectBoneRange(aBoneId, aAdditive);
    });
    connect(mModel, &ToolViewModel::boneVisibilityRequested, this, [this](int aBoneId, bool aHidden) {
        if (mDriver)
            mDriver->setBoneHidden(aBoneId, aHidden);
    });
    connect(mModel, &ToolViewModel::boneLockRequested, this, [this](int aBoneId, bool aLocked) {
        if (mDriver)
            mDriver->setBoneLocked(aBoneId, aLocked);
    });
    connect(mModel, &ToolViewModel::boneShowAllRequested, this, [this]() {
        if (mDriver)
            mDriver->showAllBones();
    });
    connect(mModel, &ToolViewModel::boneUnlockAllRequested, this, [this]() {
        if (mDriver)
            mDriver->unlockAllBones();
    });
    connect(mModel, &ToolViewModel::boneHideUnselectedRequested, this, [this]() {
        if (mDriver)
            mDriver->hideUnselectedBones();
    });
    connect(mModel, &ToolViewModel::rigIssueSelected, this, [this](int aBoneId) {
        if (mDriver && aBoneId > 0)
            mDriver->selectBone(aBoneId);
    });
    connect(mModel, &ToolViewModel::poseBoneChannelRequested, this,
            [this](int aChannel, double aValue) {
        if (mDriver)
            mDriver->setPoseBoneChannel(aChannel, aValue);
    });
    connect(mModel, &ToolViewModel::boneRenameRequested, this, [this](const QString& aName) {
        if (mDriver) {
            mDriver->renameBone(mModel->selectedBoneId(), aName);
        }
    });
    connect(mModel, &ToolViewModel::boneRestPositionRequested, this,
            [this](int aComponent, double aValue) {
        if (!mDriver) return;
        const ctrl::BoneEditor::RestTransformState state =
            mDriver->boneEditor() ? mDriver->boneEditor()->selectedRestTransform()
                                  : ctrl::BoneEditor::RestTransformState();
        const double x = aComponent == 0 ? aValue : state.worldPos.x();
        const double y = aComponent == 1 ? aValue : state.worldPos.y();
        mDriver->setBoneWorldPosition(float(x), float(y));
    });
    connect(mModel, &ToolViewModel::boneRestRotationRequested, this, [this](double aValue) {
        if (mDriver)
            mDriver->setBoneLocalAngle(float(aValue));
    });
    connect(mModel, &ToolViewModel::boneEnvelopeRequested, this,
            [this](int aEnd, int aComponent, double aValue) {
        if (mDriver)
            mDriver->setBoneEnvelope(aEnd, aComponent, aValue);
    });
    connect(mModel, &ToolViewModel::boneRotateLimitRequested, this,
            [this](bool aEnabled, double aMinDeg, double aMaxDeg) {
        if (mDriver) {
            mDriver->setBoneRotateLimit(aEnabled, aMinDeg, aMaxDeg);
        }
    });
    connect(mModel, &ToolViewModel::boneCopyRotationRequested, this,
            [this](int aTargetBoneId, double aWeight, double aOffsetDeg) {
        if (mDriver) {
            mDriver->setBoneCopyRotation(aTargetBoneId, aWeight, aOffsetDeg);
        }
    });
    connect(mModel, &ToolViewModel::boneIkTargetRequested, this, [this](int aTargetBoneId) {
        if (mDriver) {
            mDriver->setBoneIkTarget(aTargetBoneId, mModel->boneIkChain());
        }
    });
    connect(mModel, &ToolViewModel::boneIkChainRequested, this, [this](int aChainLength) {
        if (mDriver) {
            mDriver->setBoneIkChain(aChainLength);
        }
    });
    connect(mModel, &ToolViewModel::boneIkPoleRequested, this, [this](int aTargetBoneId) {
        if (mDriver) {
            mDriver->setIkPoleTarget(aTargetBoneId);
        }
    });
    connect(mModel, &ToolViewModel::boneParentRequested, this, [this](int aParentBoneId) {
        if (mDriver) {
            mDriver->setBoneParent(aParentBoneId);
        }
    });
    connect(mModel, &ToolViewModel::boneSocketRequested, this, [this]() {
        if (mDriver) {
            mDriver->socketSelectionToBone();
        }
    });
    connect(mModel, &ToolViewModel::boneDuplicateRequested, this, [this]() {
        if (mDriver) {
            mDriver->duplicateBone();
        }
    });
    connect(mModel, &ToolViewModel::rigVariantSelectRequested, this, [this](int aIndex) {
        if (!mDriver) {
            return;
        }
        if (mDriverTool == ctrl::ToolType_Pose) {
            mDriver->keyRigVariant(aIndex);
        } else {
            mDriver->selectRigVariant(aIndex);
        }
    });
    connect(mModel, &ToolViewModel::rigVariantDuplicateRequested, this, [this]() {
        if (mDriver) {
            mDriver->duplicateRigVariant();
        }
    });
    connect(mModel, &ToolViewModel::rigVariantRemoveRequested, this, [this]() {
        if (mDriver) {
            mDriver->removeRigVariant();
        }
    });
    connect(mModel, &ToolViewModel::rigVariantRenameRequested, this,
            [this](const QString& aName) {
        if (mDriver) {
            mDriver->renameRigVariant(aName);
        }
    });
    connect(mModel, &ToolViewModel::rigVariantKeyRequested, this, [this](int aIndex) {
        if (mDriver) {
            mDriver->keyRigVariant(aIndex);
        }
    });
    connect(mModel, &ToolViewModel::posePresetApplyRequested, this, [this](int aIndex) {
        if (mDriver) {
            mDriver->applyPosePreset(aIndex);
        }
    });
    connect(mModel, &ToolViewModel::posePresetSaveRequested, this, [this](const QString& aName) {
        if (mDriver) {
            mDriver->savePosePreset(aName);
        }
    });
    connect(mModel, &ToolViewModel::posePresetDeleteRequested, this, [this](int aIndex) {
        if (mDriver) {
            mDriver->deletePosePreset(aIndex);
        }
    });
    connect(mModel, &ToolViewModel::posePresetUpdateRequested, this, [this](int aIndex) {
        if (mDriver) {
            mDriver->updatePosePreset(aIndex);
        }
    });
    connect(mModel, &ToolViewModel::poseKeyWholeRequested, this, [this]() {
        if (mDriver) {
            mDriver->keyWholePose();
        }
    });
    connect(mModel, &ToolViewModel::poseResetRequested, this, [this]() {
        if (mDriver) {
            mDriver->resetPose();
        }
    });
    connect(mModel, &ToolViewModel::poseCopyRequested, this, [this]() {
        if (mDriver) {
            mDriver->copyPose();
        }
    });
    connect(mModel, &ToolViewModel::posePasteRequested, this, [this]() {
        if (mDriver) {
            mDriver->pastePose();
        }
    });

    // ---- key bindings -------------------------------------------------------
    // The tool-selection bindings press the toolbox's own buttons through the model, so
    // a bound key and a click take exactly the same route.
    struct Selection {
        const char* command;
        ctrl::ToolType type;
    };
    static const Selection kSelections[] = {
        {"SelectCursor", ctrl::ToolType_Cursor}, {"SelectSRT", ctrl::ToolType_SRT},
        {"SelectBone", ctrl::ToolType_Bone},     {"SelectPose", ctrl::ToolType_Pose},
        {"SelectMesh", ctrl::ToolType_Mesh},     {"SelectFFD", ctrl::ToolType_FFD},
    };
    for (const Selection& selection : kSelections) {
        auto* key = aKeyCommandMap.get(QString::fromLatin1(selection.command));
        if (!key)
            continue;
        const ctrl::ToolType type = selection.type;
        key->addListener([this, type]() { mModel->activate(int(type)); });
    }
    {
        const auto notch = [this, &aKeyCommandMap](const char* aCommand, int aSizeSteps, int aHardnessSteps) {
            auto* key = aKeyCommandMap.get(QString::fromLatin1(aCommand));
            if (!key)
                return;
            key->addListener([this, aSizeSteps, aHardnessSteps]() { adjustBrush(aSizeSteps, aHardnessSteps); });
        };
        notch("BrushSizeIncrease", +1, 0);
        notch("BrushSizeDecrease", -1, 0);
        notch("BrushHardnessIncrease", 0, +1);
        notch("BrushHardnessDecrease", 0, -1);
    }
    if (auto* key = aKeyCommandMap.get(QStringLiteral("InvertMask"))) {
        // GUARDED ON THE TOOL, like the value swap: Ctrl+I is the image editor's invert and means
        // nothing without a matte in hand.
        key->addListener([this]() {
            if (ctrl::ToolType(mModel->tool()) == ctrl::ToolType_Mask)
                mModel->invertMask();
        });
    }
    if (auto* key = aKeyCommandMap.get(QStringLiteral("SwapMaskValue"))) {
        // GUARDED ON THE TOOL: the mask's value swap is only meaningful while the mask
        // brush is in hand, so X stays free for every other tool (and for anything bound
        // to it later). This is the painter's X - the one key that swaps the two inks.
        key->addListener([this]() {
            if (ctrl::ToolType(mModel->tool()) == ctrl::ToolType_Mask)
                mModel->swapMaskValue();
        });
    }
}

ToolWidget::~ToolWidget() {
    mViaPoint.onAutoKeyChanged.disconnect(mAutoKeySlot);
    // The scene binds to the model and theme context objects. Tear it down first, as
    // every dialog shell here does, so teardown never re-reads a destroyed context
    // property.
    delete mQuick;
    mQuick = nullptr;
}

void ToolWidget::setDriver(ctrl::Driver* aDriver) {
    // LIFETIME: MainWindow detaches every consumer (this call with nullptr) BEFORE
    // DriverHolder destroys the outgoing driver, so this pointer is either null or
    // live. The slot id is still simply replaced rather than disconnected through the
    // old signal: that keeps a future caller that hands over after a teardown from
    // reaching into freed memory (the crash this code first shipped).
    mWeightsSlot = util::SlotId();
    mBoneListSlot = util::SlotId();
    mPosePresetSlot = util::SlotId();
    mFFDSlot = util::SlotId();

    mDriver = aDriver;
    mDriverTool = ctrl::ToolType_TERM;
    mModel->setDriverActive(aDriver != nullptr);

    if (!mDriver) {
        mModel->setFFDState(ctrl::FFDViewState());
        mModel->setWeightsState(ctrl::bone::WeightState());
        mModel->setBoneRows(QVariantList(), 0);
        mModel->setPosePresets(QStringList(), false);
        mModel->setRigVariants(QStringList(), -1, false);
        // No target, no fields: this is also what clears the chooser when a project
        // closes (the model keeps its remembered preference for the next document).
        refreshMaskTargets();
        return;
    }

    // Connected before setTool: creating the Bone editor already announces
    // its (empty) selection.
    mWeightsSlot = mDriver->onBoneWeightsStateChanged.connect([this]() { syncWeightsState(); });
    mBoneListSlot = mDriver->onBoneListChanged.connect([this]() { syncBoneList(); });
    mPosePresetSlot = mDriver->onPosePresetsChanged.connect([this]() { syncPosePresets(); });
    mFFDSlot = mDriver->onFFDStateChanged.connect([this]() {
        syncFFDState();
        // Edit-points selection/reset/key state changes while the cursor is on
        // the canvas: repaint the overlay without waiting for an unrelated event.
        emit onVisualUpdated();
    });
    // The tool the model remembers (the dock keeps it across projects, which is what
    // the widget did) is what the new driver starts on.
    mDriverTool = ctrl::ToolType(mModel->tool());
    mDriver->setTool(mDriverTool);
    syncSRTGroupMode();
    // setTool moves the driver's target for the tools that resolve one (the Bone
    // editor's rig owner, the Mask tool's tree selection), and the mask chooser is a
    // function of that target. Settle the chooser BEFORE the push: the reconciliation
    // emits `changed`, whose handler pushes the corrected param itself.
    refreshMaskTargets();
    pushParam();
    syncWeightsState();
    syncBoneList();
    syncPosePresets();
    syncFFDState();
}

void ToolWidget::onSelectionChanged(core::ObjectNode*) {
    syncSRTGroupMode();
    refreshMaskTargets();
    syncFFDState();
}

void ToolWidget::syncSRTGroupMode() {
    if (!mModel) {
        return;
    }
    bool group = false;
    if (mDriver && mDriver->toolType() == ctrl::ToolType_SRT) {
        if (const ctrl::SRTEditor* editor = mDriver->srtEditor()) {
            group = editor->targetNodes().size() >= 2;
        }
    }
    mModel->setSRTGroupMode(group);
}

void ToolWidget::onFrameUpdated() {
    refreshMaskTargets();
    syncFFDState();
}

void ToolWidget::refreshMaskTargets() {
    core::Project* project = mViaPoint.project();
    core::ObjectNode* target = mDriver ? mDriver->currentTarget() : nullptr;
    core::TimeLine* line = target ? target->timeLine() : nullptr;
    const int frame = project ? project->animator().currentFrame().get() : 0;
    const QSize canvas = project ? project->attribute().imageSize() : QSize();

    QVector<MaskField> fields;
    QString empty = QCoreApplication::translate(
        "gui::ToolViewModel", "Select a layer to paint a mask."
    );
    if (target && line) {
        const bool hasContent = target->type() == core::ObjectType_Layer
                                    ? !line->current().areaTextureSize().isEmpty()
                                    : !canvas.isEmpty();
        if (!hasContent) {
            empty = QCoreApplication::translate(
                "gui::ToolViewModel", "This layer has no image or canvas to mask."
            );
        } else {
            bool hasFilter = false;
            bool hasEnabledFilter = false;
            for (const core::FilterEntry& entry : line->filters()) {
                if (!core::isFilterType(entry.type))
                    continue;
                hasFilter = true;
                if (!entry.enabled)
                    continue;
                hasEnabledFilter = true;
                const QString lane = filterDisplayName(entry.type);
                if (lane.isEmpty())
                    continue;
                MaskField amount;
                amount.kind = ctrl::MaskTargetKind_FilterInput;
                amount.lane = entry.type;
                amount.channel = core::FilterMaskChannel_Amount;
                amount.label = QCoreApplication::translate("gui::ToolViewModel", "%1 amount").arg(lane);
                fields.append(amount);
                // The value is generic; the CONSUMER is not. Wave is the only filter
                // that reads a time-offset field today (LayerNode/FolderNode).
                if (entry.type == core::TimeKeyType_Wave) {
                    MaskField offset = amount;
                    offset.channel = core::FilterMaskChannel_TimeOffset;
                    offset.label = QCoreApplication::translate("gui::ToolViewModel", "%1 time offset").arg(lane);
                    fields.append(offset);
                }
            }

            // A matte is paintable only where a key exists to write (the base value,
            // or a key at this frame). Between keys the field is blended and read-only.
            if (core::MaskKey* key = ctrl::TimeLineUtil::maskKeyForPaint(*target, frame)) {
                if (key->data().isValid()) {
                    MaskField matte;
                    matte.kind = ctrl::MaskTargetKind_LayerMask;
                    matte.lane = core::TimeKeyType_TERM;
                    matte.channel = core::FilterMaskChannel_Amount;
                    matte.label = QCoreApplication::translate("gui::ToolViewModel", "Layer mask");
                    fields.append(matte);
                }
            }

            if (!fields.isEmpty()) {
                empty.clear();
            } else if (line->baseValue(core::TimeKeyType_Mask)
                       || !line->map(core::TimeKeyType_Mask).isEmpty()) {
                empty = QCoreApplication::translate(
                    "gui::ToolViewModel", "Key the mask at this frame to paint it."
                );
            } else if (hasFilter && !hasEnabledFilter) {
                empty = QCoreApplication::translate(
                    "gui::ToolViewModel", "Enable a filter to paint its mask."
                );
            } else if (hasFilter) {
                empty = QCoreApplication::translate(
                    "gui::ToolViewModel", "There is no mask to paint on this layer at this frame."
                );
            } else {
                empty = QCoreApplication::translate(
                    "gui::ToolViewModel", "Add a filter or a mask in Properties first."
                );
            }
        }
    }
    mModel->setMaskFields(fields, empty);
}

void ToolWidget::syncPosePresets() {
    if (mDriver && mDriver->posePresetsAvailable()) {
        mModel->setPosePresets(mDriver->posePresetNames(), true);
        mModel->setRigVariants(mDriver->rigVariantNames(), mDriver->rigVariantIndex(), false);
    } else {
        mModel->setPosePresets(QStringList(), false);
        mModel->setRigVariants(QStringList(), -1, false);
    }
}

void ToolWidget::syncBoneList() {
    QVariantList rows;
    const auto appendRows = [&rows](const QVector<ctrl::bone::RigBoneRow>& aSource) {
        for (const ctrl::bone::RigBoneRow& row : aSource) {
            QVariantMap map;
            map.insert(QStringLiteral("id"), row.id);
            map.insert(QStringLiteral("name"), row.name);
            map.insert(QStringLiteral("depth"), row.depth);
            map.insert(QStringLiteral("selected"), row.selected);
            map.insert(QStringLiteral("ikDriven"), row.ikDriven);
            map.insert(QStringLiteral("ikUnreachable"), row.ikUnreachable);
            map.insert(QStringLiteral("ikText"),
                       row.hasIkTarget
                           ? (row.ikUnreachable ? QStringLiteral("IK!")
                                                : (row.ikWeight < 0.999f
                                                       ? QStringLiteral("IK %1%").arg(
                                                             int(std::lround(row.ikWeight * 100.0f)))
                                                       : QStringLiteral("IK %1").arg(row.ikChainLength)))
                           : QString());
            map.insert(QStringLiteral("hidden"), row.hidden);
            map.insert(QStringLiteral("hiddenByAncestor"), row.hiddenByAncestor);
            map.insert(QStringLiteral("locked"), row.locked);
            map.insert(QStringLiteral("displayEditable"), row.displayEditable);
            rows.append(map);
        }
    };

    if (mDriver && mDriver->toolType() == ctrl::ToolType_Pose && mDriver->poseEditor()) {
        appendRows(mDriver->poseEditor()->boneRows());
        mModel->setBoneRows(rows, mDriver->poseEditor()->selectedBoneId());
        mModel->setPoseClipboardState(
            mDriver->poseEditor()->canCopyPose(), mDriver->poseEditor()->canPastePose()
        );
        mModel->setBoneRestState(false, 0.0, 0.0, 0.0);
        mModel->setBoneEnvelopeState(false, 0.0, 0.0, 0.0, 0.0);
        const ctrl::PoseEditor::PoseChannelState pose =
            mDriver->poseEditor()->selectedPoseChannels();
        QString poseBoneName;
        for (const QVariant& value : rows) {
            const QVariantMap map = value.toMap();
            if (map.value(QStringLiteral("id")).toInt() == mDriver->poseEditor()->selectedBoneId()) {
                poseBoneName = map.value(QStringLiteral("name")).toString();
                break;
            }
        }
        mModel->setPoseBoneState(
            pose.hasBone, poseBoneName, pose.editable, pose.supportsTransform,
            pose.rotateDeg, pose.translate.x(), pose.translate.y(),
            pose.scale.x(), pose.scale.y()
        );
        mModel->setPoseIkWeightState(
            pose.hasBone && pose.hasIkConstraint && !pose.hidden && !pose.locked,
            pose.ikWeight
        );
        mModel->setRigHealth(false, QVariantList());
        mModel->setLegacyRigState(false, 0);
        mModel->setBoneLimitState(false, false, -180.0, 180.0);
        mModel->setBoneCopyState(false, 0, 1.0, 0.0, QVariantList());
        mModel->setBoneIkState(false, 0, QVariantList());
        mModel->setBoneIkPoleState(false, 0, QVariantList());
        mModel->setBoneParentState(false, 0, QVariantList());
        mModel->setBoneSocketState(false, false);
        mModel->setBoneDuplicateState(false);
        mModel->setRigVariants(
            mDriver->rigVariantNames(), mDriver->rigVariantIndex(), false
        );
        return;
    }

    if (mDriver && mDriver->boneEditor()) {
        appendRows(mDriver->boneEditor()->boneRows());
        mModel->setBoneRows(rows, mDriver->boneEditor()->selectedBoneId());
        mModel->setPoseBoneState(false, QString(), false, false, 0.0, 0.0, 0.0, 1.0, 1.0);
        mModel->setPoseIkWeightState(false, 1.0);
        mModel->setPoseClipboardState(false, false);
        mModel->setBoneRestState(false, 0.0, 0.0, 0.0);
        mModel->setBoneEnvelopeState(false, 0.0, 0.0, 0.0, 0.0);
        const bool hasRestRig = mDriver->boneEditor()->hasRestRig();
        const ctrl::BoneEditor::RestTransformState rest =
            mDriver->boneEditor()->selectedRestTransform();
        mModel->setBoneRestState(
            hasRestRig && rest.hasBone, rest.worldPos.x(), rest.worldPos.y(), rest.localAngleDeg
        );
        const ctrl::BoneEditor::EnvelopeState envelope =
            mDriver->boneEditor()->selectedBoneEnvelope();
        mModel->setBoneEnvelopeState(
            hasRestRig && envelope.hasEnvelope,
            envelope.start.x(), envelope.start.y(), envelope.end.x(), envelope.end.y()
        );
        QVariantList issues;
        for (const core::Skeleton::ValidationIssue& issue :
             mDriver->boneEditor()->validationIssues()) {
            QVariantMap map;
            const char* severity = issue.severity == core::Skeleton::IssueSeverity::Error
                ? "error"
                : issue.severity == core::Skeleton::IssueSeverity::Warning ? "warning" : "info";
            map.insert(QStringLiteral("severity"), QString::fromLatin1(severity));
            map.insert(QStringLiteral("message"), issue.message);
            map.insert(QStringLiteral("boneId"), issue.boneId);
            issues.append(map);
        }
        mModel->setRigHealth(hasRestRig, issues);
        mModel->setLegacyRigState(
            mDriver->boneEditor()->isLegacyMultiRig(),
            mDriver->boneEditor()->legacyBoneKeyCount()
        );
        const ctrl::BoneEditor::RotateLimitState limit =
            mDriver->boneEditor()->selectedRotateLimit();
        mModel->setBoneLimitState(limit.hasBone, limit.enabled, limit.minDeg, limit.maxDeg);

        const ctrl::BoneEditor::CopyRotationState follow =
            mDriver->boneEditor()->selectedCopyRotation();
        QVariantList bones;
        for (const ctrl::BoneEditor::BoneRow& row : mDriver->boneEditor()->boneRows()) {
            QVariantMap bone;
            bone.insert(QStringLiteral("id"), row.id);
            bone.insert(QStringLiteral("name"), row.name);
            bones.append(bone);
        }
        mModel->setBoneCopyState(
            follow.hasBone, follow.targetBoneId, follow.weight, follow.offsetDeg, bones
        );
        const ctrl::BoneEditor::IkState ik = mDriver->boneEditor()->selectedIk();
        mModel->setBoneIkState(hasRestRig && ik.hasBone, ik.targetBoneId, bones);
        const ctrl::BoneEditor::IkPoleState pole = mDriver->boneEditor()->selectedIkPole();
        mModel->setBoneIkPoleState(pole.hasConstraint, pole.targetBoneId, bones);
        const ctrl::BoneEditor::BoneParentState parent =
            mDriver->boneEditor()->selectedBoneParent();
        mModel->setBoneParentState(parent.hasBone, parent.parentBoneId, bones);
        mModel->setBoneSocketState(
            hasRestRig && mDriver->boneEditor()->selectedBoneId() > 0,
            mDriver->boneEditor()->hasPaintSelection()
        );
        mModel->setBoneDuplicateState(
            hasRestRig && mDriver->boneEditor()->selectedBoneId() > 0
        );
        mModel->setRigVariants(
            mDriver->rigVariantNames(), mDriver->rigVariantIndex(), hasRestRig
        );
    } else {
        mModel->setBoneRows(QVariantList(), 0);
        mModel->setPoseBoneState(false, QString(), false, false, 0.0, 0.0, 0.0, 1.0, 1.0);
        mModel->setPoseIkWeightState(false, 1.0);
        mModel->setPoseClipboardState(false, false);
        mModel->setBoneRestState(false, 0.0, 0.0, 0.0);
        mModel->setBoneEnvelopeState(false, 0.0, 0.0, 0.0, 0.0);
        mModel->setRigHealth(false, QVariantList());
        mModel->setLegacyRigState(false, 0);
        mModel->setBoneLimitState(false, false, -180.0, 180.0);
        mModel->setBoneCopyState(false, 0, 1.0, 0.0, QVariantList());
        mModel->setBoneIkState(false, 0, QVariantList());
        mModel->setBoneIkPoleState(false, 0, QVariantList());
        mModel->setBoneParentState(false, 0, QVariantList());
        mModel->setBoneSocketState(false, false);
        mModel->setBoneDuplicateState(false);
        mModel->setPosePresets(QStringList(), false);
        mModel->setRigVariants(QStringList(), -1, false);
    }
}

void ToolWidget::syncFFDState() {
    ctrl::FFDViewState state;
    if (mDriver && mDriver->ffdEditor()) {
        state = mDriver->ffdEditor()->panelState();
    }
    mModel->setFFDState(state);
}

void ToolWidget::syncWeightsState() {
    ctrl::bone::WeightState state;
    if (mDriver && mDriver->boneEditor()) {
        state = mDriver->boneEditor()->weightsState();
    }
    mModel->setWeightsState(state);
}

void ToolWidget::onWeightsAction(int aAction) {
    if (!mDriver)
        return;

    QString error;
    switch (ToolViewModel::WeightAction(aAction)) {
    case ToolViewModel::WeightAction_Bake: mDriver->bakeBoneWeights(false, &error); break;
    case ToolViewModel::WeightAction_Rebake: mDriver->bakeBoneWeights(true, &error); break;
    case ToolViewModel::WeightAction_Revert: mDriver->revertBoneWeights(&error); break;
    case ToolViewModel::WeightAction_Clear: mDriver->clearBoneWeights(&error); break;
    case ToolViewModel::WeightAction_Prune: mDriver->pruneBoneWeights(&error); break;
    default: return;
    }
    syncWeightsState();
    onVisualUpdated();
}

void ToolWidget::onModelToolChanged(int aOldType, int aNewType) {
    if (!mDriver)
        return;

    const ctrl::ToolType oldType = ctrl::ToolType(aOldType);
    const ctrl::ToolType newType = ctrl::ToolType(aNewType);
    // FINALIZE FIRST: that is what commits a gesture still in flight, and setTool
    // destroys the editor that holds it.
    if (oldType != ctrl::ToolType_TERM)
        onFinalizeTool(oldType);

    mDriver->setTool(newType);
    mDriverTool = newType;
    onToolChanged(newType);
    syncSRTGroupMode();

    QSettings settings;
    const auto autoshowmesh = settings.value("generalsettings/tools/autoshowmesh");
    if (autoshowmesh.isValid() && autoshowmesh.toBool()) {
        if (newType != ctrl::ToolType_FFD) {
            if (meshFromFunction) {
                meshFromFunction = false;
                showHideMesh(false);
            }
        } else {
            showHideMesh(true);
        }
    }

    // The editor is brand new, so the panel's param has to reach it: this is the same
    // "push it again after the switch" rule the widget version needed for the mask
    // editor, and it applies to every tool for the same reason.
    pushParam();
    // THE DRIVER'S TARGET FOLLOWS THE TOOL, and the mask chooser is derived from that
    // target: the Bone tool resolves a rig owner, the Mask tool edits the tree's
    // representative. Re-derive the chooser from the new target; when that re-aims
    // the brush it emits `changed`, whose handler pushes the corrected param over the
    // one just pushed.
    refreshMaskTargets();
    syncWeightsState();
    syncFFDState();
    onVisualUpdated();
}

void ToolWidget::showHideMesh(bool aShow) {
    if (viewSetting().showLayerMesh && aShow && !meshFromFunction)
        return;
    if (aShow)
        meshFromFunction = true;
    // The view setting is the window's state now (ViewSettingsModel), but this
    // convenience belongs to the FFD tool: it turns the mesh on when the tool is
    // picked and off again when it leaves. Write the one setting, then announce it
    // through the same signal the viewport has always consumed.
    if (viewSetting().showLayerMesh == aShow)
        return;
    viewSetting().showLayerMesh = aShow;
    onViewSettingChanged(viewSetting());
}

void ToolWidget::beginMaskPaint(core::TimeKeyType aLane, core::FilterMaskChannel aChannel) {
    // the model is the authority for the target: select it, then press the tool so the
    // whole switch goes through the normal route
    mModel->beginFilterMaskPaint(aLane, aChannel);
    // ...and PUSH THE PARAM whether or not the tool changed: the editor is created by
    // the switch, so a panel filled in BEFORE it would otherwise leave the freshly
    // created editor on the default parameter - measured once as a stroke that painted
    // nothing at all (the editor still thought it was writing another lane's mask).
    // updateParam is idempotent, so the second push after a switch costs nothing.
    onParamUpdated();
}

bool ToolWidget::maskPaintingLayerMask() const {
    return mModel ? mModel->maskPaintingLayerMask() : false;
}

bool ToolWidget::maskToolActive() const { return mModel && mModel->maskToolActive(); }

core::TimeKeyType ToolWidget::maskLane() const {
    return mModel ? mModel->maskLane() : core::TimeKeyType_TERM;
}

core::FilterMaskChannel ToolWidget::maskChannel() const {
    return mModel ? mModel->maskChannel() : core::FilterMaskChannel_Amount;
}

void ToolWidget::beginLayerMaskPaint() {
    mModel->beginLayerMaskPaint();
    onParamUpdated(); // see beginMaskPaint: the editor is created by the switch
}

void ToolWidget::setBrushDialValues(double aRadius, double aHardness) {
    // THE DIAL'S VALUES GO STRAIGHT INTO THE MODEL, in the brush's own units: the size is the
    // radius in content pixels and the level is 0..1. Both setters clamp to the field's limits and
    // ignore a write that changes nothing, so a move inside the clamp costs no signal.
    if (!mModel)
        return;
    mModel->brush()->setRadius(aRadius);
    mModel->brush()->setHardness(aHardness);
}

double ToolWidget::brushRadiusMin() const {
    return mModel ? mModel->brush()->radiusMin() : ctrl::kBrushRadiusMin;
}

double ToolWidget::brushRadiusMax() const {
    return mModel ? mModel->brush()->radiusMax() : ctrl::kBrushRadiusMax;
}

void ToolWidget::adjustBrush(int aSizeSteps, int aHardnessSteps) {
    // the ACTIVE tool's brush: the rows are shared, but each tool owns its own
    // BrushParam, so the step goes to the one on screen (the model decides which)
    mModel->adjustBrush(aSizeSteps, aHardnessSteps);
}

const ctrl::BrushParam* ToolWidget::activeBrush() const {
    return mModel ? mModel->activeBrush() : nullptr;
}

void ToolWidget::setMaskValue(float aValue) {
    if (ctrl::ToolType(mModel->tool()) != ctrl::ToolType_Mask)
        return;
    mModel->sampleMaskValue(double(aValue));
}

void ToolWidget::onParamUpdated() {
    pushParam();
    syncWeightsState();
    syncFFDState();
    onVisualUpdated();
}

void ToolWidget::pushParam() {
    if (!mDriver)
        return;
    // Driver::updateParam ASSERTS that its editor matches its own tool, so a push is
    // only ever made for the tool the driver was last given. They agree by construction
    // (onModelToolChanged switches before anything can be pushed), and this guard is
    // what keeps a future reordering a no-op instead of a crash.
    if (mDriverTool != ctrl::ToolType(mModel->tool()))
        return;

    switch (mDriverTool) {
    case ctrl::ToolType_SRT: {
        mModel->setSRTAutoKey(mViaPoint.autoKey());
        ctrl::SRTParam param = mModel->srtParam();
        param.autoKey = mViaPoint.autoKey();
        mDriver->updateParam(param);
        break;
    }
    case ctrl::ToolType_Bone: mDriver->updateParam(mModel->boneParam()); break;
    case ctrl::ToolType_Pose: {
        ctrl::PoseParam param = mModel->poseParam();
        param.autoKey = mViaPoint.autoKey();
        mDriver->updateParam(param);
        break;
    }
    case ctrl::ToolType_FFD: mDriver->updateParam(mModel->ffdParam()); break;
    case ctrl::ToolType_Mesh: mDriver->updateParam(mModel->meshParam()); break;
    case ctrl::ToolType_Mask: mDriver->updateParam(mModel->maskParam()); break;
    default: break;
    }
}

void ToolWidget::refreshTheme() {
    mTheme->refresh();
    if (mQuick)
        mQuick->setClearColor(theme::Colors::current().base);
}

} // namespace gui
