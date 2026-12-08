// The Exports record, headless: what was written, in what state, and that it
// survives a restart.
//
// The model is the only place an export's history is kept. It never deletes the
// files it records (a row whose file has gone is still a true statement); it caps
// itself at 50 entries; and it writes one JSON file under the app's data
// directory, which a test points at a temporary directory.
//
// Run: QT_QPA_PLATFORM=offscreen ./build/tests/Debug/export_history
// harness: Catch2 (the gate needs only a QCoreApplication), ONE case on purpose:
// the numbered blocks are one stored history - block 1 writes it, 2 reloads it,
// 3 adds to it, 4 replaces it, 5 empties it - so ten cases would invent an order
// contract the old main did not state.
#include <catch2/catch_session.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>

#include <string>

#include "ctrl/export/ExportTypes.h"
#include "gui/export/ExportHistoryModel.h"

std::string aeCheckMessage(const QString& aText) { return aText.toStdString(); }

#define check(ok, what)                 \
    do {                                \
        INFO(aeCheckMessage(what));     \
        CHECK(static_cast<bool>(ok));   \
    } while (false)


static gui::ExportRecord record(const QString& aPath, const QString& aStatus, qint64 aBytes) {
    gui::ExportRecord r;
    r.path = aPath;
    r.status = aStatus;
    r.bytes = aBytes;
    r.destinationLabel = QStringLiteral("Video");
    r.time = QDateTime::currentDateTime();
    return r;
}

TEST_CASE("the export record: what was written, in what state, and that it survives", "[export_history]") {


    QTemporaryDir temp;
    check(temp.isValid(), QStringLiteral("a temporary storage directory exists"));
    const QString storage = temp.path() + QStringLiteral("/export-history.json");
    // The records name files, and the ExistsRole answers from the path itself. They
    // live in this run's directory: a fixed /tmp name would let an unrelated file (or
    // a concurrent run) decide the answer, and the "missing" check below could not
    // be trusted. One is created so the role is asserted in BOTH directions.
    const QString firstPath = temp.path() + QStringLiteral("/first.mp4");
    const QString secondPath = temp.path() + QStringLiteral("/second.mp4");
    QFile existing(firstPath);
    check(existing.open(QIODevice::WriteOnly), QStringLiteral("one record's file is created"));
    existing.write("x");
    existing.close();

    // 1. Add, order, roles.
    {
        gui::ExportHistoryModel model;
        model.setStoragePath(storage);
        check(model.count() == 0, QStringLiteral("a fresh history is empty"));

        model.addRecord(record(firstPath, QStringLiteral("ok"), 2048));
        model.addRecord(record(secondPath, QStringLiteral("failed"), 0));
        check(model.count() == 2, QStringLiteral("two records are kept"));
        check(model.data(model.index(0, 0), gui::ExportHistoryModel::NameRole).toString()
                  == QStringLiteral("second.mp4"),
              QStringLiteral("the most recent record is first"));
        check(model.data(model.index(1, 0), gui::ExportHistoryModel::NameRole).toString()
                  == QStringLiteral("first.mp4"),
              QStringLiteral("the older one follows"));
        check(model.data(model.index(0, 0), gui::ExportHistoryModel::StatusRole).toString()
                  == QStringLiteral("failed"),
              QStringLiteral("the status is one of ok/canceled/failed, not a boolean"));
        check(!model.data(model.index(0, 0), gui::ExportHistoryModel::ExistsRole).toBool(),
              QStringLiteral("a missing file is stated as missing"));
        check(model.data(model.index(1, 0), gui::ExportHistoryModel::ExistsRole).toBool(),
              QStringLiteral("and a file that is there is stated as there"));
        check(model.data(model.index(1, 0), gui::ExportHistoryModel::BytesTextRole).toString()
                  == QStringLiteral("2 KB"),
              QStringLiteral("bytes read in a person's unit (%1)")
                  .arg(model.data(model.index(1, 0), gui::ExportHistoryModel::BytesTextRole)
                           .toString()));
    }

    // 2. Persistence: a new model reads the same file back.
    {
        gui::ExportHistoryModel model;
        model.setStoragePath(storage);
        check(model.count() == 2,
              QStringLiteral("the records survive a reload (%1)").arg(model.count()));
        check(model.destinationIdAt(0) == QString(),
              QStringLiteral("a record without a destination id answers empty"));
    }

    // 3. A result with files: the rows sum the set and carry the spec's fallback.
    {
        gui::ExportHistoryModel model;
        model.setStoragePath(storage);
        ctrl::exporting::ExportSpec spec;
        spec.target.id = QStringLiteral("generic.sequence");
        spec.output.path = temp.path() + QStringLiteral("/sequence-dir");

        ctrl::exporting::ExportResult result;
        result.status = ctrl::exporting::ExportStatus::Ok;
        result.durationSeconds = 2.5;
        result.files = {
            ctrl::exporting::ExportFile{temp.path() + QStringLiteral("/a0001.png"), 1000, 1},
            ctrl::exporting::ExportFile{temp.path() + QStringLiteral("/a0002.png"), 1200, 1}};
        const QString logPath = temp.path() + QStringLiteral("/export-log.txt");
        result.logPath = logPath;
        model.addResult(result, spec, QStringLiteral("Image sequence"));

        const QModelIndex row = model.index(0, 0);
        check(model.data(row, gui::ExportHistoryModel::BytesRole).toLongLong() == 2200,
              QStringLiteral("the bytes are the whole set's, not one file's"));
        check(model.data(row, gui::ExportHistoryModel::FramesRole).toInt() == 2,
              QStringLiteral("the frames are the whole set's"));
        check(model.data(row, gui::ExportHistoryModel::DestinationLabelRole).toString()
                  == QStringLiteral("Image sequence"),
              QStringLiteral("the destination is recorded in words"));
        check(model.data(row, gui::ExportHistoryModel::LogPathRole).toString() == logPath,
              QStringLiteral("the log's location is recorded"));

        // A canceled job has no file; the row still says where it would have gone.
        ctrl::exporting::ExportResult canceled;
        canceled.status = ctrl::exporting::ExportStatus::Canceled;
        model.addResult(canceled, spec, QStringLiteral("Image sequence"));
        check(model.data(model.index(0, 0), gui::ExportHistoryModel::PathRole).toString()
                  == spec.output.path,
              QStringLiteral("a canceled export records the destination it did not write"));
        check(model.data(model.index(0, 0), gui::ExportHistoryModel::StatusRole).toString()
                  == QStringLiteral("canceled"),
              QStringLiteral("and its state is canceled, not failed"));
    }

    // 4. The cap: 50 entries, oldest dropped first.
    {
        gui::ExportHistoryModel model;
        model.setStoragePath(storage);
        model.clear();
        for (int i = 0; i < 60; ++i) {
            model.addRecord(record(temp.path() + QStringLiteral("/f%1.mp4").arg(i),
                                   QStringLiteral("ok"), 100));
        }
        check(model.count() == 50, QStringLiteral("the record caps at 50 (%1)").arg(model.count()));
        check(model.data(model.index(0, 0), gui::ExportHistoryModel::NameRole).toString()
                  == QStringLiteral("f59.mp4"),
              QStringLiteral("the newest is kept"));
        check(model.data(model.index(49, 0), gui::ExportHistoryModel::NameRole).toString()
                  == QStringLiteral("f10.mp4"),
              QStringLiteral("and the oldest five were dropped (%1)")
                  .arg(model.data(model.index(49, 0), gui::ExportHistoryModel::NameRole)
                           .toString()));
    }

    // 5. Remove and clear write through.
    {
        gui::ExportHistoryModel model;
        model.setStoragePath(storage);
        const int before = model.count();
        model.removeAt(0);
        check(model.count() == before - 1, QStringLiteral("removeAt drops one row"));
        model.clear();
        check(model.count() == 0, QStringLiteral("clear empties the record"));

        gui::ExportHistoryModel reloaded;
        reloaded.setStoragePath(storage);
        check(reloaded.count() == 0, QStringLiteral("and the emptied file is what a restart reads"));
    }
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    return Catch::Session().run(argc, argv);
}
