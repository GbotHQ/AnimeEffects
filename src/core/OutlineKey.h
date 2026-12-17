#ifndef CORE_OUTLINEKEY_H
#define CORE_OUTLINEKEY_H

#include <algorithm>
#include <array>
#include "XC.h"
#include "util/Easing.h"
#include "core/KeyEasing.h"
#include "core/TimeKey.h"

namespace core {

// An OUTER outline filter: a post-process over the isolated premultiplied
// layer/folder composite (see FilterFrame::outlineTexture). The five graph
// channels are continuous:
//   0 Width   - content-space radius in content pixels, 0..kMaxWidth
//   1 Opacity - multiplier of the added outline coverage only, 0..1
//   2 Red, 3 Green, 4 Blue - straight sRGB outline colour, 0..1
// Width and Opacity are the activity predicate; the Colour channels default to
// black so a freshly added filter is visible at its preset width.
class OutlineKey: public TimeKey {
public:
    static constexpr int kComponents = easingComponentCount(TimeKeyType_Outline);
    static constexpr float kMaxWidth = 512.0f;
    static constexpr float kMinActiveWidth = 0.001f;
    static constexpr float kMinActiveOpacity = 0.001f;
    // The fixed padding of the Amount mask field (content px), independent of
    // Width so animating the width never resets the painted field.
    static constexpr float kMaskMargin = 256.0f;

    struct Preset {
        static constexpr float width = 8.0f;
        static constexpr float opacity = 1.0f;
        static constexpr float red = 0.0f;
        static constexpr float green = 0.0f;
        static constexpr float blue = 0.0f;
    };

    class Data {
        std::array<util::Easing::Param, kComponents> mEasings;
        // The identity for a fresh Data is Width 0 and Opacity 0; the track
        // specs and addFilter's preset are what give a new filter visible
        // starter values.
        float mWidth;
        float mOpacity;
        float mRed;
        float mGreen;
        float mBlue;

    public:
        Data(): mEasings(), mWidth(0.0f), mOpacity(1.0f), mRed(0.0f), mGreen(0.0f), mBlue(0.0f) {}

        static Data presetData() {
            Data data;
            data.setWidth(Preset::width);
            data.setOpacity(Preset::opacity);
            data.setRed(Preset::red);
            data.setGreen(Preset::green);
            data.setBlue(Preset::blue);
            return data;
        }

        util::Easing::Param& easing(int aComponent) {
            XC_ASSERT(0 <= aComponent && aComponent < kComponents);
            return mEasings[aComponent];
        }
        const util::Easing::Param& easing(int aComponent) const {
            XC_ASSERT(0 <= aComponent && aComponent < kComponents);
            return mEasings[aComponent];
        }

        void setWidth(float aValue) { mWidth = std::max(0.0f, aValue); }
        float width() const { return mWidth; }

        void setOpacity(float aValue) { mOpacity = std::min(std::max(aValue, 0.0f), 1.0f); }
        float opacity() const { return mOpacity; }

        void setRed(float aValue) { mRed = std::min(std::max(aValue, 0.0f), 1.0f); }
        float red() const { return mRed; }
        void setGreen(float aValue) { mGreen = std::min(std::max(aValue, 0.0f), 1.0f); }
        float green() const { return mGreen; }
        void setBlue(float aValue) { mBlue = std::min(std::max(aValue, 0.0f), 1.0f); }
        float blue() const { return mBlue; }

        bool isActive() const {
            return mWidth > kMinActiveWidth && mOpacity > kMinActiveOpacity;
        }
    };

    OutlineKey(): mData() {}

    Data& data() { return mData; }
    const Data& data() const { return mData; }

    void setWidth(float aValue) { mData.setWidth(aValue); }
    float width() const { return mData.width(); }
    void setOpacity(float aValue) { mData.setOpacity(aValue); }
    float opacity() const { return mData.opacity(); }
    void setRed(float aValue) { mData.setRed(aValue); }
    float red() const { return mData.red(); }
    void setGreen(float aValue) { mData.setGreen(aValue); }
    float green() const { return mData.green(); }
    void setBlue(float aValue) { mData.setBlue(aValue); }
    float blue() const { return mData.blue(); }

    virtual TimeKeyType type() const { return TimeKeyType_Outline; }
    virtual TimeKey* createClone() {
        auto* key = new OutlineKey();
        key->mData = mData;
        return key;
    }
    virtual bool serialize(Serializer& aOut) const {
        aOut.writeEasings(&mData.easing(0), kComponents);
        aOut.write(mData.width());
        aOut.write(mData.opacity());
        aOut.write(mData.red());
        aOut.write(mData.green());
        aOut.write(mData.blue());
        return aOut.checkStream();
    }
    virtual bool deserialize(Deserializer& aIn) {
        aIn.pushLogScope(QStringLiteral("OutlineKey"));
        if (!aIn.readEasings(&mData.easing(0), kComponents, false)) {
            return aIn.errored(QStringLiteral("invalid easing param"));
        }
        float width = 0.0f;
        float opacity = 1.0f;
        float red = 0.0f;
        float green = 0.0f;
        float blue = 0.0f;
        aIn.read(width);
        aIn.read(opacity);
        aIn.read(red);
        aIn.read(green);
        aIn.read(blue);
        mData.setWidth(width);
        mData.setOpacity(opacity);
        mData.setRed(red);
        mData.setGreen(green);
        mData.setBlue(blue);
        aIn.popLogScope();
        return aIn.checkStream();
    }

private:
    Data mData;
};

} // namespace core

#endif // CORE_OUTLINEKEY_H
