#ifndef CMND_STACK_H
#define CMND_STACK_H

#include <functional>
#include <QUndoStack>
#include <QVector>
#include <QList>
#include <QMutableListIterator>
#include <QListIterator>
#include "util/LifeLink.h"
#include "cmnd/Base.h"
#include "cmnd/Listener.h"

namespace cmnd {

class ScopedMacro;
class ScopedUndoSuspender;

class Stack {
public:
    Stack();
    ~Stack();

    bool isSuspended() const { return mSuspendCount > 0; }
    void push(Base* aCommand);
    void push(const std::vector<Base*>&& aCommands);
    QString undo(bool* undone = nullptr);
    QString redo(bool* redone = nullptr);
    void clear();
    // The most recent top-level command (normally a Macro). Read-only handle
    // for a gesture that may later discard its own uncommitted net-zero edit.
    const Base* lastCommand() const { return mCommands.isEmpty() ? nullptr : mCommands.back(); }
    // Remove the most recent executed edit without announcing it: a net-zero
    // gesture (moved away and returned to the press value) must leave no undo
    // entry, no created keys and no timeline event. Only the top executed
    // command can be discarded; returns false for any other stack state.
    bool discardLastEdit(const Base* aExpected = nullptr);

    bool isModifiable(const Base* aBase) const;

    // Drops the last command from history and undoes it, leaving NO redo entry.
    // Used by a gesture that turned out to be a no-op (net-zero drag) or was
    // cancelled with Escape after its live command was already pushed: the
    // document is restored and the command disappears instead of sitting on
    // the undo stack. Only valid when nothing else was pushed after it.
    bool discardLastCommand();

    void resetEditingOrigin();
    bool isEdited() const;
    void setOnEditStatusChanged(const std::function<void(bool)>&);

private:
    class Macro: public Base {
    public:
        Macro(const QString& aName);
        ~Macro();
        void push(Base* aCommand);
        void setValidLink(util::LifeLink& aLink);
        void grabListener(Listener* aListener);
        virtual QString name() const;
        virtual bool tryExec();
        virtual bool tryRedo();
        virtual bool tryUndo();
        virtual bool isUseless() const;
        // Undo every child command without calling listeners (used only when
        // the whole edit is being withdrawn and its commands deleted).
        void discardSilently();

    private:
        void killListeners();
        QList<Base*> mCommands;
        bool mHasValidLink;
        util::LifeLink::Node mValidLink;
        QVector<Listener*> mListeners;
        QString mName;
    };

    friend class ScopedMacro;
    void beginMacro(const QString& aText);
    void setMacroValidLink(util::LifeLink& aLifeLink);
    void grabMacroListener(Listener* aListener);
    void endMacro();

    friend class ScopedUndoSuspender;
    void suspendUndo() { ++mSuspendCount; }
    void resumeUndo() { --mSuspendCount; }

    void pushImpl(Base* aCommand);
    void updateEditStatus();

    const int mLimit;
    QList<Base*> mCommands;
    QList<Base*>::Iterator mCurrent;
    Macro* mMacro;
    int mSuspendCount;
    Base* mModifiable;
    int mEditingOrigin;
    bool mIsEdited;
    std::function<void(bool)> mOnEditStatusChanged;
};

} // namespace cmnd

#endif // CMND_STACK_H
