#ifndef CTRL_EXPORT_ENCODEROPTIONS_H
#define CTRL_EXPORT_ENCODEROPTIONS_H

#include <QList>
#include <QMap>
#include <QString>

namespace ctrl {
namespace exporting {

// The video encoder's ADVANCED controls, mapped to the fields each encoder
// actually reads.
//
// This is deliberately not "one libav field per control", because that would be
// a control that looks right and does nothing:
//   - profile: libx264 and libx265 read their OWN `profile` string option, not
//     AVCodecContext::profile;
//   - level:   libx264 has a `level` string option, libx265 only accepts it
//     through `x265-params=level-idc=...`; AVCodecContext::level reaches x265
//     nowhere;
//   - two-pass: the pass NUMBER is the generic AV_CODEC_FLAG_PASS1/PASS2, but the
//     statistics live in `passlogfile` (x264), in `x265-params`' own `stats` and
//     `pass` keys (x265: FFmpeg's libx265 wrapper has no statistics AVOption at
//     all -- `ffmpeg -h encoder=libx265` on 8.0.1 lists only `x265-params`) or
//     the generic stats_in/stats_out buffers (libvpx).
// The mapping lives in ONE table here so the dialog, the planner and the
// encoder cannot disagree, and every supported value is verified against the
// ENCODED FILE (ffprobe) by media_exporter_e2e, never against the option
// dictionary.
//
// The supported set is the encoders this build ships as its software H.264 and
// H.265 choices. Hardware wrappers spell these options differently (and cannot
// be verified on a machine without the hardware), so the rows are hidden for
// them rather than writing a name the wrapper ignores.

struct EncoderChoice {
    QString label; // "Main", "4.1" — user-facing
    int value = 0; // 0 = auto; else the libav profile value / level idc
};

// "h264" / "hevc" for the encoders these controls are implemented for, else an
// empty string. The UI keys the Advanced rows on it.
QString advancedControlsFamily(const QString& aEncoder);

bool encoderHasProfile(const QString& aEncoder);
bool encoderHasLevel(const QString& aEncoder);
bool encoderHasColorDescription(const QString& aEncoder);
// Two-pass needs a rate to distribute; `aBitrate` is the config's bits/sec.
bool encoderHasTwoPass(const QString& aEncoder);

// True for the codecs where every frame stands alone: FFV1, Ut Video, Huffyuv,
// APNG, animated WebP, GIF and ProRes. A KEYFRAME interval is meaningless there
// (every frame is one) and a target bitrate is not a knob they have, so both the
// keyframe row and the fit loop's quality phase key on this.
bool encoderIsIntraOnly(const QString& aEncoder);

// Whether a bitrate CEILING (VBV) is a knob this encoder honours. The two
// software H.264/H.265 wrappers map AVCodecContext::rc_max_rate/rc_buffer_size
// into their own VBV sets; the row is hidden elsewhere rather than offered and
// ignored.
bool encoderSupportsMaxBitrate(const QString& aEncoder);

// Whether a target BITRATE is a knob the encoder actually has. The fit loop must
// not turn a rate where it does not: every attempt would write the same bytes.
bool encoderHasRateControl(const QString& aEncoder);

// Auto first, then the family's compatible values. Empty when unsupported.
QList<EncoderChoice> profileChoices(const QString& aEncoder);
QList<EncoderChoice> levelChoices(const QString& aEncoder);

// Write the encoder's own option(s) for the choice. False + `aError` when the
// value cannot be expressed for this encoder (a stale selection after a codec
// switch, or a caller that ignored the capability query).
bool applyProfile(const QString& aEncoder, int aProfile, QMap<QString, QString>& aOptions,
                  QString* aError);
bool applyLevel(const QString& aEncoder, int aLevel, QMap<QString, QString>& aOptions,
                QString* aError);

// The statistics destination/reading option for one pass of a two-pass encode.
// `aPass` is 1 or 2 (the file is written by pass 1 and read by pass 2) and is
// part of the option value where the wrapper wants it that way -- x265's
// statistics are expressed as `pass=N:stats=<path>` inside `x265-params`.
// libvpx uses the generic stats buffers instead of an option, so this writes
// nothing for it (VideoEncoder handles that family's buffers itself).
bool applyTwoPassStats(const QString& aEncoder, const QString& aStatsPath, int aPass,
                       QMap<QString, QString>& aOptions, QString* aError);

} // namespace exporting
} // namespace ctrl

#endif // CTRL_EXPORT_ENCODEROPTIONS_H
