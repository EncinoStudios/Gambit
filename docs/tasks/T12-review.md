# T12 review

Verdict: **APPROVE-WITH-FIXES**. The brief is covered without stubs, tests run in the simulation that players get, and the
output suits CI. But tests could pass that should fail, and the editor stubs did not type the two values that scripts use
most, `t` and `world`. Both are fixed, with the orchestrator's decision that a test which loses data fails (D-097 to D-099).

Evidence: some 70 hostile or wrong Lua tests in scratch projects, run before and after the fixes; the findings became the new
test cases in `LuaTestRunnerTests`, `TestInputTests`, `ScriptProjectTests`, `ApiDocGeneratorTests`, `ApiCompletenessTests`,
`LuaTestReportTests` and `CliEndToEndTests`. They were not built against the code before the review.

## Fixed

| Area | Problem | Fix |
|---|---|---|
| False passes | A test ran on a scene or prefab whose unknown components and fields had been dropped, and passed. | It fails with the load messages. `sim.run` warns about the same (D-097). |
| False passes | `pcall(t.Tick, t)` in a system or coroutine did nothing, silently. | An error that cannot be caught. |
| False passes | Errors and expectations in `OnDestroy` were lost below `pcall`. | Systems are destroyed while the test still collects. |
| False passes | `t:ExpectEq(f())` passed when `f` returns nothing; `ExpectError(fn, "Test")` matched the file name in front of the message. | Two values are required; the location is not matched. |
| False passes | A test that checks nothing looked like any other. | It passes and is counted: "without an expectation". |
| Isolation | Systems declared in one file of `Tests/` ran in the tests of all files. | They run in the tests of their own file (D-098). |
| Assets | A cached scene or prefab kept what it was read with: components that only tests declare were missing in a later run, and `LoadScene` returned a scene as it was before it was saved. | Read again when component types changed; saving drops the cached scene. |
| Watchdog | Describing a large table in a loop (34 s), long texts and input calls cost nothing. Ticks of large worlds were charged a fiftieth of their cost: a test could run for hours. | They count as work; the worst runaway test found ends after 34 s in Release. |
| Input | Two actions that share a key released each other; a mouse or scroll action held its value for one tick only; a refused action left a part of its input behind. | Actions are applied anew to every tick's input. |
| Replay check | It compared the first message only. | Outcome, all messages and the log. |
| Report | Script paths over 60 characters were cut, so file and line were unusable; an out-of-memory error had no place; 50 long messages filled pages. | Full paths; the place of the test; a bounded summary, errors first. |
| CLI | `--junit` failed for a missing directory and then hid the results; nothing was written when the project did not open; `--json` printed text for usage errors. | See `CliEndToEndTests`. |
| Stubs | `t`, `world`, `dt`, query loops and table rows were untyped, `Vec3()` was an error, math operators and the component overloads were hard-coded in the generator. | Definition types, generics and annotations that come from the module's own entries (D-099). |

## The seven questions

1. **Can a test pass that should fail?** Not in the ways listed above any more. What remains is what a test does to itself: an
   error it swallows with `pcall` or an ignored `coroutine.resume`, and `ExpectError` without a pattern. The guide names them.
   NaN, tables, entities, integers against floats, errors in `OnCreate`, systems that an error disabled, duplicate names
   (a load error) and tests declared inside functions (an error) were right. Filters are plain text.
2. **Hostile tests.** Each ends with a message and leaves the others alone. `t` is useless after its test, and another test
   cannot have it (a Lua state per test). What scripts store in components over many ticks is still not capped (accepted in
   D-064).
3. **Same simulation?** Yes: `EditorContext::CreateSimulationWorld`. A new test compares the state hash of every tick with
   `sim.run`, after a test that spawned, drew random numbers and held keys. FeatureTest passes from another working
   directory and one test at a time. GambitRuntime and the editor do not run scripts yet (T20, T23).
4. **Replay check.** Injected differences in an event, a random draw, an entity ID and a script local are found, at the first
   tick whose state they reach; a local that only reaches the log is found through the log.
5. **CI output.** Exit codes 0, 1 and 2. The XML was parsed with invalid UTF-8, control characters, U+FFFF and `]]>` in names
   and messages. Class names are dotted now. Scripts with Windows line ends report the right lines. The importers of GitHub,
   GitLab and Jenkins themselves were not run.
6. **Stubs.** lua-language-server 3.15.0 reports nothing for FeatureTest (before: false errors for `Vec3()` and data rows), and
   flags misspelled fields, methods and keys, wrong types and wrong enum values in a probe. It does not flag a component
   name that does not exist in `Get("Nothing")`.
7. **Later modules** add API entries and stub types with `Document`, and helpers for `t` with `AddTestMethod`, without touching
   the runner or the generator. T25 needs a call counter in the binding layer, which is part of its brief.

## Considered and left as it is

- A test without an expectation does not fail: that nothing raises is a legitimate thing to test.
- `api-stubs` for a project whose script does not load writes what it knows, with the script error on stderr.
- sol2's words for a wrong argument type name C++ types. They come from T11 and concern every binding.
- `need-check-nil` is off in the generated `.luarc.json`: `Get` may return nil, and nearly every use would be flagged.

## Open decisions

None.

Settled by the orchestrator: D-098 and D-099 are confirmed as written.
