/* Copyright (C) 2019-2022 by Mads A. Engelstad, and contributors.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */
#ifndef MEDIASTATE_H
#define MEDIASTATE_H

#include <QVector>

class QAudioOutput;
class QMediaPlayer;

// What a project's audio playback is doing right now. core::Project owns one and
// stops the players when it goes away, so the type lives in core; the widgets
// only drive it. Forward declarations are enough because the vectors hold
// pointers.
struct mediaState {
    bool playing = false;
    QVector<QMediaPlayer *> players;
    QVector<QAudioOutput *> outputs;
};

#endif // MEDIASTATE_H
