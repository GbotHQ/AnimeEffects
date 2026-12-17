#include <cstring>
#include <QDebug>
#include "core/FFDKey.h"
#include "ctrl/ffd/ffd_PositionsCommand.h"

namespace ctrl {
namespace ffd {

PositionsCommand::PositionsCommand() = default;
PositionsCommand::~PositionsCommand() = default;

int PositionsCommand::add(
    core::FFDKey& aKey, const QVector<gl::Vector3>& aBefore, const QVector<gl::Vector3>& aAfter
) {
    Entry entry;
    entry.key = &aKey;
    entry.before = aBefore;
    entry.after = aAfter;
    mEntries.push_back(entry);
    return mEntries.size() - 1;
}

core::FFDKey* PositionsCommand::keyAt(int aIndex) const {
    return aIndex >= 0 && aIndex < mEntries.size() ? mEntries.at(aIndex).key : nullptr;
}

const QVector<gl::Vector3>& PositionsCommand::beforeAt(int aIndex) const {
    return mEntries.at(aIndex).before;
}

const QVector<gl::Vector3>& PositionsCommand::afterAt(int aIndex) const {
    return mEntries.at(aIndex).after;
}

bool PositionsCommand::hasChanged(int aIndex) const {
    if (aIndex < 0 || aIndex >= mEntries.size())
        return false;
    const Entry& entry = mEntries.at(aIndex);
    if (entry.before.size() != entry.after.size())
        return true;
    for (int i = 0; i < entry.before.size(); ++i) {
        const gl::Vector3& a = entry.before.at(i);
        const gl::Vector3& b = entry.after.at(i);
        if (a.x != b.x || a.y != b.y || a.z != b.z)
            return true;
    }
    return false;
}

void PositionsCommand::apply(int aIndex, bool aAfter) {
    Entry& entry = mEntries[aIndex];
    if (!entry.key)
        return;
    const QVector<gl::Vector3>& src = aAfter ? entry.after : entry.before;
    core::FFDKey::Data& data = entry.key->data();
    const int count = std::min(int(src.size()), data.count());
    if (count > 0)
        std::memcpy(data.positions(), src.constData(), sizeof(gl::Vector3) * size_t(count));
}

void PositionsCommand::modify(int aIndex, const QVector<gl::Vector3>& aAfter) {
    if (aIndex < 0 || aIndex >= mEntries.size())
        return;
    mEntries[aIndex].after = aAfter;
    if (mExecuted)
        apply(aIndex, true);
}

void PositionsCommand::modifyAll(const QVector<QVector<gl::Vector3>>& aAfters) {
    const int count = std::min(mEntries.size(), aAfters.size());
    for (int i = 0; i < count; ++i) {
        mEntries[i].after = aAfters.at(i);
        if (mExecuted)
            apply(i, true);
    }
}

void PositionsCommand::exec() {
    mExecuted = true;
    for (int i = 0; i < mEntries.size(); ++i)
        apply(i, true);
}

void PositionsCommand::undo() {
    for (int i = mEntries.size() - 1; i >= 0; --i)
        apply(i, false);
    mExecuted = false;
}

void PositionsCommand::redo() {
    for (int i = 0; i < mEntries.size(); ++i)
        apply(i, true);
    mExecuted = true;
}

bool PositionsCommand::isUseless() const {
    for (int i = 0; i < mEntries.size(); ++i) {
        if (hasChanged(i))
            return false;
    }
    return true;
}

} // namespace ffd
} // namespace ctrl
