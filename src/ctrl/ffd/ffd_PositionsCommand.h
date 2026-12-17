#ifndef CTRL_FFD_POSITIONSCOMMAND_H
#define CTRL_FFD_POSITIONSCOMMAND_H

#include <QVector>
#include "cmnd/Stable.h"
#include "gl/Vector3.h"

namespace core {
class FFDKey;
}

namespace ctrl {
namespace ffd {

    // Whole-mesh FFD positions for one or more targets, rewritten in place
    // during a gesture so one drag is one undo entry no matter how many samples
    // arrive. The before buffers are captured at the press; exec/redo write the
    // after buffers and undo restores the before buffers exactly.
    class PositionsCommand: public cmnd::Stable {
    public:
        struct Entry {
            core::FFDKey* key = nullptr;
            QVector<gl::Vector3> before;
            QVector<gl::Vector3> after;
        };

        PositionsCommand();
        ~PositionsCommand() override;

        int add(core::FFDKey& aKey, const QVector<gl::Vector3>& aBefore, const QVector<gl::Vector3>& aAfter);
        int count() const { return mEntries.size(); }
        core::FFDKey* keyAt(int aIndex) const;
        const QVector<gl::Vector3>& beforeAt(int aIndex) const;
        const QVector<gl::Vector3>& afterAt(int aIndex) const;
        bool hasChanged(int aIndex) const;

        // Rewrites one target's destination; when the command has executed it
        // also writes the key's live storage so the viewport follows immediately.
        void modify(int aIndex, const QVector<gl::Vector3>& aAfter);
        void modifyAll(const QVector<QVector<gl::Vector3>>& aAfters);

        virtual void exec() override;
        virtual void undo() override;
        virtual void redo() override;
        virtual bool isUseless() const override;

    private:
        void apply(int aIndex, bool aAfter);

        QVector<Entry> mEntries;
        bool mExecuted = false;
    };

} // namespace ffd
} // namespace ctrl

#endif // CTRL_FFD_POSITIONSCOMMAND_H
