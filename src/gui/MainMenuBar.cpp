#include <QApplication>
#include <QClipboard>
#include <QDebug>
#include <QColor>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFont>
#include <QGuiApplication>
#include <QIcon>
#include <QMessageBox>
#include <QProcess>
#include <QRegularExpression>
#include <QScopedPointer>
#include <QSettings>
#include <QStandardPaths>
#include <QSysInfo>
#include <QThread>
#include <QUrl>

#include <cmath>
#include <limits>

#include "cmnd/BasicCommands.h"
#include "cmnd/ScopedMacro.h"
#include "core/FormatVersion.h"
#include "ctrl/CmndName.h"
#include "gui/GeneralSettingDialog.h"
#include "gui/KeyBindingDialog.h"
#include "gui/KeyCommandDelivery.h"
#include "gui/MainMenuBar.h"
#include "gui/CommandCatalogue.h"
#include "gui/MainWindow.h"
#include "gui/ProjectSettingDialog.h"
#include "gui/ResourceDialog.h"
#include "gui/ViaPoint.h"
#include "gui/qml/MenuCommand.h"
#include "media/FFmpegHelpers.h"
#include "util/NetworkUtil.h"
#include "util/TextUtil.h"

#ifdef Q_OS_WINDOWS
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#define VENDOR_ID_LEN 13

namespace gui {
//-------------------------------------------------------------------------------------------------
#ifdef Q_PROCESSOR_X86_64
    // This is gonna be rough
    #ifdef _WIN32
    #include <intrin.h> // __cpuid()
    #endif

    typedef unsigned int cpuid_t[4];

    #define EAX 0
    #define EBX 1
    #define ECX 2
    #define EDX 3

    // https://elixir.bootlin.com/linux/latest/source/arch/x86/include/asm/processor.h#L216
    // https://stackoverflow.com/questions/6491566/getting-the-machine-serial-number-and-cpu-id-using-c-c-in-linux
    // https://stackoverflow.com/questions/1666093/cpuid-implementations-in-c
    static void native_cpuid(unsigned int function_id, cpuid_t r) {
        #ifdef _WIN32
        __cpuid((int *) r, (int) function_id);
        #else
        r[EAX] = function_id;
        r[ECX] = 0;

        /* ecx is often an input as well as an output. */
        asm volatile("cpuid"
            : "=a" (r[EAX]),
              "=b" (r[EBX]),
              "=c" (r[ECX]),
              "=d" (r[EDX])
            : "0" (r[EAX]), "2" (r[ECX])
            : "memory");
        #endif
    }

// XXX: you have to make sure the vendor argument is at least lengthed VENDOR_ID_LEN
static void cpuid_vendor_id(char vendor[VENDOR_ID_LEN]) {
    // Always initialize the result in case of buggy CPU (like ES/QS CPUs)
    cpuid_t v = {};
    native_cpuid(0, v);

    // https://learn.microsoft.com/en-us/cpp/intrinsics/cpuid-cpuidx#example
    ((unsigned int *) vendor)[0] = v[EBX];
    ((unsigned int *) vendor)[1] = v[EDX];
    ((unsigned int *) vendor)[2] = v[ECX];
    vendor[VENDOR_ID_LEN - 1] = '\0';
}

#endif
//-------------------------------------------------------------------------------------------------
MainMenuBar::MainMenuBar(MainWindow& aMainWindow,
                         ViaPoint& aViaPoint,
                         GUIResources& aGUIResources,
                         CommandCatalogue& aCatalogue,
                         QObject* aParent):
    QObject(aParent),
    mMainWindow(&aMainWindow),
    mViaPoint(aViaPoint),
    mGUIResources(aGUIResources),
    mCatalogue(aCatalogue) {
    // THE MENU'S COMMANDS JOIN THE CATALOGUE FIRST (command-core migration, step A3):
    // every row the key table does not declare is added there, with the words and the
    // category gui/MenuCommandTable.h gives it, so each commandId the scene names is a
    // catalogue id before the first Action binds. A problem here is a declaration that
    // cannot be honoured (a colliding id, a shared row the key table lost) - reported,
    // never a row to skip.
    const QStringList problems = mCatalogue.setMenuCommands();
    for (const QString& problem : problems)
        qWarning().noquote() << "command catalogue:" << problem;

    // ---- File ---------------------------------------------------------------
    addCommand(QStringLiteral("new-project"), [this]() { mMainWindow->onNewProjectTriggered(); });
    addCommand(QStringLiteral("open-project"), [this]() { mMainWindow->onOpenProjectTriggered(); });
    // Save project, Undo and Redo are ALSO key commands (Ctrl+S, Ctrl+Z,
    // Ctrl+Shift+Z): the key table declares them and its listeners ARE the verb, so the
    // row is given no body here. One activation, whichever surface asked for it.
    mProjectActions.push_back(addCommand(QStringLiteral("save-project")));
    mProjectActions.push_back(addCommand(QStringLiteral("save-project-as"), [this]() {
        mMainWindow->onSaveProjectAsTriggered();
    }));
    mProjectActions.push_back(addCommand(QStringLiteral("export-project"), [this]() {
        mMainWindow->onExportTriggered();
    }));
    // "Quickly export as" is a QUICK action: the destination picker first, then the
    // export with no further dialogs. It is not a fifty-five-row tree.
    mProjectActions.push_back(addCommand(QStringLiteral("quick-export"), [this]() {
        mMainWindow->onQuickExportTriggered();
    }));
    // Re-export: the same export, one click, no dialogs. Disabled until an export
    // has succeeded, because "again" has nothing to repeat before there has been one.
    mExportAgain = addCommand(QStringLiteral("export-again"), [this]() { mMainWindow->onExportAgainTriggered(); });
    if (mExportAgain)
        mExportAgain->setEnabled(false);
    mProjectActions.push_back(
        addCommand(QStringLiteral("close-project"), [this]() { mMainWindow->onCloseProjectTriggered(); }));

    // "Open recent" is a submenu. Its rows are the scene's Instantiator over this
    // list, because the paths are dynamic and a menu is the documented place for a
    // dynamic list (Menu docs, "Dynamically Generating Menu Items"): each path is an
    // Action, and the Instantiator's onObjectAdded adds it to the recent Menu.
    {
        QSettings settings;
        settings.sync();
        const QStringList paths = settings.value("projectloader/recents").toStringList();
        for (const QString& path : paths) {
            if (mRecentFiles.size() >= 8)
                break;
            if (path.isEmpty() || path == QStringLiteral("Path placeholder"))
                continue;
            QVariantMap item;
            item.insert(QStringLiteral("text"), path);
            item.insert(QStringLiteral("path"), path);
            item.insert(QStringLiteral("enabled"), true);
            mRecentFiles.push_back(item);
        }
        if (mRecentFiles.isEmpty()) {
            QVariantMap item;
            item.insert(QStringLiteral("text"), tr("No other projects"));
            item.insert(QStringLiteral("path"), QString());
            item.insert(QStringLiteral("enabled"), false);
            mRecentFiles.push_back(item);
        }
    }

    // ---- Edit ---------------------------------------------------------------
    mProjectActions.push_back(addCommand(QStringLiteral("undo")));
    mProjectActions.push_back(addCommand(QStringLiteral("redo")));
    mProjectActions.push_back(addCommand(QStringLiteral("project-settings"), [this]() { onProjectSettingsTriggered(); }));
    mProjectActions.push_back(addCommand(QStringLiteral("assets"), [this]() {
        if (mViaPoint.resourceDialog())
            mViaPoint.resourceDialog()->setVisible(!mViaPoint.resourceDialog()->isVisible());
    }));

    // The Panels commands are added by MainWindow once the docks exist: the menu
    // structure is in QML, but the text of a panel row is the dock's own title and
    // the toggle is the window's. They are added before HeaderBar loads.

    // ---- Preferences --------------------------------------------------------
    addCommand(QStringLiteral("settings"), [this]() {
        auto* generalSettingsDialog = new GeneralSettingDialog(mGUIResources, mViaPoint, mMainWindow);
        QScopedPointer<GeneralSettingDialog> dialog(generalSettingsDialog);
        if (dialog->exec() == QDialog::DialogCode::Accepted) {
            if (generalSettingsDialog->timeFormatHasChanged())
                onTimeFormatChanged();
            if (generalSettingsDialog->themeHasChanged())
                mGUIResources.setTheme(generalSettingsDialog->theme());
            if (generalSettingsDialog->accentHasChanged())
                mGUIResources.setAccent(generalSettingsDialog->accent());
            // Autosave enable/delay are applied live (start/stop/re-arm the timer)
            // rather than waiting for the next app launch.
            mViaPoint.onGeneralSettingsChanged();
        }
    });
    addCommand(QStringLiteral("keybindings"), [this]() {
        XC_PTR_ASSERT(mViaPoint.keyCommandMap());
        QScopedPointer<KeyBindingDialog> dialog(
            new KeyBindingDialog(mCatalogue, *mViaPoint.keyCommandMap(), mMainWindow)
        );
        dialog->exec();
        // The form edits the CATALOGUE (step A4): an accepted capture is in the registry
        // before the dialog closes, which is what makes it fire without a restart, and
        // Ok mirrors the edited rows back into the key table before it persists them.
        // Publishing the table anyway is the belt to that brace and costs one call: it
        // re-derives the table's own rows (a no-op after Ok, the authoritative reset of
        // them after a Cancel) and leaves the menu-only commands' overrides alone.
        if (mViaPoint.keyCommandDelivery())
            mViaPoint.keyCommandDelivery()->syncBindings();
    });

    // ---- Help ---------------------------------------------------------------
    addCommand(QStringLiteral("about"), []() {
        QMessageBox msgBox;
        msgBox.setWindowIcon(QIcon(QStringLiteral("../src/AnimeEffects.ico")));
        auto versionString = QString::number(AE_MAJOR_VERSION) + QStringLiteral(".") + QString::number(AE_MINOR_VERSION) + QStringLiteral(".")
                             + QString::number(AE_MICRO_VERSION);
        auto platform = QSysInfo::productType();
        platform[0] = platform[0].toUpper();
        QString msgStr = tr("### AnimeEffects for ") + platform + tr(" version ") + versionString + QStringLiteral("<br />")
                         + tr("An easy to use 2D animation software maintained by the "
                              "[AnimeEffectsDevs](https://github.com/AnimeEffectsDevs)."
                              "<br />Licensed under the GPL v3.0 and powered by various open source libraries.");
        msgStr.append(tr("<br /><br />Video/audio encoding uses the FFmpeg libraries "
                         "(https://ffmpeg.org), which are licensed under the GNU Lesser GPL "
                         "v2.1+ (or GPL, depending on the build). Their corresponding source "
                         "is available as required by that license."));
        msgStr.append(tr("<br /><br />Contributors:<br />"
                         "[Hidefuku](https://github.com/hidefuku), "
                         "[Yukusai](https://github.com/p-yukusai), "
                         "[Gambot](https://github.com/GbotHQ), "
                         "[Arrangemonk](https://github.com/Arrangemonk), "
                         "[OneByStudio](https://onebystudio.com), "
                         "[Larpon](https://github.com/larpon), "
                         "[Herace](https://github.com/herace), "
                         "[Aodaruma](https://github.com/Aodaruma), "
                         "[Azagaya](https://github.com/azagaya), "
                         "[FoxyHawk](https://github.com/FoxyHawk), "
                         "[Nanashia](https://github.com/Nanashia), "
                         "[Henrich](https://github.com/henrich), "
                         "[mcddx330](https://github.com/mcddx330), "
                         "[Freddii](https://github.com/freddii), "
                         "[Aki017](https://github.com/aki017), "
                         "[PicoHz](https://github.com/picoHz), "
                         "[Peter9811](https://github.com/peter9811), "
                         "[GES233](https://github.com/GES233), "
                         "[h-banii](https://github.com/h-banii), "
                         "[henrich](https://github.com/henrich), "
                         "[Nanashia](https://github.com/Nanashia).\n"
                         "If we forgot to include you please let us know or open a PR!"));
        msgBox.setTextFormat(Qt::TextFormat::MarkdownText);
        msgBox.setText(msgStr);
        QFont font = msgBox.font();
        font.setPointSize(10);
        msgBox.setFont(font);
        msgBox.setWindowTitle(tr("About us"));
        msgBox.setStandardButtons(QMessageBox::Ok);
        msgBox.setDefaultButton(QMessageBox::Ok);
        msgBox.exec();
    });
    addCommand(QStringLiteral("check-updates"), [this]() {
        const QString url(QStringLiteral("https://api.github.com/repos/AnimeEffectsDevs/AnimeEffects/tags"));
        util::NetworkUtil::checkForUpdate(url, mMainWindow);
    });
    addCommand(QStringLiteral("telemetry"), [this]() {
        QString system_info = QStringLiteral("Unknown");
        #ifdef Q_OS_WIN
        MEMORYSTATUSEX memory_status;
        ZeroMemory(&memory_status, sizeof(MEMORYSTATUSEX));
        memory_status.dwLength = sizeof(MEMORYSTATUSEX);
        if (GlobalMemoryStatusEx(&memory_status)) {
            system_info = QString(" RAM: %1 MB").arg(memory_status.ullTotalPhys / (1024 * 1024));
        } else {
            system_info = " RAM: Unknown";
        }
        #elif defined(Q_OS_MACOS)
        QProcess p;
        p.start("system_profiler", QStringList() << "SPHardwareDataType" << "| grep" << " Memory:");
        p.waitForFinished();
        system_info = p.readAllStandardOutput();
        p.close();
        #elif defined(Q_OS_LINUX)
        QProcess p;
        p.start(QStringLiteral("awk"), QStringList() << QStringLiteral("/MemTotal/ { print $2 }") << QStringLiteral("/proc/meminfo"));
        p.waitForFinished();
        QString memory = QString::fromUtf8(p.readAllStandardOutput());
        system_info = (QStringLiteral("; RAM: %1 MB").arg(memory.toLong() / 1024));
        p.close();
        #endif
        std::string cpuVendor;
        QMessageBox msgBox;
        msgBox.setWindowIcon(QIcon(QStringLiteral("../src/AnimeEffects.ico")));
        auto versionString = QString::number(AE_MAJOR_VERSION) + QStringLiteral(".") + QString::number(AE_MINOR_VERSION) + QStringLiteral(".")
                             + QString::number(AE_MICRO_VERSION);
        auto formatVersionString = QString::number(AE_PROJECT_FORMAT_MAJOR_VERSION) + QStringLiteral(".")
                                   + QString::number(AE_PROJECT_FORMAT_MINOR_VERSION);
        auto platform = QSysInfo::productType();
        auto qtVersion = QString::number(QT_VERSION_MAJOR) + QStringLiteral(".") + QString::number(QT_VERSION_MINOR) + QStringLiteral(".")
                         + QString::number(QT_VERSION_PATCH);
        platform[0] = platform[0].toUpper();
        QString detail;
        detail += tr("Version: ") + versionString + QStringLiteral("\n");
        detail += tr("Format version: ") + formatVersionString + QStringLiteral("\n");
        detail += tr("Platform: ") + platform + QStringLiteral(" ") + QSysInfo::productVersion() + QStringLiteral("\n");
        detail += tr("Build ABI: ") + QSysInfo::buildAbi() + QStringLiteral("\n");
        #ifdef Q_OS_MACOS
        cpuVendor = "Apple";
        #endif

        #ifdef Q_PROCESSOR_X86_64
        char s[VENDOR_ID_LEN];
        cpuid_vendor_id(s);
        cpuVendor = s;

        #else
        cpuVendor = "Unknown";
        #endif

        QString vendor = QStringLiteral("Unknown");
        if (cpuVendor == "GenuineIntel") {
            vendor = QStringLiteral("Intel");
        } else if (cpuVendor == "AuthenticAMD") {
            vendor = QStringLiteral("AMD");
        } else if (cpuVendor == "Unknown" || cpuVendor == "Apple") {
            vendor = QStringLiteral("Apple");
        }
        // ---------------------- //
        detail += tr("CPU vendor: ") + vendor + QStringLiteral("\n");
        detail += tr("CPU architecture: ") + QSysInfo::currentCpuArchitecture() + QStringLiteral("\n");
        detail += tr("CPU threads: ") + QString::number(QThread::idealThreadCount()) + QStringLiteral("\n");
        #ifdef Q_OS_APPLE
        QRegularExpression regexp = QRegularExpression("(?<=Memory:)(.*?)(?=\r?\n)");
        QString ram = regexp.match(system_info).captured(0);
        detail += tr("System RAM:") + ram + "\n"; //RAM
        #else
        detail += tr("System ") + system_info + QStringLiteral("\n"); //RAM
        #endif
        detail += tr("Current GPU: ") + QString::fromUtf8(mViaPoint.glDeviceInfo().renderer.c_str()) + QStringLiteral("\n");
        QString vramString;
        int vram = mViaPoint.getVRAM();
        if (vram == -1) {
            vramString = QStringLiteral("Unknown VRAM");
        }
        #ifdef Q_OS_APPLE
        if (vram == -2) {
            QRegularExpression captureNumber = QRegularExpression("\\d+");
            vramString = "Roughly "
                         + QString::number(captureNumber.match(ram).captured(0).toInt() * 75 / 100) + ".5 GB";
        }
        #endif
        else {
            int digits = 1 + std::log10(vram);
            QString format = QStringLiteral("MB");
            if (digits >= 4) {
                format = QStringLiteral("GB");
            }
            #ifdef Q_OS_APPLE
            format = "GB";
            #endif
            int threes = digits / 3;
            bool numNotOdd = digits % 2;
            for (; threes > 0; --threes) {
                int padding = numNotOdd ? 0 : 1;
                if (digits > 3 && threes * 3 + 1 == digits && padding == 1) {
                    vramString = QString::number(vram).insert(digits - (digits - 1), QLatin1Char(','));
                } else {
                    vramString = QString::number(vram).insert(threes * 3 + padding, QLatin1Char(','));
                }
            }
            vramString.append(format);
        }
        detail += tr("GPU Vendor: ") + QString::fromUtf8(mViaPoint.glDeviceInfo().vender.c_str()) + QStringLiteral("\n");
        detail += tr("Max VRAM: ") + vramString + QStringLiteral("\n");
        detail += tr("OpenGL version: ") + QString::fromUtf8(mViaPoint.glDeviceInfo().version.c_str()) + QStringLiteral("\n");
        detail += tr("Qt Version: ") + qtVersion + QStringLiteral("\n");
        detail += tr("System locale: ") + QLocale::system().name() + QStringLiteral("\n");

        // Unicode Check
        auto nonAscii = QRegularExpression(QStringLiteral("[^\\x00-\\x7F]+"));
        QString hasUnicode = QApplication::applicationFilePath().contains(nonAscii) ? QStringLiteral("True") : QStringLiteral("False");
        detail += tr("Location Has Unicode: ") + hasUnicode + QStringLiteral("\n");
        // Write Check: the app's writable storage is the cache (and QSettings);
        // probe the cache dir rather than the old co-located data dir.
        QDir().mkpath(QStandardPaths::writableLocation(QStandardPaths::CacheLocation));
        QFile file(QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/.writeTest"));
        bool isWritable = true;
        if (!file.open(QIODevice::WriteOnly)) {
            isWritable = false;
        } else {
            file.close();
        }
        const QString isFolderWritable = isWritable ? QStringLiteral("True") : QStringLiteral("False");
        detail += tr("Location Is Writable: ") + isFolderWritable + QStringLiteral("\n");
        // THE MEDIA BACKEND, AS LINKED. There is no ffmpeg process to check for:
        // media/ links libav* directly, so what a bug report needs is the build of
        // those libraries, not the reachability of a binary nothing invokes.
        detail += tr("libav licence: ") + media::ffmpeg::license() + QStringLiteral("\n");
        detail += tr("libav configuration: ") + media::ffmpeg::configuration() + QStringLiteral("\n");
        msgBox.setText(tr("System specs successfully copied to the clipboard"));
        QClipboard* clipboard = QGuiApplication::clipboard();
        clipboard->setText(detail);
        msgBox.setDetailedText(detail);
        msgBox.setWindowTitle(tr("System telemetry"));
        msgBox.setStandardButtons(QMessageBox::Ok);
        msgBox.setDefaultButton(QMessageBox::Ok);
        msgBox.exec();
    });

    // ---- Donate -------------------------------------------------------------
    // A top-level BUTTON in the bar (see HeaderBar.qml), not a menu: it has no
    // submenu and one command. The registry makes it the same kind of command as
    // every row; only the scene's placement differs.
    QSettings settings;
    bool donationAllowed = !settings.value("generalsettings/ui/donationAllowed").isValid()
                           || settings.value("generalsettings/ui/donationAllowed").toBool();
    if (donationAllowed) {
        addCommand(QStringLiteral("donate"), []() { QDesktopServices::openUrl(QUrl(QStringLiteral("https://ko-fi.com/yukusai"))); });
    }

    setProject(nullptr);
}

//-------------------------------------------------------------------------------------------------
MenuCommand* MainMenuBar::addCommand(const QString& aId, std::function<void()> aRun) {
    Q_ASSERT_X(!mCommands.contains(aId), "MainMenuBar::addCommand", "duplicate command id");
    commandcore::Registry* registry = mCatalogue.registry();
    commandcore::Dispatcher* dispatcher = mCatalogue.dispatcher();
    // The catalogue declares every row: the key table's (undo/redo/save-project) and
    // gui/MenuCommandTable.h's (everything else). An id neither declares is a typo in
    // this constructor or in a scene's commandId, so it is asserted here rather than
    // shipped as a row with no words.
    const bool declared = registry && dispatcher && registry->contains(aId);
    Q_ASSERT_X(declared, "MainMenuBar::addCommand", "unknown command id");
    if (!declared)
        return nullptr;

    auto* command = new MenuCommand(*registry, *dispatcher, aId, this);
    mCommands.insert(aId, command);
    if (aRun)
        mCatalogue.setMenuRun(aId, std::move(aRun));
    return command;
}

bool MainMenuBar::setCommandRun(const QString& aId, std::function<void()> aRun) {
    Q_ASSERT_X(mCommands.contains(aId), "MainMenuBar::setCommandRun", "unknown command id");
    if (!mCommands.contains(aId))
        return false;
    mCatalogue.setMenuRun(aId, std::move(aRun));
    return true;
}

QObject* MainMenuBar::command(const QString& aId) const {
    auto it = mCommands.constFind(aId);
    Q_ASSERT_X(it != mCommands.constEnd(), "MainMenuBar::command", "unknown command id");
    return it == mCommands.constEnd() ? nullptr : it.value();
}

void MainMenuBar::setExportAgainEnabled(bool aOn) {
    if (mExportAgain) mExportAgain->setEnabled(aOn);
}

void MainMenuBar::setProject(core::Project* aProject) {
    // A null row can only come from addCommand's release-build path for an id the
    // catalogue does not declare (a programming error the debug build asserts); skipping
    // it keeps a menu that lost one row from taking the window down with it.
    for (MenuCommand* action : mProjectActions) {
        if (action)
            action->setEnabled(aProject != nullptr);
    }
}

void MainMenuBar::openRecentPath(const QString& aPath) {
    if (!aPath.isEmpty())
        mMainWindow->onOpenRecentTriggered(aPath);
}

void MainMenuBar::onProjectSettingsTriggered() {
    core::Project* project = mViaPoint.project();
    if (!project)
        return;

    auto curSize = project->attribute().imageSize();
    auto curRange = project->attribute().frameRange();
    auto curLoop = project->attribute().loop();
    auto curFPS = project->attribute().fps();
    auto curHasViewportBackground = project->attribute().hasViewportBackground();
    auto curViewportBackground = project->attribute().viewportBackground();

    // create dialog
    QScopedPointer<ProjectSettingDialog> dialog(new ProjectSettingDialog(mViaPoint, *project, mMainWindow));

    // execute dialog
    dialog->exec();
    if (dialog->result() != QDialog::Accepted)
        return;

    // apply each changed attribute as its own undoable command
    {
        // canvas size
        const QSize newSize = dialog->canvasSize();
        XC_ASSERT(!newSize.isEmpty());
        if (curSize != newSize) {
            cmnd::ScopedMacro macro(project->commandStack(), CmndName::tr("Change the canvas size"));

            core::Project* projectPtr = project;
            auto command = new cmnd::Delegatable(
                [=]() {
                    projectPtr->attribute().setImageSize(newSize);
                    this->onProjectAttributeUpdated();
                    this->onVisualUpdated();
                },
                [=]() {
                    projectPtr->attribute().setImageSize(curSize);
                    this->onProjectAttributeUpdated();
                    this->onVisualUpdated();
                });
            project->commandStack().push(command);
        }

        // frame range
        const util::Range newRange = dialog->frameRange();
        if (curRange != newRange) {
            cmnd::ScopedMacro macro(project->commandStack(), CmndName::tr("Change the frame range"));

            core::Project* projectPtr = project;
            auto command = new cmnd::Delegatable(
                [=]() {
                    projectPtr->attribute().setFrameRange(newRange);
                    this->onProjectAttributeUpdated();
                    this->onVisualUpdated();
                },
                [=]() {
                    projectPtr->attribute().setFrameRange(curRange);
                    this->onProjectAttributeUpdated();
                    this->onVisualUpdated();
                });
            project->commandStack().push(command);
        }

        // loop animation
        const bool newLoop = dialog->loop();
        if (curLoop != newLoop) {
            cmnd::ScopedMacro macro(project->commandStack(), CmndName::tr("Change loop settings"));

            core::Project* projectPtr = project;
            auto command = new cmnd::Delegatable(
                [=]() {
                    projectPtr->attribute().setLoop(newLoop);
                    this->onProjectAttributeUpdated();
                    this->onVisualUpdated();
                },
                [=]() {
                    projectPtr->attribute().setLoop(curLoop);
                    this->onProjectAttributeUpdated();
                    this->onVisualUpdated();
                });
            project->commandStack().push(command);
        }

        // frames per second
        const int newFPS = dialog->fps();
        XC_ASSERT(newFPS > 0);
        if (curFPS != newFPS) {
            cmnd::ScopedMacro macro(project->commandStack(), CmndName::tr("Change the FPS"));

            core::Project* projectPtr = project;
            auto command = new cmnd::Delegatable(
                [=]() {
                    projectPtr->attribute().setFps(newFPS);
                    this->onProjectAttributeUpdated();
                    this->onVisualUpdated();
                },
                [=]() {
                    projectPtr->attribute().setFps(curFPS);
                    this->onProjectAttributeUpdated();
                    this->onVisualUpdated();
                });
            project->commandStack().push(command);
        }

        // viewport background: its own command so one undo takes the colour back,
        // separate from the geometry it sits behind. A no-op when the dialog left the
        // override exactly as it found it (same presence AND, when present, the same
        // colour).
        const bool newHasViewportBackground = !dialog->viewportBackgroundIsThemeDefault();
        const QColor newViewportBackground = dialog->viewportBackground();
        const bool viewportBackgroundChanged = (curHasViewportBackground != newHasViewportBackground)
                                               || (newHasViewportBackground
                                                   && curViewportBackground != newViewportBackground);
        if (viewportBackgroundChanged) {
            cmnd::ScopedMacro macro(project->commandStack(),
                                    CmndName::tr("Change the viewport background"));

            core::Project* projectPtr = project;
            auto command = new cmnd::Delegatable(
                [=]() {
                    if (newHasViewportBackground)
                        projectPtr->attribute().setViewportBackground(newViewportBackground);
                    else
                        projectPtr->attribute().clearViewportBackground();
                    this->onProjectAttributeUpdated();
                    this->onVisualUpdated();
                },
                [=]() {
                    if (curHasViewportBackground)
                        projectPtr->attribute().setViewportBackground(curViewportBackground);
                    else
                        projectPtr->attribute().clearViewportBackground();
                    this->onProjectAttributeUpdated();
                    this->onVisualUpdated();
                });
            project->commandStack().push(command);
        }
    }
}

} // namespace gui
