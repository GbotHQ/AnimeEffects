#ifndef GUI_QML_INSPECTORROWMODEL_H
#define GUI_QML_INSPECTORROWMODEL_H

#include <QColor>
#include <QObject>
#include <QString>
#include <QVariantMap>
#include <QVector>

#include "core/TimeKeyType.h"

namespace core {
class ObjectNode;
class TimeLine;
}

namespace gui {

class InspectorViewModel;

// One keyable property row. The row owns WHAT to show and HOW to write it; the
// QML owns where it sits. Values aggregate every supporting selected target:
// uniform values display normally, mixed values carry an explicit mixed flag
// and a canonical anchor (so a scrub starts deterministically), and the key dot
// has static / animated / keyed / mixed states with per-target counts.
class InspectorRowModel: public QObject {
    Q_OBJECT
    Q_PROPERTY(QString kind READ kind CONSTANT)
    Q_PROPERTY(QString label READ label CONSTANT)
    Q_PROPERTY(bool visible READ visible NOTIFY changed)
    Q_PROPERTY(bool enabled READ enabled NOTIFY changed)
    Q_PROPERTY(bool keyEnabled READ keyEnabled NOTIFY changed)
    Q_PROPERTY(QString keyState READ keyState NOTIFY changed)
    Q_PROPERTY(QColor keyColor READ keyColor NOTIFY changed)
    Q_PROPERTY(QVariantMap keyStateCounts READ keyStateCounts NOTIFY changed)
    Q_PROPERTY(QString keyStateCountsText READ keyStateCountsText NOTIFY changed)
    Q_PROPERTY(QString scopeNote READ scopeNote NOTIFY changed)
    Q_PROPERTY(QVariantMap mixedFields READ mixedFields NOTIFY changed)

    Q_PROPERTY(bool xMixed READ xMixed NOTIFY changed)
    Q_PROPERTY(bool yMixed READ yMixed NOTIFY changed)
    Q_PROPERTY(bool centroidXMixed READ centroidXMixed NOTIFY changed)
    Q_PROPERTY(bool centroidYMixed READ centroidYMixed NOTIFY changed)
    Q_PROPERTY(bool smoothMixed READ smoothMixed NOTIFY changed)
    Q_PROPERTY(bool angleMixed READ angleMixed NOTIFY changed)
    Q_PROPERTY(bool scaleXMixed READ scaleXMixed NOTIFY changed)
    Q_PROPERTY(bool scaleYMixed READ scaleYMixed NOTIFY changed)
    Q_PROPERTY(bool shearMixed READ shearMixed NOTIFY changed)
    Q_PROPERTY(bool depthMixed READ depthMixed NOTIFY changed)
    Q_PROPERTY(bool opacityMixed READ opacityMixed NOTIFY changed)
    Q_PROPERTY(bool assetNameMixed READ assetNameMixed NOTIFY changed)
    Q_PROPERTY(bool centerXMixed READ centerXMixed NOTIFY changed)
    Q_PROPERTY(bool centerYMixed READ centerYMixed NOTIFY changed)
    Q_PROPERTY(bool cellSizeMixed READ cellSizeMixed NOTIFY changed)

    // Move / Image both expose their primary pair; unused values stay zero.
    Q_PROPERTY(double x READ x NOTIFY changed)
    Q_PROPERTY(double y READ y NOTIFY changed)
    Q_PROPERTY(double centroidX READ centroidX NOTIFY changed)
    Q_PROPERTY(double centroidY READ centroidY NOTIFY changed)
    Q_PROPERTY(bool smooth READ smooth NOTIFY changed)
    Q_PROPERTY(double angle READ angle NOTIFY changed)
    Q_PROPERTY(double scaleX READ scaleX NOTIFY changed)
    Q_PROPERTY(double scaleY READ scaleY NOTIFY changed)
    Q_PROPERTY(double shear READ shear NOTIFY changed)
    Q_PROPERTY(double depth READ depth NOTIFY changed)
    Q_PROPERTY(double opacity READ opacity NOTIFY changed)
    Q_PROPERTY(QString assetName READ assetName NOTIFY changed)
    Q_PROPERTY(double centerX READ centerX NOTIFY changed)
    Q_PROPERTY(double centerY READ centerY NOTIFY changed)
    Q_PROPERTY(int cellSize READ cellSize NOTIFY changed)

public:
    enum class Kind { Move, Rotate, Scale, Shear, Depth, Opacity, Image, Pose, FFD };
    Q_ENUM(Kind)

    InspectorRowModel(Kind aKind, InspectorViewModel& aOwner, QObject* aParent = nullptr);

    QString kind() const;
    QString label() const;
    bool visible() const { return mVisible; }
    bool enabled() const { return mEnabled; }
    bool keyEnabled() const { return mKeyEnabled; }
    QString keyState() const { return mKeyState; }
    QColor keyColor() const { return mKeyColor; }
    QVariantMap keyStateCounts() const { return mKeyStateCounts; }
    QString keyStateCountsText() const { return mKeyStateCountsText; }
    QString scopeNote() const { return mScopeNote; }
    QVariantMap mixedFields() const { return mMixedFields; }

    bool xMixed() const { return mMixedFields.value(QStringLiteral("x")).toBool(); }
    bool yMixed() const { return mMixedFields.value(QStringLiteral("y")).toBool(); }
    bool centroidXMixed() const { return mMixedFields.value(QStringLiteral("centroidX")).toBool(); }
    bool centroidYMixed() const { return mMixedFields.value(QStringLiteral("centroidY")).toBool(); }
    bool smoothMixed() const { return mMixedFields.value(QStringLiteral("smooth")).toBool(); }
    bool angleMixed() const { return mMixedFields.value(QStringLiteral("angle")).toBool(); }
    bool scaleXMixed() const { return mMixedFields.value(QStringLiteral("scaleX")).toBool(); }
    bool scaleYMixed() const { return mMixedFields.value(QStringLiteral("scaleY")).toBool(); }
    bool shearMixed() const { return mMixedFields.value(QStringLiteral("shear")).toBool(); }
    bool depthMixed() const { return mMixedFields.value(QStringLiteral("depth")).toBool(); }
    bool opacityMixed() const { return mMixedFields.value(QStringLiteral("opacity")).toBool(); }
    bool assetNameMixed() const { return mMixedFields.value(QStringLiteral("assetName")).toBool(); }
    bool centerXMixed() const { return mMixedFields.value(QStringLiteral("centerX")).toBool(); }
    bool centerYMixed() const { return mMixedFields.value(QStringLiteral("centerY")).toBool(); }
    bool cellSizeMixed() const { return mMixedFields.value(QStringLiteral("cellSize")).toBool(); }

    double x() const { return mX; }
    double y() const { return mY; }
    double centroidX() const { return mCentroidX; }
    double centroidY() const { return mCentroidY; }
    bool smooth() const { return mSmooth; }
    double angle() const { return mAngle; }
    double scaleX() const { return mScaleX; }
    double scaleY() const { return mScaleY; }
    double shear() const { return mShear; }
    double depth() const { return mDepth; }
    double opacity() const { return mOpacity; }
    QString assetName() const { return mAssetName; }
    double centerX() const { return mCenterX; }
    double centerY() const { return mCenterY; }
    int cellSize() const { return mCellSize; }

    void refresh();
    void refreshTheme();

    Q_INVOKABLE void toggleKey();
    Q_INVOKABLE void browseAsset();

    // Per-FIELD keying: the row's shared dot keys the value group; one field's
    // context menu keys only that channel. Multi actions aggregate over every
    // supporting target: Remove only when all have the channel key.
    Q_INVOKABLE bool channelKeyExists(int aComponent) const;
    Q_INVOKABLE QString channelKeyAction(int aComponent) const;
    Q_INVOKABLE void toggleChannelKey(int aComponent);

    // Field edit session protocol (QML): begin captures the gesture token,
    // preview rewrites the same command, commit applies the final value, cancel
    // discards the preview command. The one-shot setters below remain available.
    Q_INVOKABLE void beginFieldEdit(int aComponent);
    Q_INVOKABLE void previewValue(int aComponent, double aValue);
    Q_INVOKABLE void commitFieldEdit(int aComponent, double aValue);
    Q_INVOKABLE void cancelFieldEdit(int aComponent);

    Q_INVOKABLE void setX(double aValue);
    Q_INVOKABLE void setY(double aValue);
    Q_INVOKABLE void setCentroidX(double aValue);
    Q_INVOKABLE void setCentroidY(double aValue);
    Q_INVOKABLE void setSmooth(bool aValue);
    Q_INVOKABLE void setAngle(double aValue);
    Q_INVOKABLE void setScaleX(double aValue);
    Q_INVOKABLE void setScaleY(double aValue);
    Q_INVOKABLE void setShear(double aValue);
    Q_INVOKABLE void setDepth(double aValue);
    Q_INVOKABLE void setOpacity(double aValue);
    Q_INVOKABLE void setCenterX(double aValue);
    Q_INVOKABLE void setCenterY(double aValue);
    Q_INVOKABLE void setCellSize(int aValue);

signals:
    void changed();

private:
    friend class InspectorViewModel;
    core::TimeKeyType type() const;
    bool isStateChannelRow() const;
    QVector<core::ObjectNode*> allTargets() const;
    QVector<core::ObjectNode*> rowSupportTargets() const;
    QVector<core::ObjectNode*> editTargets(int aComponent) const;
    bool fieldRequest(int aComponent, const QVector<core::ObjectNode*>& aTargets,
                      QVector<int>* aComponents, QVector<double>* aValues,
                      bool* aState, int* aStateField, double* aStateValue) const;
    void applyChannelField(int aComponent, double aValue, const QString& aName);
    void applyStateField(int aStateField, double aValue, const QString& aName);
    void readTargets();
    void clearValues();
    double currentComponentValue(int aComponent) const;

    InspectorViewModel& mOwner;
    Kind mKind;
    bool mVisible = false;
    bool mEnabled = false;
    bool mKeyEnabled = false;
    QString mKeyState;
    QColor mKeyColor;
    QVariantMap mKeyStateCounts;
    QString mKeyStateCountsText;
    QString mScopeNote;
    QVariantMap mMixedFields;

    double mX = 0.0;
    double mY = 0.0;
    double mCentroidX = 0.0;
    double mCentroidY = 0.0;
    bool mSmooth = false;
    double mAngle = 0.0;
    double mScaleX = 1.0;
    double mScaleY = 1.0;
    double mShear = 0.0;
    double mDepth = 0.0;
    double mOpacity = 1.0;
    QString mAssetName;
    double mCenterX = 0.0;
    double mCenterY = 0.0;
    int mCellSize = 0;

    int mGestureEpoch = -1;
    int mGestureComponent = -1;
};

} // namespace gui

#endif // GUI_QML_INSPECTORROWMODEL_H
