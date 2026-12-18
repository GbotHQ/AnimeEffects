#ifndef UTIL_PROJECTFILE_H
#define UTIL_PROJECTFILE_H

#include <QString>

namespace util {

// A project file's identity for "is this document already open?". Existing paths use
// their canonical spelling (resolving symlinks, relative segments and, on Windows,
// case); a path that does not exist yet is still compared in absolute clean form.
QString comparableProjectFilePath(const QString& aFileName);

// True only when both name the same non-empty project file.
bool sameProjectFilePath(const QString& aLhs, const QString& aRhs);

} // namespace util

#endif // UTIL_PROJECTFILE_H
