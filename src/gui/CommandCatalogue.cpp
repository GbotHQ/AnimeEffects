#include "gui/CommandCatalogue.h"

#include <QSettings>

#include <algorithm>

namespace gui {
namespace {

// THE RENAME: one row per command of KeyCommandMap's table, in that table's order.
//
// The old key is the id this application has stored in QSettings since the format
// was introduced; the new id is what command-core sees; the third column is the menu
// command that performs the same verb ("" when the key has no menu row).
//
// This is DATA rather than a transformation of the old name on purpose. Kebab-casing
// algorithmically would turn "ResetCanvasAngle" into a guess, make "SelectSRT" the
// hook every future rename hangs on, and re-derive a different id the day the
// camelCase spelling changes. The rename is a migration and a migration is a table.
//
// tests/command_catalogue.cpp walks this table and KeyCommandMap's table in BOTH
// directions, so a key added without its row, or a row left behind, fails a gate
// instead of shipping an unmapped binding.
struct IdRow {
    const char* legacyKey;
    const char* id;
    const char* menuCommand;
};

const IdRow kIds[] = {
    {"Undo", "undo", "undo"},
    {"Redo", "redo", "redo"},
    {"Copy", "copy", ""},
    {"Paste", "paste", ""},
    {"Delete", "delete", ""},
    {"SaveProject", "save-project", "saveProject"},
    {"ToggleDocks", "toggle-docks", ""},
    {"MoveRight", "move-right", ""},
    {"MoveLeft", "move-left", ""},
    {"MoveToInit", "move-to-init", ""},
    {"MoveToLast", "move-to-last", ""},
    {"ToggleRepeat", "toggle-repeat", ""},
    {"PlayPause", "play-pause", ""},
    {"MoveCanvas", "move-canvas", ""},
    {"RotateCanvas", "rotate-canvas", ""},
    {"RotateCanvas15Clockwise", "rotate-canvas-15-clockwise", ""},
    {"RotateCanvas15AntiClockwise", "rotate-canvas-15-anticlockwise", ""},
    {"ResetCanvasAngle", "reset-canvas-angle", ""},
    {"SelectCursor", "select-cursor", ""},
    {"SelectSRT", "select-srt", ""},
    {"SelectBone", "select-bone", ""},
    {"SelectPose", "select-pose", ""},
    {"SelectMesh", "select-mesh", ""},
    {"SelectFFD", "select-ffd", ""},
    {"BrushSizeIncrease", "brush-size-increase", ""},
    {"BrushSizeDecrease", "brush-size-decrease", ""},
    {"BrushHardnessIncrease", "brush-hardness-increase", ""},
    {"BrushHardnessDecrease", "brush-hardness-decrease", ""},
    {"SwapMaskValue", "swap-mask-value", ""},
    {"InvertMask", "invert-mask", ""},
    {"MoveFrameLeft", "move-frame-left", ""},
    {"MoveFrameRight", "move-frame-right", ""},
};

const IdRow* rowForLegacyKey(const QString& aKey) {
    for (const IdRow& row : kIds) {
        if (aKey == QLatin1String(row.legacyKey))
            return &row;
    }
    return nullptr;
}

const IdRow* rowForId(const QString& aId) {
    for (const IdRow& row : kIds) {
        if (aId == QLatin1String(row.id))
            return &row;
    }
    return nullptr;
}

} // namespace

//-------------------------------------------------------------------------------------------------
CommandCatalogue::CommandCatalogue(): mRegistry(new commandcore::Registry) {}

CommandCatalogue::~CommandCatalogue() = default;

QString CommandCatalogue::idForLegacyKey(const QString& aKey) {
    const IdRow* row = rowForLegacyKey(aKey);
    return row ? QString::fromLatin1(row->id) : QString();
}

QString CommandCatalogue::legacyKeyForId(const QString& aId) {
    const IdRow* row = rowForId(aId);
    return row ? QString::fromLatin1(row->legacyKey) : QString();
}

QString CommandCatalogue::menuCommandForId(const QString& aId) {
    const IdRow* row = rowForId(aId);
    return row && *row->menuCommand ? QString::fromLatin1(row->menuCommand) : QString();
}

const QVector<commandcore::IdMigration>& CommandCatalogue::migrations() {
    static const QVector<commandcore::IdMigration> table = [] {
        QVector<commandcore::IdMigration> rows;
        for (const IdRow& row : kIds) {
            commandcore::IdMigration migration;
            migration.from = QString::fromLatin1(row.legacyKey);
            migration.to = QString::fromLatin1(row.id);
            rows.push_back(migration);
        }
        return rows;
    }();
    return table;
}

std::optional<commandcore::Chord> CommandCatalogue::chordFor(
    const ctrl::KeyBinding& aBinding, QString* aRefusal
) {
    const auto refuse = [aRefusal](const QString& aWhy) -> std::optional<commandcore::Chord> {
        if (aRefusal)
            *aRefusal = aWhy;
        return std::nullopt;
    };

    // ctrl::KeyBinding only accepts a key this application can deliver, so this also
    // refuses a hand-edited settings value that names a key Qt never sends.
    if (!aBinding.isValidBinding())
        return refuse(QStringLiteral("not a key this application can bind"));
    if (aBinding.hasSubKeyCode())
        return refuse(QStringLiteral(
            "two keys in sequence, and a chord is one combination (command-core, not in v0.1)"
        ));

    Qt::KeyboardModifiers modifiers = Qt::NoModifier;
    if (aBinding.hasControlModifier())
        modifiers |= Qt::ControlModifier;
    if (aBinding.hasShiftModifier())
        modifiers |= Qt::ShiftModifier;
    if (aBinding.hasAltModifier())
        modifiers |= Qt::AltModifier;
    if (aBinding.hasMetaModifier())
        modifiers |= Qt::MetaModifier;

    const commandcore::Chord chord(aBinding.keyCode(), modifiers);
    if (!chord.isValid())
        return refuse(QStringLiteral("the key has no chord form"));
    return chord;
}

void CommandCatalogue::setRows(const QVector<KeyRow>& aRows) {
    mRows = aRows;
    mSpecs.clear();
    mCategories.clear();
    mUnrepresentableDefaults.clear();
    mUnnamedRows.clear();
    mRegistry.reset(new commandcore::Registry);

    // Categories in order of first appearance: that is the order the key-bindings
    // form already lists its groups in, so the catalogue cannot reorder a surface the
    // user knows.
    QVector<KeyRow> groups;
    for (const KeyRow& row : mRows) {
        const bool known = std::any_of(groups.cbegin(), groups.cend(), [&row](const KeyRow& aGroup) {
            return aGroup.groupKey == row.groupKey;
        });
        if (!known)
            groups.push_back(row);
    }
    for (const KeyRow& group : groups) {
        commandcore::Category category;
        category.id = group.groupKey;
        category.title = group.group;
        mCategories.push_back(category);
    }
    mRegistry->setCategories(mCategories);

    for (const KeyRow& row : mRows) {
        commandcore::CommandSpec spec;
        spec.id = idForLegacyKey(row.key);
        if (spec.id.isEmpty()) {
            // The key exists and the id table does not name it. Keep the row (so the
            // count still matches the table) and report it: an invented id here would
            // be a second, silent naming scheme.
            spec.id = row.key;
            mUnnamedRows.push_back(
                QStringLiteral("%1: the id table has no row for this key").arg(row.key)
            );
        }
        spec.title = row.label;
        spec.category = row.groupKey;
        // No scopes: this application gates keys with one "an ImGui overlay has the
        // keyboard" test, which is a typing context (step A2), not a context stack.
        spec.scope = QString();
        if (const QString menuId = menuCommandForId(spec.id); !menuId.isEmpty()) {
            spec.tags.push_back(QStringLiteral("menu:") + menuId);
        }

        QString refusal;
        if (const auto chord = chordFor(row.defaultBinding, &refusal)) {
            spec.defaultChords.push_back(chord->text());
        } else {
            mUnrepresentableDefaults.push_back(
                QStringLiteral("%1 (%2): %3").arg(row.key, spec.id, refusal)
            );
        }
        mSpecs.push_back(spec);
        if (!mRegistry->addCommand(spec)) {
            // The registry refuses a blank or duplicate id. Report it here as well:
            // a spec the library did not take is a command the catalogue only looks
            // like it has.
            mUnnamedRows.push_back(
                QStringLiteral("%1: the registry refused the command (id '%2')").arg(row.key, spec.id)
            );
        }
    }
}

QStringList CommandCatalogue::auditLines() const {
    return mRegistry ? mRegistry->auditLines() : QStringList();
}

QStringList CommandCatalogue::validationLines() const {
    return mRegistry ? mRegistry->validationLines() : QStringList();
}

//-------------------------------------------------------------------------------------------------
LegacyBindings LegacyBindings::read(const QSettings& aKeybindingsGroup) {
    LegacyBindings read;

    const QStringList keys = aKeybindingsGroup.childKeys();
    for (const QString& legacyKey : keys) {
        ++read.mStoredEntries;
        const QString id = CommandCatalogue::idForLegacyKey(legacyKey);
        const QString raw = aKeybindingsGroup.value(legacyKey).toString();
        const QString named = id.isEmpty()
            ? legacyKey
            : legacyKey + QStringLiteral(" (") + id + QStringLiteral(")");

        if (id.isEmpty()) {
            // A key from a release that had commands this one does not. Nothing can
            // carry it forward, and inventing a command for it would be worse than
            // saying so.
            read.mDropped.push_back(
                named + QStringLiteral(": no command holds this key, stored '") + raw
                + QStringLiteral("'")
            );
            continue;
        }
        if (raw.trimmed().isEmpty()) {
            // The application has always treated an entry it cannot read as "the
            // shipped default applies", so this is a report, not a loss.
            read.mDropped.push_back(
                named + QStringLiteral(": empty value, so the shipped default applies")
            );
            continue;
        }

        ctrl::KeyBinding binding;
        binding.setSerialValue(raw);
        QString refusal;
        const auto chord = CommandCatalogue::chordFor(binding, &refusal);
        if (!chord) {
            read.mDropped.push_back(named + QStringLiteral(": ") + refusal + QStringLiteral(", stored '")
                                    + raw + QStringLiteral("'"));
            continue;
        }
        read.mChords.insert(id, QVector<commandcore::Chord>{*chord});
        read.mMigrated.push_back(legacyKey + QStringLiteral(" -> ") + id);
    }
    return read;
}

commandcore::BindingStore::LegacyImport LegacyBindings::importFunction() const {
    // By value: BindingStore keeps the function, not this object.
    const QHash<QString, QVector<commandcore::Chord>> chords = mChords;
    return [chords](const QString& aId) -> std::optional<QVector<commandcore::Chord>> {
        const auto found = chords.constFind(aId);
        if (found == chords.cend())
            return std::nullopt;
        return found.value();
    };
}

} // namespace gui
