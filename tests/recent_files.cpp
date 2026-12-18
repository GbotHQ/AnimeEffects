// THE RECENT-PROJECT LIST, as a list.
//
// util::recent::record is the one writer the loader and the menu agree on. The
// code it replaces dropped the newest project at the eight-entry cap (it popped
// the oldest and then forgot to append the file that had just opened), so the
// checks below are about the two properties that bug broke: the newest path is
// FIRST, and a cap of eight keeps it.
//
// harness: QTEST_GUILESS_MAIN — pure QStringList logic, no GUI or scene graph.
#include <QtTest>
#include <QStringList>

#include "util/ProjectFile.h"
#include "util/RecentFiles.h"
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

namespace {

QString qs(const char* aText) {
    return QString::fromLatin1(aText);
}

QStringList paths(int aCount, const char* aPrefix = "p") {
    QStringList list;
    for (int i = 0; i < aCount; ++i)
        list.push_back(qs(aPrefix) + QString::number(i));
    return list;
}

void check(bool aPassed, const char* aWhat) {
    QVERIFY2(aPassed, aWhat);
}

} // namespace

class TestRecentFiles : public QObject {
    Q_OBJECT

private slots:
    void contract() {
        using namespace util::recent;

        check(record(QStringList(), qs("a")) == QStringList{qs("a")},
              "an empty list records the first path");
        check(record(QStringList{qs("a")}, qs("b")) == QStringList{qs("b"), qs("a")},
              "a new path goes to the front");
        check(record(QStringList{qs("a"), qs("b")}, qs("a")) == (QStringList{qs("a"), qs("b")}),
              "re-opening the first path is stable");
        check(record(QStringList{qs("a"), qs("b")}, qs("b")) == (QStringList{qs("b"), qs("a")}),
              "re-opening an older path moves it to the front");
        check(record(QStringList{qs("a"), qs("b"), qs("a")}, qs("c"))
                  == (QStringList{qs("c"), qs("a"), qs("b")}),
              "duplicates are collapsed");
        check(record(QStringList{qs("a")}, qs("")) == QStringList{qs("a")},
              "an empty open path changes nothing");

        {
            // The old failure: at the cap, the newest path must survive, and the
            // list must stay at the cap.
            const QStringList full = paths(kMaxCount);
            const QStringList next = record(full, qs("newest"));
            check(next.size() == kMaxCount, "the list stays at the cap");
            check(next.front() == qs("newest"), "the newest path is first at the cap");
            check(next.back() == full.at(kMaxCount - 2), "the oldest path was dropped at the cap");
            check(!next.contains(full.back()), "the dropped path is gone");
        }
        {
            const QStringList full = paths(kMaxCount);
            check(record(full, full.back()).front() == full.back(),
                  "an old path re-opened at the cap becomes first");
            check(record(full, full.back()).size() == kMaxCount,
                  "re-opening at the cap does not grow the list");
        }

        check(without(QStringList{qs("a"), qs("b")}, qs("a")) == QStringList{qs("b")},
              "without removes a path");
        check(without(QStringList{qs("a"), qs("b"), qs("a")}, qs("a")) == QStringList{qs("b")},
              "without removes every occurrence");
        check(without(QStringList{qs("a")}, qs("missing")) == QStringList{qs("a")},
              "without a missing path changes nothing");
        check(without(QStringList{qs("a")}, qs("")) == QStringList{qs("a")},
              "without an empty path changes nothing");
    }

    void projectFileIdentity() {
        using namespace util;

        QTemporaryDir dir;
        check(dir.isValid(), "temporary project directory");
        const QString one = dir.filePath(QStringLiteral("one.anie"));
        const QString two = dir.filePath(QStringLiteral("two.anie"));
        check(QFile(one).open(QIODevice::WriteOnly), "can create first project file");
        check(QFile(two).open(QIODevice::WriteOnly), "can create second project file");

        check(sameProjectFilePath(one, one), "the same project path matches itself");
        check(sameProjectFilePath(one, dir.filePath(QStringLiteral("./sub/../one.anie"))),
              "relative segments normalize to the same project");
        check(!sameProjectFilePath(one, two), "different project files do not match");
        check(!sameProjectFilePath(QString(), QString()), "empty paths never match");
        check(!sameProjectFilePath(one, QString()), "a path does not match an empty path");

#ifndef Q_OS_WIN
        const QString link = dir.filePath(QStringLiteral("one-link.anie"));
        if (QFile::link(one, link))
            check(sameProjectFilePath(one, link), "a symlink matches its target project");
#else
        // QFile::link writes a shortcut .lnk on Windows, which the filesystem does not resolve
        // as a path alias; the drive path itself is case-insensitive, which is the Windows
        // spelling difference that could otherwise open the same project twice.
        check(sameProjectFilePath(one, one.toUpper()),
              "Windows path case does not make a second project identity");
#endif
    }
};

QTEST_GUILESS_MAIN(TestRecentFiles)
#include "recent_files.moc"
