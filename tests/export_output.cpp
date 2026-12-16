// The output transaction and the structural verifier.
//
// The rules this pins: a file is a result only after it has been written to a
// temporary name, verified and renamed; an abort leaves nothing; the artifact
// owns the extension; KeepBoth never destroys the file it was asked to keep;
// and a sequence's commit replaces the SET, including the stale tail a shorter
// export would otherwise leave for an uploader to find.
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QTest>
#include <QImage>
#include <QTextStream>

#include <cstdio>

#include "ctrl/ExportTarget.h"
#include "ctrl/export/ExportVerifier.h"
#include "ctrl/export/OutputTransaction.h"
#include "media/FileVerifier.h"
#include "temp_util.h"

// The core library references two globals the application's main() provides and
// one GUI-side audio-loader stub (core/Project.cpp's .aemus sidecar path). These
// gates never render a project, but the linker needs the symbols.
#include "XCAssert.h"
#include "gui/AudioPlaybackWidget.h"

XCAssertHandler* gXCAssertHandler = nullptr;
XCErrorHandler* gXCErrorHandler = nullptr;

// harness: Qt Test (QGuiApplication: the sinks write real PNGs), one slot per
// independent output-transaction contract; each slot uses its own temporary dir.

using ctrl::exporting::ExportError;
using ctrl::exporting::ExportFile;
using ctrl::exporting::OutputSpec;
using ctrl::exporting::OutputTransaction;
using ctrl::exporting::OverwritePolicy;

static QByteArray aeCheckMessage(const char* aText) { return QByteArray(aText); }
static QByteArray aeCheckMessage(const QString& aText) { return aText.toUtf8(); }

#define check(ok, what) \
    QTest::qVerify((ok), #ok, aeCheckMessage(what).constData(), __FILE__, __LINE__)

static QString freshDir(const QString& aName) {
    const QString path = aeTestTempPath(aName);
    QDir(path).removeRecursively();
    QDir().mkpath(path);
    return path;
}

static void writeBytes(const QString& aPath, const QByteArray& aBytes) {
    QFile file(aPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return;
    file.write(aBytes);
}

static QByteArray readBytes(const QString& aPath) {
    QFile file(aPath);
    if (!file.open(QIODevice::ReadOnly)) return QByteArray();
    return file.readAll();
}

static bool writePng(const QString& aPath, const QSize& aSize, const QColor& aColor) {
    QImage image(aSize, QImage::Format_ARGB32);
    image.fill(aColor);
    return image.save(aPath, "PNG");
}

class TestExportOutput : public QObject {
    Q_OBJECT

private slots:
    void extensionReconciliation() {
        const QString dir = freshDir(QStringLiteral("output"));
        // ---- extension reconciliation -----------------------------------------
        {
            QString notice;
            const QString fixed =
                OutputTransaction::reconcileExtension(dir + QStringLiteral("/clip.mov"), QStringLiteral("mp4"), &notice);
            check(fixed == dir + QStringLiteral("/clip.mp4"), "a foreign extension is replaced by the artifact's");
            check(!notice.isEmpty(), "and the correction is stated, not silent");

            QString none;
            check(OutputTransaction::reconcileExtension(dir + QStringLiteral("/clip"), QStringLiteral("webm"), &none)
                      == dir + QStringLiteral("/clip.webm"),
                  "a name with no extension gets the artifact's");
            check(none.isEmpty(), "appending an extension is not a correction");

            QString same;
            check(OutputTransaction::reconcileExtension(dir + QStringLiteral("/clip.PNG"), QStringLiteral("png"), &same)
                      == dir + QStringLiteral("/clip.PNG"),
                  "a matching extension keeps the typed case");
            check(same.isEmpty(), "and says nothing");
        }
    }

    void fileTempThenCommit() {
        const QString dir = freshDir(QStringLiteral("output"));
        // ---- a file: temp -> commit -------------------------------------------
        {
            const QString finalPath = dir + QStringLiteral("/commit.mp4");
            OutputSpec out;
            out.path = finalPath;
            out.overwrite = OverwritePolicy::Replace;
            OutputTransaction tx(out, ctrl::ArtifactKind::Video, QStringLiteral("mp4"));
            QString error;
            check(tx.prepare(&error), "file transaction prepares");
            check(tx.tempPath() != finalPath && !QFileInfo::exists(finalPath),
                  "the temporary name is not the final name and nothing exists yet");
            writeBytes(tx.tempPath(), "new-bytes");
            check(QFileInfo::exists(tx.tempPath()), "the artifact is written to the temporary name");

            QList<ExportFile> files;
            check(tx.commit(&files, &error), "commit succeeds");
            check(QFileInfo::exists(finalPath) && readBytes(finalPath) == "new-bytes",
                  "the finished artifact is at the final name");
            check(files.size() == 1 && files.first().path == finalPath && files.first().bytes == 9,
                  "the result names the committed file and its size");
            check(!QFileInfo::exists(tx.tempPath()), "the temporary name is gone");

            tx.abort();
            check(QFileInfo::exists(finalPath), "abort after commit does not remove the result");
        }
    }

    void abortKeepsPreviousFile() {
        const QString dir = freshDir(QStringLiteral("output"));
        // ---- abort leaves the previous file untouched -------------------------
        {
            const QString finalPath = dir + QStringLiteral("/abort.mp4");
            writeBytes(finalPath, "old");
            OutputSpec out;
            out.path = finalPath;
            out.overwrite = OverwritePolicy::Replace;
            OutputTransaction tx(out, ctrl::ArtifactKind::Video, QStringLiteral("mp4"));
            QString error;
            check(tx.prepare(&error), "replacing transaction prepares");
            writeBytes(tx.tempPath(), "partial");
            check(readBytes(finalPath) == "old", "the old file is untouched while the new one is temp");
            tx.abort();
            check(readBytes(finalPath) == "old", "abort keeps the old file");
            check(!QFileInfo::exists(tx.tempPath()), "abort removes the partial file");
        }
    }

    void keepBoth() {
        const QString dir = freshDir(QStringLiteral("output"));
        // ---- KeepBoth ----------------------------------------------------------
        {
            const QString finalPath = dir + QStringLiteral("/both.mp4");
            writeBytes(finalPath, "first");
            OutputSpec out;
            out.path = finalPath;
            out.overwrite = OverwritePolicy::KeepBoth;
            OutputTransaction tx(out, ctrl::ArtifactKind::Video, QStringLiteral("mp4"));
            QString error;
            check(tx.prepare(&error), "KeepBoth transaction prepares");
            check(tx.finalPath() == dir + QStringLiteral("/both (2).mp4"),
                  "KeepBoth chooses the next free name");
            writeBytes(tx.tempPath(), "second");
            QList<ExportFile> files;
            check(tx.commit(&files, &error), "KeepBoth commits");
            check(readBytes(finalPath) == "first" && readBytes(tx.finalPath()) == "second",
                  "both files survive, with the second one under its own name");
        }
    }

    void askIsTheCallersQuestion() {
        const QString dir = freshDir(QStringLiteral("output"));
        // ---- Ask is the caller's question -------------------------------------
        {
            const QString finalPath = dir + QStringLiteral("/ask.mp4");
            writeBytes(finalPath, "old");
            OutputSpec out;
            out.path = finalPath;
            out.overwrite = OverwritePolicy::Ask;
            OutputTransaction tx(out, ctrl::ArtifactKind::Video, QStringLiteral("mp4"));
            QString error;
            check(!tx.prepare(&error) && tx.askRequired(),
                  "Ask with an existing target reports that the caller must ask");
            check(readBytes(finalPath) == "old", "and writes nothing");
        }
    }

    void sequenceReplacesSet() {
        const QString dir = freshDir(QStringLiteral("output"));
        // ---- a sequence: replace the set, remove the stale tail ----------------
        {
            const QString finalDir = freshDir(QStringLiteral("sequence"));
            writeBytes(finalDir + QStringLiteral("/seq0001.png"), "old1");
            writeBytes(finalDir + QStringLiteral("/seq0002.png"), "old2");
            writeBytes(finalDir + QStringLiteral("/seq0009.png"), "stale");
            writeBytes(finalDir + QStringLiteral("/unrelated.txt"), "keep");

            OutputSpec out;
            out.path = finalDir;
            out.imageStem = QStringLiteral("seq");
            out.overwrite = OverwritePolicy::Replace;
            OutputTransaction tx(out, ctrl::ArtifactKind::Sequence, QStringLiteral("png"));
            QString error;
            check(tx.prepare(&error), "sequence transaction prepares");
            const QString temp = tx.tempPath();
            check(QDir(temp).exists(), "it writes into a temporary directory");
            writeBytes(temp + QStringLiteral("/seq0001.png"), "new1");
            writeBytes(temp + QStringLiteral("/seq0002.png"), "new2");
            writeBytes(temp + QStringLiteral("/seq0003.png"), "new3");

            QList<ExportFile> files;
            check(tx.commit(&files, &error), "sequence commit succeeds");
            check(readBytes(finalDir + QStringLiteral("/seq0001.png")) == "new1"
                      && readBytes(finalDir + QStringLiteral("/seq0003.png")) == "new3",
                  "the new frames are in the final directory");
            check(!QFileInfo::exists(finalDir + QStringLiteral("/seq0009.png")),
                  "the stale tail of the previous, longer export is removed");
            check(readBytes(finalDir + QStringLiteral("/unrelated.txt")) == "keep",
                  "a file that is not part of the set is left alone");
            check(QDir(temp).exists() == false, "the temporary directory is gone");
            check(!tx.notices().isEmpty(), "the stale removal is stated in the notices");
            check(files.size() == 3, "the result has one entry per committed frame");
        }
    }

    void sequenceKeepBoth() {
        const QString dir = freshDir(QStringLiteral("output"));
        // ---- a sequence: KeepBoth moves the whole set --------------------------
        {
            const QString finalDir = freshDir(QStringLiteral("sequence_keep"));
            writeBytes(finalDir + QStringLiteral("/set0001.png"), "first");
            OutputSpec out;
            out.path = finalDir;
            out.imageStem = QStringLiteral("set");
            out.overwrite = OverwritePolicy::KeepBoth;
            OutputTransaction tx(out, ctrl::ArtifactKind::Sequence, QStringLiteral("png"));
            QString error;
            check(tx.prepare(&error), "sequence KeepBoth prepares");
            check(tx.finalPath() == finalDir + QStringLiteral(" (2)"),
                  "the whole set moves into a new directory");
            writeBytes(tx.tempPath() + QStringLiteral("/set0001.png"), "second");
            QList<ExportFile> files;
            check(tx.commit(&files, &error), "sequence KeepBoth commits");
            check(readBytes(finalDir + QStringLiteral("/set0001.png")) == "first"
                      && readBytes(finalDir + QStringLiteral(" (2)/set0001.png")) == "second",
                  "the existing set is kept intact");
        }
    }

    void sequenceCollisionPreflightKeepsSet() {
        const QString finalDir = freshDir(QStringLiteral("sequence_collision"));
        writeBytes(finalDir + QStringLiteral("/seq0001.png"), "old1");
        writeBytes(finalDir + QStringLiteral("/seq0003.png"), "old3");

        OutputSpec out;
        out.path = finalDir;
        out.imageStem = QStringLiteral("seq");
        out.overwrite = OverwritePolicy::Replace;
        OutputTransaction tx(out, ctrl::ArtifactKind::Sequence, QStringLiteral("png"));
        QString error;
        check(tx.prepare(&error), "sequence transaction prepares");
        const QString temp = tx.tempPath();
        writeBytes(temp + QStringLiteral("/seq0001.png"), "new1");
        writeBytes(temp + QStringLiteral("/seq0002.png"), "new2");
        writeBytes(temp + QStringLiteral("/seq0004.png"), "new4");

        // An obstacle at a LATER frame (a non-empty directory cannot be removed
        // by QFile::remove) must fail the commit before any earlier frame is
        // moved, or a failed Replace leaves a mixed old/new set.
        const QString obstacle = finalDir + QStringLiteral("/seq0002.png");
        check(QDir().mkpath(obstacle), "the obstacle directory exists");
        writeBytes(obstacle + QStringLiteral("/keep"), "x");

        QList<ExportFile> files;
        check(!tx.commit(&files, &error), "a collision at a later frame fails the commit");
        check(!error.isEmpty(), "and the failure is explained");
        check(readBytes(finalDir + QStringLiteral("/seq0001.png")) == "old1",
              "no earlier frame was moved before the failing one");
        check(readBytes(finalDir + QStringLiteral("/seq0003.png")) == "old3",
              "the old set is untouched");
        check(QDir(temp).exists(), "the temporary set remains until the transaction aborts");
        tx.abort();
        check(!QDir(temp).exists(), "abort removes the temporary set");
        check(QDir(obstacle).exists(), "and the obstacle is not removed");
    }

    void keepBothPicksNextFreeName() {
        const QString dir = freshDir(QStringLiteral("output_keepnext"));
        {
            const QString finalPath = dir + QStringLiteral("/out.mp4");
            writeBytes(finalPath, "first");
            writeBytes(dir + QStringLiteral("/out (2).mp4"), "second");
            OutputSpec out;
            out.path = finalPath;
            out.overwrite = OverwritePolicy::KeepBoth;
            OutputTransaction tx(out, ctrl::ArtifactKind::Video, QStringLiteral("mp4"));
            QString error;
            check(tx.prepare(&error), "KeepBoth prepares with two existing files");
            check(tx.finalPath() == dir + QStringLiteral("/out (3).mp4"),
                  QStringLiteral("the third free name is chosen (%1)").arg(tx.finalPath()));
            writeBytes(tx.tempPath(), "third");
            QList<ExportFile> files;
            check(tx.commit(&files, &error), "and commits");
            check(readBytes(finalPath) == "first"
                      && readBytes(dir + QStringLiteral("/out (2).mp4")) == "second"
                      && readBytes(tx.finalPath()) == "third",
                  "both existing files survive and the third is written");
        }
        {
            const QString finalDir = freshDir(QStringLiteral("sequence_keepnext"));
            writeBytes(finalDir + QStringLiteral("/set0001.png"), "first");
            const QString secondDir = finalDir + QStringLiteral(" (2)");
            QDir().mkpath(secondDir);
            writeBytes(secondDir + QStringLiteral("/set0001.png"), "second");
            OutputSpec out;
            out.path = finalDir;
            out.imageStem = QStringLiteral("set");
            out.overwrite = OverwritePolicy::KeepBoth;
            OutputTransaction tx(out, ctrl::ArtifactKind::Sequence, QStringLiteral("png"));
            QString error;
            check(tx.prepare(&error), "sequence KeepBoth prepares with two existing sets");
            check(tx.finalPath() == finalDir + QStringLiteral(" (3)"),
                  QStringLiteral("the third free folder is chosen (%1)").arg(tx.finalPath()));
            writeBytes(tx.tempPath() + QStringLiteral("/set0001.png"), "third");
            QList<ExportFile> files;
            check(tx.commit(&files, &error), "the third set commits");
            check(readBytes(finalDir + QStringLiteral("/set0001.png")) == "first"
                      && readBytes(secondDir + QStringLiteral("/set0001.png")) == "second"
                      && readBytes(tx.finalPath() + QStringLiteral("/set0001.png")) == "third",
                  "all three sets survive under their own folders");
        }
    }

    void replaceCommitReplacesExistingFile() {
        const QString dir = freshDir(QStringLiteral("output_replace"));
        const QString finalPath = dir + QStringLiteral("/target.mp4");
        writeBytes(finalPath, "old");
        OutputSpec out;
        out.path = finalPath;
        out.overwrite = OverwritePolicy::Replace;
        OutputTransaction tx(out, ctrl::ArtifactKind::Video, QStringLiteral("mp4"));
        QString error;
        check(tx.prepare(&error), "Replace prepares over an existing file");
        writeBytes(tx.tempPath(), "new-bytes");
        check(readBytes(finalPath) == "old", "the old file survives while the new one is temporary");
        QList<ExportFile> files;
        check(tx.commit(&files, &error), "Replace commits");
        check(readBytes(finalPath) == "new-bytes", "the new bytes replace the old ones");
        check(files.size() == 1 && files.first().path == finalPath && files.first().bytes == 9,
              "the result describes the replaced file");
    }

    void keepBothLateCollisionLeavesBothSetsAlone() {
        const QString root = freshDir(QStringLiteral("output_race"));
        {
            const QString finalPath = root + QStringLiteral("/race.mp4");
            writeBytes(finalPath, "first");
            OutputSpec out;
            out.path = finalPath;
            out.overwrite = OverwritePolicy::KeepBoth;
            OutputTransaction tx(out, ctrl::ArtifactKind::Video, QStringLiteral("mp4"));
            QString error;
            check(tx.prepare(&error), "file KeepBoth prepares");
            const QString chosen = tx.finalPath();
            check(chosen == root + QStringLiteral("/race (2).mp4"), "it chose the second name");
            writeBytes(tx.tempPath(), "second");
            writeBytes(chosen, "appeared"); // someone creates it after prepare
            QList<ExportFile> files;
            check(!tx.commit(&files, &error),
                  "a file that appeared at the chosen name fails the commit");
            check(readBytes(finalPath) == "first",
                  "the original is untouched");
            check(readBytes(chosen) == "appeared",
                  "the file that appeared is not overwritten");
            tx.abort();
            check(readBytes(chosen) == "appeared" && !QFileInfo::exists(tx.tempPath()),
                  "abort removes only the temporary file");
        }
        {
            const QString finalDir = freshDir(QStringLiteral("seq_race"));
            writeBytes(finalDir + QStringLiteral("/set0001.png"), "first");
            OutputSpec out;
            out.path = finalDir;
            out.imageStem = QStringLiteral("set");
            out.overwrite = OverwritePolicy::KeepBoth;
            OutputTransaction tx(out, ctrl::ArtifactKind::Sequence, QStringLiteral("png"));
            QString error;
            check(tx.prepare(&error), "sequence KeepBoth prepares");
            const QString chosen = tx.finalPath();
            check(chosen == finalDir + QStringLiteral(" (2)"),
                  QStringLiteral("it chose the second folder (%1)").arg(chosen));
            writeBytes(tx.tempPath() + QStringLiteral("/set0001.png"), "second");
            writeBytes(tx.tempPath() + QStringLiteral("/set0002.png"), "third");
            // The second name appears in the chosen folder after prepare.
            writeBytes(chosen + QStringLiteral("/set0002.png"), "appeared");
            QList<ExportFile> files;
            check(!tx.commit(&files, &error),
                  "an appeared frame in the chosen folder fails the commit");
            check(readBytes(finalDir + QStringLiteral("/set0001.png")) == "first",
                  "the original set is untouched");
            check(!QFileInfo::exists(chosen + QStringLiteral("/set0001.png")),
                  "no earlier frame was moved into the chosen folder");
            check(readBytes(chosen + QStringLiteral("/set0002.png")) == "appeared",
                  "the appeared frame is not overwritten");
            tx.abort();
            check(!QDir(tx.tempPath()).exists(), "abort removes the temporary set");
            check(readBytes(chosen + QStringLiteral("/set0002.png")) == "appeared",
                  "and leaves the appeared frame");
        }
    }

    void defaultStemKeepsDirectoryDots() {
        const QString finalDir = freshDir(QStringLiteral("my.export"));
        OutputSpec out;
        out.path = finalDir;
        out.overwrite = OverwritePolicy::Replace;
        OutputTransaction tx(out, ctrl::ArtifactKind::Sequence, QStringLiteral("png"));
        QString error;
        check(tx.prepare(&error), "sequence transaction on a dotted folder prepares");
        check(tx.sequenceStem() == QStringLiteral("my.export"),
              QStringLiteral("the folder's whole name is the default stem, dots included (%1)")
                  .arg(tx.sequenceStem()));
    }

    void unicodeSpacesAndLongPathsWriteThrough() {
        const QString root = freshDir(QStringLiteral("output_unicode"));
        const QString unicodeDir = root + QStringLiteral("/Ünïcode 名称 with spaces");
        check(QDir().mkpath(unicodeDir), "a Unicode folder with spaces exists");
        const QString longStem = QStringLiteral("Ünïcode 名称 ") + QString(150, QLatin1Char('x'));

        // File artifact with a long Unicode name in a Unicode folder.
        {
            const QString finalPath = unicodeDir + QStringLiteral("/") + longStem + QStringLiteral(".mp4");
            OutputSpec out;
            out.path = finalPath;
            out.overwrite = OverwritePolicy::Replace;
            OutputTransaction tx(out, ctrl::ArtifactKind::Video, QStringLiteral("mp4"));
            QString error;
            check(tx.prepare(&error), "the long Unicode file transaction prepares");
            check(tx.finalPath() == finalPath,
                  "the exact Unicode path is kept, not mangled");
            writeBytes(tx.tempPath(), "unicode-file");
            QList<ExportFile> files;
            check(tx.commit(&files, &error), "the long Unicode file commits");
            check(readBytes(finalPath) == "unicode-file",
                  "and reads back through the exact path");

            QString notice;
            const QString foreign = unicodeDir + QStringLiteral("/Ünïcode clip.mov");
            check(OutputTransaction::reconcileExtension(foreign, QStringLiteral("mp4"), &notice)
                      == unicodeDir + QStringLiteral("/Ünïcode clip.mp4"),
                  "a foreign extension on a Unicode name is reconciled");
            check(!notice.isEmpty(), "and says so");
        }

        // Sequence set with a long Unicode stem inside a Unicode folder.
        {
            const QString finalDir = unicodeDir + QStringLiteral("/frames 帧");
            QDir().mkpath(finalDir);
            OutputSpec out;
            out.path = finalDir;
            out.imageStem = longStem;
            out.overwrite = OverwritePolicy::Replace;
            OutputTransaction tx(out, ctrl::ArtifactKind::Sequence, QStringLiteral("png"));
            QString error;
            check(tx.prepare(&error), "the long Unicode sequence prepares");
            const QString expectedName = longStem + QStringLiteral("0001.png");
            writeBytes(tx.tempPath() + QStringLiteral("/") + expectedName, "unicode-frame");
            QList<ExportFile> files;
            check(tx.commit(&files, &error), "the long Unicode sequence commits");
            check(readBytes(finalDir + QStringLiteral("/") + expectedName) == "unicode-frame",
                  "the frame exists under its exact Unicode name");
        }
    }

    void prepareRefusesMissingKindAndWrongKind() {
        const QString root = freshDir(QStringLiteral("output_refuse"));
        {
            OutputSpec out;
            out.path = root + QStringLiteral("/missing/out.mp4");
            out.overwrite = OverwritePolicy::Replace;
            OutputTransaction tx(out, ctrl::ArtifactKind::Video, QStringLiteral("mp4"));
            QString error;
            check(!tx.prepare(&error) && !tx.askRequired(),
                  "a missing parent folder refuses before writing");
            check(!error.isEmpty(), "with a sentence naming the problem");
        }
        {
            const QString rootDir = freshDir(QStringLiteral("output_is_dir"));
            const QString taken = rootDir + QStringLiteral("/taken.mp4");
            check(QDir().mkpath(taken), "a directory already carries the artifact name");
            OutputSpec out;
            out.path = taken;
            out.overwrite = OverwritePolicy::Replace;
            OutputTransaction tx(out, ctrl::ArtifactKind::Video, QStringLiteral("mp4"));
            QString error;
            check(!tx.prepare(&error),
                  "a directory where a file is needed refuses before writing");
            check(!error.isEmpty(), "and explains the kind mismatch");
        }
        {
            const QString finalFile = root + QStringLiteral("/a_file");
            writeBytes(finalFile, "not a folder");
            OutputSpec out;
            out.path = finalFile;
            out.imageStem = QStringLiteral("seq");
            out.overwrite = OverwritePolicy::Replace;
            OutputTransaction tx(out, ctrl::ArtifactKind::Sequence, QStringLiteral("png"));
            QString error;
            check(!tx.prepare(&error),
                  "a file where a sequence folder is needed refuses before writing");
            check(!error.isEmpty(), "and explains the kind mismatch");
            check(readBytes(finalFile) == "not a folder",
                  "the existing file is untouched");
        }
    }

    void catalogMinScalePctInsideCaps() {
        const QString dir = freshDir(QStringLiteral("output_catalog"));
        const QString table = dir + QStringLiteral("/targets.xml");
        writeBytes(table, QByteArrayLiteral(
            "<export_targets>\n"
            "  <destination id=\"test.capped\" label=\"Capped\" container=\"gif\"\n"
            "               codec=\"gif\" codecs=\"gif\" default=\"gif\"\n"
            "               alpha=\"forbidden\" audio=\"forbidden\" loop=\"choice\"\n"
            "               source=\"test\" checked=\"2026-12-16\" verified=\"true\">\n"
            "    <size mode=\"free\"/>\n"
            "    <caps maxBytes=\"1000\" minScalePct=\"40\"/>\n"
            "  </destination>\n"
            "</export_targets>\n"));
        const QList<ctrl::ExportTarget> loaded = ctrl::ExportTargets::load(table);
        check(loaded.size() == 1, QStringLiteral("the synthetic catalog row loads"));
        if (!loaded.isEmpty()) {
            check(loaded.first().minScalePct == 40,
                  QStringLiteral("a minScalePct tabulated inside <caps> is honoured (%1)")
                      .arg(loaded.first().minScalePct));
        }
    }

    void verificationNamesTheProblem() {
        const QString dir = freshDir(QStringLiteral("output"));
        // ---- verification says what is wrong ----------------------------------
        {
            const QString corrupt = dir + QStringLiteral("/corrupt.mp4");
            writeBytes(corrupt, "not a video at all");
            ctrl::exporting::VerifyExpectation expected;
            expected.artifact = ctrl::ArtifactKind::Video;
            expected.size = QSize(320, 180);
            expected.fps = 24;
            ExportError error;
            check(!ctrl::exporting::verifyArtifact(corrupt, expected, &error),
                  "a corrupt video fails verification");
            check(error.code == ExportError::VerifyFailed && !error.message.isEmpty(),
                  "and the failure is typed and explained");

            const QString png = dir + QStringLiteral("/still.png");
            check(writePng(png, QSize(32, 16), Qt::red), "fixture still written");
            ctrl::exporting::VerifyExpectation still;
            still.artifact = ctrl::ArtifactKind::Still;
            still.size = QSize(32, 16);
            still.imageSuffix = QStringLiteral("png");
            check(ctrl::exporting::verifyArtifact(png, still, &error),
                  "a correct still passes verification");

            still.size = QSize(64, 16);
            check(!ctrl::exporting::verifyArtifact(png, still, &error),
                  "a wrong-sized still is rejected");

            // A single-pixel mismatch is still a different image: the old ±1
            // tolerance for video must not accept a wrong still size.
            still.size = QSize(33, 16);
            check(!ctrl::exporting::verifyArtifact(png, still, &error),
                  "a still one pixel off the planned width is rejected");
            still.size = QSize(32, 15);
            check(!ctrl::exporting::verifyArtifact(png, still, &error),
                  "a still one pixel off the planned height is rejected");

            // The media probe is the one both the verifier and the UI read.
            const media::ImageProbe probe = media::probeImage(png);
            check(probe.ok && probe.size == QSize(32, 16) && probe.format == QLatin1String("png"),
                  "the image probe reports size and format");
        }
    }
};

QTEST_MAIN(TestExportOutput)
#include "export_output.moc"
