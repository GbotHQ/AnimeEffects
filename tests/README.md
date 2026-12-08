# Test harnesses in `tests/`

Every binary here is declared with `ae_test_binary(<class> <name> ...)` in
`tests/CMakeLists.txt`; the class is its ctest label, TIMEOUT and platform, and
declaring the binary is what registers it (see AGENTS.md, "Verifying").  This
note is the recipe for the next step: giving a gate **per-case** reporting
instead of one line per binary.

`ae_test_binary` also accepts

    FRAMEWORK Catch2       # Catch2 v3, TEST_CASE/SECTION/CHECK
    FRAMEWORK QtTest       # Qt Test, slots (and data rows)

between the name and the sources.  A framework entry is still **one ctest
entry** for the whole binary.  The registration appends the reporter flags:

| framework | ctest command gets | per-case report |
|---|---|---|
| Catch2 | `-r console -r junit::out=build/test-results/<name>.xml` | `<testcase name="...">` per `TEST_CASE` |
| QtTest | `-o -,txt -o build/test-results/<name>.xml,junitxml` | `<testcase name="slot">` per slot; data rows become `slot(row)` |

`-` is Qt Test's stdout logger, so `ctest --output-on-failure` still shows the
gate's own PASS/FAIL lines.  The JUnit file is written on success too.  The
XML has per-case `time`, which is the number a future per-case budget can use;
ctest's own `--output-junit` only sees the binary entry (R11 stays binary-level).

## Why one ctest entry, not one per case

`catch_discover_tests()` would register each case as its own ctest test and run
the binary once per case.  That is right for a cheap pure function; it is wrong
for this suite, where a case means a GL context, an imported project or a real
encode.  The pilot keeps **one process per binary** (R4) and gets case names and
times from the framework's own JUnit report.  A single case is still runnable:
see "Run one case" below.  For an expensive *setup* with cheap cases, put the
setup in a fixture (Catch2 `TEST_CASE_METHOD`, Qt Test `initTestCase`) rather
than in every case.

## Which framework

| the gate needs | use |
|---|---|
| no application object, or only `QCoreApplication` (Qt Core, a real encoder, files) | **Catch2 v3** |
| `QApplication`/`QGuiApplication` (widgets, QML, an `QOpenGLWidget` context) | **Qt Test** |
| QML behaviour (a `TestCase` in `.qml`) | **Qt Quick Test** |
| a benchmark/soak whose contract is a printed measurement | a `tool`, not a ctest gate (`R10-ok:` if it has a main) |

That is the R10 split: Qt Test for Qt application code, Catch2 for the
QCoreApplication tier.  Do not construct a `QApplication` just to use a
framework; construct the application the gate already needs.

## Convert one file

1. **Read the file's `check` and `main`.**  Keep every assertion and every
   input.  If a check was vacuous, leave it vacuous with a comment naming why:
   deleting it changes the contract silently.

2. **Replace the local reporter.**  The old helpers print PASS/FAIL and count
   failures.  The framework assertion is non-fatal, so a case still reports all
   of its failures in one run.

   Three traps, each measured while converting the bulk:

   * a local `CHECK` macro that RETURNS on failure (the usual hand-rolled
     shape) must keep that early exit: `QTest::qVerify` + `return;` in a void
     slot, or `REQUIRE` in Catch2. Replacing it with a bare `QVERIFY` changes a
     fatal check into a continuing one.
   * a bare `return 1;` left in a body that becomes a Qt Test slot does not
     compile, and "fixing" it to `return;` after only a `printf` makes the
     failure invisible. Every such site becomes `QFAIL`/`QVERIFY2` (message
     included) unless a `check` immediately above already recorded the failure.
   * a helper whose name is also a member function once the body moves into a
     `QObject` subclass resolves to the member: a file-local `children(model,
     section)` became `QObject::children()` and the local `index` could resolve
     to POSIX `index()`. Rename the helper or qualify it, do not cast around it.

   Catch2 (the file needs `#include <catch2/catch_test_macros.hpp>`):

       std::string aeCheckMessage(const char* aText) { return aText; }
       std::string aeCheckMessage(const QString& aText) { return aText.toStdString(); }

       #define check(ok, what)               \
           do {                              \
               INFO(aeCheckMessage(what));    \
               CHECK(static_cast<bool>(ok));  \
           } while (false)

   `static_cast<bool>` matters: Catch2 refuses a chained comparison
   (`a < b && c < d`) inside an assertion with a `static_assert`, and wrapping
   the whole expression in `bool` is the portable form.

   Qt Test (the file needs `#include <QTest>`):

       #define check(ok, what) \
           QTest::qVerify((ok), #ok, (what).toUtf8().constData(), __FILE__, __LINE__)

   `QTest::qVerify` is the non-fatal primitive under `QVERIFY`; using it
   directly keeps the old "continue after a failed check" behaviour.  Do not
   replace a `check` with `QVERIFY` if the original continued.

3. **Make the cases.**  Existing `TEST_SECTION`/section functions become
   `TEST_CASE` declarations; a numbered block becomes a slot or a `TEST_CASE`.
   The case name is what a failure prints, so name the contract, not the
   function (`"size rules"`, not `run_size_rules`).

   Shared setup goes in a fixture, not in every case:

   * Catch2: `TEST_CASE_METHOD(Fixture, "name", "[tag]")`; the fixture is
     constructed per case.  A shared object that must exist once for the
     process (a `QCoreApplication`, a project loaded from a file) belongs in
     the custom main or a static, because Catch2 has no `initTestCase`.
   * Qt Test: `initTestCase()` / `cleanupTestCase()` build and tear down the
     members; slots run in declaration order.  Make the dependency explicit
     when a slot continues the previous one (a sequential scene), or give the
     slot its own setup if the blocks are independent.

   Prefer independent cases.  A sequential scene gate whose blocks mutate one
   model is a valid **one-case** conversion; naming ten dependent steps as ten
   cases would make their order a hidden contract.  Say so in the class
   comment.

4. **Move main-level setup.**  Keep `XCAssert`/`XCError` handlers registered
   before any case can assert (main or `initTestCase`); a fatal handler must
   still abort.  Keep a GL context (and every `gl::DeviceInfo`) alive for the
   whole test class: make the widget a member, create it in `initTestCase`,
   make it current there and destroy it in `cleanupTestCase`.

   * Catch2: link `Catch2::Catch2` (the library **without** main) and write

         int main(int argc, char** argv) {
             QCoreApplication app(argc, argv);
             return Catch::Session().run(argc, argv);
         }

     so the application exists before the first case.  `Catch::Session`
     accepts the reporter flags ctest appends and the single-case argument a
     developer passes.
   * Qt Test: `QTEST_MAIN(TheClass)` when nothing must happen before the
     application is created.  When the gate must parse its own options, set a
     `QSurfaceFormat` before the application, or choose the source file from
     argv, use a custom main:

         int main(int argc, char** argv) {
             QApplication app(argc, argv);
             TheClass test;
             return QTest::qExec(&test, argc, argv);
         }

     A `Q_OBJECT` class in a `.cpp` needs `#include "<file>.moc"` at the end
     (CMake's AUTOMOC generates it).

5. **Declare the target.**  Add `FRAMEWORK Catch2` or `FRAMEWORK QtTest`
   after the ctest name, and link the framework:

       ae_test_binary(headless my_gate FRAMEWORK Catch2 my_gate.cpp)
       target_link_libraries(my_gate PRIVATE Qt6::Core media Catch2::Catch2)

       ae_test_binary(display my_gl_gate FRAMEWORK QtTest my_gl_gate.cpp)
       target_link_libraries(my_gl_gate PRIVATE ... Qt6::Test ...)

   Do not change the class to compensate for the harness: a display gate stays
   `display` (the wrapper asserts its device), a real encode stays `headless`
   or `e2e`.

6. **Verify.**  Run the whole binary through ctest, run one case, read the
   JUnit, and prove the gate can fail before trusting it.

       heavygate --tree build -- ctest --test-dir build -C Debug -R '^my_gate$' --output-on-failure
       ./build/tests/Debug/my_gate "the case name"          # Catch2
       ./build/tests/Debug/my_gate theSlotName              # Qt Test
       ./build/tests/Debug/my_gate parity:ae/sample         # Qt Test data row

   The JUnit is `build/test-results/my_gate.xml`.  Break one assertion, show
   the failure naming the case, then restore it (R8).

## Case names and the report

* Catch2: `TEST_CASE("size rules", "[media_export_target]")` reports
  `classname="media_export_target.<tag or fixture>"`, `name="size rules"`.
  Several `TEST_CASE_METHOD`s share the fixture name in `classname`.
* Qt Test: the **slot name** is the case (`stillHold`); a data row is
  `parity(ae/sample)`.  `initTestCase`/`cleanupTestCase` appear as their own
  entries; they are setup/teardown, not contracts.
* A failure line names the case in the framework's output
  (`FAIL!  : TestGifQuality::stillHold() ...` or a Catch2 failing `TEST_CASE`),
  and the same name is in the JUnit file.
* **Catch2's console reporter prints no PASS line for a passing case.** It
  names a failing `TEST_CASE` in a banner and prints the failing assertion, then
  the totals (`All tests passed (N assertions in M test cases)`); Qt Test prints
  `PASS   : Class::slot()` for every slot and `Totals: N passed, 0 failed`. So
  a Catch2 gate's per-case evidence is its JUnit file, not its stdout. `-s`
  prints assertions, not cases, so it is not the substitute.

## `main`-level setup and `XCAssert`

The old harnesses install two global handlers.  They are still required:
`gXCAssertHandler` is what turns an `XC_ASSERT` in product/library code into a
fatal error rather than a silent no-op, and `gXCErrorHandler` must abort on a
fatal GL/format error.  Keep their definitions and the process-wide
`gl::Global`/`gl::DeviceInfo::setInstance` lifetime exactly as the old main had
them; the framework does not provide them.  For Qt Test put the handlers and
the widget in `initTestCase`; for Catch2 put them in the custom main before
`Catch::Session().run`.

## Migrated in this pilot

| gate | framework | cases |
|---|---|---|
| `media_export_target` | Catch2 | 17 `TEST_CASE`s |
| `verify_mipmap` | Qt Test | 18 slots (20 JUnit entries with setup/teardown) |
| `psd_parity` | Qt Test | 19 corpus-file data rows |
| `media_exporter_e2e` | Qt Test | 18 scenario slots |
| `asset_remove_layers` | Qt Test | 8 slots |
| `gif_quality` | Qt Test | 7 slots |
| `media_video_encoder` | Qt Test | 18 slots |
| `video_encoder_controls` | Catch2 | 5 `TEST_CASE`s |

The rules checker recognizes both spellings (`QTest::qExec`, `Catch::Session`)
as a framework main, so converting a gate lowers R10 by one; a `// harness:`
line in the first 40 lines states the rung and the reason (R2).

## What not to convert yet

* A gate whose whole body is one sequential scene with state carried between
  its blocks (`tools_panel`, `tooltip_contract`, `hover_parity`) needs the
  scenario split into independent fixtures first.  Wrapping it in one case is
  a framework migration, not per-case reporting.
* A tool that needs an argument or writes artefacts is declared `tool` and is
  never a ctest entry (R6); leave it.
* A gate with fixed sleeps (R3) must lose the sleeps before it is converted;
  otherwise the framework will make the flakiness look official.

## Notes from the bulk conversion (2026-12-08)

Measured while converting 17 more gates in one `ae-harness-4` slice; each one is a
rule that cost a build or a run.

* **Catch2's console reporter prints nothing for a PASSING case.** `FRAMEWORK
  Catch2` appends `-r console`, so the ctest log shows only the failure (or the
  final `All tests passed (N assertions in M test cases)`). `Totals: N passed, 0
  failed` is Qt Test's line. The per-case record for Catch2 is its JUnit file;
  pass `-s` to the binary by hand when you want the PASS lines on a terminal.
* **A `check` that RETURNED on failure maps to `QVERIFY`, not to a bare
  `qVerify`.** The non-fatal form is right for a helper that used to continue
  and wrong for one that used to stop (a later step then reads state the first
  failure left unbuilt). Inside a helper that must keep its `int` return, write
  `if (!QTest::qVerify(...)) return 1;` and wrap it with a `RUN_TEST`-style slot
  (`asset_remove_layers.cpp` is the shape).
* **A loop over states is a data row, not a loop in one slot.** The JUnit then
  names the state (`state(light)`, `parity(ae/sample)`), which is the difference
  between "the ruler gate failed" and "the light ruler's number ink differs".
  `frame_ruler_canvas.cpp` and `time_body_canvas.cpp` are the two examples.
* **A custom `main` also receives the framework's own flags.** The registration
  appends `-o -,txt -o <file>,junitxml` (Qt Test) or `-r console -r junit...`
  (Catch2), so do not read `argv[1]` as a path unconditionally: skip an argument
  that starts with `-` (`dock_host_scene.cpp`, `dock_host_widget.cpp` keep their
  optional output directory that way).
* **A gate that only needs `QCoreApplication` still uses Catch2** (the tier
  table above), which means its `tests/CMakeLists.txt` entry needs BOTH
  `FRAMEWORK Catch2` and `Catch2::Catch2` on the link line. A Qt Test gate is a
  single-file change, because `ae_test_binary()` already links `Qt6::Test` for
  every gate.
* **`static_cast<bool>` is not decoration.** Catch2 refuses a chained comparison
  inside `CHECK` with a `static_assert`; the `check` wrapper above casts, and a
  converted file that calls `CHECK(a < b && c < d)` directly will not compile.
