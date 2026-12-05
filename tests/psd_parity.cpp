// The PSD import parity harness.
//
// AnimeEffects' importer is moving from src/img/PSDReader.cpp to the shared
// psd-core library (find_package(psd-core CONFIG)). "Migrated" is only worth
// anything if the documents it produces are the same, so this harness records
// what the importer does for every file in the corpus and compares.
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
//   --generate             record `legacy` and `expected` from the current backend
//   --check  (default)     compare the current backend against each golden's
//                          `expected`
//   --diff                 run BOTH backends and report where they disagree; this
//                          is the transition instrument, it needs the legacy
//                          reader to still exist
//   --accept <prefix>[,...] --note <text>
//                          rewrite `expected` from the NEW backend for the entries
//                          whose id starts with one of the prefixes, and record why.
//                          Only for a difference that is a deliberate improvement.
//
// The corpus itself is not in this repository (it is the consumer checkouts'
// fixtures, several megabytes); tests/psd_parity/corpus.json names each file by
// (root, relative path) plus its SHA-256, so a changed file is reported instead
// of silently changing what the goldens mean. Roots default to the sibling
// checkouts under $HOME/dev and can be overridden with --root name=path.
//
// Run it by hand (scripts/run_suites.sh skips it when the corpus is absent):
//   QT_QPA_PLATFORM=offscreen ./build/tests/Debug/psd_parity --check
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <vector>

#include <QApplication>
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

// core::Project's constructor path references the GUI AudioPlaybackWidget::deserialize
// (it loads a project file's audio tracks, which this harness never does), and XC's
// assert/error handlers are process-global hooks every test binary defines itself.
bool AudioPlaybackWidget::deserialize(const QJsonObject&, std::vector<audioConfig>*) { return false; }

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
    obj["size"] = QJsonArray{aBuffer.width(), aBuffer.height()};
    obj["format"] = int(aBuffer.format());
    obj["sha256"] = hashBytes(aBuffer.data(), aBuffer.size());
    return obj;
}

QJsonObject snapshotNode(core::ObjectNode& aNode) {
    QJsonObject obj;
    obj["name"] = aNode.name();
    obj["kind"] = aNode.type() == core::ObjectType_Layer ? "layer" : "folder";
    obj["rect"] = rectArray(aNode.initialRect());
    obj["visible"] = aNode.isVisible();
    obj["depth"] = fixed(aNode.initialDepth());
    if (core::Renderer* renderer = aNode.renderer()) {
        obj["blend"] = img::getQuadIdFromBlendMode(renderer->blendMode());
        obj["clipped"] = renderer->isClipped();
    }
    if (core::TimeLine* timeline = aNode.timeLine()) {
        if (core::TimeKey* key = timeline->baseValue(core::TimeKeyType_Opacity)) {
            obj["opacity"] = fixed(static_cast<core::OpacityKey*>(key)->data().opacity());
        }
        if (core::TimeKey* key = timeline->baseValue(core::TimeKeyType_Mask)) {
            const core::MaskKey::Data& data = static_cast<core::MaskKey*>(key)->data();
            const QImage& field = data.field();
            if (!field.isNull()) {
                QJsonObject mask;
                mask["size"] = QJsonArray{field.width(), field.height()};
                mask["sha256"] = hashGrayImage(field);
                const QRectF content = data.contentRect();
                mask["content"] = QJsonArray{
                    fixed(content.x()), fixed(content.y()), fixed(content.width()), fixed(content.height())
                };
                obj["mask"] = mask;
            }
        }
    }
    QJsonArray children;
    for (auto* child : aNode.children()) {
        children.append(snapshotNode(*child));
    }
    obj["children"] = children;
    return obj;
}

QJsonObject snapshotResource(const img::ResourceNode& aNode) {
    QJsonObject obj;
    obj["name"] = aNode.data().identifier();
    obj["identity"] = aNode.data().identityId();
    obj["layer"] = aNode.data().isLayer();
    obj["visible"] = aNode.data().isVisible();
    obj["blend"] = img::getQuadIdFromBlendMode(aNode.data().blendMode());
    obj["pos"] = QJsonArray{aNode.data().pos().x(), aNode.data().pos().y()};
    obj["image"] = imageJson(aNode.data().image());
    QJsonArray children;
    for (auto* child : aNode.children()) {
        children.append(snapshotResource(*child));
    }
    obj["children"] = children;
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

Snapshot takeSnapshot(const QString& aPath) {
    Snapshot snapshot;

    TestAnimator animator;
    auto project = std::make_unique<core::Project>(QString(), animator, nullptr);
    project->resourceHolder().setRootPath(QFileInfo(aPath).path());

    ctrl::ImageFileLoader loader(gl::DeviceInfo::instance());
    Reporter reporter;
    const bool loaded = loader.load(aPath, *project, reporter);

    QJsonObject obj;
    obj["status"] = loaded ? "ok" : "error";
    obj["log"] = loader.log();
    QJsonArray warnings;
    for (const QString& warning : loader.warnings()) {
        warnings.append(warning);
    }
    obj["warnings"] = warnings;
    const QSize canvas = project->attribute().imageSize();
    obj["canvas"] = QJsonArray{canvas.width(), canvas.height()};
    if (loaded) {
        if (core::ObjectNode* top = project->objectTree().topNode()) {
            obj["objects"] = snapshotNode(*top);
        }
        for (const auto& tree : project->resourceHolder().imageTrees()) {
            // The absolute path is machine-specific; the file name is what the
            // tree imports are keyed by.
            obj["asset"] = QFileInfo(tree.filePath).fileName();
            obj["resources"] = snapshotResource(*tree.topNode);
        }
    } else {
        obj["objects"] = QJsonValue(QJsonValue::Null);
        obj["resources"] = QJsonValue(QJsonValue::Null);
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
        return text.size() > 160 ? text.left(157) + "..." : text;
    }
    if (aValue.isArray()) {
        const QByteArray compact = QJsonDocument(aValue.toArray()).toJson(QJsonDocument::Compact);
        QString text = QString::fromUtf8(compact);
        return text.size() > 120 ? text.left(117) + "..." : text;
    }
    if (aValue.isString())
        return "\"" + aValue.toString() + "\"";
    if (aValue.isNull())
        return "null";
    if (aValue.isBool())
        return aValue.toBool() ? "true" : "false";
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
        aOut.append(QString("%1: %2 != %3").arg(aPath, valueText(aLhs), valueText(aRhs)));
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
                aPath.isEmpty() ? key : aPath + "." + key, aOut, aLimit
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
                lhs.at(i), rhs.at(i), QString("%1[%2]").arg(aPath).arg(i), aOut, aLimit
            );
            if (int(aOut.size()) >= aLimit)
                return;
        }
        return;
    }
    if (aLhs != aRhs) {
        aOut.append(QString("%1: %2 != %3").arg(aPath, valueText(aLhs), valueText(aRhs)));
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
    if (aPath.startsWith("~/"))
        return QDir::homePath() + aPath.mid(1);
    return aPath;
}

Corpus loadCorpus(const QString& aManifestPath, const QHash<QString, QString>& aRoots, QString& aError) {
    Corpus corpus;
    QFile file(aManifestPath);
    if (!file.open(QFile::ReadOnly)) {
        aError = "cannot open the corpus manifest: " + aManifestPath;
        return corpus;
    }
    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (doc.isNull() || !doc.isObject()) {
        aError = "the corpus manifest is not JSON: " + parseError.errorString();
        return corpus;
    }
    const QJsonObject root = doc.object();

    // `"self"` is the repository this manifest belongs to: tests/psd_parity/..
    QString selfRoot = QFileInfo(aManifestPath).absolutePath();
    selfRoot = QFileInfo(selfRoot + "/../..").absoluteFilePath();
    QHash<QString, QString> roots;
    const QJsonObject rootDefaults = root.value("roots").toObject();
    for (auto it = rootDefaults.begin(); it != rootDefaults.end(); ++it) {
        roots.insert(it.key(), it.value().toString() == "self" ? selfRoot : expandHome(it.value().toString()));
    }
    for (auto it = aRoots.begin(); it != aRoots.end(); ++it) {
        roots.insert(it.key(), it.value());
    }

    for (const QJsonValue& value : root.value("files").toArray()) {
        const QJsonObject entry = value.toObject();
        CorpusFile item;
        item.id = entry.value("id").toString();
        item.sha256 = entry.value("sha256").toString();
        item.required = entry.value("required").toBool(false);
        const QString rootName = entry.value("root").toString();
        const QString relative = entry.value("path").toString();
        if (!roots.contains(rootName)) {
            aError = "the corpus manifest names an unknown root: " + rootName;
            return Corpus();
        }
        const QDir rootDir(roots.value(rootName));
        item.path = rootDir.absoluteFilePath(relative);
        item.present = QFileInfo::exists(item.path);
        if (!item.present && item.required) {
            aError = "a required corpus file is missing: " + item.path;
            return Corpus();
        }
        if (item.present && !item.sha256.isEmpty()) {
            // A golden only means anything for the bytes it was recorded from. A
            // fixture that was regenerated upstream is reported, not silently
            // compared against a record of different content.
            QFile file(item.path);
            if (!file.open(QFile::ReadOnly)) {
                aError = "cannot read a corpus file: " + item.path;
                return Corpus();
            }
            const QByteArray actual =
                QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256).toHex();
            if (QString::fromLatin1(actual) != item.sha256) {
                aError = "a corpus file changed since the goldens were recorded: " + item.id +
                         " (sha256 " + QString::fromLatin1(actual) + ", expected " + item.sha256 + ")";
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
    relative.replace('/', "__");
    return aGoldenDir + "/" + relative + ".json";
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
    QString manifest = "tests/psd_parity/corpus.json";
    QString goldenDir = "tests/psd_parity/golden";
    QString mode = "check";
    QString report;
    QString acceptPrefixes;
    QString acceptNote;
    QString backend = ""; // "", "legacy", "core"
    QString only;
    QHash<QString, QString> roots;
    bool strict = false;
};

int runGenerate(const Options& aOptions, const Corpus& aCorpus) {
    int written = 0;
    int failed = 0;
    for (const CorpusFile& file : aCorpus.files) {
        if (!file.present)
            continue;
        if (!aOptions.only.isEmpty() && !file.id.contains(aOptions.only))
            continue;
        const Snapshot snapshot = takeSnapshot(file.path);
        QJsonObject golden;
        golden["id"] = file.id;
        golden["sha256"] = file.sha256;
        golden["legacy"] = snapshot.json;
        golden["expected"] = snapshot.json;
        golden["intentional"] = QJsonValue(QJsonValue::Null);
        const QString path = goldenPathFor(aOptions.goldenDir, file);
        if (!writeGolden(path, golden)) {
            err << "WRITE FAILED " << path << "\n";
            ++failed;
        }
        ++written;
    }
    out << "generated " << written << " golden(s), " << failed << " write failure(s)\n";
    return failed == 0 ? 0 : 1;
}

int runCheck(const Options& aOptions, const Corpus& aCorpus) {
    int checked = 0;
    int failed = 0;
    int skipped = 0;
    QStringList failures;
    for (const CorpusFile& file : aCorpus.files) {
        if (!file.present) {
            ++skipped;
            continue;
        }
        if (!aOptions.only.isEmpty() && !file.id.contains(aOptions.only))
            continue;
        const QString path = goldenPathFor(aOptions.goldenDir, file);
        QJsonObject golden;
        if (!readGolden(path, golden)) {
            // Only the files this repository OWNS are a gate. A sibling checkout
            // that happens to be present brings files nobody has recorded yet;
            // failing on those would make the gate depend on what else the
            // machine has checked out, which is the opposite of a gate.
            if (!file.required) {
                ++skipped;
                out << "SKIP " << file.id << " (present, no golden yet)\n";
                continue;
            }
            failures.append(file.id + ": no golden at " + path);
            ++failed;
            continue;
        }
        const Snapshot snapshot = takeSnapshot(file.path);
        const QJsonObject expected = golden.value("expected").toObject();
        const QStringList differences = diffSnapshots(expected, snapshot.json);
        ++checked;
        if (!differences.isEmpty()) {
            ++failed;
            failures.append(QString("%1: %2 difference(s)").arg(file.id).arg(differences.size()));
            for (const QString& line : differences) {
                failures.append("    " + line);
            }
        }
    }
    for (const QString& line : failures) {
        out << "FAIL " << line << "\n";
    }
    out << (failed == 0 ? "=== psd_parity: OK" : "=== psd_parity: FAILED")
        << " (" << checked << " checked, " << failed << " failed, " << skipped
        << " skipped: corpus not present) ===\n";
    if (!aCorpus.missingRoots.isEmpty()) {
        out << "    absent corpus roots: " << aCorpus.missingRoots.join(", ") << "\n";
    }
    if (aOptions.strict && skipped > 0) {
        out << "    --strict: " << skipped << " corpus file(s) were not present\n";
        return 1;
    }
    return failed == 0 ? 0 : 1;
}

int runDiff(const Options& aOptions, const Corpus& aCorpus) {
    QFile reportFile;
    if (!aOptions.report.isEmpty()) {
        reportFile.setFileName(aOptions.report);
        if (!reportFile.open(QFile::WriteOnly | QFile::Truncate)) {
            err << "cannot write the report: " << aOptions.report << "\n";
            return 1;
        }
    }
    auto writeLine = [&](const QString& aLine) {
        out << aLine << "\n";
        if (reportFile.isOpen()) {
            reportFile.write(aLine.toUtf8());
            reportFile.write("\n");
        }
    };

    int same = 0;
    int differed = 0;
    int compared = 0;
    QStringList differingIds;
    for (const CorpusFile& file : aCorpus.files) {
        if (!file.present)
            continue;
        if (!aOptions.only.isEmpty() && !file.id.contains(aOptions.only))
            continue;

        ctrl::ImageFileLoader::setPsdBackend(ctrl::ImageFileLoader::PsdBackend_Legacy);
        const Snapshot legacy = takeSnapshot(file.path);
        ctrl::ImageFileLoader::setPsdBackend(ctrl::ImageFileLoader::PsdBackend_PsdCore);
        const Snapshot migrated = takeSnapshot(file.path);
        ++compared;

        const QStringList differences = diffSnapshots(legacy.json, migrated.json);
        QJsonObject golden;
        readGolden(goldenPathFor(aOptions.goldenDir, file), golden);
        QJsonObject accepted;
        QJsonArray acceptedDifferences;
        if (!golden.isEmpty() && golden.value("expected").toObject() != golden.value("legacy").toObject()) {
            accepted = golden.value("expected").toObject();
            acceptedDifferences = golden.value("difference").toArray();
        }

        if (differences.isEmpty()) {
            ++same;
            continue;
        }
        // An already-accepted difference is not a regression: the golden carries
        // the new path's own record and the reason.
        if (!accepted.isEmpty() &&
            diffSnapshots(migrated.json, accepted, 1).isEmpty()) {
            ++same;
            continue;
        }
        ++differed;
        differingIds.append(file.id);
        writeLine(QString("[%1] %2 difference(s)").arg(file.id).arg(differences.size()));
        for (const QString& line : differences) {
            emit("    " + line);
        }
        writeLine("");
    }

    writeLine(QString("=== psd_parity --diff: %1 compared, %2 identical, %3 different ===")
             .arg(compared)
             .arg(same)
             .arg(differed));
    return differed == 0 ? 0 : 1;
}

int runAccept(const Options& aOptions, const Corpus& aCorpus) {
    const QStringList prefixes = aOptions.acceptPrefixes.split(',', Qt::SkipEmptyParts);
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
        ctrl::ImageFileLoader::setPsdBackend(ctrl::ImageFileLoader::PsdBackend_PsdCore);
        const Snapshot migrated = takeSnapshot(file.path);
        const QStringList differences = diffSnapshots(golden.value("legacy").toObject(), migrated.json);
        golden["expected"] = migrated.json;
        golden["intentional"] = aOptions.acceptNote;
        QJsonArray list;
        for (const QString& line : differences) {
            list.append(line);
        }
        golden["difference"] = list;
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
    for (int i = 1; i < argc; ++i) {
        const QString arg = argv[i];
        auto next = [&]() -> QString { return i + 1 < argc ? QString(argv[++i]) : QString(); };
        if (arg == "--corpus") {
            options.manifest = next();
        } else if (arg == "--golden") {
            options.goldenDir = next();
        } else if (arg == "--generate") {
            options.mode = "generate";
        } else if (arg == "--check") {
            options.mode = "check";
        } else if (arg == "--diff") {
            options.mode = "diff";
        } else if (arg == "--accept") {
            options.mode = "accept";
            options.acceptPrefixes = next();
        } else if (arg == "--note") {
            options.acceptNote = next();
        } else if (arg == "--backend") {
            options.backend = next();
        } else if (arg == "--report") {
            options.report = next();
        } else if (arg == "--only") {
            options.only = next();
        } else if (arg == "--root") {
            const QString pair = next();
            const int equal = pair.indexOf('=');
            if (equal <= 0) {
                err << "--root wants name=path\n";
                return 2;
            }
            options.roots.insert(pair.left(equal), pair.mid(equal + 1));
        } else if (arg == "--strict") {
            options.strict = true;
        } else if (arg == "--help" || arg == "-h") {
            out << "usage: psd_parity [--generate|--check|--diff|--accept <prefixes> --note <text>]\n"
                   "                   [--corpus corpus.json] [--golden dir] [--report file]\n"
                   "                   [--root name=path] [--only substring] [--strict]\n";
            return 0;
        } else {
            err << "unknown argument: " << arg << "\n";
            return 2;
        }
    }

    // The migration's dev switch (see ImageFileLoader::setPsdBackend).
    if (!options.backend.isEmpty()) {
        if (options.backend == "legacy") {
            ctrl::ImageFileLoader::setPsdBackend(ctrl::ImageFileLoader::PsdBackend_Legacy);
        } else if (options.backend == "core") {
            ctrl::ImageFileLoader::setPsdBackend(ctrl::ImageFileLoader::PsdBackend_PsdCore);
        } else {
            err << "--backend wants legacy or core\n";
            return 2;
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

    if (options.mode == "generate")
        return runGenerate(options, corpus);
    if (options.mode == "diff")
        return runDiff(options, corpus);
    if (options.mode == "accept")
        return runAccept(options, corpus);
    return runCheck(options, corpus);
}
