// The prelude the application's libraries precompile.
//
// WHY THIS FILE EXISTS
//
// Every translation unit in this tree reaches Qt through its own project headers,
// and Qt's headers are almost all of a Debug TU's compile time. MEASURED
// 2026-12-08 (clang++ 21, Debug, this tree, ccache disabled, one TU at a time):
//
//   TU                              no prelude   warm prelude   prelude build
//   src/gui/MainWindow.cpp             29.0 s        9.5 s
//   the gui moc TU (mocs_compilation)  34.1 s       16.6 s
//   src/core/TimeLine.cpp              23.1 s        5.0 s          22.8 s
//   src/ctrl/Driver.cpp                22.3 s        3.5 s          23.0 s
//   src/img/PsdImport.cpp               8.4 s        1.9 s          11.5 s
//   src/gl/Texture.cpp                 16.9 s        1.2 s          18.1 s
//   the gui prelude, for the two gui rows above                         22.8 s
//
// -ftime-trace on a single such TU attributes the bulk of it to nested parse time
// inside /home/gambot/Qt headers (tests/AeTestPch.h holds that measurement), so the
// cost is parsing, not debug info and not our own code. A prelude is compiled once
// per target per configuration (the column above) and every TU in the target then
// loads it. The five application preludes are 98 s of CPU together (the tests' own
// prelude is 21.8 s more), i.e. ~25 s of wall at -j8: that is what rebuilding them
// costs before the TUs they invalidate start, and it is the price of the column
// above, which is paid on every TU of the target.
//
// That cost is paid per TU, and a central header is included by nearly every one of
// them: MEASURED with ninja's own edge plan, touching src/XC.h rebuilds 1106 edges of
// this tree. Touching it is also the trade this file makes - every TU that loads a
// prelude depends on everything the prelude includes, so the same touch rebuilds
// more edges (962 compiles instead of 389) and still takes 360 s instead of 981 s,
// measured with ccache disabled in both configurations.
//
// WHAT MAY GO IN HERE
//
//   - a Qt header the library's translation units overwhelmingly reach, directly or
//     through a project header;
//   - a standard header the same way;
//   - XC.h, whose macros every project header uses.
//
// NO PROJECT HEADER OF THIS TREE. Those go in the per-library list that
// ae_app_pch() is called with (see the top-level CMakeLists.txt), because their
// change cost differs per library: a header in this file would rebuild the prelude
// of every library that uses it, which is the wrong shape for, say, core/Skeleton.h.
//
// AND ONLY A QUIET, SLOW-MOVING ONE. The gui moc TU is still 16.6 s with the prelude
// (it parses every Q_OBJECT header of the executable by definition) and MainWindow.cpp
// is 9.5 s, so the obvious next step is to precompile half of gui/. That is refused:
// the panel and view-model headers are the tree's most-edited files, so every one of
// those edits would rebuild this prelude (~23 s) before the TUs it already rebuilds.
// A prelude is a bet that its headers change less often than the TUs loading it.
//
// THE RULE THIS FILE MUST KEEP: -DAE_PCH=OFF MUST BUILD. A prelude that covers for a
// missing include makes the build faster and the code worse, and the off build is
// the only thing that catches it. Keep the include graph honest: a source includes
// what it uses, and this file only makes parsing it cheaper.
//
// The off build is also where the warnings of a header listed here are seen: CMake
// writes `#pragma clang system_header` into the prelude it generates, so a header the
// prelude includes is not re-diagnosed in every TU. That is what keeps a prelude from
// repeating the same warning 400 times, and it is why a header belongs here only if it
// is both hot and quiet - and why a warning sweep of src/ still runs -DAE_PCH=OFF.
#pragma once

// Qt. QApplication is the expensive one (~8 s of nested parse on its own) and it
// drags in QWidget/QGuiApplication/QtCore with it, which is why the list below is
// short: QApplication plus the individual headers a sizeable share of the tree
// includes by name.
#include <QApplication>
#include <QByteArray>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontMetrics>
#include <QImage>
#include <QKeyEvent>
#include <QMap>
#include <QMatrix4x4>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPoint>
#include <QPointF>
#include <QRect>
#include <QRectF>
#include <QSettings>
#include <QSize>
#include <QSizeF>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QVector>
#include <QVector2D>
#include <QWidget>
#include <QtMath>

// The standard headers with real template weight behind them.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

// The project's macro header: QC_ASSERT, XC_POINTER, the XC_ enum helpers. Every
// project header includes it, so every TU parses it anyway.
#include "XC.h"
