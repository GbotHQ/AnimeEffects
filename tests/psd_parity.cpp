// The PSD import parity harness.
// harness: Qt Test (QApplication + QOpenGLWidget; no window is presented).
//
// AnimeEffects' importer reads PSD through the shared psd-core library
// (find_package(psd-core CONFIG)). It used to read through src/img/PSDReader.cpp,
// the application's own reader; that reader is deleted now, and what is left of it
// is the ORACLE: the goldens under tests/psd_parity/golden/ record what it produced
// for every file this repository owns. "Migrated" is only worth anything if the
// documents are the same, so this harness compares the live importer against those
// frozen records.
//
// It is deliberately ABOVE the reader: it drives the real ctrl::ImageFileLoader
// into a real core::Project and records the two trees the application then
// renders from - the object tree (names, kinds, rects, visibility, clipping,
// depth, opacity, blend mode, the attached mask) and the resource tree (the
// identifiers, the layer images themselves), plus the loader's log and warnings.
// A reader that parsed the same bytes but placed a layer one pixel off, dropped
// a matte, or resolved a duplicate blend differently is a failure here.
//
// Modes
//   --check  (default)     compare the importer against each golden's `expected`
//   --accept <prefix>[,...] --note <text>
//                          rewrite `expected` from the current importer for the
//                          entries whose id starts with one of the prefixes, and
//                          record why plus the field-by-field differences against
//                          the golden's frozen `legacy` record. Only for a
//                          difference that is a deliberate improvement.
//
// THE GOLDENS ARE FROZEN. `--generate` (which used to record them) is refused: with
// the legacy reader gone, recording from the only remaining reader would compare
// psd-core with itself and prove nothing. Re-establishing an oracle is an explicit
// act on a tree that still has src/img/PSDReader.cpp - the refusal explains how.
//
// The corpus itself is not in this repository (it is the consumer checkouts'
// fixtures, several megabytes); tests/psd_parity/corpus.json names each file by
// (root, relative path) plus its SHA-256, so a changed file is reported instead
// of silently changing what the goldens mean. Roots default to the sibling
// checkouts under $HOME/dev and can be overridden with --root name=path.
//
// Run it by hand (scripts/run_suites.sh skips it when the corpus is absent):
//   QT_QPA_PLATFORM=offscreen ./build/tests/Debug/psd_parity --check
//
// ONE PROJECT FOR THE WHOLE RUN, RESET BETWEEN FILES. Each entry is one import of
// its own file through the real ctrl::ImageFileLoader into a real core::Project;
// what the project must NOT be is a NEW one per file. A core::Project owns the
// ShaderHolder, and the first image a project imports compiles the three
// mesh-transform programs: MEASURED 2026-12-08 under xvfb, that is 464 ms of a
// 465 ms import of a 64x64 three-layer fixture, after which the second and third
// layer of the same file cost 1.8 and 1.9 ms. Nineteen fresh projects therefore
// paid the same three compilations nineteen times - 8.5 s of this gate's 11.6 s of
// import time - to compare object and resource records that never look at a
// shader. The document is cleared between files instead (the object tree and the
// resource trees, the way the app's own TreeDeleter takes a tree out, see
// gui/res/res_ResourceUpdater), and both are asserted empty before the next import
// plus "exactly one image tree" after it, so a snapshot can only ever describe the
// file it was taken from.
#include <cmath>
#include <cstdio>
#include <functional>
#include <vector>

#include <QApplication>
#include <QDebug>
#include <QTest>
#include <QVector>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QOpenGLVersionFunctionsFactory>
#include <QOpenGLWidget>
#include <QStringList>
#include <QSurfaceFormat>
#include <QTextStream>

#include "XC.h"
#include "gui/AudioPlaybackWidget.h"
#include "core/Animator.h"
#include "core/FolderNode.h"
#include "core/LayerNode.h"
#include "core/MaskKey.h"
#include "core/ObjectTree.h"
#include "core/OpacityKey.h"
#include "core/Project.h"
#include "ctrl/ImageFileLoader.h"
#include "gl/DeviceInfo.h"
#include "gl/Global.h"
#include "img/BlendMode.h"
#include "img/Buffer.h"
#include "img/ResourceData.h"
#include "img/ResourceNode.h"
#include "img/Util.h"
#include "util/IProgressReporter.h"

// (it loads a project file's audio tracks, which this harness never does), and XC's
// assert/error handlers are process-global hooks every test binary defines itself.

namespace {

class AssertHandler : public XCAssertHandler {
public:
    void failure() const override { std::abort(); }
};
class ErrorHandler : public XCErrorHandler {
public:
    void critical(const QString&, const QString&, const QString&) const override { std::abort(); }
};

AssertHandler gAssertHandlerInstance;
ErrorHandler gErrorHandlerInstance;

QTextStream out(stdout);
QTextStream err(stderr);

// ---------------------------------------------------------------------------
// Snapshot: the document the importer produced, as comparable JSON
// ---------------------------------------------------------------------------

QString hashBytes(const void* aData, size_t aSize) {
    return QString::fromLatin1(
        QCryptographicHash::hash(
            QByteArrayView(static_cast<const char*>(aData), qsizetype(aSize)), QCryptographicHash::Sha256
        )
            .toHex()
    );
}

// Grayscale8 row by row: QImage rows carry an alignment pad, which must not be
// part of the hash (it is uninitialised in a converted image).
QString hashGrayImage(const QImage& aImage) {
    if (aImage.isNull())
        return QString();
    QCryptographicHash hash(QCryptographicHash::Sha256);
    for (int y = 0; y < aImage.height(); ++y) {
        hash.addData(QByteArrayView(
            reinterpret_cast<const char*>(aImage.constScanLine(y)), qsizetype(aImage.width())
        ));
    }
    return QString::fromLatin1(hash.result().toHex());
}

QString fixed(double aValue, int aDigits = 4) {
    // -0 must not read as a difference from 0
    if (std::abs(aValue) < 5e-5)
        aValue = 0.0;
    return QString::number(aValue, 'f', aDigits);
}

QJsonArray rectArray(const QRect& aRect) {
    return QJsonArray{aRect.x(), aRect.y(), aRect.width(), aRect.height()};
}

QJsonValue imageJson(const img::Buffer& aBuffer) {
    if (!aBuffer.data() || aBuffer.width() <= 0 || aBuffer.height() <= 0)
        return QJsonValue(QJsonValue::Null);
    QJsonObject obj;
    obj[QStringLiteral("size")] = QJsonArray{aBuffer.width(), aBuffer.height()};
    obj[QStringLiteral("format")] = int(aBuffer.format());
    obj[QStringLiteral("sha256")] = hashBytes(aBuffer.data(), aBuffer.size());
    return obj;
}

QJsonObject snapshotNode(core::ObjectNode& aNode) {
    QJsonObject obj;
    obj[QStringLiteral("name")] = aNode.name();
    obj[QStringLiteral("kind")] = aNode.type() == core::ObjectType_Layer ? QStringLiteral("layer") : QStringLiteral("folder");
    obj[QStringLiteral("rect")] = rectArray(aNode.initialRect());
    obj[QStringLiteral("visible")] = aNode.isVisible();
    obj[QStringLiteral("depth")] = fixed(aNode.initialDepth());
    if (core::Renderer* renderer = aNode.renderer()) {
        obj[QStringLiteral("blend")] = img::getQuadIdFromBlendMode(renderer->blendMode());
        obj[QStringLiteral("clipped")] = renderer->isClipped();
    }
    if (core::TimeLine* timeline = aNode.timeLine()) {
        if (core::TimeKey* key = timeline->baseValue(core::TimeKeyType_Opacity)) {
            obj[QStringLiteral("opacity")] = fixed(static_cast<core::OpacityKey*>(key)->data().opacity());
        }
        if (core::TimeKey* key = timeline->baseValue(core::TimeKeyType_Mask)) {
            const core::MaskKey::Data& data = static_cast<core::MaskKey*>(key)->data();
            const QImage& field = data.field();
            if (!field.isNull()) {
                QJsonObject mask;
                mask[QStringLiteral("size")] = QJsonArray{field.width(), field.height()};
                mask[QStringLiteral("sha256")] = hashGrayImage(field);
                const QRectF content = data.contentRect();
                mask[QStringLiteral("content")] = QJsonArray{
                    fixed(content.x()), fixed(content.y()), fixed(content.width()), fixed(content.height())
                };
                obj[QStringLiteral("mask")] = mask;
            }
        }
    }
    QJsonArray children;
    for (auto* child : aNode.children()) {
        children.append(snapshotNode(*child));
    }
    obj[QStringLiteral("children")] = children;
    return obj;
}

QJsonObject snapshotResource(const img::ResourceNode& aNode) {
    QJsonObject obj;
    obj[QStringLiteral("name")] = aNode.data().identifier();
    obj[QStringLiteral("identity")] = aNode.data().identityId();
    obj[QStringLiteral("layer")] = aNode.data().isLayer();
    obj[QStringLiteral("visible")] = aNode.data().isVisible();
    obj[QStringLiteral("blend")] = img::getQuadIdFromBlendMode(aNode.data().blendMode());
    obj[QStringLiteral("pos")] = QJsonArray{aNode.data().pos().x(), aNode.data().pos().y()};
    obj[QStringLiteral("image")] = imageJson(aNode.data().image());
    QJsonArray children;
    for (auto* child : aNode.children()) {
        children.append(snapshotResource(*child));
    }
    obj[QStringLiteral("children")] = children;
    return obj;
}

class Reporter : public util::IProgressReporter {
public:
    void setSection(const QString& aSection) override { mSection = aSection; }
    void setMaximum(int aMax) override { mMaximum = aMax; }
    void setProgress(int aValue) override { mValue = aValue; }
    bool wasCanceled() const override { return false; }

    QString mSection;
    int mMaximum = 0;
    int mValue = 0;
};

class TestAnimator : public core::Animator {
public:
    core::Frame currentFrame() const override { return core::Frame(); }
    void stop() override {}
    void suspend() override {}
    void resume() override {}
    bool isSuspended() const override { return false; }
};

struct Snapshot {
    QJsonObject json;
    bool ok = false;
};

// Empty the document the previous file filled, so the next import starts from the
// same state a fresh core::Project has - except for the GL programs it should keep.
// The object tree goes first: its LayerNodes hold handles into the resource trees.
void resetDocument(core::Project& aProject) {
    aProject.objectTree().grabTopNode(nullptr);
    while (!aProject.resourceHolder().imageTrees().empty()) {
        // Taking a tree out hands its nodes to the caller, which is what the app's
        // resource tree deleter does (gui/res/res_ResourceUpdater's TreeDeleter):
        // the holder owns them only for its own destroy().
        const core::ResourceHolder::ImageTree tree = aProject.resourceHolder().imageTree(0);
        aProject.resourceHolder().removeImageTree(0);
        delete tree.topNode;
    }
    XC_ASSERT(aProject.objectTree().topNode() == nullptr);
    XC_ASSERT(aProject.resourceHolder().imageTrees().empty());
}

Snapshot takeSnapshot(core::Project& aProject, const QString& aPath) {
    Snapshot snapshot;

    aProject.resourceHolder().setRootPath(QFileInfo(aPath).path());

    ctrl::ImageFileLoader loader(gl::DeviceInfo::instance());
    Reporter reporter;
    const bool loaded = loader.load(aPath, aProject, reporter);

    QJsonObject obj;
    obj[QStringLiteral("status")] = loaded ? QStringLiteral("ok") : QStringLiteral("error");
    obj[QStringLiteral("log")] = loader.log();
    QJsonArray warnings;
    for (const QString& warning : loader.warnings()) {
        warnings.append(warning);
    }
    obj[QStringLiteral("warnings")] = warnings;
    const QSize canvas = aProject.attribute().imageSize();
    obj[QStringLiteral("canvas")] = QJsonArray{canvas.width(), canvas.height()};
    if (loaded) {
        if (core::ObjectNode* top = aProject.objectTree().topNode()) {
            obj[QStringLiteral("objects")] = snapshotNode(*top);
        }
        // Exactly one: resetDocument() emptied the holder first, and this is what
        // makes reading the LAST tree correct rather than lucky.
        XC_ASSERT(aProject.resourceHolder().imageTrees().size() == 1);
        for (const auto& tree : aProject.resourceHolder().imageTrees()) {
            // The absolute path is machine-specific; the file name is what the
            // tree imports are keyed by.
            obj[QStringLiteral("asset")] = QFileInfo(tree.filePath).fileName();
            obj[QStringLiteral("resources")] = snapshotResource(*tree.topNode);
        }
    } else {
        obj[QStringLiteral("objects")] = QJsonValue(QJsonValue::Null);
        obj[QStringLiteral("resources")] = QJsonValue(QJsonValue::Null);
    }
    snapshot.json = obj;
    snapshot.ok = loaded;
    return snapshot;
}

// ---------------------------------------------------------------------------
// JSON diff with readable paths
// ---------------------------------------------------------------------------

QString valueText(const QJsonValue& aValue) {
    if (aValue.isObject()) {
        const QByteArray compact = QJsonDocument(aValue.toObject()).toJson(QJsonDocument::Compact);
        QString text = QString::fromUtf8(compact);
        return text.size() > 160 ? text.left(157) + QStringLiteral("...") : text;
    }
    if (aValue.isArray()) {
        const QByteArray compact = QJsonDocument(aValue.toArray()).toJson(QJsonDocument::Compact);
        QString text = QString::fromUtf8(compact);
        return text.size() > 120 ? text.left(117) + QStringLiteral("...") : text;
    }
    if (aValue.isString())
        return QStringLiteral("\"") + aValue.toString() + QStringLiteral("\"");
    if (aValue.isNull())
        return QStringLiteral("null");
    if (aValue.isBool())
        return aValue.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    return QString::number(aValue.toDouble());
}

void diffValues(
    const QJsonValue& aLhs, const QJsonValue& aRhs, const QString& aPath, QStringList& aOut, int aLimit
) {
    if (int(aOut.size()) >= aLimit)
        return;
    if (aLhs.type() != aRhs.type()) {
        // Null vs a value is the common "absent / present" shape and reads better
        // as one line than as two type complaints.
        aOut.append(QStringLiteral("%1: %2 != %3").arg(aPath, valueText(aLhs), valueText(aRhs)));
        return;
    }
    if (aLhs.isObject()) {
        const QJsonObject lhs = aLhs.toObject();
        const QJsonObject rhs = aRhs.toObject();
        QStringList keys = lhs.keys();
        for (const QString& key : rhs.keys()) {
            if (!keys.contains(key))
                keys.append(key);
        }
        keys.sort();
        for (const QString& key : keys) {
            diffValues(
                lhs.value(key), rhs.value(key),
                aPath.isEmpty() ? key : aPath + QStringLiteral(".") + key, aOut, aLimit
            );
            if (int(aOut.size()) >= aLimit)
                return;
        }
        return;
    }
    if (aLhs.isArray()) {
        const QJsonArray lhs = aLhs.toArray();
        const QJsonArray rhs = aRhs.toArray();
        const int count = std::max(lhs.size(), rhs.size());
        for (int i = 0; i < count; ++i) {
            diffValues(
                lhs.at(i), rhs.at(i), QStringLiteral("%1[%2]").arg(aPath).arg(i), aOut, aLimit
            );
            if (int(aOut.size()) >= aLimit)
                return;
        }
        return;
    }
    if (aLhs != aRhs) {
        aOut.append(QStringLiteral("%1: %2 != %3").arg(aPath, valueText(aLhs), valueText(aRhs)));
    }
}

QStringList diffSnapshots(const QJsonObject& aLhs, const QJsonObject& aRhs, int aLimit = 8) {
    QStringList differences;
    diffValues(QJsonValue(aLhs), QJsonValue(aRhs), QString(), differences, aLimit);
    return differences;
}

// ---------------------------------------------------------------------------
// Corpus
// ---------------------------------------------------------------------------

struct CorpusFile {
    QString id;
    QString path;
    QString sha256;
    bool required = false;
    bool present = false;
};

struct Corpus {
    QVector<CorpusFile> files;
    QStringList missingRoots;
};

QString expandHome(const QString& aPath) {
    if (aPath.startsWith(QLatin1String("~/")))
        return QDir::homePath() + aPath.mid(1);
    return aPath;
}

Corpus loadCorpus(const QString& aManifestPath, const QHash<QString, QString>& aRoots, QString& aError) {
    Corpus corpus;
    QFile file(aManifestPath);
    if (!file.open(QFile::ReadOnly)) {
        aError = QStringLiteral("cannot open the corpus manifest: ") + aManifestPath;
        return corpus;
    }
    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (doc.isNull() || !doc.isObject()) {
        aError = QStringLiteral("the corpus manifest is not JSON: ") + parseError.errorString();
        return corpus;
    }
    const QJsonObject root = doc.object();

    // `"self"` is the repository this manifest belongs to: tests/psd_parity/..
    QString selfRoot = QFileInfo(aManifestPath).absolutePath();
    selfRoot = QFileInfo(selfRoot + QStringLiteral("/../..")).absoluteFilePath();
    QHash<QString, QString> roots;
    const QJsonObject rootDefaults = root.value(QStringLiteral("roots")).toObject();
    for (auto it = rootDefaults.begin(); it != rootDefaults.end(); ++it) {
        roots.insert(it.key(), it.value().toString() == QLatin1String("self") ? selfRoot : expandHome(it.value().toString()));
    }
    for (auto it = aRoots.begin(); it != aRoots.end(); ++it) {
        roots.insert(it.key(), it.value());
    }

    for (const QJsonValue& value : root.value(QStringLiteral("files")).toArray()) {
        const QJsonObject entry = value.toObject();
        CorpusFile item;
        item.id = entry.value(QStringLiteral("id")).toString();
        item.sha256 = entry.value(QStringLiteral("sha256")).toString();
        item.required = entry.value(QStringLiteral("required")).toBool(false);
        const QString rootName = entry.value(QStringLiteral("root")).toString();
        const QString relative = entry.value(QStringLiteral("path")).toString();
        if (!roots.contains(rootName)) {
            aError = QStringLiteral("the corpus manifest names an unknown root: ") + rootName;
            return Corpus();
        }
        const QDir rootDir(roots.value(rootName));
        item.path = rootDir.absoluteFilePath(relative);
        item.present = QFileInfo::exists(item.path);
        if (!item.present && item.required) {
            aError = QStringLiteral("a required corpus file is missing: ") + item.path;
            return Corpus();
        }
        if (item.present && !item.sha256.isEmpty()) {
            // A golden only means anything for the bytes it was recorded from. A
            // fixture that was regenerated upstream is reported, not silently
            // compared against a record of different content.
            QFile file(item.path);
            if (!file.open(QFile::ReadOnly)) {
                aError = QStringLiteral("cannot read a corpus file: ") + item.path;
                return Corpus();
            }
            const QByteArray actual =
                QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256).toHex();
            if (QString::fromLatin1(actual) != item.sha256) {
                aError = QStringLiteral("a corpus file changed since the goldens were recorded: ") + item.id +
                         QStringLiteral(" (sha256 ") + QString::fromLatin1(actual) + QStringLiteral(", expected ") + item.sha256 + QStringLiteral(")");
                return Corpus();
            }
        }
        if (!item.present && !corpus.missingRoots.contains(rootName)) {
            corpus.missingRoots.append(rootName);
        }
        corpus.files.append(item);
    }
    return corpus;
}

// ---------------------------------------------------------------------------
// Golden files
// ---------------------------------------------------------------------------

QString goldenPathFor(const QString& aGoldenDir, const CorpusFile& aFile) {
    QString relative = aFile.id;
    relative.replace(QLatin1Char('/'), QStringLiteral("__"));
    return aGoldenDir + QStringLiteral("/") + relative + QStringLiteral(".json");
}

bool readGolden(const QString& aPath, QJsonObject& aOut) {
    QFile file(aPath);
    if (!file.open(QFile::ReadOnly))
        return false;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    if (!doc.isObject())
        return false;
    aOut = doc.object();
    return true;
}

bool writeGolden(const QString& aPath, const QJsonObject& aObject) {
    QDir().mkpath(QFileInfo(aPath).absolutePath());
    QFile file(aPath);
    if (!file.open(QFile::WriteOnly | QFile::Truncate))
        return false;
    file.write(QJsonDocument(aObject).toJson(QJsonDocument::Indented));
    return file.error() == QFileDevice::NoError;
}

// ---------------------------------------------------------------------------
// Modes
// ---------------------------------------------------------------------------

struct Options {
    QString manifest = QStringLiteral("tests/psd_parity/corpus.json");
    QString goldenDir = QStringLiteral("tests/psd_parity/golden");
    QString mode = QStringLiteral("check");
    QString acceptPrefixes;
    QString acceptNote;
    QString only;
    QHash<QString, QString> roots;
    bool strict = false;
};

// The legacy reader is deleted; the goldens are its frozen record. A mode that would
// need it again is refused with the one thing the caller actually needs: how to
// re-establish an oracle, instead of a silent recording from psd-core against itself.
int refuseRemovedMode(const QString& aArgument) {
    if (aArgument == QLatin1String("--generate")) {
        err << "--generate is gone: the goldens are FROZEN records of the hand-written\n"
               "reader (src/img/PSDReader.cpp), which this tree no longer contains.\n"
               "Recording them from the only remaining reader (psd-core) would compare\n"
               "psd-core with itself and prove nothing.\n"
               "\n"
               "To re-establish an oracle after a corpus change:\n"
               "  1. check out 357ff30f (or any commit whose src/img/PSDReader.cpp exists)\n"
               "     in a separate worktree and build it there;\n"
               "  2. run ITS psd_parity --generate --backend legacy --golden <dir>;\n"
               "  3. run THIS build's psd_parity --check --golden <dir> to confirm the\n"
               "     importer still reproduces that record, then copy <dir>'s entries for\n"
               "     this repository's files into tests/psd_parity/golden/.\n"
               "\n"
               "corpus.json's SHA-256 guard still reports a fixture whose bytes changed.\n"
               "A golden that no longer matches is a psd-core change to explain with\n"
               "--accept <id-prefix> --note \"why\" - never a --generate away.\n";
        return 2;
    }
    if (aArgument == QLatin1String("--diff")) {
        err << "--diff is gone: it ran the legacy reader against psd-core, and the legacy\n"
               "reader is deleted. Each golden's `legacy` field still holds the frozen\n"
               "record the old reader produced; --check compares the importer against\n"
               "`expected`, and --accept records a difference against `legacy`.\n";
        return 2;
    }
    err << aArgument << " is gone: it selected the legacy PSD backend, which is deleted.\n"
           "The importer has one path now; see --generate's refusal for how an oracle is\n"
           "re-established.\n";
    return 2;
}

int runAccept(const Options& aOptions, const Corpus& aCorpus, core::Project& aProject) {
    const QStringList prefixes = aOptions.acceptPrefixes.split(QLatin1Char(','), Qt::SkipEmptyParts);
    if (prefixes.isEmpty()) {
        err << "--accept needs at least one id prefix\n";
        return 2;
    }
    int accepted = 0;
    for (const CorpusFile& file : aCorpus.files) {
        if (!file.present)
            continue;
        bool matches = false;
        for (const QString& prefix : prefixes) {
            if (file.id.startsWith(prefix)) {
                matches = true;
                break;
            }
        }
        if (!matches)
            continue;
        const QString path = goldenPathFor(aOptions.goldenDir, file);
        QJsonObject golden;
        if (!readGolden(path, golden)) {
            err << "no golden at " << path << "\n";
            return 1;
        }
        resetDocument(aProject);
        const Snapshot migrated = takeSnapshot(aProject, file.path);
        const QStringList differences = diffSnapshots(golden.value(QStringLiteral("legacy")).toObject(), migrated.json);
        golden[QStringLiteral("expected")] = migrated.json;
        golden[QStringLiteral("intentional")] = aOptions.acceptNote;
        QJsonArray list;
        for (const QString& line : differences) {
            list.append(line);
        }
        golden[QStringLiteral("difference")] = list;
        if (!writeGolden(path, golden)) {
            err << "cannot write " << path << "\n";
            return 1;
        }
        ++accepted;
    }
    out << "accepted " << accepted << " golden(s)\n";
    return 0;
}

} // namespace

// ---------------------------------------------------------------------------
// The check mode is Qt Test: one data row per corpus FILE, so the JUnit report
// names the file and carries its own time. The project and the GL context are
// made once in main() and the rows reuse them (see "ONE project for the whole
// run" above); --accept is not a test run and stays the ordinary code path.
namespace {
Options gOptions;
Corpus gCorpus;
core::Project* gProject = nullptr;
int gSkipped = 0;
} // namespace

class TestPsdParity: public QObject {
    Q_OBJECT

private slots:
    void parity_data() {
        QTest::addColumn<QString>("id");
        QTest::addColumn<QString>("path");
        QTest::addColumn<QString>("goldenFile");
        QTest::addColumn<bool>("hasGolden");

        for (const CorpusFile& file : gCorpus.files) {
            if (!file.present) {
                ++gSkipped;
                out << "SKIP " << file.id << " (corpus file not present)\n";
                continue;
            }
            if (!gOptions.only.isEmpty() && !file.id.contains(gOptions.only))
                continue;
            const QString goldenFile = goldenPathFor(gOptions.goldenDir, file);
            QJsonObject ignored;
            const bool hasGolden = readGolden(goldenFile, ignored);
            if (!hasGolden && !file.required) {
                // Only the files this repository OWNS are a gate. A sibling
                // checkout that happens to be present brings files nobody has
                // recorded yet; failing on those would make the gate depend on
                // what else the machine has checked out.
                ++gSkipped;
                out << "SKIP " << file.id << " (present, no golden yet)\n";
                continue;
            }
            QTest::newRow(qPrintable(file.id))
                << file.id << file.path << goldenFile << hasGolden;
        }
        out.flush();
    }

    void parity() {
        QFETCH(QString, id);
        QFETCH(QString, path);
        QFETCH(QString, goldenFile);
        QFETCH(bool, hasGolden);

        QVERIFY2(hasGolden, qPrintable(id + QStringLiteral(": no golden at ") + goldenFile));
        QJsonObject golden;
        QVERIFY2(readGolden(goldenFile, golden),
                 qPrintable(id + QStringLiteral(": cannot read the golden at ") + goldenFile));

        resetDocument(*gProject);
        const Snapshot snapshot = takeSnapshot(*gProject, path);
        const QJsonObject expected = golden.value(QStringLiteral("expected")).toObject();
        const QStringList differences = diffSnapshots(expected, snapshot.json);
        for (const QString& line : differences)
            qWarning().noquote() << line;
        QVERIFY2(differences.isEmpty(),
                 qPrintable(QStringLiteral("%1: %2 difference(s)").arg(id).arg(differences.size())));
    }

    void cleanupTestCase() {
        if (!gCorpus.missingRoots.isEmpty())
            qInfo().noquote() << "absent corpus roots:" << gCorpus.missingRoots.join(QStringLiteral(", "));
        if (gOptions.strict)
            QVERIFY2(gSkipped == 0, qPrintable(QStringLiteral("--strict: %1 corpus file(s) were not present")
                                                   .arg(gSkipped)));
    }
};

XCAssertHandler* gXCAssertHandler = &gAssertHandlerInstance;
XCErrorHandler* gXCErrorHandler = &gErrorHandlerInstance;

int main(int argc, char** argv) {
    QApplication app(argc, argv);

    // A live GL context: core::ImageKey's mesh binds GL, and the loader creates one
    // per imported layer. Nothing renders.
    QSurfaceFormat format = QSurfaceFormat::defaultFormat();
    format.setProfile(QSurfaceFormat::CoreProfile);
    format.setVersion(gl::Global::kVersion.first, gl::Global::kVersion.second);
    QSurfaceFormat::setDefaultFormat(format);
    QOpenGLWidget glWidget;
    glWidget.resize(4, 4);
    glWidget.show();
    glWidget.makeCurrent();
    if (!glWidget.context()) {
        err << "=== psd_parity: no GL context ===\n";
        return 2;
    }
    auto* functions = QOpenGLVersionFunctionsFactory::get<gl::Global::Functions>(glWidget.context());
    if (!functions || !functions->initializeOpenGLFunctions()) {
        err << "=== psd_parity: no GL functions ===\n";
        return 2;
    }
    gl::Global::setContext(glWidget);
    gl::Global::setFunctions(*functions);

    // The importer reads the texture limit from gl::DeviceInfo::instance(), which
    // asserts when none was published. The exporters' harnesses publish a
    // synthetic one for the same reason.
    gl::DeviceInfo deviceInfo;
    deviceInfo.vender = "harness";
    deviceInfo.renderer = "harness";
    deviceInfo.version = "5";
    deviceInfo.maxTextureSize = 16384;
    deviceInfo.maxRenderBufferSize = 16384;
    gl::DeviceInfo::setInstance(&deviceInfo);

    Options options;
    QStringList passthrough;   // arguments Qt Test owns (-o, test names, ...)
    for (int i = 1; i < argc; ++i) {
        const QString arg = QString::fromLocal8Bit(argv[i]);
        auto next = [&]() -> QString { return i + 1 < argc ? QString::fromLocal8Bit(argv[++i]) : QString(); };
        if (arg == QLatin1String("--corpus")) {
            options.manifest = next();
        } else if (arg == QLatin1String("--golden")) {
            options.goldenDir = next();
        } else if (arg == QLatin1String("--generate") || arg == QLatin1String("--diff") || arg == QLatin1String("--backend")) {
            return refuseRemovedMode(arg);
        } else if (arg == QLatin1String("--check")) {
            options.mode = QStringLiteral("check");
        } else if (arg == QLatin1String("--accept")) {
            options.mode = QStringLiteral("accept");
            options.acceptPrefixes = next();
        } else if (arg == QLatin1String("--note")) {
            options.acceptNote = next();
        } else if (arg == QLatin1String("--report")) {
            err << "--report is gone with --diff: there are no two backends to diff.\n";
            return 2;
        } else if (arg == QLatin1String("--only")) {
            options.only = next();
        } else if (arg == QLatin1String("--root")) {
            const QString pair = next();
            const int equal = pair.indexOf(QLatin1Char('='));
            if (equal <= 0) {
                err << "--root wants name=path\n";
                return 2;
            }
            options.roots.insert(pair.left(equal), pair.mid(equal + 1));
        } else if (arg == QLatin1String("--strict")) {
            options.strict = true;
        } else if (arg == QLatin1String("--help") || arg == QLatin1String("-h")) {
            out << "usage: psd_parity [--check|--accept <prefixes> --note <text>]\n"
                   "                   [--corpus corpus.json] [--golden dir]\n"
                   "                   [--root name=path] [--only substring] [--strict]\n"
                   "\n"
                   "The goldens are frozen records of the deleted hand-written reader;\n"
                   "--generate and --diff are refused (see tests/psd_parity/README.md).\n";
            return 0;
        } else {
            passthrough << arg;
        }
    }

    QString error;
    const Corpus corpus = loadCorpus(options.manifest, options.roots, error);
    if (!error.isEmpty()) {
        err << "=== psd_parity: " << error << " ===\n";
        return 2;
    }
    if (corpus.files.isEmpty()) {
        err << "=== psd_parity: the corpus is empty ===\n";
        return 2;
    }

    // The one document every file is imported into (see the note at the top): its
    // ShaderHolder is what a fresh project per file kept rebuilding.
    TestAnimator animator;
    core::Project project(QString(), animator, nullptr);

    if (options.mode == QLatin1String("accept"))
        return runAccept(options, corpus, project);

    gOptions = options;
    gCorpus = corpus;
    gProject = &project;

    QVector<QByteArray> qtBytes;
    qtBytes.append(QByteArray(argv[0]));
    for (const QString& arg : passthrough)
        qtBytes.append(arg.toLocal8Bit());
    QVector<char*> qtArgv;
    qtArgv.reserve(qtBytes.size());
    for (QByteArray& bytes : qtBytes)
        qtArgv.append(bytes.data());

    TestPsdParity test;
    return QTest::qExec(&test, qtArgv.size(), qtArgv.data());
}

#include "psd_parity.moc"
