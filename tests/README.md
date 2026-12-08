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

## Traps measured by the bulk conversion

These cost a failed build or a wrong report during the 122-gate conversion; they
are not style advice.

* **Catch2's custom main needs two headers.** `catch_session.hpp` declares
  `Catch::Session`; `catch_test_macros.hpp` declares `TEST_CASE`/`CHECK`. The
  recipe used to name only the second, and a main copied from it fails with
  "no member named 'Session' in namespace 'Catch'".
* **Catch2's console reporter does NOT print a PASS line per successful case.**
  It prints the `FAILED:` block of a failing case and a summary
  (`All tests passed (N assertions in M test cases)`); successful case names are
  in the JUnit file, not on stdout. Qt Test is the framework that prints
  `PASS : Class::slot()` and `Totals: N passed, 0 failed`. Verify a Catch2
  conversion through the JUnit (`<testcase name=... time=...>`), not by looking
  for PASS lines.
* **The old `check` messages are mixed.** Most gates pass a `const char*`;
  some pass a `QString`. `.toUtf8()` on a `const char*` does not compile, so a
  Qt Test file needs both forms, marked `[[maybe_unused]]` (one of the two is
  always unused in a given file, and the warning policy is on):

      [[maybe_unused]] QByteArray aeCheckText(const char* aText) { return QByteArray(aText); }
      [[maybe_unused]] QByteArray aeCheckText(const QString& aText) { return aText.toUtf8(); }
      #define check(ok, what) \
          QTest::qVerify((ok), #ok, aeCheckText(what).constData(), __FILE__, __LINE__)

* **A gate that took positional arguments must filter Qt Test's loggers first.**
  ctest appends `-o -,txt -o <build>/test-results/<name>.xml,junitxml`, so the
  old `argv[1]` is `-o`, not the gate's output directory. Measured:
  `dock_host_scene` wrote its screenshots into a directory named `-o`. The
  custom main skips `-o` and its value and keeps the remaining positional
  argument under its old meaning.
* **Keep a fatal check fatal.** When the old `check` printed and then
  `return`ed (or `XC_ASSERT`ed), the conversion must use Catch2 `REQUIRE` /
  Qt Test `QVERIFY`; `CHECK`/`QTest::qVerify` continue and turn a guard
  (`if (ptr)` checked before a dereference) into a cascade. Use the non-fatal
  form only for checks that incremented a counter and kept going.
* **A test class in a `.cpp` goes after the file's anonymous namespace, not
  inside it.** MOC and `QTEST_MAIN` are happiest with a class at namespace
  scope; the bulk conversions close the helper namespace (the old file already
  closed it before `main`) and then define the class.
* **A sequential scene stays one case, and the class comment says so.** Several
  gates (the dock scenes, the object tree panel, the SRT gizmo) drive one
  window/model through a numbered list of states. Splitting them into cases
  would make the order an undocumented contract; one case named after the scene
  is the honest conversion, and the framework still gives it a JUnit entry.
