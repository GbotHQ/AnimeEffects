#ifndef GUI_QML_INSPECTORVIEWMODEL_H
#define GUI_QML_INSPECTORVIEWMODEL_H

#include <QColor>
#include <QObject>
#include <QImage>
#include <QVariantList>
#include <QVector>

#include "core/ObjectNode.h"
#include "core/Project.h"
#include "util/Signaler.h"
#include "util/LinkPointer.h"
#include "gui/prop/prop_KeyAccessor.h"
#include "ctrl/prop/PropertyLiveSession.h"

namespace gui {

class InspectorRowModel;
class FilterStackModel;
class ViaPoint;

// The widget-free model behind PropertiesPanel.qml: a fixed set of property rows
// plus one filter stack, driven by the selected target set. Every document edit
// goes through ctrl::prop; this class owns the target list, the multi-target
// aggregates (mixed values, key states, scope notes) and the session lifecycle.
class InspectorViewModel: public QObject {
    Q_OBJECT

    Q_PROPERTY(InspectorRowModel* move READ move CONSTANT)
    Q_PROPERTY(InspectorRowModel* rotate READ rotate CONSTANT)
    Q_PROPERTY(InspectorRowModel* scale READ scale CONSTANT)
    Q_PROPERTY(InspectorRowModel* shear READ shear CONSTANT)
    Q_PROPERTY(InspectorRowModel* depth READ depth CONSTANT)
    Q_PROPERTY(InspectorRowModel* opacity READ opacity CONSTANT)
    Q_PROPERTY(InspectorRowModel* image READ image CONSTANT)
    Q_PROPERTY(InspectorRowModel* pose READ pose CONSTANT)
    Q_PROPERTY(InspectorRowModel* ffd READ ffd CONSTANT)
    Q_PROPERTY(FilterStackModel* filters READ filters CONSTANT)

    // ---- the node's MATTE (core::MaskKey), aggregated over the target set ----
    Q_PROPERTY(bool maskPresent READ maskPresent NOTIFY changed)
    Q_PROPERTY(bool maskPresenceMixed READ maskPresenceMixed NOTIFY changed)
    Q_PROPERTY(bool maskKeyed READ maskKeyed NOTIFY changed)
    Q_PROPERTY(bool maskHasKeyAtFrame READ maskHasKeyAtFrame NOTIFY changed)
    Q_PROPERTY(QString maskKeyState READ maskKeyState NOTIFY changed)
    Q_PROPERTY(QString maskKeyStateDetails READ maskKeyStateDetails NOTIFY changed)
    Q_PROPERTY(QString maskScopeNote READ maskScopeNote NOTIFY changed)
    Q_PROPERTY(bool maskThumbnailVisible READ maskThumbnailVisible NOTIFY changed)
    Q_PROPERTY(int maskKeyCount READ maskKeyCount NOTIFY changed)
    Q_PROPERTY(int maskRevision READ maskRevision NOTIFY changed)
    Q_PROPERTY(int currentFrame READ frame NOTIFY changed)

    Q_PROPERTY(bool hasTarget READ hasTarget NOTIFY changed)
    Q_PROPERTY(int targetCount READ targetCount NOTIFY changed)
    Q_PROPERTY(QString selectionSummary READ selectionSummary NOTIFY changed)
    // Compatibility derived flag: true when more than one node is selected.
    Q_PROPERTY(bool multipleSelection READ multipleSelection NOTIFY changed)
    Q_PROPERTY(QString multipleSelectionText READ multipleSelectionText CONSTANT)
    Q_PROPERTY(bool playbackActive READ playbackActive NOTIFY changed)
    Q_PROPERTY(bool maskPaintActive READ maskPaintActive NOTIFY maskPaintStateChanged)
    Q_PROPERTY(bool maskPaintIsFilter READ maskPaintIsFilter NOTIFY maskPaintStateChanged)
    Q_PROPERTY(int maskPaintLane READ maskPaintLane NOTIFY maskPaintStateChanged)
    Q_PROPERTY(int maskPaintChannel READ maskPaintChannel NOTIFY maskPaintStateChanged)

    Q_PROPERTY(QString blendLabel READ blendLabel CONSTANT)
    Q_PROPERTY(QString clippedLabel READ clippedLabel CONSTANT)
    Q_PROPERTY(QString centroidLabel READ centroidLabel CONSTANT)
    Q_PROPERTY(QString pathLabel READ pathLabel CONSTANT)
    Q_PROPERTY(QString smoothLabel READ smoothLabel CONSTANT)
    Q_PROPERTY(QString smoothTooltip READ smoothTooltip CONSTANT)
    Q_PROPERTY(QString centerLabel READ centerLabel CONSTANT)
    Q_PROPERTY(QString meshCellLabel READ meshCellLabel CONSTANT)
    Q_PROPERTY(QString meshCellTooltip READ meshCellTooltip CONSTANT)
    Q_PROPERTY(QString shearTooltip READ shearTooltip CONSTANT)
    Q_PROPERTY(QVariantList blendOptions READ blendOptions CONSTANT)
    Q_PROPERTY(int blendIndex READ blendIndex NOTIFY changed)
    Q_PROPERTY(bool blendMixed READ blendMixed NOTIFY changed)
    Q_PROPERTY(bool blendVisible READ blendVisible NOTIFY changed)
    Q_PROPERTY(bool blendEnabled READ blendEnabled NOTIFY changed)
    Q_PROPERTY(bool clipped READ clipped NOTIFY changed)
    Q_PROPERTY(bool clippedMixed READ clippedMixed NOTIFY changed)
    Q_PROPERTY(bool clippedVisible READ clippedVisible NOTIFY changed)
    Q_PROPERTY(bool clippedEnabled READ clippedEnabled NOTIFY changed)
    Q_PROPERTY(QString blendScopeNote READ blendScopeNote NOTIFY changed)
    Q_PROPERTY(QString clippedScopeNote READ clippedScopeNote NOTIFY changed)

    Q_PROPERTY(double translateMin READ translateMin CONSTANT)
    Q_PROPERTY(double translateMax READ translateMax CONSTANT)
    Q_PROPERTY(double rotateMin READ rotateMin CONSTANT)
    Q_PROPERTY(double rotateMax READ rotateMax CONSTANT)
    Q_PROPERTY(double scaleMin READ scaleMin CONSTANT)
    Q_PROPERTY(double scaleMax READ scaleMax CONSTANT)
    Q_PROPERTY(double shearMin READ shearMin CONSTANT)
    Q_PROPERTY(double shearMax READ shearMax CONSTANT)
    Q_PROPERTY(int imageCellMin READ imageCellMin CONSTANT)
    Q_PROPERTY(int imageCellMax READ imageCellMax CONSTANT)
    Q_PROPERTY(double blurMax READ blurMax CONSTANT)
    Q_PROPERTY(double blurAngleMin READ blurAngleMin CONSTANT)
    Q_PROPERTY(double blurAngleMax READ blurAngleMax CONSTANT)
    Q_PROPERTY(int hsvHueMax READ hsvHueMax CONSTANT)
    Q_PROPERTY(int hsvComponentMax READ hsvComponentMax CONSTANT)
    Q_PROPERTY(double waveStrengthMin READ waveStrengthMin CONSTANT)
    Q_PROPERTY(double waveStrengthMax READ waveStrengthMax CONSTANT)
    Q_PROPERTY(double waveWavelengthMin READ waveWavelengthMin CONSTANT)
    Q_PROPERTY(double waveWavelengthMax READ waveWavelengthMax CONSTANT)
    Q_PROPERTY(double wavePhaseMin READ wavePhaseMin CONSTANT)
    Q_PROPERTY(double wavePhaseMax READ wavePhaseMax CONSTANT)
    Q_PROPERTY(double waveMixMax READ waveMixMax CONSTANT)
    Q_PROPERTY(double waveSpeedMin READ waveSpeedMin CONSTANT)
    Q_PROPERTY(double waveSpeedMax READ waveSpeedMax CONSTANT)
    Q_PROPERTY(double waveCrestMin READ waveCrestMin CONSTANT)
    Q_PROPERTY(double waveCrestMax READ waveCrestMax CONSTANT)
    Q_PROPERTY(double waveDualScaleMin READ waveDualScaleMin CONSTANT)
    Q_PROPERTY(double waveDualScaleMax READ waveDualScaleMax CONSTANT)
    Q_PROPERTY(double outlineWidthMax READ outlineWidthMax CONSTANT)

public:
    explicit InspectorViewModel(ViaPoint* aViaPoint, QObject* aParent = nullptr);
    ~InspectorViewModel() override;

    void setProject(core::Project* aProject);
    void setSelection(core::ObjectNode* aRepresent, const QVector<core::ObjectNode*>& aSelection);
    void setTarget(core::ObjectNode* aTarget);
    void setMultipleSelection(bool aMultiple);
    void onTreeRestructured();
    void setPlaybackActive(bool aActive);
    void setMaskPaintState(core::ObjectNode* aNode, bool aLayerMask, bool aFilterInput,
                           core::TimeKeyType aLane, core::FilterMaskChannel aChannel);
    void refresh();
    void refreshAttributes();
    void refreshKeys();
    void refreshFrame();
    void refreshTheme();

    InspectorRowModel* move() const { return mMove; }
    InspectorRowModel* rotate() const { return mRotate; }
    InspectorRowModel* scale() const { return mScale; }
    InspectorRowModel* shear() const { return mShear; }
    InspectorRowModel* depth() const { return mDepth; }
    InspectorRowModel* opacity() const { return mOpacity; }
    InspectorRowModel* image() const { return mImage; }
    InspectorRowModel* pose() const { return mPose; }
    InspectorRowModel* ffd() const { return mFFD; }
    FilterStackModel* filters() const { return mFilters; }

    bool hasTarget() const;
    int targetCount() const;
    QVector<core::ObjectNode*> targets() const;
    QString selectionSummary() const;
    bool multipleSelection() const { return targetCount() > 1; }
    QString multipleSelectionText() const;
    bool playbackActive() const { return mPlaybackActive; }
    bool maskPaintActive() const { return mMaskPaintActive; }
    bool maskPaintIsFilter() const { return mMaskPaintIsFilter; }
    int maskPaintLane() const { return int(mMaskPaintLane); }
    int maskPaintChannel() const { return int(mMaskPaintChannel); }
    core::TimeLine* timeLine() const;
    int frame() const;
    int editEpoch() const { return mEditEpoch; }
    bool autoKey() const { return mAccessor.autoKey(); }
    ctrl::prop::PropertyLiveSession& liveSession() { return mSession; }
    const ctrl::prop::PropertyLiveSession& liveSession() const { return mSession; }
    bool isOwnLiveEvent(const core::TimeLineEvent& aEvent) const;
    gui::prop::KeyAccessor& accessor() { return mAccessor; }
    core::Project* project() const { return mProject; }
    core::ObjectNode* target() const;

    QString blendLabel() const;
    QString clippedLabel() const;
    QString centroidLabel() const;
    QString pathLabel() const;
    QString smoothLabel() const;
    QString smoothTooltip() const;
    QString centerLabel() const;
    QString meshCellLabel() const;
    QString meshCellTooltip() const;
    QString shearTooltip() const;
    QVariantList blendOptions() const { return mBlendOptions; }
    int blendIndex() const { return mBlendIndex; }
    bool blendMixed() const { return mBlendMixed; }
    bool blendVisible() const { return mBlendVisible; }
    bool blendEnabled() const { return mBlendEnabled; }
    bool clipped() const { return mClipped; }
    bool clippedMixed() const { return mClippedMixed; }
    bool clippedVisible() const { return mClippedVisible; }
    bool clippedEnabled() const { return mClippedEnabled; }
    QString blendScopeNote() const { return mBlendScopeNote; }
    QString clippedScopeNote() const { return mClippedScopeNote; }

    double translateMin() const;
    double translateMax() const;
    double rotateMin() const;
    double rotateMax() const;
    double scaleMin() const;
    double scaleMax() const;
    double shearMin() const;
    double shearMax() const;
    int imageCellMin() const;
    int imageCellMax() const;
    double blurMax() const;
    double blurAngleMin() const;
    double blurAngleMax() const;
    int hsvHueMax() const;
    int hsvComponentMax() const;
    double waveStrengthMin() const;
    double waveStrengthMax() const;
    double waveWavelengthMin() const;
    double waveWavelengthMax() const;
    double wavePhaseMin() const;
    double wavePhaseMax() const;
    double waveMixMax() const;
    double waveSpeedMin() const;
    double waveSpeedMax() const;
    double waveCrestMin() const;
    double waveCrestMax() const;
    double waveDualScaleMin() const;
    double waveDualScaleMax() const;
    double outlineWidthMax() const;

    util::Signaler<void(core::TimeKeyType, core::FilterMaskChannel)> onMaskPaintRequested;
    void requestMaskPaint(core::TimeKeyType aLane, core::FilterMaskChannel aChannel);
    util::Signaler<void()> onLayerMaskPaintRequested;

    Q_INVOKABLE void setMeshPreviewActive(bool aActive);
    util::Signaler<void(core::ObjectNode*, bool)> onMeshPreviewRequested;

    bool maskPresent() const;
    bool maskPresenceMixed() const;
    bool maskKeyed() const;
    bool maskHasKeyAtFrame() const;
    QString maskKeyState() const;
    QString maskKeyStateDetails() const;
    QString maskScopeNote() const;
    bool maskThumbnailVisible() const;
    int maskKeyCount() const;
    int maskRevision() const { return mMaskRevision; }
    QImage maskThumbnail(const QSize& aRequested = QSize()) const;

    Q_INVOKABLE void addMask();
    Q_INVOKABLE void removeMask();
    Q_INVOKABLE void invertMask();
    Q_INVOKABLE void toggleMaskKey();
    void notifyMaskState();
    Q_INVOKABLE void requestLayerMaskPaint();

    Q_INVOKABLE void setBlendIndex(int aIndex);
    Q_INVOKABLE void setClipped(bool aValue);
    Q_INVOKABLE void browseImageAsset();
    Q_INVOKABLE void addImageKey();

signals:
    void changed();
    void maskPaintStateChanged();

private:
    friend class InspectorRowModel;
    friend class FilterRowModel;
    friend class FilterStackModel;

    QVector<core::ObjectNode*> resolvedTargets(
        core::ObjectNode* aRepresent, const QVector<core::ObjectNode*>& aSelection
    ) const;
    void setTargetsInternal(const QVector<core::ObjectNode*>& aNodes);
    void updateConstants();
    void refreshAttributesImpl(bool aEmit);
    void closeSessionKeeping(int aEpochBump);
    void refreshMaskFacts();

    ViaPoint* mViaPoint;
    core::Project* mProject = nullptr;
    QVector<util::LinkPointer<core::ObjectNode>> mTargets;
    bool mPlaybackActive = false;
    bool mAutoKey = false;
    int mEditEpoch = 0;
    bool mMaskPaintActive = false;
    bool mMaskPaintIsFilter = false;
    core::TimeKeyType mMaskPaintLane = core::TimeKeyType_TERM;
    core::FilterMaskChannel mMaskPaintChannel = core::FilterMaskChannel_Amount;
    bool mMeshPreviewActive = false;
    gui::prop::KeyAccessor mAccessor;
    util::SlotId mAutoKeySlot;
    ctrl::prop::PropertyLiveSession mSession;

    InspectorRowModel* mMove = nullptr;
    InspectorRowModel* mRotate = nullptr;
    InspectorRowModel* mScale = nullptr;
    InspectorRowModel* mShear = nullptr;
    InspectorRowModel* mDepth = nullptr;
    InspectorRowModel* mOpacity = nullptr;
    InspectorRowModel* mImage = nullptr;
    InspectorRowModel* mPose = nullptr;
    InspectorRowModel* mFFD = nullptr;
    FilterStackModel* mFilters = nullptr;

    QVariantList mBlendOptions;
    int mBlendIndex = 0;
    bool mBlendMixed = false;
    bool mBlendVisible = false;
    bool mBlendEnabled = false;
    bool mClipped = false;
    bool mClippedMixed = false;
    bool mClippedVisible = false;
    bool mClippedEnabled = false;
    QString mBlendScopeNote;
    QString mClippedScopeNote;
    QString mMaskScopeNote;
    int mMaskRevision = 0;
};

} // namespace gui

#endif // GUI_QML_INSPECTORVIEWMODEL_H
