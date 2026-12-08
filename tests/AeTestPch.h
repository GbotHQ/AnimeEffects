// The headers every test binary parses before it reaches its own line 1.
//
// MEASURED 2026-12-07 (clang++ 21, Debug, tests/graph_panel_model.cpp):
// 23.6 s to compile that one test translation unit, of which -ftime-trace
// attributes ~94 s of nested parse time to /home/gambot/Qt headers (QtWidgets'
// QApplication alone is 8.1 s of it) and ~40 s to src/ headers, with 16.8 s of
// template instantiation and 12.5 s of class instantiation. -g0 and -g1 change
// nothing (24.3 s and 24.0 s), so it is parsing, not debug info. The same file
// with these headers precompiled: 7.0 s.
//
// That cost is paid per translation unit, and this project has one translation
// unit per test (130+ binaries), so a merge that touches one widely included
// header recompiles 600 TUs at ~24 s each: MEASURED as a 745 s wall for 434
// edges, 601 of them real compiles. The precompiled header is built once per
// build directory (~20 s) and reused by every test target.
//
// The application's own targets have their own prelude since 2026-12-08 (src/AePch.h,
// and a per-library header list in ae_app_pch(); the measurement there is the same
// experiment on the app's TUs: 8-34 s each down to 1-17 s). This file is the tests'
// one and stays separate because a test binary parses a different set of headers
// than a library TU and is compiled by a target whose flags must match the PCH's
// exactly (see REUSE_FROM below).
//
// Rule for this file: only headers the tests overwhelmingly include anyway, and
// no test-only code. A header added here is a header whose change now rebuilds
// the PCH first; a header added here also stops being a "missing include" the
// compiler would have caught in a TU, so `-DAE_PCH=OFF` must keep building - the
// alternative build is what proves the prelude is not covering for a broken
// include chain.
#pragma once

#include <QApplication>
#include <QCommonStyle>
#include <QFont>
#include <QFontMetrics>
#include <QImage>
#include <QPainter>
#include <QPointF>
#include <QRectF>
#include <QScrollBar>
#include <QString>
#include <QStringList>
#include <QStyleOptionSlider>
#include <QVector2D>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <type_traits>

#include "core/ObjectTree.h"
#include "core/Project.h"
#include "core/TimeKey.h"
#include "core/TimeLine.h"
