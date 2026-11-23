#ifndef CTRL_EXPORT_OUTPUTTRANSACTION_H
#define CTRL_EXPORT_OUTPUTTRANSACTION_H

#include <QCoreApplication>
#include <QList>
#include <QString>
#include <QStringList>

#include "ctrl/export/ExportTypes.h"

namespace ctrl {
namespace exporting {

// Where an export is written before it is allowed to be the result.
//
// Every artifact is written to a temporary name in the destination directory
// (so the commit is a rename on one filesystem), verified, and only then
// renamed into place. abort() removes the temporary output and leaves whatever
// was there before untouched. The transaction never verifies and never prompts:
// the job verifies, the UI answers Ask.
class OutputTransaction {
    // Strings filed under this class, not under the enclosing namespace.
    Q_DECLARE_TR_FUNCTIONS(OutputTransaction)

public:
    OutputTransaction(const OutputSpec& aOutput, ctrl::ArtifactKind aArtifact,
                      const QString& aExtension);

    // Resolve the final path and the temporary path, apply the collision
    // policy and create the temporary directory a sequence writes into. A
    // failure with `askRequired()` set is the Ask policy meeting an existing
    // target: the caller must resolve it and start a new transaction.
    bool prepare(QString* aError);
    bool askRequired() const { return mAskRequired; }

    QString finalPath() const { return mFinalPath; }
    QString tempPath() const { return mTempPath; }
    bool isSequence() const { return mArtifact == ctrl::ArtifactKind::Sequence; }
    QStringList notices() const { return mNotices; }

    // The stem the sequence's files carry, after any KeepBoth suffix.
    QString sequenceStem() const { return mStem; }
    QString extension() const { return mExtension; }

    // Move the temporary artifact(s) to their final names. On success `aFiles`
    // holds the committed files, measured at their final paths. A sequence's
    // stale files from a previous, longer export are removed here (and named in
    // notices()), because a set that is only half replaced is a wrong set.
    bool commit(QList<ExportFile>* aFiles, QString* aError);

    // Delete the temporary output. Safe to call more than once and safe after a
    // successful commit (it then has nothing to remove).
    void abort();

    // Remove whatever a previous fit attempt wrote into the temporary output,
    // keeping the temporary path/directory ready for the next attempt.
    void clearTemporaryOutput();

    // The one extension rule: an artifact owns its extension. A typed foreign
    // extension is replaced (and named in `aNotice`), never written as another
    // format.
    static QString reconcileExtension(const QString& aPath, const QString& aExtension,
                                      QString* aNotice = nullptr);

private:
    QString freeFileName(const QString& aPath) const;
    bool verifyTemporaryExists(QString* aError) const;
    QString sequencePattern() const;

    OutputSpec mOutput;
    ctrl::ArtifactKind mArtifact = ctrl::ArtifactKind::Video;
    QString mExtension;
    QString mFinalPath;
    QString mTempPath;
    QString mStem;
    QList<ExportFile> mCommitted;
    QStringList mNotices;
    bool mAskRequired = false;
    bool mPrepared = false;
    bool mCommittedOk = false;
    bool mCreatedFinalDir = false;
};

} // namespace exporting
} // namespace ctrl

#endif // CTRL_EXPORT_OUTPUTTRANSACTION_H
