#ifndef CTRL_EXPORT_SEQUENCESINK_H
#define CTRL_EXPORT_SEQUENCESINK_H

#include <QCoreApplication>
#include "ctrl/export/EncoderSink.h"

#include <QStringList>
#include <QVector>

namespace ctrl {
namespace exporting {

// A numbered set of images in the transaction's temporary directory. Every
// save() is checked, and the set's names are the transaction's stem and
// numbering — there is one naming policy, so a fitted set and a plain set
// cannot come out differently named.
class SequenceSink : public IEncoderSink {
    // Strings filed under this class, not under the enclosing namespace.
    Q_DECLARE_TR_FUNCTIONS(SequenceSink)

public:
    bool open(const SinkConfig& aConfig, ExportError* aError) override;
    bool write(const QImage& aImage, ExportError* aError) override;
    bool finish(ExportResult& aResult, ExportError* aError) override;
    void abort() override;

private:
    SinkConfig mConfig;
    QColor mFill;
    QStringList mWritten;
    QVector<qint64> mBytes;
    int mIndex = 0;
    bool mOpened = false;
};

} // namespace exporting
} // namespace ctrl

#endif // CTRL_EXPORT_SEQUENCESINK_H
