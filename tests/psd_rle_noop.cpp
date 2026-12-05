// Regression test for the RLE ("PackBits") reader the PSD import reaches.
//
// The import used to carry its own decoder (img::PSDUtil::decodePlanePackBits),
// and it carried the same defect as util::PackBits::decode:
//     if (packHead == -128)
//         continue;
// A 0x80 header is one byte of "copy nothing", so the loop has to consume it.
// It did not, and `while (srcData < lineEnd)` re-read that byte forever: importing
// a PSD whose RLE data contains a single 0x80 never returned (one core at 100%,
// no dialog, no error). Photoshop does not emit 0x80, but a truncated or edited
// file can carry one, and a decoder whose failure mode is a hang is worse than
// one whose failure mode is a false return.
//
// The decoder now lives in psd-core, reached through img::readPsd
// (src/img/PsdImport.h), so this drives the real import of a crafted file rather
// than a helper: the file has a one-row merged image whose red plane is the packed
// bytes under test, and the decoded red samples are read back through the imported
// composite. The gate is unchanged -- "a line of nothing but noop packets
// terminates and is a failure" -- and so are the cases around it: a noop before a
// literal must decode to the same bytes as the literal alone (the fix must not
// turn a skippable packet into a decode error), and the width bounds still fail.
//
// Data layout for one plane (PSD specification): a big-endian uint16 line length
// per row (for every channel), then that many packed bytes per row.
#include <cstdio>
#include <cstring>
#include <vector>
#include <QByteArray>
#include <QString>
#include <QTextStream>
#include "XCAssert.h"
#include "img/PsdImport.h"

namespace {

int failures = 0;

void check(bool aCond, const QString& aWhat) {
    if (aCond) {
        QTextStream(stdout) << "PASS " << aWhat << "\n";
    } else {
        ++failures;
        QTextStream(stdout) << "FAIL " << aWhat << "\n";
    }
}

class ByteWriter {
public:
    void u8(int aValue) { mData.append(char(aValue & 0xff)); }
    void u16(int aValue) {
        u8((aValue >> 8) & 0xff);
        u8(aValue & 0xff);
    }
    void u32(quint32 aValue) {
        u8(int((aValue >> 24) & 0xff));
        u8(int((aValue >> 16) & 0xff));
        u8(int((aValue >> 8) & 0xff));
        u8(int(aValue & 0xff));
    }
    void s32(int aValue) { u32(quint32(aValue)); }
    void raw(const char* aText) { mData.append(aText); }
    void bytes(const std::vector<int>& aValues) {
        for (int value : aValues)
            u8(value);
    }
    QByteArray& data() { return mData; }

private:
    QByteArray mData;
};

// One row's packed bytes, as the RLE layout stores them: the packed bytes alone.
// The per-scanline byte counts are a separate table at the front of the merged
// image data (big-endian uint16 per row, channels times height entries), and they
// count the packed bytes WITHOUT a per-row length prefix.
QByteArray packedRow(const std::vector<int>& aPacked) {
    ByteWriter row;
    row.bytes(aPacked);
    return row.data();
}

// A 1-row 8-bit RGB document whose red plane is aRedPacked and whose green/blue
// planes are a plain literal row of zeros, so the file is well formed and only the
// plane under test can make the read fail.
QByteArray psdWithRedRow(const std::vector<int>& aRedPacked, int aWidth) {
    const QByteArray red = packedRow(aRedPacked);

    // a literal run of aWidth zero bytes: header (aWidth-1) then the bytes
    std::vector<int> zeroRow;
    zeroRow.push_back(aWidth - 1);
    for (int i = 0; i < aWidth; ++i)
        zeroRow.push_back(0);
    const QByteArray green = packedRow(zeroRow);

    ByteWriter file;
    file.raw("8BPS");
    file.u16(1);   // version
    for (int i = 0; i < 6; ++i)
        file.u8(0);
    file.u16(3);        // channels
    file.u32(1);        // height
    file.u32(aWidth);   // width
    file.u16(8);        // depth
    file.u16(3);        // mode: RGB
    file.u32(0);        // color mode data
    file.u32(0);        // image resources
    file.u32(0);        // layer and mask info: no layers, flattened

    // merged image data: RLE, one scanline per channel
    file.u16(1);
    file.u16(red.size());
    file.u16(green.size());
    file.u16(green.size());
    file.data().append(red);
    file.data().append(green);
    file.data().append(green);
    return file.data();
}

// The red samples of the imported composite, or an empty vector when the import
// refused the file.
std::vector<uint8> decodeRed(const std::vector<int>& aPacked, int aWidth, QString* aError) {
    QString error;
    const std::shared_ptr<img::PsdDocument> document =
        img::readPsd(psdWithRedRow(aPacked, aWidth), &error);
    if (aError)
        *aError = error;
    std::vector<uint8> red;
    if (!document || !document->composite) {
        return red;
    }
    const QSize size = document->composite->size;
    if (size.width() != aWidth || size.height() != 1) {
        return red;
    }
    for (int x = 0; x < aWidth; ++x) {
        red.push_back(document->composite->rgba[size_t(x) * 4]);
    }
    return red;
}

} // namespace

class AssertHandler : public XCAssertHandler {
public:
    void failure() const override { std::abort(); }
};
class ErrorHandler : public XCErrorHandler {
public:
    void critical(const QString&, const QString&, const QString&) const override { std::abort(); }
};

AssertHandler gAssertHandler;
ErrorHandler gErrorHandler;
XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

int main() {
    // Control: 2 px wide, one row, one literal packet (header 1 = two literals).
    {
        QString error;
        const std::vector<uint8> red = decodeRed({0x01, 'A', 'B'}, 2, &error);
        check(red.size() == 2, QStringLiteral("control: a literal-only row decodes (%1)").arg(error));
        check(red.size() == 2 && red[0] == 'A' && red[1] == 'B',
              QStringLiteral("control: the literal bytes land in the decoded plane"));
    }

    // A noop before the literal: same result as the control.
    {
        const std::vector<uint8> red = decodeRed({0x80, 0x01, 'A', 'B'}, 2, nullptr);
        check(red.size() == 2, QStringLiteral("0x80 (noop) before a literal packet still decodes"));
        check(red.size() == 2 && red[0] == 'A' && red[1] == 'B',
              QStringLiteral("the noop contributes nothing: the literal still lands"));
    }

    // The gate. Pre-fix this call never returns.
    {
        QString error;
        const std::vector<uint8> red = decodeRed({0x80, 0x80}, 2, &error);
        check(red.empty(),
              QStringLiteral("a row of nothing but noop packets terminates and reports the width "
                             "mismatch (pre-fix: spins forever)"));
        check(!error.isEmpty(), QStringLiteral("the refusal carries the decoder's reason"));
    }

    // The width bound is unaffected by the fix.
    {
        QString error;
        check(decodeRed({0xFE, 'A'}, 2, &error).empty(),
              QStringLiteral("a repeat run wider than the row fails (x > width)"));
        check(!error.isEmpty(), QStringLiteral("the over-wide repeat names its reason"));
    }
    {
        QString error;
        check(decodeRed({0x03, 'A', 'B', 'C', 'D'}, 2, &error).empty(),
              QStringLiteral("a literal run wider than the row fails (x > width)"));
        check(!error.isEmpty(), QStringLiteral("the over-wide literal names its reason"));
    }

    QTextStream(stdout) << (failures == 0
                                ? QStringLiteral("=== psd_rle_noop: OK ===\n")
                                : QStringLiteral("=== psd_rle_noop: %1 FAILED ===\n").arg(failures));
    return failures == 0 ? 0 : 1;
}
