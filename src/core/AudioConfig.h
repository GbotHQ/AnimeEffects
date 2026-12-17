/* Copyright (C) 2019-2022 by Mads A. Engelstad, and contributors.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */
#ifndef AUDIOCONFIG_H
#define AUDIOCONFIG_H

#include <QFileInfo>
#include <QJsonObject>
#include <QString>
#include <vector>

// One audio track of a project, and the .aemus (playback configuration) reader.
//
// This used to live in gui/AudioPlaybackWidget.h, which made core::Project
// depend on a GUI class for a data-only operation: libcore held an undefined
// reference to AudioPlaybackWidget::deserialize, test binaries that pulled
// Project.cpp.o only linked because GNU ld happened not to need that member,
// and mold (whose archive resolution is stricter) failed all of them. The
// configuration is project data, so the type and its parser belong in core; the
// widget edits and plays it.
struct audioConfig {
    QString audioName = QStringLiteral("Placeholder");
    QFileInfo audioPath = QFileInfo();
    // Whether the track is heard while animating, and whether it is mixed into
    // an export. These are DIFFERENT on purpose: a track loaded purely as timing
    // reference (a voice pass, a temp music bed) is played back but must not
    // appear in the exported file.
    bool playbackEnable = true;
    bool exportEnable = true;
    int volume = 100;
    int startFrame = 0;
    int endFrame = 500;
};

// Reads the "Tracks" object of a .aemus document. An empty object, or one that
// cannot be read, returns false and leaves playbackConfig untouched; the caller
// decides what an unreadable configuration means.
bool deserializeAudioConfig(const QJsonObject &pConf,
                            std::vector<audioConfig> *playbackConfig);

#endif // AUDIOCONFIG_H
