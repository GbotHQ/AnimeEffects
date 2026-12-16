#include "ctrl/export/OutputTransaction.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QUuid>

#include <algorithm>

namespace ctrl {
namespace exporting {
namespace {

QString uniqueSuffix() {
    return QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
}

bool removeTree(const QString& aPath) {
    // An empty path is Qt's CURRENT directory, not "nothing": never recurse into
    // the user's working directory because a transaction was never prepared.
    if (aPath.isEmpty()) return true;
    QDir dir(aPath);
    return !dir.exists() || dir.removeRecursively();
}

} // namespace

OutputTransaction::OutputTransaction(const OutputSpec& aOutput, ctrl::ArtifactKind aArtifact,
                                     const QString& aExtension)
    : mOutput(aOutput), mArtifact(aArtifact), mExtension(aExtension.toLower()) {
    if (mExtension.isEmpty()) mExtension = QStringLiteral("bin");
}

QString OutputTransaction::reconcileExtension(const QString& aPath, const QString& aExtension,
                                              QString* aNotice) {
    const QString ext = aExtension.toLower();
    if (aPath.isEmpty()) return aPath;
    const QFileInfo info(aPath);
    const QString suffix = info.suffix();
    if (suffix.isEmpty()) return aPath + QLatin1Char('.') + ext;
    if (suffix.compare(ext, Qt::CaseInsensitive) == 0) return aPath;

    // The typed name ends in another artifact's extension. The file will be
    // THIS artifact, so it must carry THIS extension: writing MP4 bytes into a
    // .mov is how a user gets a file that neither plays nor uploads.
    if (aNotice) {
        *aNotice = tr("Saved as .%1, because this export produces %1, not .%2.")
                       .arg(ext, suffix.toLower());
    }
    const QString base = aPath.left(aPath.size() - int(suffix.size()) - 1);
    return base + QLatin1Char('.') + ext;
}

QString OutputTransaction::freeFileName(const QString& aPath) const {
    const QFileInfo info(aPath);
    const QString dir = info.absolutePath();
    const QString base = info.completeBaseName();
    const QString suffix = info.suffix();
    for (int i = 2; i < 10000; ++i) {
        const QString candidate = dir + QLatin1Char('/') + base + QStringLiteral(" (%1)").arg(i)
                                  + (suffix.isEmpty() ? QString() : QLatin1Char('.') + suffix);
        if (!QFileInfo::exists(candidate)) return candidate;
    }
    return aPath;
}

bool OutputTransaction::prepare(QString* aError) {
    mNotices.clear();
    mAskRequired = false;
    if (mPrepared) return true;

    if (mOutput.path.isEmpty()) {
        if (aError) *aError = tr("No output path was given.");
        return false;
    }

    if (isSequence()) {
        mFinalPath = mOutput.path;
        QFileInfo finalInfo(mFinalPath);
        if (finalInfo.exists() && !finalInfo.isDir()) {
            if (aError) *aError = tr("The output path exists and is not a directory.");
            return false;
        }
        if (!finalInfo.exists()) {
            if (!QDir().mkpath(mFinalPath)) {
                if (aError) *aError = tr("The output folder could not be created.");
                return false;
            }
            mCreatedFinalDir = true;
        }
        if (!QFileInfo(mFinalPath).isWritable()) {
            if (aError) *aError = tr("The output folder is not writable.");
            return false;
        }

        // A sequence's folder is a directory name, not a file name: its dots
        // are part of the name, not an extension. completeBaseName() dropped
        // them ("my.export" became "my"), writing frames under another stem.
        const QString folderName = QFileInfo(mFinalPath).fileName();
        const QString defaultStem = folderName.isEmpty() ? QStringLiteral("export") : folderName;
        mStem = mOutput.imageStem.isEmpty() ? defaultStem : mOutput.imageStem;

        // Whether any frame of this set already exists. The collision is about
        // the SET, not about one file: asking per frame is how a sequence used
        // to overwrite 0002..N after one accepted prompt.
        const QRegularExpression pattern(sequencePattern());
        bool exists = false;
        const QDir dir(mFinalPath);
        for (const QFileInfo& fi : dir.entryInfoList(QDir::Files)) {
            if (pattern.match(fi.fileName()).hasMatch()) { exists = true; break; }
        }
        if (exists) {
            switch (mOutput.overwrite) {
            case OverwritePolicy::Ask:
                mAskRequired = true;
                if (aError) *aError = tr("The output already exists.");
                return false;
            case OverwritePolicy::KeepBoth: {
                QString base = mFinalPath;
                while (base.endsWith(QLatin1Char('/'))) base.chop(1);
                const QFileInfo info(base);
                const QString parent = info.absolutePath();
                const QString name = info.fileName();
                QString chosen;
                for (int i = 2; i < 10000; ++i) {
                    const QString candidate =
                        parent + QLatin1Char('/') + name + QStringLiteral(" (%1)").arg(i);
                    if (!QFileInfo::exists(candidate)) { chosen = candidate; break; }
                }
                if (chosen.isEmpty()) {
                    if (aError) *aError = tr("No free output folder name was found.");
                    return false;
                }
                mNotices << tr("The set was written to %1, so the existing one is kept.")
                                .arg(QFileInfo(chosen).fileName());
                // The whole set gets the same suffix when the stem was derived
                // from the folder. An explicitly typed stem is the user's own
                // naming and is left alone.
                if (mOutput.imageStem.isEmpty()) {
                    const QString chosenName = QFileInfo(chosen).fileName();
                    if (!chosenName.isEmpty()) mStem = chosenName;
                }
                mFinalPath = chosen;
                if (!QDir().mkpath(mFinalPath)) {
                    if (aError) *aError = tr("The output folder could not be created.");
                    return false;
                }
                mCreatedFinalDir = true;
                break;
            }
            case OverwritePolicy::Replace:
                break;
            }
        }

        mTempPath = mFinalPath + QStringLiteral("/.ae-tmp-") + uniqueSuffix();
        if (!QDir().mkpath(mTempPath)) {
            if (mCreatedFinalDir) {
                QDir dir(mFinalPath);
                if (dir.exists()
                    && dir.entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot)
                           .isEmpty()) {
                    QDir().rmdir(mFinalPath);
                }
                mCreatedFinalDir = false;
            }
            if (aError) *aError = tr("A temporary folder could not be created in the output folder.");
            return false;
        }
    } else {
        QString notice;
        mFinalPath = reconcileExtension(mOutput.path, mExtension, &notice);
        if (!notice.isEmpty()) mNotices << notice;
        const QFileInfo finalInfo(mFinalPath);
        if (finalInfo.exists() && finalInfo.isDir()) {
            if (aError) *aError = tr("The output path is a directory; a file was expected.");
            return false;
        }
        const QFileInfo dirInfo(finalInfo.absolutePath());
        if (!dirInfo.exists() || !dirInfo.isDir()) {
            if (aError) *aError = tr("The output folder does not exist.");
            return false;
        }
        if (!dirInfo.isWritable()) {
            if (aError) *aError = tr("The output folder is not writable.");
            return false;
        }
        if (finalInfo.exists()) {
            switch (mOutput.overwrite) {
            case OverwritePolicy::Ask:
                mAskRequired = true;
                if (aError) *aError = tr("The output file already exists.");
                return false;
            case OverwritePolicy::KeepBoth: {
                const QString free = freeFileName(mFinalPath);
                mNotices << tr("Saved as %1, so the existing file is kept.")
                                .arg(QFileInfo(free).fileName());
                mFinalPath = free;
                break;
            }
            case OverwritePolicy::Replace:
                break;
            }
        }
        mTempPath = finalInfo.absolutePath() + QLatin1Char('/') + QStringLiteral(".ae-tmp-")
                    + uniqueSuffix() + QLatin1Char('.') + mExtension;
    }

    mPrepared = true;
    return true;
}

QString OutputTransaction::sequencePattern() const {
    // The set's own naming convention, which is the only thing a sequence can
    // use to tell its frames from an unrelated file in the same folder.
    const int digits = std::max(1, mOutput.digits);
    return QStringLiteral("^%1\\d{%2}\\.%3$")
        .arg(QRegularExpression::escape(mStem))
        .arg(digits)
        .arg(QRegularExpression::escape(mExtension));
}

bool OutputTransaction::verifyTemporaryExists(QString* aError) const {
    if (isSequence()) {
        const QDir dir(mTempPath);
        if (!dir.exists() || dir.entryList(QDir::Files).isEmpty()) {
            if (aError) *aError = tr("The export produced no frames.");
            return false;
        }
        return true;
    }
    const QFileInfo info(mTempPath);
    if (!info.isFile() || info.size() <= 0) {
        if (aError) *aError = tr("The export wrote no file.");
        return false;
    }
    return true;
}

bool OutputTransaction::commit(QList<ExportFile>* aFiles, QString* aError) {
    if (!mPrepared) {
        if (aError) *aError = tr("The output was not prepared.");
        return false;
    }
    if (mCommittedOk) {
        if (aFiles) *aFiles = mCommitted;
        return true;
    }
    if (!verifyTemporaryExists(aError)) return false;

    QList<ExportFile> committed;
    if (isSequence()) {
        const QDir temp(mTempPath);
        const QFileInfoList entries =
            temp.entryInfoList(QDir::Files | QDir::NoDotAndDotDot, QDir::Name);

        // Preflight EVERY destination name before moving any frame. A failed
        // replace used to leave the earlier frames of the new set beside the
        // untouched tail of the old one; refusing here keeps the old set whole.
        for (const QFileInfo& entry : entries) {
            const QString finalName = entry.fileName();
            const QString finalFile = mFinalPath + QLatin1Char('/') + finalName;
            const QFileInfo existing(finalFile);
            if (!existing.exists() && !existing.isSymLink()) continue;
            // KeepBoth promised the existing set would survive. A file that
            // appeared at a name this transaction chose as free is not ours
            // to destroy; fail and let the caller retry.
            if (mOutput.overwrite == OverwritePolicy::KeepBoth) {
                if (aError) {
                    *aError = tr("The file %1 was created while exporting; nothing was "
                                 "replaced.")
                                  .arg(finalName);
                }
                return false;
            }
            if (existing.isDir()) {
                if (aError) {
                    *aError = tr("The existing file %1 could not be replaced.").arg(finalName);
                }
                return false;
            }
        }

        QStringList producedNames;
        for (const QFileInfo& entry : entries) {
            const QString finalName = entry.fileName();
            const QString finalFile = mFinalPath + QLatin1Char('/') + finalName;
            if (QFileInfo::exists(finalFile)) {
                if (mOutput.overwrite == OverwritePolicy::KeepBoth) {
                    if (aError) {
                        *aError = tr("The file %1 was created while exporting; nothing was "
                                     "replaced.")
                                      .arg(finalName);
                    }
                    return false;
                }
                if (!QFile::remove(finalFile)) {
                    if (aError) {
                        *aError = tr("The existing file %1 could not be replaced.").arg(finalName);
                    }
                    return false;
                }
            }
            if (!QFile::rename(entry.absoluteFilePath(), finalFile)) {
                if (aError) *aError = tr("The frame %1 could not be moved into place.").arg(finalName);
                return false;
            }
            producedNames.append(finalName);
            ExportFile file;
            file.path = finalFile;
            file.bytes = QFileInfo(finalFile).size();
            committed.append(file);
        }

        // Stale frames from a previous, longer export. A set that keeps the old
        // tail is not the set the user asked for, and an uploader will find the
        // leftovers.
        const QRegularExpression pattern(sequencePattern());
        QDir finalDir(mFinalPath);
        int removed = 0;
        for (const QFileInfo& fi : finalDir.entryInfoList(QDir::Files, QDir::Name)) {
            if (!pattern.match(fi.fileName()).hasMatch()) continue;
            if (producedNames.contains(fi.fileName())) continue;
            if (QFile::remove(fi.absoluteFilePath())) ++removed;
        }
        if (removed > 0) {
            mNotices << QCoreApplication::translate(
                "OutputTransaction", "Removed %n stale frame(s) from a previous export.",
                nullptr, removed);
        }
        removeTree(mTempPath);
    } else {
        if (QFileInfo::exists(mFinalPath)) {
            if (mOutput.overwrite == OverwritePolicy::KeepBoth) {
                if (aError) {
                    *aError = tr("The output file was created while exporting; nothing was "
                                 "replaced.");
                }
                return false;
            }
            if (!QFile::remove(mFinalPath)) {
                if (aError) *aError = tr("The existing file could not be replaced.");
                return false;
            }
        }
        if (!QFile::rename(mTempPath, mFinalPath)) {
            if (aError) *aError = tr("The finished file could not be moved into place.");
            return false;
        }
        ExportFile file;
        file.path = mFinalPath;
        file.bytes = QFileInfo(mFinalPath).size();
        committed.append(file);
    }

    mCommitted = committed;
    mCommittedOk = true;
    if (aFiles) *aFiles = mCommitted;
    return true;
}

void OutputTransaction::abort() {
    if (isSequence()) {
        if (!mTempPath.isEmpty()) removeTree(mTempPath);
    } else if (!mTempPath.isEmpty()) {
        QFile::remove(mTempPath);
    }
    if (mCreatedFinalDir && !mCommittedOk) {
        // Only a folder this transaction created, and only while it is empty:
        // an aborted export must leave no trace of itself.
        QDir dir(mFinalPath);
        if (dir.exists() && dir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty()) {
            QDir().rmdir(mFinalPath);
        }
    }
    mPrepared = false;
}

void OutputTransaction::clearTemporaryOutput() {
    if (isSequence()) {
        if (mTempPath.isEmpty()) return;
        QDir dir(mTempPath);
        if (!dir.exists()) return;
        for (const QFileInfo& fi : dir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot)) {
            QFile::remove(fi.absoluteFilePath());
        }
        for (const QFileInfo& fi : dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            removeTree(fi.absoluteFilePath());
        }
    } else if (!mTempPath.isEmpty()) {
        QFile::remove(mTempPath);
    }
}

} // namespace exporting
} // namespace ctrl
