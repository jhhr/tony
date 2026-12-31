# Testing

QtTest suites in `main/test/`, in two executables that mirror the two libraries
(see [architecture.md](architecture.md)), plus one for the development checks. The
commands are in [AGENTS.md](../AGENTS.md).

| Executable | Links | Suites | Time |
| --- | --- | --- | --- |
| `test-tony-core` | `tony_core`, svcore, pyin's `YinUtil.cpp` as the YIN reference. `QCoreApplication`, no GUI. | `TestAndroidFiles`, `TestRealtimeYin`, `TestRealtimePitchTracker`, `TestOctaveSlips`, `TestPitchCandidates`, `TestVoiceThreshold`, `TestInputChannel`, `TestInputDevice`, `TestInputLevel`, `TestStatusLine`, `TestUserText`, `TestSettingsKey`, `TestDeviceSwitch`, `TestHotkeys`, `TestRecordingAlignment`, `TestTakeReplacement`, `TestVoiceGate`, `TestLatencyShift`, `TestCoverage`, `TestDecodedPcm`, `TestLogFile`, `TestPinchZoom`, `TestPopupArea`, `TestStreamLatency`, `TestTakeAudio`, `TestTakeEvents`, `TestSingingTakes`, `TestAnalysisSettings`, `TestTakesFile`, `TestVoiceTracks`, `TestTakeTiming`, `TestVerticalZoom`, `TestSongScroll`, `TestLyrics`, `TestLyricsTtml`, `TestLyricsEdit`, `TestLatencyCheck`, `TestLatencyCalibration`, `TestAudioDriverSettings`, `TestPlaybackSettings`, `TestTakeDiff`, `TestLiveDotsFeed`, `TestRunSuite` | seconds |
| `test-tony-app` | `tony_app` + `tony_core`, a real `MainWindow` on the offscreen platform, the real pYIN plugin, `FakeAudioIO`, and Tony's icons (`tony.qrc`: without them every toolbar button is as wide as its text, and `TestCompactLayout` needs the real sizes). | `TestSingingDocument`, `TestViewCache`, `TestSingingAnalysis`, `TestTransposition` (the svapp fork's `TransposingReader` and `SharedFftw`, with no window), `TestLyricsLayer`, `TestPlotSize`, `TestDisplayRatio` (pitch and notes shown at another pitch than they have), `TestWelcomeDialog` (and `TextDialog`, over a window of a phone's size; no `MainWindow`), `TestRecordWorkflow`, `TestTouchGestures`, `TestUiChecks`, `TestCompactLayout`, `TestTouchMenuStyle`, `TestAudioCheck` | on Linux about 17 minutes in one process, two and a half in eight (2026-12-23); on Windows about 12 in one process on 2026-09-26, when Linux took 10.5, and not measured since. Nearly all of it `TestRecordWorkflow`, `TestAudioCheck` and `TestUiChecks`, then `TestTouchGestures`: takes are recorded in real time |
| `test-tony-dev` | as `test-tony-app`, without the icons; built only where the development checks are (any build type but `release`, `TONY_DEV_CHECKS`) | `TestDevChecks` | about 9 minutes in one process, two in eight (Linux): each test records a dev run's takes, or part of them, in real time |
| `test-pyin` | pYIN's sources and its own tests, from the fork's `test/` ([forks.md](forks.md#pyin)): Boost.Test's header-only variant, no Qt | `TestMeanFilter`, `TestFFT`, `TestYin`, `TestYinUtil`, `TestMonoNote`, `TestMonoPitchHMM`, `TestHarmonicSalience`, `TestLevelGate`, `TestVoiceFollower`, `TestPYinVamp` (the parameters for vocals with harmonies and echoes, end to end on synthetic voices), `TestRegression` (the plugin on its `testdata/bob_02.wav`, its pitch track and notes against `test/regression`) | seconds |

`meson test` / `build.bat test` runs these four (`test-tony-dev` where it is built) plus
four svcore suites. No suite uses the
real audio device: that is checked in the app itself, by Calibrate Audio with the
development checks (section 1 of the [manual checklist](manual-checklist.md)).
`test-tony-dev` is apart from `test-tony-app` so that the everyday runs stay shorter: run
it when a change touches what the development checks drive (see
[AGENTS.md](../AGENTS.md)).

- The `tony-app` meson test has `timeout: 1800`, `tony-dev` `timeout: 900` and
  `tony-core` `timeout: 300`. The core suite outgrew meson's own 30 s on 2026-10-04:
  37 s in one process on Linux, 15 s of it `TestRecordingAlignment`, mostly rendering
  its synthetic singing. The app suite took about 277 s unloaded when 900 was set. On
  2026-09-26 it took 628 s on Linux and 743 s on the Windows machine, before the touch
  and compact-layout suites came, which add about half a minute; on CI's Windows 863 s
  that day, and more than 900 the next. On 2026-12-23 it took 1017 s on Linux, with 476
  tests. Every workflow test adds real time, so if a
  suite comes near its limit, raise it in `meson.build`: `meson test` reports a timeout
  even when every test passes. Running the executable by hand has no timeout.
- `main()` of the app and dev suites replaces `VAMP_PATH` with the executable's directory,
  so an installed pYIN is never the one tested; their meson tests `depends:` on
  `pyin_plugin` because no test executable links `pyin.dll`, and the app suite's on
  `chp_plugin` too, for its test of a frequency range's re-analysis, which skips without
  it. Build `pyin.dll` (`pyin.so` on Linux) too when running by hand after a clean or a
  change in `pyin/`. Without it every test that waits for an analysis hangs until
  QtTest's five-minute watchdog aborts the run; with an old one, a test of a new analysis
  parameter fails as if the parameter did nothing, since a plugin ignores a parameter it
  does not have.
- The mains set the organisation/application names to `tony-tests` / `test-tony-*` (a
  shard's name with a suffix of its own, see "Running") and every suite works in a
  `QTemporaryDir`, so the user's QSettings and record directory are never touched.
- `Tony.exe` links both libraries with `link_whole:`. A new source file that is in neither
  `tony_core_files` nor `tony_app_files` is invisible to the tests.
- `build_mingw/meson-logs/testlog.txt` contains a dump of the whole inherited environment.
  Do not print it or grep it loosely.

Suites are header-only classes (`TestX.h`). A new suite needs: the header, an `#include`
and a `runSuite()` block in `tony-core-test.cpp` or `tony-app-test.cpp`, and the header in
the matching moc list in `meson.build` (`tony_core_test_moc_files`,
`tony_app_test_moc_headers`). The tests are built for the desktop only, never for
Android, but for every desktop: a test's names must not be Windows' macros (`near`, `far`
and the rest: [building.md](building.md#what-is-particular-about-this-mesonbuild)).
`tony-dev-test.cpp` runs `TestDevChecks` alone, and its moc list is inside meson's `if
dev_checks` with the `TONY_DEV_CHECKS` define for moc. A new test function in an existing
suite needs nothing but itself (a private slot). **Every private slot runs as a test**, so
helpers must not be slots; connect to lambdas instead. A static helper among the slots
that takes no arguments counts as one too, whatever it returns: a sharded run passes its
name to QtTest, which fails it as not found. For access to private statics use
`friend class TestX;`, as `RealtimePitchTracker.h` does.

Suites find the files in `testdata/` through `TONY_TEST_DATA_DIR`, which `meson.build`
defines for the core and app executables (not the dev one) as a path with forward
slashes: the backslash of a Windows path would start an escape in the C string.

## Running

- `RunSuite.h` writes each suite's results to `$TONY_TEST_LOG_DIR/<SuiteClassName>.txt`.
  Read those with `grep -a` (the files can contain odd bytes); stdout is unreliable when
  redirected.
- Test function names on the command line are passed to **every** suite in the
  executable. The ones that do not have the function report it as unknown and fail, so
  the exit status of a run with names is always 1. Only a run with no names has a
  meaningful exit status; `test-tony-dev` has one suite, so there a run with names has one
  too.
- `QT_QPA_PLATFORM=offscreen` is set by `main()` when not given.
- **Shards.** With `TONY_TEST_SHARD=i/n` each suite runs only every n-th of its test
  functions, from the i-th, in declaration order, and a suite with none in the shard does
  not run. The app suite nearly only waits on `FakeAudioIO`'s real-time clock, so n
  processes at once take about 1/n of the time: on four cores the load stayed under 2 with
  eight, and reached 3.5 with twelve. `deploy/linux/run-tests.sh` starts them and adds up
  their results. Processes running at once must not share settings: the suites clear and
  rewrite them, and would do it under each other. So each shard runs under an application
  name of its own, `<base>-shard<i>of<n>` (`RunSuite.h`), and its settings, data location,
  svcore temp directory and log are all keyed by that name, in `QStandardPaths`' test mode
  too. That holds on Linux and Windows alike (on Windows they are the registry and known
  folders, which no environment variable moves), so every process shares the user's
  `HOME`; each shard leaves a settings file and a data folder of its own, one per `i` and
  `n`. The script is written to run from Git Bash on Windows too, with the environment
  AGENTS.md gives and executable names with `.exe`. CI's Windows job runs the app suite
  through it in four processes, from MSYS2's bash; on the Windows machine it has not run
  yet, and how many processes suit that machine is not measured
  ([windows-shards.md](windows-shards.md#on-the-windows-machine-after-the-merge)). Do not
  combine shards with test names on the command line.
- A sharded run is a whole run of the suites, but the tests that share a process are other
  ones. After a change to object lifetimes, threads or teardown (see "Timing and races"),
  run the one-process run as well. It also loads the machine more: judge a failure of a
  timed test there by running it alone. Two such were the dev checks' item 14, whose
  allowance is one look of the take timer (in eight processes a take once stopped 0.400 s
  past its selection against 0.385 s allowed, and passed alone), and
  `stale_pitch_event_ignored`, which once failed at `QVERIFY(model)` in eight processes
  and passed alone and in the next run.
- **Under that load a stopwatch must start before the call that starts the application's
  clock**, not after it returns. Stop splices the take before it returns, after the idle
  time before a suspend has started: timed from Stop's return, a device suspended on time
  looked early (`a_kept_running_device_is_suspended_once_idle`, now timed from before
  Stop).
- **On Linux no test is expected to fail** in a one-process run, with Ubuntu's Qt 6.4 as
  with conda-forge's 6.11 ([building.md](building.md#building-on-linux)). `TestTakesFile`
  checks Windows paths (`C:\...`, case-insensitive) on Windows only, and the tests that
  race the analysis of a take hold its merge ("Timing and races").
- **Qt 6.4's watchdog times the whole suite**, not one test function: with
  `QTEST_FUNCTION_TIMEOUT=20000` it ended `TestRecordWorkflow` 20 s after the suite began,
  2.5 s into a test. That suite runs for longer than the five-minute default, so
  `runSuite()` raises the limit to 30 minutes when built against a Qt older than 6.5.
  After such a fatal error the executable does not exit: it spins, or waits for the gdb
  that Qt starts for a backtrace. A run that has written nothing for minutes has
  stopped; kill it.
- **A crash that damaged the heap can hang the process instead of ending it**, in QtTest's
  own crash handler, and `run-tests.sh`, which sets no limit of time, with it. A suite that
  crashed has a result file with no Totals line. Run the test by hand then, with
  `timeout -s KILL 300 ./test-tony-app -nocrashhandler NAME`: the crash ends the process,
  and what hangs anyway is killed.
- **Qt 6.4 takes a finger's press for a double click** whenever the press before it, on
  any device, was with the same button and nothing has moved since: it compares the
  press's time with its own. A touch test that ended on a tap made the next test's first
  finger a double click, and the pane opened an item's edit dialog. `TestTouchGestures`'
  `openWindow()` moves the mouse away first on that Qt; a new suite that touches needs
  the same.
- CI runs every suite on Linux (Ubuntu 24.04, Qt 6.4) and macOS one suite at a time, in
  one process; the Android job runs none. On Windows (MSYS2) the app suite took 20 minutes
  so, and runs instead as four shards through `run-tests.sh`, the other suites as on the
  other two: the one-process run of the app suite on CI is Linux's and macOS's. When a run
  fails, its `test-failures` step lists each failed test with the lines QTest indents under
  it, from meson's full log, and on Windows from the suites' result files. In a cloud
  session `deploy/linux/ci-local.sh` runs the Linux and Android jobs
  ([building.md](building.md#the-ci-jobs-in-a-cloud-session)), and on the Windows machine
  `build.bat test` runs the Windows job's suites, the app suite in one process.
- **With Ubuntu's Qt 6.4 the reference starts 150 to 240 ms into a take**, against 10 to
  35 ms with Qt 6.11, so the cursor, which runs from when the recording began, is that much
  further ahead of the live dots. The dots themselves are as prompt. Starting a take waits
  about three times for the play source to fill its buffers, 3 s of audio at once with its
  mutex held, and there the pitch track's tone (`ContinuousSynth`) takes 60 ms instead of
  8: something on that thread leaves the upper halves of the AVX registers in use, and SSE
  code runs slowly until they are cleared (a `vzeroupper` before it gave Qt 6.11's times).
  `live_dots_under_the_cursor` therefore takes the start gap off what it measures. A test
  that times something from the start of a take should do the same.
- **CI's macOS runs timers and sleeps late**: a 20 ms `QTimer` fired every 60 to 67 ms and
  a 5.8 ms sleep took about 30. A test that needs something to have happened a number of
  times waits for it (`QTRY_*`), and one that checks what was timed checks it against its
  own clock, not against the interval asked for. One that checks what a pane's own timer
  drew runs a timer of its own at the same interval, and allows as much more as that one
  is late (`live_dots_under_the_cursor`, for the play pointer).

## Design principles

- **Split a number from what is done with it.** Latency is tested as arithmetic
  (`LatencyUtils.h`, `TakeTiming` — core suite) and, separately, as "the application applies
  the number it was given" (app suite, with `FakeAudioIO` reporting latencies chosen by the
  test and delaying its input by exactly that much). The real figure of a real device is
  measured in the app, by Calibrate Audio ([manual checklist](manual-checklist.md),
  section 1).
- **Pure logic goes in `tony_core`** so that it can have many cheap tests. The app suite is
  for order-of-events and ownership: what is in the document, the pane, the play source
  and the undo history after a workflow.
- **Ranged analysis is judged against a whole-file analysis of the same audio**, over the
  whole file, not just around the range (`ranged_leaves_the_rest_alone`): that is what
  caught the merge damaging unchanged audio half a second away.
- **A layer painted in strips must equal the layer painted whole**
  (`painting_in_strips_matches_painting_whole`, `TestLyricsLayer`). A view that scrolls
  repaints only the strip that comes into sight, so anything a layer lays out from its
  neighbours must not depend on the rect being painted. The test paints into an image once
  whole and once strip by strip, and compares the pixels; a layout worked out from the
  painted rect fails it.

## What is there to reuse (`TestRecordWorkflow.h`, `TestMainWindow.h`)

- `FakeAudioIO` (`FakeAudioIO.h`): a duplex device with a worker thread that runs the
  callback in real time, input first and then output, as PortAudio, JACK and Oboe do.
  `Config` sets rate, block size, channels, `inputChannels` (fewer inputs than outputs, as
  a phone records one and plays two), reported latencies, `recordLatencyStep` (added to
  the reported record latency at each resume after the first, as Oboe measures its
  latencies anew at each start, while the input's real delay stays put), `route` (the
  route reported, as `OboeAudioIO` reports the one Android opened), a programmed mono
  input, its delay, and whether the input clock starts at the first audible output sample
  ("a singer exactly on time"), `loopback` (the output, the mean of its channels, fed
  back into the input `inputDelay` frames late, as speakers into a microphone, times
  `loopbackGain`, below 1 for a microphone that hears them quietly),
  `echoDelay` / `echoGain` (a second arrival of the loopback, as an input played back out
  and heard again), `inputChannel` (the input on one channel only, as a microphone on
  input 2), `otherInput` (what the other inputs hear meanwhile), `humHz` / `humGain` (a steady sine under everything, as a room's fans),
  `reportLevels` (the peaks of each block, as `PortAudioIO` reports them for the meters),
  `restartShift` (the loopback moved that many frames at each resume after the first:
  early, late, on time, and again, as a real stream's input moves against its output at
  each start) and `neverCallsBack` (a device that opens and then delivers nothing). It
  opens as many inputs as the application asks for, at most `inputChannels`, as
  `PortAudioIO` does. It captures the output, mixed to mono and each channel apart
  (`getCapturedOutput(channel)`: which ear a sound went to), so tests can assert what
  reached the speakers, and counts its resumes (`getResumeCount()`, `isSuspended()`). Its programmed input, the origin of
  `inputFollowsPlayback` and `getPlayStartFrame()` all start again at each resume.
- `TestMainWindow` (`TestMainWindow.h`, shared by the four suites that drive a window:
  `TestRecordWorkflow`, `TestUiChecks` and `TestAudioCheck` in `test-tony-app`,
  `TestDevChecks` in `test-tony-dev`): subclass of `MainWindow` that exposes protected
  operations as `doRecord()`, `doSwitchToTake()`, `seekTo()`, `selectRange()` and so on,
  and the audio check's parts (`audioCheck()`, `devChecks()`, `takeLatency()`, the
  Record and Devices menus' actions). The voice threshold the take started with is
  `takeVoiceThreshold()`, and Record > Voice Threshold is `voiceThresholdMenu()`; the
  input channel likewise `takeInputChannel()` and `inputChannelMenu()`, with the device a
  choice is kept for (`doInputChannelKey()`); the input meters' levels `inputLevels()`,
  the meter's action `inputMeterAction()`, and Record > Check Input Level
  `checkInputLevelAction()` and `checkInputLevelDialog()`;
  `setAudioCheckTakes()` sets the check's override by hand, as the runner does before each
  of its takes, and the test that sets it clears it again, as the runner does. Made with the application's audio mode
  (`AUDIO_PLAYBACK_NOW_RECORD_LATER`; the default is duplex from the start), the window
  opens the device again when recording is first asked for, which `audioIOOpened()` counts,
  though the fake is duplex either way. It
  installs the fake device through `openAudioIO()`, which `MainWindow::createAudioIO()`
  calls once it has named the driver and applied its latency, or no device at all when
  made with `installDevice` false, and keeps what the Preferences named for the last
  device opened (`audioIOOpenedFor()`). Every test window is without the spectrogram, as
  `--no-spectrogram` makes it; made with `withSonification` false, it is without the
  sonification too. It hands out the bottom bar's toggles, level controls and fader
  (`playAudioAction()`, `audioLevelControl()`, `fader()` and the like). The drivers are
  the ones a test gives with `setAudioImplementations()`, none by default, whatever the
  platform has. **It suspends the device at Stop and at the end of a take**, as svapp does
  by default and unlike the application, which keeps the stream running
  ([recording.md](recording.md#latency)): a great many tests rely on each take resuming
  the fake, and so starting its programmed input again. A test that wants the
  application's way calls `keepAudioRunning(true)`; `applicationSuspendsAudioOnStop()`
  gives what `MainWindow` itself chooses. Nor does it suspend a device that idles, unless
  a test sets an idle time (`setAudioIdleSuspendMillis()`;
  `applicationAudioIdleSuspendMillis()` is the application's). `setFakeRoute()` changes
  the route the fake reports and opens the device again, as a phone does when its route
  changes, and `setFakeInputChannels()` the inputs it has, as another device chosen;
  `setFakeListedInputs()` lists inputs as a phone's `AudioManager` does, with the one the
  phone chooses, and the route then records from the one the window asks to open;
  `setLiveDotsDelay()` makes the GUI thread that much slower each time the live
  dots are handed to it, as a phone's is. It **answers dialogs through virtual seams**:
  `confirmRecordingOverTake()`, `confirmDeleteTake()`, `askForTakeName()`,
  `askToSaveIncompleteSession()`, `getSaveFileName()` (Save As's file; the real dialog
  when no answer is set), `askForLyricsFile()`, `askForTakeRecordingFile()`
  (`setTakeRecordingAnswer()`), `askForLyricsExportFile()` (which also
  keeps the path it was offered), each with a `set...Answer()` and most with a counter of
  questions asked. `askForLyricsWordText()` takes a queue of answers (`answerWordText()`,
  `cancelWordText()`; none left is Cancel) and can run something while the question is
  open (`whileAskingWordText()`), as a real dialog's event loop lets anything happen.
  `askForLyricsShift()` is answered the same way (`answerLyricsShift()`,
  `cancelLyricsShift()`, `whileAskingLyricsShift()`). Anything new that asks the user
  needs such a virtual. `setRecordOverAskedInDialog()` lets the real dialog through
  instead, for a test that presses its buttons.
- `TestTouchGestures` and `TestCompactLayout` have `MainWindow` subclasses of their own,
  on show at a size of their own (see "The phone on the desktop"); `TestPlotSize`,
  `TestViewCache` and `TestLyricsLayer` paint panes or layers with no `MainWindow`.
- Fixture helpers: `makeWindow(config)`, `writeWav()`, `openReference()`, `startTake()` /
  `stopTake()` / `take(ms)`, `verifyPlaySourceClean()`, `layersOnModel()`,
  `paneHasLayer()`, `documentHasLayer()`, `reopenAsSession()` / `reopenSession()`,
  `verifyEventsSurvived()`; for the lyrics `lyricsFixture()`, `writeLrc()`,
  `verifyLyricsUntouched()`; for editing them `lyricsEditFixture()` and the mouse helpers
  below; for the voice threshold `setVoiceThreshold()` (the setting, as the menu writes
  it), `chooseVoiceThreshold()` (through the menu) and `quietTone()` (music heard from
  speakers, under the fixture's `voiceThreshold`, which `tone()` is over).
  `TestRecordWorkflow` sets the voice threshold Off in `init()` and in `cleanup()`: a test
  of it that sets one relies on that to leave it Off, for the next test and for the other
  suites of the process, which record too. Another suite that sets it has to do the same.
  So with the input channel (group `InputChannel`, removed in both), which
  `chooseInputChannel()` chooses through the menu.
- For the input level: `toolbarMeter()` (the meter in the window's toolbar),
  `meterBar()` and `meterHold()` (the feed's meter now; judge a steady sound by its hold,
  or by `meterBarAtMost()`, the bar's highest over a short while, taken as each of the
  feed's readings lands: it falls 1 dB between two, and CI's runners failed a single read
  of it, and on macOS a read every 5 ms as well; that Check Input Level has heard a phrase
  is judged by the dialog's `peakDbfs()`, the loudest it has read, which only rises),
  `drawnMeter()` (a meter of the window's levels drawn at a size of the test's own: the
  window is never shown, and its toolbar's meter has no size of its own) and `clippedAt()`
  (where the status bar says a take clipped). The meters read nothing unless the fake has
  `reportLevels` on.
- For what is kept between launches (`TestRecordWorkflow`): `relaunch(config)` is a new
  window reading the settings the old one left (the session closed as `cleanup()` closes
  it). `turnWheel()` turns a level control's level or pan with real wheel events, and
  `dragFader()` drags the fader, as the user does: the fader's `setValue()` says nothing,
  and a level set in code is not the user's action. `allSettings()` and
  `settingsChanged()` say which keys a step wrote; `settingsChangedByOpening()` leaves out
  what an Open keeps of where the user has been: the folder (`FileFinder/`) and Open
  Recent (`RecentFiles/`). svcore keeps a file in a temporary directory, as the tests'
  are, out of Open Recent only where it knows the directory by its name (`/tmp`, Windows'
  `Temp`); macOS's `/var/folders/…/T` it does not, and there each new file opened goes
  into the list. `storeRoundTrip()` keeps a measured figure at a device rate, and
  `latencyLine()` reads the Devices menu's line as the menu shows it.
- For playback (`TestRecordWorkflow`), in a window made without the sonification, so that
  only audio is heard: `playFrom()` plays from a frame of the song and waits until it is
  heard, `waitUntilPlayed()` waits for a frame of the output. A song of
  `notesHalfASecondApart()` says where in it playback is, and `notesHeard()` how late each
  note came and at what pitch; `largestJump()` finds a break in a steady tone.
  `TestMainWindow` has `loopOver()`, `selectOnly()` and `setLooping()`.
  **`openInSixteenChannels()` makes any machine slow at transposing**, for what only shows
  on a slow one: buffers that run dry, or a stop before a change is heard. A slower one
  (CI's) cannot keep up with them at all: playback stalls, a note comes in pieces and is
  over late. So such a test asks for no time, waits until the note before is over, and
  adds the pieces up (`stretchesOfSound()`).
- A **dialog watchdog**: a 50 ms timer closes any modal dialog and records it, and
  `cleanup()` fails the test for one that was not expected. Check Input Level's dialog is
  an exception: its tests open it, drive it and close it; so is Configure Hotkeys'.
  `init()` forgets the hotkeys chosen, there and in `TestUiChecks`, as a test that changed
  one and failed would leave the next suite's keys changed. Replace Take Audio's progress
  dialog is another: its search closes it. A message box is answered with its escape
  button where it names one, else with its last button, Cancel or No in every question
  Tony asks: the session reader's "locate this file?" asks again until one of its own
  buttons is pressed, and its Cancel is not the last. `dialogsMatching()` is for the
  dialogs a test does expect; `messagesMatching(title, text)` for a message box, whose
  title macOS does not keep, so that there its text alone must tell it apart.
- `analysed()` waits for analysis completion, no running transformers **and** no ranged
  run. `snapshotTake()`, `verifyStripMatchesTake()`, `takeLayers()`.
- `TestSignals.h`: sine, sawtooth, seeded noise, comparison in cents.
  `TestSingingAnalysis.h` works the expected ranges out for itself (`widenRange()`,
  `mergeWindow()`, `comparePitchAcrossFile()`, `verifyNothingLeftOver()`).
- `PyinReference.*`: pYIN's YIN as the reference for the live tracker. A translation unit
  of its own because the Vamp *plugin* SDK headers must not meet the *host* SDK headers
  svcore uses.
- `testdata/happy_birthday_gp_masked.wav`: a real sung recording.
- `testdata/lyrics/`: LRC and TTML files with invented text. Two LRC files are in the
  exact format of the Moises lyrics exporter (word timing and line timing: no end times, a
  `♪` gap line, a word with punctuation glued to the one before, a line its clamp stamped
  0); the third is a generic LRC that does give ends. `moises-exporter-words.ttml` and
  `moises-exporter-lines.ttml` are the exporter's TTML, word by word and line by line,
  offset 0, **made by the exporter's own code**: a small node script copied its input
  handling and TTML branch verbatim and ran them on an invented Moises-style JSON (segment
  format, one word in syllables, punctuation as a word of its own). The script is not in
  the repository, because it is the exporter's code; to make the files again, do the same
  from the exporter's reviewed commit. `amll-style.ttml` is written by hand in the style
  of AMLL TTML Tool: times `mm:ss.mmm`, two agents, a background-vocal span and
  translation spans.

Prefer signals that describe themselves: `TestTakeAudio` uses constants and ramps so that
every sample says where it came from. Assert **identity** as well as equality where the
point is that something survived: the same layer and model objects before and after.

### The mouse in pane 0 (`lyrics_edit_*`)

The lyrics editor is an event filter on pane 0, so its tests send it real mouse events.
The rules of the edits themselves are tested without a window, in `TestLyricsEdit`.

- **`QApplication::sendEvent()` to the pane** (`sendMouse()`, and `hoverAt()`,
  `pressAt()`, `moveHeldTo()`, `releaseAt()`, `dragFromTo()`, `doubleClickAt()`,
  `rightPressAt()` on top of it, and `shiftPressAt()` ... `shiftDragFromTo()` with Shift
  held): an event sent so goes to the pane's event filters first
  and then to the pane, as real input does. Not `QTest::mouseMove`, which does not carry
  the buttons held. A double-click is sent as Qt makes one: a press and a release, then
  `MouseButtonDblClick` in place of the second press, and its release.
- **Positions from what was painted**: y from `getLyricsBoxRow()`, x from the pane's
  `getXForFrame()` (`inRow()`, `columnOf()`). The layer knows where the row is only once
  it has painted it, so the helpers paint the pane first (`grab()`).
- **The pane gets a size and a zoom of its own** (`showEditableLyrics()`: 1000 x 120,
  128 frames a pixel). The test window is never shown, and its layout leaves pane 0 a few
  pixels high, or never lays a new pane out at all. At that zoom every word is in view and
  about a hundred pixels wide, so an edge's grab never reaches across a word; the fixture
  checks all of that before the test relies on it.
- The words' menu: `menuEntriesAt()` / `choose()` are the seam for what it offers and
  does (`menuAt()`, `chooseAt()`); `lyrics_edit_right_press` also finds the menu really
  popped up (`wordsMenu()`) and triggers its entries. A popped-up menu has no event loop
  to end and the dialog watchdog leaves it alone: close it with `closeMenus()`.
- A double-click that the pane handles itself (edit mode off, or between words) can open
  the edit dialog of the pitch point there, as upstream Tony does in Navigate mode. The
  watchdog closes it, and a test that sends one takes it with `takeDialogs()`, or
  `cleanup()` fails it.
- `lyricsModel()` changes the words straight in the model, as setup: no command, nothing
  marked modified.
- A spy on `CommandHistory::commandExecuted()` counts undos and redos as well as pushes:
  count pushes before any undo, or from a count taken after the last one.

### Setup that fails confusingly when it is missing

- An `Analyser` without a `MainWindow` needs `qRegisterMetaType` for `"ModelId"`,
  `"sv_frame_t"` and `"sv_samplerate_t"` (else "No such slot" and completion never
  fires), the QSettings value `Transformer/use-flexi-note-model=true`, and the named
  colours in `ColourDatabase`. Delete the `Document` before the `PaneStack`.
- A `MainWindow` needs `setApplicationSessionExtension("ton")` and the record directory.
- `QSignalSpy` connects directly; for a signal from another thread use a receiver object
  on the test thread.
- A window starts from the bottom bar's settings, which the tests' own settings store
  keeps from one test to the next. The four suites that drive a `TestMainWindow` remove,
  in `init()`, both analysers' groups (`Analyser`, `SingingAnalyser`) and the master
  volume and background music keys of `MainWindow`: without that, a track one test
  switched off is off in the next test's window. A new such suite needs the same.
- In `TestMainWindow` override only `openAudioIO()`: `~MainWindowBase` calls
  `deleteAudioIO()` non-virtually, and `MainWindow::createAudioIO()` names the driver and
  applies its latency before it calls `openAudioIO()`.
- A hidden `QAction` reads as disabled, whatever it was set to: a test of when the Audio
  Driver and Audio Latency menus are greyed out gives the window drivers first
  (`setAudioImplementations()`, `doRebuildAudioDriverMenus()`), so that they are shown.
- The app and dev mains draw text without sub-pixel anti-aliasing. Ubuntu's fontconfig asks
  for it and Qt 6.4 follows it: the scale's labels then have orange fringes, which
  `TestUiChecks` takes for live dots. On Windows they also give the font by name, Arial:
  the offscreen platform asks for "Sans Serif", which Windows does not have, and Qt then
  takes any font installed. On one machine that was a font of ornaments twice as wide, and
  the toolbars did not fit the windows of `TestCompactLayout` and `TestUiChecks`. Segoe UI,
  which Tony itself has on Windows, will not do: it is 16 pixels high there, svgui draws
  everything larger from a font of more than 15, and `TestPlotSize` compares pixels. A new
  main that shows a window needs the same.
- With `FakeAudioIO`'s `inputFollowsPlayback`, `inputDelay` must be at least one block.
  The device delivers about two blocks before the application sets its recording flag;
  `inputIsKept` counts only input that was kept, which exact start-gap tests need.

Copy the shape of a neighbouring test. Use `QVERIFY2` with a message that says what went
wrong, and `if (QTest::currentTestFailed()) return;` after a helper that asserts.

## How tests turned out to be worthless, and how to avoid it

A review found five tests that could not fail. So: **see each important test fail** — write
it first, or break the code for a moment (mark the line `MUTATION`, and check
`git diff | grep -c MUTATION` is 0 afterwards; rebuild after putting it back).

- An assertion made vacuous by an earlier guard or early return in the test.
- Setup that resets the state under test: `openReference()` goes through `ReplaceSession`
  → `closeSession()`, which clears the very flags a test may have just set.
- Passing by accident: the play source reads about **3 s ahead**, so a take that is
  wrongly audible is still not heard in a short test. Only a test that re-seeks
  (`take_silent_in_output_after_reseek`) proves a mute at the device output.
- A comparison that is true for the wrong reason: `QFileInfo` equality compares canonical
  paths, which are both empty when neither file exists.
- **Test tones need a whole number of samples per period** (220.5 Hz = 200 samples,
  294 Hz = 150, at 44.1 kHz). Otherwise pYIN reports a subharmonic: 220, 330 and 440 Hz all
  came out as 110 Hz. That is at the rate pYIN is given, which for a take is the
  reference's: a take sung at 48 kHz uses the same two pitches, as sines (a sawtooth made
  at 48 kHz aliases into partials that are not harmonics, and those whole at both rates
  came out an octave low after a step, or not, as the step fell between frames). Even
  whole, **a tone that repeats exactly** repeats at two and three periods as exactly as at
  one, pYIN weighs those alike, and it took some for a subharmonic (294 Hz as 73.5): a
  slight vibrato, as Calibrate Audio's tones have, leaves the period the best match. Which
  multiple pYIN takes for such a tone in vague time is down to the rounding of its FFT, so
  it differs from build to build (compiler, processor, maths library): macOS's arm64 build
  made a note of a 98 Hz tail of a 294 Hz phrase that the Linux build kept too short for
  one. A tone that grows a little louder leaves the period the best match in every block,
  on every build (`swelling()` in `TestSingingAnalysis`); one that grows quieter does not,
  as pYIN's off-by-one in the power term (below) then makes the further multiples look the
  closer.
- **What was played transposed is judged by its audio, never by a pitch track.** A
  transposed test tone is just such a tone, at a period of no whole number of samples:
  pYIN reads 247.5 Hz as 61.9, and does so of a tone made at that pitch too, if it has
  nothing above 20 kHz. `loudestHz()` finds the pitch in the take's audio or in what the
  fake captured. **Its time is judged by a note that begins out of a silence**
  (`partedNotes()`, `noteStart()`): the shifter blurs the bare step between two tones, as
  `melody()` has it, by up to 10 ms. Allow one hop, not two, which are a block of the
  fake's and pass an error of a block.
- **The reference and a take are analysed differently**
  ([architecture.md](architecture.md#who-owns-what)): at a leap the reference's track
  reaches the new note two or three hops before a take's of the same audio. A test that
  checks where a take was placed by comparing its pitch steps with the reference's has the
  reference analysed as a take is (`Analyser::setPlainAnalysis()`), as the latency tests
  do.
- **A repaint from elsewhere can hide a missing connection.** The song scroll bar's
  contour, rebuilt late, repainted the strip and so hid that it was never told of the
  playback frame, until the test first waited for the rebuild
  (`SongScrollBar::isContourPending()`). Let what is pending settle before checking that
  a signal repaints.
- `MainWindowBase::m_timeRulerLayer` is set only by a `.ton` load. Bugs about the ruler or
  pane pruning show only in the `_after_session` variants; the plain-wav tests passed
  against the broken code.
- Re-analysis does not change an event count. Detect it by the layer or model object
  having been replaced, or with a spy on `layersChanged()`.
- Sparse models are inaudible by default (`getDefaultPlayAudible()`), so asserting that
  one is muted proves nothing.
- `RealtimePitchTracker`'s FFT difference shares pYIN's off-by-one in the power term on
  purpose. "Fixing" one side makes the live dots and the pYIN track disagree.

A bug that is known and not yet fixed is committed as a test with `QEXPECT_FAIL` naming
it; the marker goes in the commit that fixes it. There are none at present.

## Timing and races

- Wait for conditions (`QTRY_VERIFY`, the helpers' waits), never for fixed times. Wait for
  `ModelTransformerFactory::haveRunningTransformers()` to go false before closing anything
  — but not after making a selection: a selection starts `reAnalyseSelection()` on the
  reference, so a transformer is then usually running and nothing of the take depends on it.
- A take's analysis lands in two steps, `rangedAnalysisMerged()` then
  `initialAnalysisCompleted()`. Read results after the merge (`analysingRange()` false),
  not after some other signal that happens to come at about the same time.
- `analyseRange()` looks at a range's completion from the event loop, so the take's range
  is always being analysed when Stop returns; but pYIN may finish a short one by the next
  turn of the loop. A test that lets the loop run and then acts during that analysis calls
  `holdRangedMerges(true)` on its `TestMainWindow` before Stop
  (`Analyser::setRangedMergeHeld()`), and `false` before it waits for `analysed()`, or
  from a timer where a save's own wait has to let the merge go.
- A take stopped as soon as it started can have nothing in it under load: the fake device
  has delivered nothing yet, the take is dropped, and no analysis comes for `stopTake()`
  to wait for. A test that only looks at something during a take calls
  `waitForSomethingRecorded()` before `stopTake()`.
- The status bar is written by three base-class timers; a test that reads it must go
  through what `showTakeCountdown()` controls.
- Deleting a derived layer does not stop its transform; only
  `Analyser::cancelAnalyses()` does, and the transformer still counts as running for one
  more turn of the event loop. The live dots likewise go one turn after the models report
  completion.
- The evidence for a fixed race is N clean runs **under CPU load** (run `test-tony-core`
  alongside, say): a regression shows as an intermittent crash of the executable, often
  several tests later, not as a failed assertion. The tests this matters for:
  `swap_during_analysis`, `rerecord_during_analysis`,
  `range_analysis_torn_down_while_running`, `close_session_during_analysis`.
- If a worker thread drops the last reference to a `WritableWaveFileModel`, it dies off the
  GUI thread with its `QTimer` ("Timers cannot be stopped from another thread", then an
  access violation). That message in a test log means an analysis was not cancelled before
  its model was released.
- After a `.ton` round trip compare frames exactly and values with a tolerance (six
  significant figures in the file).

## The window as it is seen (`TestUiChecks`)

The window is shown (still offscreen), made active so that its shortcuts work, and driven
with `QTest` key presses, mouse gestures on pane 0 and the dialogs MainWindow shows. What
it draws is judged by pixels:

- **Read the screen**: `grabPane()` has pane 0 paint itself, as its next update would, and
  copies it out of the window's backing store. Without the paint, a pane that has just
  turned a page is still the old page in the backing store while every position asked of
  it is on the new one: a play pointer 500 px from where it was looked for.
- After any playback the pane's cache holds the translucent note boxes painted twice.
  Compare images only after `grabPaneRedrawn()`, which forces a full redraw (a zoom one
  step away snaps back to the same level and redraws nothing; it doubles the level).
- The pane has its vertical scale at the left, about 30 px, over everything; the play
  pointer is two dark lines around a light one (`pointerX()`), drawn over the band.
- The take's pitch track is under its notes' translucent purple, so its orange reads as
  about (246, 126, 114) there: `isSinging()` takes both. Bright orange is the reference's
  pitch candidates, which a selection makes.
- Record puts the view back on the take's position: work out x positions again after it.
- What the Edit tool does is decided by where the pointer last hovered over a note
  (`FlexiNoteLayer::mouseMoveEvent()`): near its top a drag moves the note, near its bottom
  a click splits it, and before any hover a drag moves and a click does nothing. `hover()`
  sends that move to the pane; `QTest::mouseMove()` with no button held moves the
  platform's cursor instead.
- A drag of a note re-analyses the pitch under it. The candidates arrive when that
  transform finishes, and one of them may go into the pitch track, so judge only once
  `haveRunningTransformers()` is false. The drag may leave more than one entry in the undo
  history, and undoing them leaves the candidates in the pane: they are the analyser's own
  layers, gone at the next re-analysis.
- Timing checks in real time go through the pane's own timers (the pointer moves every
  20 ms): allow a tick.

With `TONY_TEST_SHOT_DIR` set, the suite saves the images it judged, and some of the whole
window, as `<test>-<what>.png`, for the [manual checklist](manual-checklist.md)'s look.

## The audio check and the dev checks (`TestAudioCheck`, `TestDevChecks`)

What they cover is in [calibrate-audio.md](calibrate-audio.md), section 11. Both fixtures
follow `TestRecordWorkflow`'s (a `TestMainWindow`, the dialog watchdog, the user's toggles
reset in `init()`), and `TestDevChecks`' is a copy of `TestAudioCheck`'s, not shared: each
class keeps its own. `cleanup()` also removes any round trip a test stored, which would
place the next test's takes, and `TestAudioCheck`'s the driver, the devices kept per
driver and the latencies a test named. How they are built, and what to keep in mind when
adding to them:

- **The loopback fake.** Both record through `FakeAudioIO` with `loopback` on (their
  `loopback()`). The device reports 2 × 4096 frames out and 4096 in, and the true round
  trip (`inputDelay`) is 123 frames longer: a check that works measures the true one, and
  with it every sweep lands at 0 frames, while a run placed with the reported pair lands
  2.8 ms off. With the fake at 48 kHz (`sampleRate`) the delay and the reported latencies
  count its own frames, so work the true round trip out in seconds at that rate; bqaudioio's
  `ResamplerWrapper` then adds about 1.1 ms that nothing reports, which the check measures
  with the rest. `TestDevChecks`' loopback also has `reportLevels` on, for the observer's
  output levels.
- **The stream kept running.** With `restartShift` at 441 frames (10 ms), a check whose
  window suspends at Stop, as the tests' windows do, lands its second punch-in 10 ms from
  the first (Unsteady), and with `keepAudioRunning(true)` both land alike, the fake
  resumed once; one whole dev run passes so, and fails items 1, 2, 7 and 13 without it.
  Kept running, the programmed input plays once, from the first take: the room's noise
  of `loopbackInARoom()` is then in the first 10 s of the run only.
- **Keep them short.** Every run records in real time.
  - `TestAudioCheck`'s `shortPlan()` is two punch-ins of two sweeps on the calibration
    reference cut short after its fifth event (10.8 s), about 13 s a run.
  - A dev run takes `DevChecks::Options`, which `options()` fills in: the round trip for
    the run, the report and scratch directories of the test's own, and the long song's
    length (`longSeconds`). The passing run's long song is 60 s, not 240: long enough that
    its whole analysis takes well over twice a punch-in's (item 9), and about 50 s for the
    whole run. Runs that look at other things leave the long song out (0), and a fault run
    may cancel the run once the stage it needs is done (at "Pre-roll near the start", for
    the re-record's faults): the checks of the stages it got through are worked out all the
    same. `runDevChecks()` waits up to 120 s.
- **A dev check is not a QtTest function.** Each returns a `CheckResult`; a test runs a
  dev run, or part of one, and asserts on its report: `check(item)` gives a check,
  `number(check, label)` one of its numbers by its label, `describe()` every check's
  verdict, message and numbers for a failure message (QtTest cuts a long one: pass the
  item). Each check has a run where it passes and one where it fails, from a fault given to
  the fake or the window, or was seen failing with the code broken for a moment. The
  faults: the round trip given 20 ms off; `echoDelay` / `echoGain` with the input on
  channel 2 (`inputChannel`); the take made audible as the re-record's punch-in starts
  recording (a lambda on the runner's `progress()` that sets its play parameters); a stall.
- **A noise floor for the output checks.** On a noiseless loopback the take holds the
  reference and nothing else, silent wherever the reference is, so a take played back out
  shows in no silent gap, and items 4 and 12 cannot fail. `loopbackInARoom()` adds a
  programmed input of white noise at −60 dBFS, as a room gives a microphone: too quiet for
  the sweep finder, and no pitch for the live tracker or pYIN. And all along a steady
  306 Hz at −66 dBFS (`humHz`, `humGain`), as the fans of the user's room: YIN finds a
  pitch in it, the live tracker's level floor none. Where the white noise plays, in the
  first 10 s after each resume, it hides the hum from YIN; kept running, the later takes
  have the hum alone, and `dev_checks_pass_with_the_stream_kept_running` fails item 3 on
  it without the floor, or with the floor measured over the whole window. The passing
  runs, at 44.1 kHz, 48 kHz, kept running and on the phone, and the lead-in's fault and
  stall runs use it.
- **Holding the GUI thread up on purpose** (`stallTheReRecording()`,
  `dev_checks_lead_in_through_a_stall`): a busy-wait in the slot of a 5 ms timer, due by
  where the reference is being handed out (playback start plus the frames received), not by
  the take's recorded duration, which is counted on the GUI thread and stands still while
  it is held up.
- **Where files go.** `TestAudioCheck`'s plans name a reference file in the test's own
  directory; its tests of the check's own directory, and all of `TestDevChecks`, write
  references where the check writes them, the application data directory, with
  `QStandardPaths::setTestModeEnabled()` on so that it is Qt's test location. Reports and
  scratch folders go to the test's own directory, never `TONY_TEST_LOG_DIR`: a failing
  run's `DevChecks.txt` would land among the suites' result files, which are grepped for
  `^FAIL` and `Totals`. The passing test prints the report line by line after `report:`, so
  that its Totals never begins a line of the suite's log.
- **`TestAudioCheck`'s windows have no dev checks.** Its fixture deletes each window's
  `DevChecks` (`doDeleteDevChecks()`): in a development build its dialog tests would
  otherwise carry on into them, the checkbox being on. So it runs the same in a `release`
  build, where it is the only test of the button.
- **No device, and a dead one.** `makeWindow(config, false)` makes a window with no audio
  device at all; `neverCallsBack` a device that opens and delivers nothing.

## The phone on the desktop

The suites run on the desktop only. What only Android has cannot run here:
`OboeAudioIO`, `AndroidStorage` (the picker's documents, All files access, MediaStore),
`AndroidScreen`, `AndroidMediaReadStream` (the phone's decoders), and the `Q_OS_ANDROID`
parts of `MainWindow` and `main.cpp` (the microphone permission, what happens when Tony
goes to the background, the log kept from logcat, the plugins' links). The port covered
them in three ways:

- **Their arithmetic and rules are pure functions in `tony_core`, with core suites**, so
  that what is left in the Android-only classes is calls into Android: `StreamLatency`
  (Oboe's latencies from its timestamps, how much input a callback reads, which readings
  are refused), `AndroidFiles` (a picked URI to a path, names, the size a provider
  reports), `DecodedPcm` (the decoders' samples to float), `LogFile`, `PopupArea` (popups
  clear of a phone's bars and edges), and the route's key and staleness rule in
  `TestLatencyCalibration`.
- **What the phone needs but Android does not provide is built for every platform** and
  tested here: the touch gestures (`TestTouchGestures`), the compact layout and the song
  scroll bar (`TestCompactLayout`), the touch menu style (`TestTouchMenuStyle`), the plot
  size (`TestPlotSize`), Calibrate Audio's dialog in a phone's window
  (`calibrate_audio_fits_a_phone`).
- **The fake plays the phone's device**: at 48 kHz (the `..._at_48000` tests), one input
  and two outputs, a route, reported latencies that move at each start, the stream kept
  running and suspended once idle; and the window a phone's slow GUI thread
  (`live_dots_keep_up_with_a_slow_gui`). `calibrate_audio_on_a_phone` and
  `dev_checks_on_a_phone` put these together.

The rest is judged on the phone, from its log ([manual-checklist.md](manual-checklist.md)).
Not tested anywhere but there: Oboe itself, the picker and the storage grants, the
decoders, the suspend when Tony goes to the background, the screen kept on during a check.

What these tests need:

- **Touch needs a window on show**, since Qt looks for the widget under a touch only among
  widgets on show, **and a touch device of its own for each test**: fingers that a failed
  test left down stay down on its device. `QTest::touchEvent()` goes in where a platform's
  touch does, so Qt makes mouse events of it as it does on a phone. Qt 6.4's double click
  needs clearing first (see "Running").
- **A phone's size.** The phone's window in landscape is 923 x 411 logical pixels, 817 x
  387 of it clear of the system bars; the offscreen platform has no bars, so a test that
  wants the clear part makes the window that size. `TestCompactLayout` shows its window at
  900 x 400. Sizes at a phone's pixel ratio (3) are judged in images painted through a
  `ViewProxy` at that ratio (`TestPlotSize`), not by scaling the platform.
- **A screen Android draws itself** (the picker, the settings page for All files access) is
  not a modal widget of Qt's, and `QApplication::activeModalWidget()` misses it: on the
  phone only the event loop Tony runs while it is up shows it. `dev_checks_see_a_dialog_qt_does_not_draw` makes
  such a loop with nothing on screen.
- **To look at the phone's layout on the desktop**, start the desktop build with
  `--compact` and `QT_SCALE_FACTOR=3` in a window of about the phone's logical size: the
  panes then paint at the phone's pixel ratio, which is also how its painting costs were
  measured here.

## What stays manual

Anything about a real device, real timing by ear, or how something looks:
[manual-checklist.md](manual-checklist.md).
