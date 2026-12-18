#include "util/ProjectFile.h"

#include <QDir>
#include <QFileInfo>

namespace util {

QString comparableProjectFilePath(const QString& aFileName) {
    if (aFileName.isEmpty())
        return QString();
    const QFileInfo info(aFileName);
    const QString canonical = info.canonicalFilePath();
    QString path = canonical.isEmpty() ? info.absoluteFilePath() : canonical;
    path = QDir::cleanPath(path);
#ifdef Q_OS_WIN
    path = path.toLower();
#endif
    return path;
}

bool sameProjectFilePath(const QString& aLhs, const QString& aRhs) {
    const QString lhs = comparableProjectFilePath(aLhs);
    if (lhs.isEmpty())
        return false;
    return lhs == comparableProjectFilePath(aRhs);
}

} // namespace util
