#ifndef CTRL_EXPORT_STILLSINK_H
#define CTRL_EXPORT_STILLSINK_H

#include <QCoreApplication>
#include "ctrl/export/EncoderSink.h"

namespace ctrl {
namespace exporting {

// ONE image file, written by Qt's image writer. The save return value is
// checked: a still that could not be written is a failure, not a directory that
// happens to exist.
class StillSink : public IEncoderSink {
    // Strings filed under this class, not under the enclosing namespace.
    Q_DECLARE_TR_FUNCTIONS(StillSink)

public:
    bool open(const SinkConfig& aConfig, ExportError* aError) override;
    bool write(const QImage& aImage, ExportError* aError) override;
    bool finish(ExportResult& aResult, ExportError* aError) override;
    void abort() override;

private:
    SinkConfig mConfig;
    QColor mFill;
    qint64 mBytes = 0;
    bool mOpened = false;
    bool mWritten = false;
};

} // namespace exporting
} // namespace ctrl

#endif // CTRL_EXPORT_STILLSINK_H
