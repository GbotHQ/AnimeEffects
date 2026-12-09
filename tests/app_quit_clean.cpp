// THE APPLICATION QUITS CLEANLY: a spawned app, closed through the window-manager
// route, exits 0 and finishes its own teardown.
//
// The defect this gate exists for (MEASURED 2026-12-09, every quit of the Debug app):
// exit 139, one core per run, on a stack that ends in the DESTRUCTION ORDER of
// gui::MainWindow's members versus its QWidget children:
//
//   #3 util::Signaler<void()>::disconnect(SlotId)      src/util/Signaler.h:45
//   #4 gui::ToolWidget::~ToolWidget()                  src/gui/ToolWidget.cpp:332
//   #6 QObjectPrivate::deleteChildren()
//   #8 gui::DockHost::~DockHost()
//  #12 gui::MainWindow::~MainWindow()
//  #16 entryPoint                                     src/gui/Main.cpp:275
//
// gui::ToolWidget holds `ViaPoint& mViaPoint`, a REFERENCE to a member of MainWindow.
// Members are destroyed before the QWidget base class sweeps its children, so the
// panel's `mViaPoint.onAutoKeyChanged.disconnect(...)` read a freed std::list. A
// reference member surviving into QObject destruction is the defect; ToolWidget is
// only the one that happened to dereference it. The fix is the order
// (MainWindow::~MainWindow tears the dock host down in its body), not a guard.
//
// WHAT IS MEASURED. Not a widget and not a signal handler: the shipped binary, started
// on the display tests/support/headless-x.sh provides (so it renders on the ASSERTED
// device - the app reports its own renderer through AE_GL_DEVICE_LOG, which the wrapper
// reads), then closed the way a window manager closes a window: a WM_DELETE_WINDOW
// ClientMessage on the window's own WM_PROTOCOLS. The assertions:
//
//   [1] the application PRESENTS a window (a run that failed to start must not pass);
//   [2] the window advertises WM_DELETE_WINDOW, so [3] is a close and not a guess;
//   [3] it exits on its own (no kill), normally, with status 0 - a SIGSEGV arrives as
//       QProcess::CrashExit, which is the 139 this gate was born from;
//   [4] its own log reached "core application end", i.e. the teardown Main.cpp runs
//       AFTER `mainWindow.reset()` completed - the pre-fix log stopped at
//       "clearing main window", which is the destructor that crashed.
//
// WHY NOT openbox + alt+F4 (the probe's route). MEASURED 2026-12-09 on the display the
// suite gives this class: openbox does not become the window manager there (no
// _NET_SUPPORTING_WM_CHECK on the root for 80 s, twice, on a freshly allocated display
// with no stray WM), because sway's Xwayland integration already owns the X11 root.
// The WM_DELETE_WINDOW ClientMessage is exactly the message Xwayland's own window
// manager sends when the compositor closes an X11 client, which is the user's action on
// this machine; the app-side path (Qt's xcb plugin -> QCloseEvent -> exec() returns) is
// identical either way.
//
// harness: Qt Test (QTEST_GUILESS_MAIN: the gate spawns the app and speaks X11 through
// Xlib; it creates no window of its own). Class e2e: it needs the display, and the
// application binary is a build dependency of it.
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>
#include <cstdio>
#include <functional>

#include <X11/Xlib.h>
#include <X11/Xutil.h>

namespace {

// The binary under test (tests/CMakeLists.txt points this at the app target).
#ifndef AE_APP_BINARY
#error "app_quit_clean needs AE_APP_BINARY (tests/CMakeLists.txt points it at the app)"
#endif

// Deadlines are FAILURES, not sleeps: each wait below polls a predicate and gives up
// with the state it saw. The start is allowed 40 s because a cold Debug app on a loaded
// machine takes ~5 s to import its sample project (measured: the main window is viewable
// after 0.9-2.8 s); the close loop's worst case is 20 s, many times the measured
// teardown.
constexpr int kStartTimeoutMs = 40000;
// The close is REPEATED, and the repeats are the point rather than a sleep. The
// application imports its sample document for a few seconds AFTER its window is
// viewable, and a close request that lands during that import is consumed before the
// main window is up (MEASURED 2026-12-09: one close at ~1 s after the window appears
// left the app running with no dialog and no log line). Each attempt is the same
// protocol message, and the wait between them ends the moment the process exits.
constexpr int kCloseAttempts = 8;
constexpr int kCloseAttemptMs = 2500;

// The application's main window, by WM_CLASS. Its two other X windows (a 1x1 helper and
// the selection owner) carry no class at all, and the 1x1 one is not viewable, so the
// pair (class, viewable, larger than a splash) names exactly one window. MEASURED on
// this display: `xdotool search --name "^AnimeEffects$"` matches the HELPERS instead
// (the main window's WM_NAME is not what xdotool's ICCCM read looks for), which is why
// this gate asks X11 directly rather than shelling out to xdotool.
Window findMainWindow(Display* aDisplay) {
    const Window root = DefaultRootWindow(aDisplay);
    Window rootReturn = 0;
    Window parentReturn = 0;
    Window* children = nullptr;
    unsigned count = 0;
    if (!XQueryTree(aDisplay, root, &rootReturn, &parentReturn, &children, &count)) {
        return 0;
    }
    Window found = 0;
    for (unsigned i = 0; i < count && !found; ++i) {
        XWindowAttributes attributes{};
        if (!XGetWindowAttributes(aDisplay, children[i], &attributes)) {
            continue;
        }
        if (attributes.map_state != IsViewable || attributes.width < 200 || attributes.height < 200) {
            continue;
        }
        XClassHint hint{};
        if (!XGetClassHint(aDisplay, children[i], &hint)) {
            continue;
        }
        const QByteArray name = hint.res_name ? QByteArray(hint.res_name) : QByteArray();
        const QByteArray cls = hint.res_class ? QByteArray(hint.res_class) : QByteArray();
        if (hint.res_name) {
            XFree(hint.res_name);
        }
        if (hint.res_class) {
            XFree(hint.res_class);
        }
        if (name == "AnimeEffects" && cls == "AnimeEffects") {
            found = children[i];
        }
    }
    if (children) {
        XFree(children);
    }
    return found;
}

// Does the window speak the close protocol? A close request to a window that does not
// advertise WM_DELETE_WINDOW is not a close (ICCCM: the WM would have to kill it).
bool supportsDeleteWindow(Display* aDisplay, Window aWindow) {
    const Atom deleteWindow = XInternAtom(aDisplay, "WM_DELETE_WINDOW", False);
    Atom* protocols = nullptr;
    int count = 0;
    bool found = false;
    if (XGetWMProtocols(aDisplay, aWindow, &protocols, &count) && protocols) {
        for (int i = 0; i < count && !found; ++i) {
            found = protocols[i] == deleteWindow;
        }
        XFree(protocols);
    }
    return found;
}

// THE WINDOW MANAGER'S CLOSE, as one ClientMessage on WM_PROTOCOLS.
bool sendDeleteWindow(Display* aDisplay, Window aWindow) {
    XEvent event{};
    event.xclient.type = ClientMessage;
    event.xclient.window = aWindow;
    event.xclient.message_type = XInternAtom(aDisplay, "WM_PROTOCOLS", False);
    event.xclient.format = 32;
    event.xclient.data.l[0] = long(XInternAtom(aDisplay, "WM_DELETE_WINDOW", False));
    event.xclient.data.l[1] = CurrentTime;
    const Status sent = XSendEvent(aDisplay, aWindow, False, NoEventMask, &event);
    XFlush(aDisplay);
    return sent != 0;
}

// Poll a predicate with a deadline. Every wait in this gate goes through here, so a
// timeout names what it was waiting for and the run fails instead of sleeping through.
bool waitUntil(const std::function<bool()>& aPredicate, int aTimeoutMs, int* aWaitedMs = nullptr) {
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < aTimeoutMs) {
        if (aPredicate()) {
            if (aWaitedMs) {
                *aWaitedMs = int(timer.elapsed());
            }
            return true;
        }
        QTest::qWait(20);
    }
    if (aWaitedMs) {
        *aWaitedMs = int(timer.elapsed());
    }
    return aPredicate();
}

} // namespace

class TestAppQuitClean: public QObject {
    Q_OBJECT

private:
    Display* mDisplay = nullptr;
    // The child's own HOME and XDG roots. The harness already gives the gate a private
    // session, but the app reads its crash-recovery copies from the cache and would open
    // a modal "Recover unsaved project?" in front of the close being measured; a fresh
    // directory makes that impossible rather than unlikely.
    QTemporaryDir mSandbox;
    QByteArray mLog;

    void drain(QProcess& aApp) {
        const QByteArray chunk = aApp.readAll();
        if (chunk.isEmpty()) {
            return;
        }
        // Forwarded as it arrives: the wrapper reads this gate's output for the
        // renderer line the app prints, and a failing run must show the app's log.
        std::fwrite(chunk.constData(), 1, size_t(chunk.size()), stdout);
        std::fflush(stdout);
        mLog += chunk;
    }

private slots:
    void initTestCase() {
        QVERIFY2(qgetenv("DISPLAY") != QByteArray(),
                 "no DISPLAY: this gate must run on the display the suite provides "
                 "(tests/support/headless-x.sh), never on a bare or inherited one");
        mDisplay = XOpenDisplay(nullptr);
        QVERIFY2(mDisplay != nullptr, "the X server named by DISPLAY does not answer");
        QVERIFY2(mSandbox.isValid(), "a temporary HOME for the application is created");
    }

    void cleanupTestCase() {
        if (mDisplay) {
            XCloseDisplay(mDisplay);
            mDisplay = nullptr;
        }
    }

    // ONE case: the gate is one application launch and one close. A second case would
    // have to start a second app, and the rung's cost is the app start.
    void closesThroughTheWindowManager() {
        const QString home = mSandbox.filePath(QStringLiteral("home"));
        const QString config = mSandbox.filePath(QStringLiteral("config"));
        const QString data = mSandbox.filePath(QStringLiteral("data"));
        const QString cache = mSandbox.filePath(QStringLiteral("cache"));
        for (const QString& path : {home, config, data, cache}) {
            QVERIFY2(QDir().mkpath(path), qPrintable(QStringLiteral("could not create %1").arg(path)));
        }

        QProcess app;
        app.setProcessChannelMode(QProcess::MergedChannels);
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("HOME"), home);
        env.insert(QStringLiteral("XDG_CONFIG_HOME"), config);
        env.insert(QStringLiteral("XDG_DATA_HOME"), data);
        env.insert(QStringLiteral("XDG_CACHE_HOME"), cache);
        // Qt writes qDebug to the journal when stderr is a pipe; the log is the gate's
        // second statement ("core application end" is printed after the teardown).
        env.insert(QStringLiteral("QT_FORCE_STDERR_LOGGING"), QStringLiteral("1"));
        app.setProcessEnvironment(env);
        QObject::connect(&app, &QProcess::readyRead, this, [this, &app]() { drain(app); });

        // THE PLAIN APPLICATION START: no project on the command line. A project
        // argument raises the "has been modified. Save changes?" prompt on close
        // (MEASURED: a titleless dialog window appears and the close is answered by a
        // BUTTON, not by the window manager), which would make this gate measure the
        // prompt as well as the teardown. Without one the debug build still opens its
        // sample document, so the window, the dock and every panel are the real thing.
        app.start(QStringLiteral(AE_APP_BINARY), {});
        QVERIFY2(app.waitForStarted(10000), "the application binary started");

        // ---- [1] the application PRESENTS its window ----
        Window main = 0;
        int waited = 0;
        const bool presented = waitUntil(
            [this, &main]() {
                main = findMainWindow(mDisplay);
                return main != 0;
            },
            kStartTimeoutMs, &waited
        );
        if (!presented) {
            const bool died = app.state() == QProcess::NotRunning;
            app.kill();
            app.waitForFinished(2000);
            drain(app);
            std::printf("app log at the point of failure:\n%s\n", mLog.constData());
            QVERIFY2(presented, qPrintable(QStringLiteral(
                "the application presented a main window within %1 ms (it %2)")
                .arg(kStartTimeoutMs)
                .arg(died ? QStringLiteral("had already exited")
                          : QStringLiteral("is still running"))));
        }
        std::printf("MEASURED main window 0x%lx after %d ms\n", (unsigned long)main, waited);

        // ---- [2] the window takes a close request ----
        const bool closeable = supportsDeleteWindow(mDisplay, main);
        QVERIFY2(closeable, "the main window advertises WM_DELETE_WINDOW");

        // ---- [3] the window manager's close ----
        // A real window manager sends this once, to a window it considers ready; this
        // gate repeats it until the process leaves (see kCloseAttempts). Every attempt
        // is one WM_DELETE_WINDOW on the same WM_PROTOCOLS route.
        bool finished = false;
        int attempts = 0;
        for (; attempts < kCloseAttempts && !finished; ++attempts) {
            const bool sent = sendDeleteWindow(mDisplay, main);
            QVERIFY2(sent, "the WM_DELETE_WINDOW ClientMessage reached the window");
            finished = app.waitForFinished(kCloseAttemptMs);
        }
        std::printf("MEASURED close attempts: %d\n", attempts);
        drain(app);
        if (!finished) {
            app.kill();
            app.waitForFinished(2000);
            drain(app);
            std::printf("app log at the point of failure:\n%s\n", mLog.constData());
            QFAIL(qPrintable(QStringLiteral("the application did not exit within %1 x %2 ms of "
                                            "the close request")
                                 .arg(kCloseAttempts)
                                 .arg(kCloseAttemptMs)));
        }

        // A crash arrives here as CrashExit (the process died from a signal), which is
        // the 139 (`128 + SIGSEGV`) the report measured from a shell.
        std::printf(
            "MEASURED exit: status=%d code=%d\n",
            int(app.exitStatus()), app.exitCode()
        );
        QVERIFY2(app.exitStatus() == QProcess::NormalExit,
                 "the application exited normally (no signal, no SIGSEGV)");
        QVERIFY2(app.exitCode() == 0, "the application's exit code is 0");

        // ---- [4] the teardown RAN TO THE END ----
        // Main.cpp prints this after `mainWindow.reset()` returned; the pre-fix log
        // stopped at "clearing main window", the destructor that crashed.
        QVERIFY2(mLog.contains("clearing main window"),
                 "the application reached its teardown (\"clearing main window\")");
        QVERIFY2(mLog.contains("core application end"),
                 "the application finished its teardown (\"core application end\")");
        QVERIFY2(!mLog.contains("Segmentation fault"), "the application's log reports no crash");
    }
};

QTEST_GUILESS_MAIN(TestAppQuitClean)

#include "app_quit_clean.moc"
