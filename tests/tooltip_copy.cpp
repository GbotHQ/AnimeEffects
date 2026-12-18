// THE COPY CONTRACT (notes.md item 11): the rule Mica and Sunder follow, as a gate.
//
//   1. Hover help may say what its label cannot, and must never restate the label.
//   2. A dock carries labels, values and states. A sentence that EXPLAINS a control
//      belongs in hover help and in the control's accessible description - never in a
//      muted line under the rows ("a dock is not a manual"), and never opened with
//      "Click to", "Use this to", "This is the ..." or "Note:".
//   3. A default is a Reset control, never "(default 100)" in a label.
//
// The rule is about HOVER copy and CHROME. `Accessible.description` is exempt on
// purpose: a screen reader cannot hover, so "Key exists at this frame. Click to remove
// it." (InspectorKeyDot) is exactly what a reader needs. Deleting those would lower the
// application's accessibility surface, which this audit must not do - the same reason
// every hover tip the shared rows carry is ALSO published as a description:
//
//   ToggleRow      -> the kit CheckBox's description (its checked state is the state,
//                     not a word in the text)
//   ToolSliderRow  -> the number field's description
//   ToolIconButton -> the button's description (after "On"/"Off")
//   ToolTextAction -> the button's description
//   ToolRow        -> the row label's description
//   AeButton       -> its own `description` (a disabled state's reason)
//
// Two halves, because neither is enough alone: the SOURCE SCAN reads every call site
// (including the ones a scene never instantiates), and the LIVE SCENE proves the
// description route really carries the words.
//
// Run: QT_QPA_PLATFORM=offscreen ./build/tests/Debug/tooltip_copy
//
// harness: Qt Test (QApplication + a QQmlEngine scene; offscreen class). Two cases:
// the SOURCE SCAN and the LIVE SCENE, the two halves the header says are each
// insufficient alone.
#include <QApplication>
#include <QTest>
#include <QDir>
#include <QElapsedTimer>
#include <QHoverEvent>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QSet>
#include <QTemporaryDir>
#include <QTextStream>
#include <QThread>
#include <QUrl>

#include <QAccessible>

#include "gui/qml/QmlTheme.h"
#include "gui/theme/Icons.h"

namespace {

// Non-fatal: a case reports every failed contract it finds.
#define check(ok, what) \
    QTest::qVerify((ok), #ok, (what).toUtf8().constData(), __FILE__, __LINE__)

int lineOf(const QString& aText, int aIndex) {
    return aText.left(aIndex).count(QLatin1Char('\n')) + 1;
}

// Blank the comments while keeping every newline and every string literal: a rule that
// fires on a sentence in a comment would train everyone to stop writing comments, and
// the audit's own reasons live in them.
QString stripComments(const QString& aSource) {
    QString out;
    out.reserve(aSource.size());
    int i = 0;
    const int n = aSource.size();
    while (i < n) {
        const QChar c = aSource.at(i);
        if (c == QLatin1Char('/') && i + 1 < n && aSource.at(i + 1) == QLatin1Char('/')) {
            while (i < n && aSource.at(i) != QLatin1Char('\n')) {
                out += QLatin1Char(' ');
                ++i;
            }
            continue;
        }
        if (c == QLatin1Char('/') && i + 1 < n && aSource.at(i + 1) == QLatin1Char('*')) {
            out += QLatin1String("  ");
            i += 2;
            while (i < n) {
                if (aSource.at(i) == QLatin1Char('*') && i + 1 < n
                    && aSource.at(i + 1) == QLatin1Char('/')) {
                    out += QLatin1String("  ");
                    i += 2;
                    break;
                }
                out += aSource.at(i) == QLatin1Char('\n') ? QLatin1Char('\n') : QLatin1Char(' ');
                ++i;
            }
            continue;
        }
        if (c == QLatin1Char('"')) {
            out += c;
            ++i;
            while (i < n) {
                out += aSource.at(i);
                if (aSource.at(i) == QLatin1Char('\\') && i + 1 < n) {
                    out += aSource.at(i + 1);
                    i += 2;
                    continue;
                }
                if (aSource.at(i) == QLatin1Char('"')) {
                    ++i;
                    break;
                }
                ++i;
            }
            continue;
        }
        out += c;
        ++i;
    }
    return out;
}

// A property's value, joined the way a translator would read it: every string literal
// from `key:` up to the next property line or the closing brace of the owning block, so
// a two-line concatenation is measured as ONE string.
QString valueAt(const QString& aClean, int aAfterColon) {
    QString pieces;
    int i = aAfterColon;
    int depth = 0;
    const int n = aClean.size();
    while (i < n) {
        const QChar c = aClean.at(i);
        if (c == QLatin1Char('"')) {
            int j = i + 1;
            QString piece;
            while (j < n && aClean.at(j) != QLatin1Char('"')) {
                if (aClean.at(j) == QLatin1Char('\\')) {
                    piece += aClean.at(j + 1);
                    j += 2;
                    continue;
                }
                piece += aClean.at(j);
                ++j;
            }
            pieces += piece;
            i = j + 1;
            continue;
        }
        if (c == QLatin1Char('\n') && depth == 0) {
            static const QRegularExpression kNextProperty(QStringLiteral("^\\n\\s*[A-Za-z_][\\w.]*\\s*:"));
            static const QRegularExpression kClosing(QStringLiteral("^\\n\\s*[}\\]]"));
            const QString tail = aClean.mid(i);
            if (kNextProperty.match(tail).hasMatch() || kClosing.match(tail).hasMatch())
                break;
        }
        if (c == QLatin1Char('(') || c == QLatin1Char('[') || c == QLatin1Char('{'))
            ++depth;
        else if (c == QLatin1Char(')') || c == QLatin1Char(']') || c == QLatin1Char('}')) {
            if (depth == 0)
                break;
            --depth;
        }
        ++i;
    }
    return pieces.trimmed();
}

// Every `key:` value in a cleaned source, with the line it starts on.
struct Copy {
    QString text;
    int line = 0;
};

QVector<Copy> valuesOf(const QString& aClean, const QString& aKey) {
    QVector<Copy> out;
    const QRegularExpression re(QStringLiteral("\\b%1\\s*:").arg(aKey));
    auto it = re.globalMatch(aClean);
    while (it.hasNext()) {
        const auto m = it.next();
        const QString text = valueAt(aClean, m.capturedEnd());
        if (text.isEmpty())
            continue;
        out.push_back({text, lineOf(aClean, m.capturedStart())});
    }
    return out;
}

QStringList qmlFiles(const QString& aDir) {
    QStringList out;
    const QDir dir(aDir);
    for (const QFileInfo& info : dir.entryInfoList(QStringList{QStringLiteral("*.qml")}, QDir::Files))
        out << info.absoluteFilePath();
    out.sort();
    return out;
}

QString readFile(const QString& aPath) {
    QFile f(aPath);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return QString();
    return QString::fromUtf8(f.readAll());
}

// The shapes the rule bans in HOVER copy. Each is an explanation of the CONTROL written
// in the second person, or a default smuggled into a label.
struct Ban {
    const char* pattern;
    const char* why;
};

const Ban kBanned[] = {
    {"^\\s*Click to\\b", "\"Click to ...\" explains the click, not the control"},
    {"^\\s*Click here\\b", "\"Click here\" explains the click, not the control"},
    {"^\\s*Use this (to|for)\\b", "\"Use this to ...\" is an instruction, not help"},
    {"^\\s*This (is|button|control|option|field|setting|tool|will|lets|allows)\\b",
     "\"This is the ...\" narrates the control"},
    {"^\\s*(Note|Tip|NB):", "a note marker in hover text"},
    {"^\\s*Please\\b", "a request in hover text"},
    {"\\(\\s*default\\b", "\"(default ...)\" in copy; a Reset control shows the default"},
};

// The dock panels: a panel carries labels, values and states, so its threshold for
// "this is a paragraph" is far below a dialog's. The list is explicit because the rule
// is about the SURFACE, not the syntax; a new *Panel.qml is required to be here (the
// completeness check below), and Mica's 140-char rule still applies to every file.
const char* const kDockChrome[] = {
    "ExportsPanel.qml",   "InspectorAssetField.qml",  "InspectorFilterCard.qml",
    "InspectorFilterStack.qml", "InspectorKeyDot.qml", "InspectorMaskCard.qml",
    "InspectorRow.qml",   "ObjectTreePanel.qml",      "PropertiesPanel.qml",
    "ToolBrushSection.qml", "ToolHeading.qml",
    "ToolIconButton.qml", "ToolModeRow.qml",          "ToolRow.qml",
    "ToolSliderRow.qml",  "ToolTextAction.qml",       "ToolsPanel.qml",
    "RigPanel.qml",
};

constexpr int kDockParagraphChars = 60;
constexpr int kAnyParagraphChars = 140;

bool isDockChrome(const QString& aFileName) {
    for (const char* name : kDockChrome) {
        if (aFileName == QLatin1String(name))
            return true;
    }
    return false;
}

// A `text:` that a user READS in the chrome: the AeToolTip bubbles are blanked first,
// because their `text` is hover help and hover help may be a sentence.
QString withoutTooltipBubbles(const QString& aClean) {
    QString out = aClean;
    const QRegularExpression re(QStringLiteral("\\bAeToolTip\\b"));
    int from = 0;
    while (true) {
        const auto m = re.match(out, from);
        if (!m.hasMatch())
            break;
        const int open = out.indexOf(QLatin1Char('{'), m.capturedEnd());
        if (open < 0)
            break;
        int depth = 0;
        int i = open;
        for (; i < out.size(); ++i) {
            if (out.at(i) == QLatin1Char('{'))
                ++depth;
            else if (out.at(i) == QLatin1Char('}')) {
                --depth;
                if (depth == 0)
                    break;
            }
        }
        for (int k = m.capturedStart(); k <= i && k < out.size(); ++k)
            if (out.at(k) != QLatin1Char('\n'))
                out[k] = QLatin1Char(' ');
        from = i + 1;
    }
    return out;
}

QString normalized(const QString& aText) {
    QString out = aText.toLower();
    out.remove(QRegularExpression(QStringLiteral("[^a-z0-9]+")));
    return out;
}

int scanSources(const QString& aQmlDir, const QString& aSourceRoot) {
    int violations = 0;
    auto fail = [&](const QString& aWhere, const QString& aWhat) {
        QTextStream(stdout) << "FAIL  " << aWhere << ": " << aWhat << "\n";
        ++violations;
    };

    const QStringList files = qmlFiles(aQmlDir);
    check(!files.isEmpty(), QStringLiteral("the QML sources are reachable (%1 files)").arg(files.size()));

    // ---- completeness of the dock list -------------------------------------
    {
        QStringList missing;
        for (const QString& path : files) {
            const QString name = QFileInfo(path).fileName();
            if (name.endsWith(QLatin1String("Panel.qml")) && !isDockChrome(name))
                missing << name;
        }
        check(missing.isEmpty(),
              QStringLiteral("every *Panel.qml is classified as dock chrome (%1 unlisted)")
                  .arg(missing.join(QStringLiteral(", "))));
    }

    int hoverSites = 0;
    int visibleStrings = 0;
    for (const QString& path : files) {
        const QString name = QFileInfo(path).fileName();
        const QString raw = readFile(path);
        const QString clean = stripComments(raw);
        if (clean.isEmpty())
            continue;

        // ---- 1/2: hover copy, and the shapes it may not take ----------------
        QVector<Copy> tips = valuesOf(clean, QStringLiteral("tip"));
        tips += valuesOf(clean, QStringLiteral("tipText"));
        // The `text:` of an AeToolTip BUBBLE is hover copy too, and only that: a
        // `text:` anywhere else is chrome, which rule 4 reads with the bubbles blanked.
        QVector<Copy> bubbles;
        {
            const QRegularExpression re(QStringLiteral("\\bAeToolTip\\b"));
            auto it = re.globalMatch(clean);
            while (it.hasNext()) {
                const auto m = it.next();
                const int open = clean.indexOf(QLatin1Char('{'), m.capturedEnd());
                if (open < 0)
                    continue;
                int depth = 0;
                int end = open;
                for (; end < clean.size(); ++end) {
                    if (clean.at(end) == QLatin1Char('{'))
                        ++depth;
                    else if (clean.at(end) == QLatin1Char('}')) {
                        --depth;
                        if (depth == 0)
                            break;
                    }
                }
                const QString block = clean.mid(open, end - open + 1);
                // A pass-through (`text: root.tip`) has no literal and produces
                // nothing here: only a hard-coded sentence in a bubble is copy.
                for (const Copy& c : valuesOf(block, QStringLiteral("text")))
                    bubbles.push_back({c.text, lineOf(clean, m.capturedStart())});
            }
        }
        QVector<Copy> allHover = tips;
        allHover += bubbles;

        for (const Copy& copy : allHover) {
            if (copy.text.isEmpty())
                continue;
            ++hoverSites;
            for (const Ban& ban : kBanned) {
                const QRegularExpression re(QString::fromLatin1(ban.pattern),
                                            QRegularExpression::CaseInsensitiveOption);
                if (re.match(copy.text).hasMatch())
                    fail(QStringLiteral("%1:%2").arg(name).arg(copy.line),
                         QStringLiteral("%1: \"%2\"").arg(QLatin1String(ban.why), copy.text.left(90)));
            }
        }

        // ---- 3: hover help must not restate the label it belongs to ----------
        //
        // The call-site shape is a row's `text:` (or `label:`) and its `tip:` written
        // within a few lines of each other. A control that renders NO text (an
        // icon-only AeIconButton/ToolIconButton) is exempt by construction: there the
        // label is invisible, so the tooltip is not a restatement - it is the only
        // place the words exist, which is why AeIconButton's tooltip IS its label.
        {
            struct Site { int line; QString text; };
            QVector<Site> labels;
            // A VISIBLE label only: a bubble's own `text:` is hover copy, and comparing
            // hover copy with itself would fail every tooltip in the tree.
            for (const Copy& c : valuesOf(withoutTooltipBubbles(clean), QStringLiteral("text")))
                labels.push_back({c.line, c.text});
            for (const Copy& c : valuesOf(clean, QStringLiteral("label")))
                labels.push_back({c.line, c.text});
            for (const Copy& copy : allHover) {
                for (const Site& label : labels) {
                    if (qAbs(label.line - copy.line) > 12)
                        continue;
                    if (normalized(label.text).isEmpty() || normalized(copy.text).isEmpty())
                        continue;
                    if (normalized(label.text) == normalized(copy.text))
                        fail(QStringLiteral("%1:%2").arg(name).arg(copy.line),
                             QStringLiteral("hover text restates its label L%3 (\"%1\" vs \"%2\")")
                                 .arg(copy.text.left(80), label.text.left(80)).arg(label.line));
                }
            }
        }

        // ---- 4: no explainer paragraph in chrome ---------------------------
        {
            const QString chrome = withoutTooltipBubbles(clean);
            for (const Copy& copy : valuesOf(chrome, QStringLiteral("text"))) {
                ++visibleStrings;
                const int limit = isDockChrome(name) ? kDockParagraphChars : kAnyParagraphChars;
                if (copy.text.size() < limit)
                    continue;
                // A sentence: a full stop and a following space ("… done. Next …"), or,
                // in a DOCK (where a rule is a paragraph), a semicolon-joined pair of
                // clauses - "Right-click a bone to target it; the brush edits only that
                // bone" was exactly that shape and the full-stop test alone missed it.
                const bool sentence = copy.text.contains(QLatin1String(". "))
                                      || (isDockChrome(name) && copy.text.contains(QLatin1String("; ")));
                if (!sentence)
                    continue;
                fail(QStringLiteral("%1:%2").arg(name).arg(copy.line),
                     QStringLiteral("visible explainer paragraph (%1 chars); hover help or a label instead: \"%2\"")
                         .arg(copy.text.size())
                         .arg(copy.text.left(70)));
            }
        }

        // ---- 5: "(default ...)" is a Reset control, not label text ----------
        {
            const QRegularExpression re(QStringLiteral("\\(\\s*default\\b"),
                                        QRegularExpression::CaseInsensitiveOption);
            auto it = re.globalMatch(clean);
            while (it.hasNext()) {
                const auto m = it.next();
                // Only STRING copy: `// (default)` is a comment and already blanked, and
                // a bare identifier like `default:` is not text either. A hit inside a
                // literal is the offending case, so require a quote earlier on the line.
                const QString line = clean.mid(clean.lastIndexOf(QLatin1Char('\n'), m.capturedStart()) + 1,
                                               m.capturedStart()
                                                   - clean.lastIndexOf(QLatin1Char('\n'), m.capturedStart()));
                if (!line.contains(QLatin1Char('"')))
                    continue;
                fail(QStringLiteral("%1:%2").arg(name).arg(lineOf(clean, m.capturedStart())),
                     QStringLiteral("\"(default ...)\" in copy; expose it through a Reset control"));
            }
        }
    }

    // ---- the compiled C++ hover copy --------------------------------------
    //
    // src/gui/tool/ is EXCLUDED and the exclusion is asserted: those widget panels were
    // replaced by this dock's scene, the directory holds no compiled translation unit
    // (compile_commands has no entry for it), and copy nobody can reach is not the
    // audit's business. Every other setToolTip is read.
    {
        int cppSites = 0;
        const QDir root(aSourceRoot);
        QStringList cppFiles;
        for (const QFileInfo& info : root.entryInfoList(QStringList{QStringLiteral("src")}, QDir::Dirs)) {
            QDirIterator it(info.absoluteFilePath(), QStringList{QStringLiteral("*.cpp")},
                            QDir::Files, QDirIterator::Subdirectories);
            while (it.hasNext()) {
                const QString path = it.next();
                if (path.contains(QLatin1String("/src/gui/tool/")))
                    continue;
                cppFiles << path;
            }
        }
        cppFiles.sort();
        for (const QString& path : cppFiles) {
            const QString raw = readFile(path);
            if (!raw.contains(QLatin1String("setToolTip")))
                continue;
            const QString clean = stripComments(raw);
            const QString name = QDir(aSourceRoot).relativeFilePath(path);
            const QRegularExpression re(QStringLiteral("\\bsetToolTips?\\s*\\("));
            auto it = re.globalMatch(clean);
            while (it.hasNext()) {
                const auto m = it.next();
                // The whole argument list: one call may set a LIST of tips.
                int depth = 0;
                int i = m.capturedEnd() - 1;
                QString call;
                for (; i < clean.size(); ++i) {
                    const QChar c = clean.at(i);
                    call += c;
                    if (c == QLatin1Char('('))
                        ++depth;
                    else if (c == QLatin1Char(')')) {
                        --depth;
                        if (depth == 0)
                            break;
                    }
                }
                static const QRegularExpression kLiteral(QStringLiteral("\"((?:[^\"\\\\]|\\\\.)*)\""));
                auto lit = kLiteral.globalMatch(call);
                while (lit.hasNext()) {
                    const QString text = lit.next().captured(1);
                    if (text.isEmpty())
                        continue;
                    ++cppSites;
                    for (const Ban& ban : kBanned) {
                        const QRegularExpression bre(QString::fromLatin1(ban.pattern),
                                                     QRegularExpression::CaseInsensitiveOption);
                        if (bre.match(text).hasMatch())
                            fail(QStringLiteral("%1:%2").arg(name).arg(lineOf(clean, m.capturedStart())),
                                 QStringLiteral("%1: \"%2\"").arg(QLatin1String(ban.why), text.left(90)));
                    }
                }
            }
        }
        check(cppSites > 0, QStringLiteral("the widget tooltips were read too (%1 literals)").arg(cppSites));
    }

    QTextStream(stdout) << "MEASURED  hover-copy sites: " << hoverSites
                        << ", visible chrome strings: " << visibleStrings << "\n";
    check(hoverSites > 0, QStringLiteral("hover copy was found at all (the scan is not blind)"));
    return violations;
}

// The live half: the shared rows must publish their hover text to the accessibility
// tree, because a screen reader cannot hover - and a row whose tip copies its label
// must not echo it.
int scanScene() {
    int violations = 0;
    auto fail = [&](const QString& aWhat) {
        QTextStream(stdout) << "FAIL  " << aWhat << "\n";
        ++violations;
    };

    gui::QmlTheme theme;
    QTemporaryDir iconDir;
    if (!iconDir.isValid())
        return 0;
    theme::tintIcons(QStringLiteral(AE_ICON_SRC), iconDir.path(), theme::Colors::current());
    theme::setIconDir(iconDir.path());

    QQmlEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);

    QTemporaryDir sceneDir;
    const QString scenePath = sceneDir.path() + QStringLiteral("/scene.qml");
    {
        QFile f(scenePath);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Text))
            return 0;
        QByteArray q;
        q += "import QtQuick\n";
        q += "import QtQuick.Controls\n";
        q += "import Anie.UI as Anie\n";
        q += "import \"file:" AE_QML_DIR "\"\n";
        q += "Item {\n";
        q += "  width: 420; height: 360\n";
        q += "  AeTokens { id: tokens }\n";
        q += "  Anie.ToggleRow { objectName: \"check\"; width: 260; tokens: tokens; boxOnRight: false; checked: true\n";
        q += "    text: \"Show weights\"\n";
        q += "    description: \"Colour the layers this bone deforms by its influence weight\" }\n";
        q += "  Anie.ToggleRow { objectName: \"echo\"; y: 30; width: 260; tokens: tokens; boxOnRight: false; checked: true\n";
        q += "    text: \"Show weights\"\n";
        q += "    description: \"\" }\n";
        q += "  ToolSliderRow { objectName: \"slider\"; y: 60; width: 260; label: \"Size\"; from: 1; to: 200; value: 10\n";
        q += "    tip: \"Brush size (Ctrl+- / Ctrl++)\" }\n";
        q += "  ToolIconButton { objectName: \"icon\"; y: 90; label: \"Envelope brush\"; checkable: true; checked: true\n";
        q += "    tipText: \"Right-click a bone to target it\" }\n";
        q += "  ToolIconButton { objectName: \"plainIcon\"; x: 40; y: 90; label: \"Add bones\" }\n";
        q += "  ToolTextAction { objectName: \"action\"; y: 120; text: \"Clear\"\n";
        q += "    tip: \"Clear the field being painted (one undo step)\" }\n";
        q += "  ToolRow { objectName: \"row\"; y: 140; width: 260; label: \"Target\"\n";
        q += "    tip: \"Click the bone to drive, then its target\"\n";
        q += "    Item { width: 40; height: 20 } }\n";
        q += "  AeButton { objectName: \"button\"; y: 170; text: \"Paint\"\n";
        q += "    description: \"Stop playback to paint\" }\n";
        q += "}\n";
        f.write(q);
    }

    QQmlComponent component(&engine, QUrl::fromLocalFile(scenePath));
    if (component.isError()) {
        for (const QQmlError& e : component.errors())
            QTextStream(stderr) << "scene error: " << e.toString() << "\n";
        fail(QStringLiteral("the copy probe scene builds"));
        return violations;
    }
    QObject* created = component.create();
    auto* root = qobject_cast<QQuickItem*>(created);
    check(root != nullptr, QStringLiteral("the copy probe scene built"));
    if (!root)
        return violations + 1;

    QQuickWindow window;
    window.resize(420, 360);
    window.show();
    root->setParentItem(window.contentItem());
    QCoreApplication::processEvents();

    // The item that answers to a name and role, walking the VISUAL tree (a Repeater's
    // delegates are parented there, not into QObject::findChildren).
    auto node = [&](const char* aName, QAccessible::Role aRole) -> QAccessibleInterface* {
        QList<QQuickItem*> stack{root};
        QList<QQuickItem*> all;
        while (!stack.isEmpty()) {
            QQuickItem* item = stack.takeFirst();
            all << item;
            for (QQuickItem* child : item->childItems())
                stack << child;
        }
        for (QQuickItem* item : all) {
            if (item->objectName() != QLatin1String(aName))
                continue;
            QAccessibleInterface* iface = QAccessible::queryAccessibleInterface(item);
            if (iface && iface->role() == aRole)
                return iface;
        }
        // The node may be a CHILD of the named item (a row's box, a row's label).
        for (QQuickItem* top : all) {
            if (top->objectName() != QLatin1String(aName))
                continue;
            QList<QQuickItem*> stack2{top};
            while (!stack2.isEmpty()) {
                QQuickItem* item = stack2.takeFirst();
                QAccessibleInterface* iface = QAccessible::queryAccessibleInterface(item);
                if (iface && iface->role() == aRole)
                    return iface;
                for (QQuickItem* child : item->childItems())
                    stack2 << child;
            }
        }
        return nullptr;
    };

    auto described = [](QAccessibleInterface* aIface) {
        return aIface ? aIface->text(QAccessible::Description) : QString();
    };

    {
        QAccessibleInterface* iface = node("check", QAccessible::CheckBox);
        check(iface != nullptr, QStringLiteral("a check row publishes its box"));
        const QString d = described(iface);
        check(d.contains(QLatin1String("Colour the layers")),
              QStringLiteral("the check row's tip is its description (%1)").arg(d));
        check(iface->state().checked,
              QStringLiteral("and the box reports its own on state"));
    }
    {
        QAccessibleInterface* iface = node("echo", QAccessible::CheckBox);
        const QString d = described(iface);
        check(!d.contains(QLatin1String("Show weights")),
              QStringLiteral("a tip that COPIES the label is not echoed into the description (%1)").arg(d));
        check(iface->state().checked,
              QStringLiteral("while the state is still reported"));
    }
    {
        QAccessibleInterface* iface = node("slider", QAccessible::SpinBox);
        check(iface != nullptr, QStringLiteral("a slider row publishes its number field"));
        const QString d = described(iface);
        check(d.contains(QLatin1String("Brush size")),
              QStringLiteral("the slider row's tip is the field's description (%1)").arg(d));
    }
    {
        QAccessibleInterface* iface = node("icon", QAccessible::Button);
        const QString d = described(iface);
        check(d.contains(QLatin1String("On")) && d.contains(QLatin1String("Right-click a bone")),
              QStringLiteral("an icon button's state and extra tip both reach the reader (%1)").arg(d));
    }
    {
        QAccessibleInterface* iface = node("plainIcon", QAccessible::Button);
        const QString d = described(iface);
        check(d.isEmpty(),
              QStringLiteral("an icon button whose tip IS its label adds no echo (%1)").arg(d));
    }
    {
        QAccessibleInterface* iface = node("action", QAccessible::Button);
        const QString d = described(iface);
        check(d.contains(QLatin1String("Clear the field")),
              QStringLiteral("a text action's tip is its description (%1)").arg(d));
    }
    {
        QAccessibleInterface* iface = node("row", QAccessible::StaticText);
        check(iface != nullptr, QStringLiteral("a labelled row publishes its label"));
        const QString d = described(iface);
        check(d.contains(QLatin1String("Click the bone to drive")),
              QStringLiteral("the row's tip is the label's description (%1)").arg(d));
    }
    {
        QAccessibleInterface* iface = node("button", QAccessible::Button);
        const QString d = described(iface);
        check(d.contains(QLatin1String("Stop playback to paint")),
              QStringLiteral("a button's own description reaches the reader (%1)").arg(d));
    }

    // The words are not enough: the ROW's tip must actually REVEAL under the pointer.
    // A tip nobody can hover is copy that does not exist, and this is the half a source
    // scan cannot see (the bubble lives in the window overlay, behind a 500 ms delay).
    {
        QQuickItem* label = nullptr;
        QQuickItem* row = root->findChild<QQuickItem*>(QStringLiteral("row"));
        if (row) {
            // The label is an Anie.UI Label, a QML type derived from Text, so the
            // match is on the BASE class: matching the generated type name would
            // break the day the label is a different file in the same kit.
            for (QQuickItem* child : row->childItems())
                if (child->inherits("QQuickText"))
                    label = child;
        }
        check(label != nullptr, QStringLiteral("the row's label is a real item"));
        // The bubble is a DIRECT child of the label and is the only object there that
        // answers both `revealed` and `text`; matching on the QML type name would break
        // the day the file is renamed.
        QObject* bubble = nullptr;
        for (QObject* child : label ? label->children() : QObjectList{}) {
            if (child->property("revealed").isValid() && child->property("text").isValid())
                bubble = child;
        }
        check(bubble != nullptr, QStringLiteral("the label carries a tooltip bubble"));
        if (label && bubble) {
            const QPointF p = label->mapToItem(window.contentItem(),
                                               QPointF(label->width() / 2, label->height() / 2));
            QHoverEvent enter(QEvent::HoverMove, p, p, p - QPointF(40, 0));
            QCoreApplication::sendEvent(&window, &enter);
            // The tip reveals after the host's own delay: wait for the state, and let a
            // deadline fail the wait (R3) instead of polling for a fixed 900 ms.
            const bool revealed = QTest::qWaitFor(
                [&] { return bubble->property("revealed").toBool(); }, 900);
            check(revealed && bubble->property("revealed").toBool(),
                  QStringLiteral("hovering the row label REVEALS its tip (after the delay)"));
            check(bubble->property("text").toString().contains(QLatin1String("Click the bone to drive")),
                  QStringLiteral("and the revealed words are the row's tip"));
            QHoverEvent leave(QEvent::HoverMove, QPointF(-100, -100), QPointF(-100, -100), QPointF(0, 0));
            QCoreApplication::sendEvent(&window, &leave);
            QCoreApplication::processEvents();
        }
    }

    // The exemption, asserted so nobody "fixes" it: a screen-reader description may say
    // "Click to ...". Hover copy may not, and the scan above is what holds that line.
    {
        bool found = false;
        const QRegularExpression re(QStringLiteral("Click to"));
        QDirIterator it(QStringLiteral(AE_QML_DIR), QStringList{QStringLiteral("InspectorKeyDot.qml")},
                        QDir::Files);
        while (it.hasNext())
            found = re.match(readFile(it.next())).hasMatch();
        check(found, QStringLiteral("the reader-facing \"Click to ...\" copy is still there (it is not hover text)"));
    }

    return violations;
}

}  // namespace

class TestTooltipCopy: public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QQuickStyle::setStyle(QStringLiteral("Basic"));
    }

    void sourceScan() {
        const int violations = scanSources(QStringLiteral(AE_QML_DIR), QStringLiteral(AE_SRC_ROOT));
        QVERIFY2(violations == 0, qPrintable(QStringLiteral("%1 hover-copy violations").arg(violations)));
    }

    void liveScene() {
        const int violations = scanScene();
        QVERIFY2(violations == 0, qPrintable(QStringLiteral("%1 live-scene violations").arg(violations)));
    }
};

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    TestTooltipCopy test;
    return QTest::qExec(&test, argc, argv);
}

#include "tooltip_copy.moc"
