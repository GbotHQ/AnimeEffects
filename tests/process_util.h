// Run an external probe (ffprobe/ffmpeg/ImageMagick) through QProcess.
//
// The media gates used popen() and POSIX shell quoting around these tools.
// That does not build with MSVC, and the shell fragments themselves (`2>/dev/null`,
// `| head -1`) are not valid on Windows. Passing argv directly gives the tools the
// same arguments on every platform and keeps the output in a QByteArray.
#ifndef AE_TESTS_PROCESS_UTIL_H
#define AE_TESTS_PROCESS_UTIL_H

#include <QByteArray>
#include <QProcess>
#include <QString>
#include <QStringList>

struct AeProcessResult {
    bool finished = false;
    int exitCode = -1;
    QByteArray out;
    QByteArray err;
};

inline AeProcessResult aeRunProcess(const QString& aProgram, const QStringList& aArgs,
                                    int aTimeoutMs = 60000)
{
    AeProcessResult result;
    QProcess process;
    process.setProcessChannelMode(QProcess::SeparateChannels);
    process.start(aProgram, aArgs);
    if (!process.waitForStarted(5000)) {
        result.err = process.errorString().toUtf8();
        return result;
    }
    if (!process.waitForFinished(aTimeoutMs)) {
        process.kill();
        process.waitForFinished(1000);
        result.err = QByteArrayLiteral("process timed out");
        return result;
    }
    result.finished = true;
    result.exitCode = process.exitCode();
    result.out = process.readAllStandardOutput();
    result.err = process.readAllStandardError();
    return result;
}

#endif // AE_TESTS_PROCESS_UTIL_H
