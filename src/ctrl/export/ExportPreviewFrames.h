#ifndef CTRL_EXPORT_EXPORTPREVIEWFRAMES_H
#define CTRL_EXPORT_EXPORTPREVIEWFRAMES_H

#include <QList>

#include <algorithm>
#include <cmath>

#include "ctrl/ExportTarget.h"

namespace ctrl {
namespace exporting {

// The settings page's filmstrip, as a pure policy: which OUTPUT frames it
// samples, and which PROJECT frame each sample shows.
//
// This is deliberately separate from the renderer and the widget. The strip once
// looked hardcoded (the screenshot happened to be a full 0..200 range, labelled
// 0/100/200); the answer is not a sentence in a document, it is a function the
// gate below can prove: the samples are positions in the plan's OUTPUT, and the
// caption is the selected project frame at that position. A plan exported from
// 50..60 samples 50/55/60; an export from 300..400 samples 300/350/400.
//
// Rules:
//   - one sample for a one-frame output, two for two, otherwise first/middle/last;
//   - a still maps its single output frame to the playhead's selection;
//   - a sequence maps output index N to the N-th selected PROJECT frame (it
//     writes one file per selected frame, by construction);
//   - a video resamples in time, so output frame N sits at
//     N * sourceFps / outputFps in the selected list; the caption is the
//     selected frame at that position (never a frame outside the selection).
inline QList<int> previewOutputFrames(int aOutputCount) {
    QList<int> frames;
    if (aOutputCount <= 0) return frames;
    frames << 0;
    if (aOutputCount > 2) frames << aOutputCount / 2;
    if (aOutputCount > 1) frames << aOutputCount - 1;
    return frames;
}

inline int previewProjectFrame(const ExportPlan& aPlan, int aSourceFps, int aOutputIndex) {
    const QList<int> selected = aPlan.selection.indices();
    if (selected.isEmpty()) return -1;
    int base = aOutputIndex;
    if (aPlan.artifact == ctrl::ArtifactKind::Video) {
        const int source = aSourceFps > 0 ? aSourceFps : (aPlan.fps > 0 ? aPlan.fps : 1);
        const int output = aPlan.fps > 0 ? aPlan.fps : source;
        const double position = double(aOutputIndex) * double(source) / double(output);
        base = int(std::floor(position));
    }
    base = std::clamp(base, 0, int(selected.size()) - 1);
    return selected.at(base);
}

} // namespace exporting
} // namespace ctrl

#endif // CTRL_EXPORT_EXPORTPREVIEWFRAMES_H
