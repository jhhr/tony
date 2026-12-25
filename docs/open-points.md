# Open points

Decisions waiting for the user, ideas not built, and known weak spots. Limitations that
belong to the takes design are in [takes.md](takes.md#known-limitations); defects in the
library forks are in [forks.md](forks.md). Remove an item when it is dealt with.

## For the user to decide

- **Pre-roll length** is fixed at 3 s (QSettings `MainWindow/prerollseconds`) with no UI.
  Is 3 s right, and should there be a control?
- **No overwrite question when recording into a selection**: the selection is taken as the
  consent. Right in use?
- **Take operations clear the undo history with no prompt** (all but Rename).
- **A shortcut for Show Lyrics?** There is none. Edit Lyrics and Shift Lyrics have
  Ctrl+L and Ctrl+Shift+L (the user, 2026-10-11).
- **Configure Hotkeys lists only the commands that have a hotkey of their own.** One
  without (Analyse Now!, New Empty Take, the bottom bar's track toggles, ...) cannot be
  given one there; each would be an `m_hotkeys->add()` with no defaults, and
  `every_hotkey_is_configurable` asks for defaults now.
- **An Alt and letter key chosen for a command is not checked against the menu bar's
  letters**: Alt+F would then be both File's and the command's. Which one it does is not
  checked.
- **The editing constants** were defaults taken without the user: the 20 ms shortest
  word, the 0.5 s new word, the 6 px grab on each side of an edge, the menu's wording,
  and Edit Lyrics living in the Edit menu.
- **Replace Take Audio from Recording brings the recording to the take's level**, which
  was not asked for: the voice threshold, the meter's figures and the take's scan read the
  take's file as recorded, and a transmitter's file at another level would move them all
  ([takes.md](takes.md#replace-take-audio-from-recording)). The other way, the take
  would sound as the transmitter recorded it.
- **The alternate pitch track at ±3 octaves** of a 220 Hz reference (28 Hz, 1.8 kHz) is
  outside the range the pane shows, and nothing scrolls to it; ±2 is in view, though not
  with an octave of transposition the same way on top. Two octaves of transposition put
  the reference itself out of view in the same way, where it is above about 370 Hz (up) or
  below 160 Hz (down).
- **Transposing the music** ([takes.md](takes.md#the-takes-transposition)) has defaults
  nobody has commented on: no hotkeys, as `every_hotkey_is_configurable` asks for
  defaults; a new take begins in the key of the one before; pitches and notes are
  exported in the song's key, not the take's. And it is not undoable: Ctrl+Z after a
  change of the key undoes what was recorded before it.
- Of the [manual checklist](manual-checklist.md), the device check (Calibrate Audio with
  the dev checks) has been run on real hardware only in part: Calibrate Audio, and a dev
  run of an early build with items 1 and 2 only (the user's PC, MME, 2026-09-26); then
  Calibrate Audio and a whole dev run on MME at 200 ms and on WASAPI at 20 and 10 ms
  (2026-09-26, [audio-drivers.md](audio-drivers.md), §7). Not DirectSound, nor the driver
  menus themselves (section 2). Of section 3, only the looks, from cloud screenshots (2026-09-25). None of the lyrics
  items. On the phone, what section 6 lists as tried: Bluetooth only, of the routes.
- **Dialogs that do not fit a phone**: in a window of the user's phone's size (817 x 387
  dp inside its safe area) with the compact layout, What's New does not fit (its minimum
  of 520 x 450 grows with the font, to about 624 x 540), nor About at a 17 px font (537 x
  393), and the Key and Mouse Reference has no parent, so Qt places it. The rest of
  Tony's dialogs fit ([mobile-port.md](mobile-port.md#dialogs)). No cause common to them
  was found; which to fix, and how, is for the user.
- **The dev checks' "not judged" reads Pass.** Items 4 and 12 pass when no look at the
  output lay in a silent gap, with a message that says so, and the report's Totals then
  overstate. Should it count otherwise, as Measured say?
  ([calibrate-audio.md](calibrate-audio.md), §10.)
- **The thresholds** of the sweep finder, the verdicts and the dev checks are starting
  values, to be tuned from the report files of real runs (what to send back:
  [calibrate-audio.md](calibrate-audio.md), §8).
- **After a leap a take's pitch reaches the new note later than the reference's.** The
  pitch HMM moves at most a semitone a frame: the reference's analysis glides across a
  leap and reaches the new note within a hop of where it is sung, while pYIN's own, the
  takes', goes unvoiced over it and comes back two or three hops (12 to 17 ms) later. A
  take sung exactly in time so shows its leaps that much behind the reference's.
  Analysing takes as the reference is, but for the level floor and the voice to follow,
  would remove it: in the pitch lab such a take reaches the latency tests' leap 4.6 ms
  after it is sung, as the reference does, against 16.3 ms. It is the harmonic salience
  that does it; the voiced floor and the voice hold without it gain nothing. But the
  salience tracks a tone whose lowest partials a small speaker lost at the lowest partial
  left, where pYIN's own finds the period: Calibrate Audio's 196 Hz tone through a phone's
  speaker comes out at 588 Hz (`reference_tones_found_without_their_fundamental`, small
  speaker), with or without `commonf0`. Such a take also voices a note after silence
  three hops before it, where the window first holds some of it (`shift_aligns_onset`).
  So takes keep pYIN's own until the salience finds such a period; the latency tests
  compare the two analysed alike (`Analyser::setPlainAnalysis()`).

## Not built

- **No higher or middle voice to follow through a whole song.** The pyin fork follows
  either ([forks.md](forks.md#pyin)), but neither holds through a song: where three
  voices sing, the higher takes the middle one, as it finds no top voice an octave above
  the lowest, and where two sing, the middle takes now one, now the other. On the pitch
  lab's second song the higher kept the top voice in 0.44 of the frames where several
  sang (the lower: the lowest in 0.91). So Analysis > Voice to Follow offers the
  strongest and the lower, and the higher is offered per selection, by the pitch
  candidates and Prefer Higher Voice, where one can see whether it found the voice.
- **An echo canceller ahead of pYIN**: the pitch lab's front end found the wrong delay on
  the second song (0.16 s, where the repeats are at 0.48 and 0.96 s) and made its track a
  little worse. It would need a delay estimate that holds first.
- **FCPE**, a neural pitch tracker (MIT licence, 22 MB of weights, about 500 lines to port
  to C++), did as well as the fork's analysis in the pitch lab (0.96 of sung frames on a
  voice on the test set, 0.92 to 0.97 on the songs), but tracks reverb tails and changes
  voice two or three times a second. A candidate for an optional analysis.
- **Beyond the three drivers** ([audio-drivers.md](audio-drivers.md), §8): WASAPI's
  exclusive mode and WDM-KS, lower still but taking the device from every other program.
- Showing two takes at once, or any comparison of takes other than switching.
- Singing track gain and pan are not saved in the session.
- An old session (before takes) loses its singing track without telling the user why.
- Recording that starts before frame 0 of the reference.
- A Sailfish OS version: researched, not built ([port-sailfish.md](port-sailfish.md)).
- **Nothing follows the pitch vertically**: a pinch keeps the pitch in view while it zooms,
  but playback does not move the range to the phrase playing, and there is no "fit the
  pitch" action. Not asked for.
- **On the phone the screen is kept on only while a check of the audio runs**
  (`AndroidScreen`), not during a take of the user's own: a screen that times out sends
  Tony to the background, which stops the take as Stop does.
- **Lyrics are edited a word at a time, or all together**: the whole song can be shifted
  (Shift-drag, Edit > Shift Lyrics...), but not one line or the words from one on; no
  splitting or merging of words, no editing of line breaks, no syllables (a file's
  syllables are joined into their word). Not wanted for now. Import and Remove are not
  undoable, and a new import replaces the lyrics, edits made in Tony included, without
  asking.
- **Shift-drag in the lyrics' box row is the editor's while edit mode is on**: in
  Navigate mode it is also the pane's "Re-Analyse Area" gesture, which then works only
  above the row. A shift is clamped at the first word reaching 0 and says so only by
  the amount in the status bar (the dialog's) or by the words stopping (the drag's).
- **TTML and LRC only**: no SRT or Moises JSON. Another format is another parser that
  `parseLyrics()` chooses.
- **A take's clipped places are not marked on the coverage strip**: the strip's model is
  the stored coverage, read back from it as it is, so marks there would read as coverage.
  They would need a model and a layer of their own for each take (saved with the session,
  or not), and a style of the svgui fork's to draw them; the status bar says where
  instead ([recording.md](recording.md#the-input-level)).
- **The meter shows peaks, the voice threshold compares a level** (RMS) that a voice's
  peaks stand some 10 dB over: a second bar of that level would show the two on one scale,
  but only the live tracker measures it, and only during a take.

## Weak spots

- **Loop Playback is left on during a take**, unlike Constrain Playback to Selection: a
  take that runs past the end of the reference would hear it start again while the take
  places what is sung after the end. Not tried.
- **Transposed playback has been run on Linux only.** On Windows bqfft and Rubber Band
  share one FFTW as well, and need both halves of `SharedFftw`
  ([architecture.md](architecture.md#the-two-fft-libraries)): not tried there. Whether
  Rubber Band uses FFTW on macOS was not checked: if it does, FFTW's planner is not locked
  there, which is half of what keeps the two from crashing.
- **A change of the key or a level, or a start of playback, can hold the window up** for
  some tens of ms while the music is transposed: the thread that shifts the audio holds
  the play source's lock for the 8192 frames it makes at a time. By the cloud machine's
  figures; not seen.
- **An undo back to where the session was last saved marks it unmodified**, whatever was
  changed since without a command: the alternate pitch track, lyrics imported. Save,
  record, turn the track on and undo the recording: closing the session does not ask, and
  the track is lost. Found by reading (`CommandHistory`), not tried. A change of the
  transposition is kept from it (`MainWindow::backWhereSaved()`), and they could be too.
- After playback the pane's own cache of what it drew holds the translucent note boxes
  painted twice over themselves, darker, until the next zoom or scroll. Seen with the
  offscreen platform, through the window's backing store; whether it shows on a real screen
  is not known. `TestUiChecks::grabPaneRedrawn()` works around it.
- With no audio device at all, "Couldn't open audio device" is shown again for every file
  opened (`MainWindowBase::createAudioIO()` tries each time).
- **The reference's analysis of separated vocals** ([forks.md](forks.md#pyin)) still goes
  wrong in places. Across a leap, and where the voiced floor carries the track from one
  voice to another across a gap, it draws a short line through the pitches between. A
  low voice whose fundamental the separation took away was tracked two octaves up (the
  third song, 57 to 59 s). A rough low note whose partials between the harmonics come
  within about 16 dB of them is tracked an octave down, as pYIN's own analysis does.
  Echoes less than 13 dB below the singing's level are still tracked. A passage sung about
  20 dB softer than the singing of the ten seconds before it is not voiced until those
  ten seconds have passed (in the pitch lab, a phrase 22 dB softer straight after a loud
  one: 0 of 172 hops voiced, against all of them by pYIN's own). The level floor's
  reference counts only sung frames, so rests do not lower it, but a soft passage is
  sung. And on one clean
  voice it does a little worse than pYIN's own analysis (in the pitch lab, 0.984 of sung
  frames on the voice against 0.998, half of it the level floor cutting the quiet ends of
  notes short), which is why takes keep pYIN's own.
- **Following the lower voice** ([forks.md](forks.md#pyin)) needs a second voice 1 to
  9.5 semitones from the track for most of two seconds. A voice an octave below, or one
  that joins for a note or two, is not followed: the track there is the strongest
  voice's. In the pitch lab it kept the lower voice in 0.92 and 0.91 of the two songs'
  frames where several sang, but in only 0.6 to 0.77 where the lower voice was the lead
  itself shifted down a third or a fourth, as loud (the test set), and in 0.77 where it
  was 4 dB quieter throughout, on one of the two synthetic singers (0.99 on the other).
  A reverb tail holding one note under the next can look like a second voice: on the
  one-voice song the gate opened over about 2% of the singing, there without moving the
  track off the voice.
- **If pYIN fails part-way, the live dots wait for ever**: they are removed on
  `initialAnalysisCompleted`, which then never comes.
- **`Analyser::newFileLoaded()` error path for the singing track** (pYIN plugin missing):
  not verified that no layers or models are leaked before the error return.
- **Play Singing Audio pressed during the first take of a song** (no singing track yet)
  does nothing: there is no singing audio to mute or unmute, and nothing is written, so
  the choice is not kept for the next take. During any later take it is kept at once.
- `Analyser::cancelAnalyses()` cannot see transforms whose layers are held only by the undo
  history.
- The dead pane-pruning fallback in `record()` (`m_pendingExtraPanes`,
  `drainPendingExtraPanes()` from `teardownRecordingLayer()`) is kept as a safety net since
  `RecordCreateUnshownModel`; it can go once that has proved itself.
- `Coverage::regionLabel()` gives every region a blank label, for a stock `RegionLayer`
  that printed the value otherwise. With `PlotStrip` it is no longer needed.
- **A word in the first ~30 px of the view is hidden** under the pane's vertical scale,
  which the pane draws over the left edge for its top layer: at the bottom left now, as it
  was at the top. Seen by rendering the window with the view scrolled so that a word sat
  at the left edge: only its last letters showed. With the view at the start, that zoom
  (about 86 px/s) showed 1.6 s before 0 s, so a word at 0 s was clear of the scale, but
  the half of its box before 0 s was under the pale wash the pane draws before the start
  of the reference.
- **The lyrics' layout is a guess at what reads well**: the gap between labels (a sixth of
  the font size), how far a label may move from its box (until its middle would leave it),
  the second row, the bold line starts, the font size and its growth, and the 2 s / 5 s
  caps on inferred ends are all constants to be judged by eye
  ([manual checklist](manual-checklist.md)).
- **Zoomed out, words still go to the second row or are left out**: with the font twice
  the view's at the least, a fast word's label is wider than its box. Rendered with
  made-up but realistic timing (about three words a second) and a 26 px font: one row at
  200 px/s and above, a few words in the second row at 150 px/s, many in it and some left
  out at 100 px/s. Only the word being sung is always drawn.
- **An undo from the keyboard in the middle of a lyrics drag can leave the word twice**:
  once the word has moved, undoing an earlier step of the same word (Ctrl+Z with the
  mouse button still held) removes the word as that step left it, which is not in the
  model, and adds the old one back beside the moved one. The word the drag made is still
  there, so the drag's own check does not see the change. There is no hook before an
  undo to end the drag first. A Shift-drag sees any change and is dropped, but an undo
  in the middle of one acts on words the drag has moved and the history does not know
  about, so it can leave a word twice in the same way.
- **The first click of a double-click on a word moves the playback cursor** there, as
  any click does; only the second is the editor's. Accepted for now.
- **A double-click the pane handles itself** (edit mode off, or between words in edit
  mode) can open the edit dialog of the pitch point under it: upstream Tony's Navigate
  mode, not new, but easier to meet now that double-clicks are in use there.
- **Lyrics steps left on the history after Remove Lyrics or an import do nothing** when
  undone or redone: their model is gone (the command logs a warning). The menu still
  offers them.
- **Pane 0 of a reference has no context-help connection**: only `newSession()` connects
  its pane to the status bar, so the pane's own help never shows there; the lyrics editor
  sends its help itself and clears it on leaving the row.
- **Right after `closeSession()`, Show Lyrics and the alternate pitch actions keep their
  enabled and checked states** until the next reference or session opens: nothing there
  calls `updateLayerStatuses()`. Show Lyrics then does nothing when chosen.
- Untested by any suite: removal of dots placed before the latency was measured; the
  deferred and error paths of the dot teardown; `ContinuousSynth` deletion in the svapp
  fork; the 30 s give-up of `waitForRangedAnalysis()`; `commitData()` relocating takes on
  Windows (the test runs elsewhere only); the two other ways `MainWindowBase::record()` can
  fail; the device opened again with input for the first take (svapp's `record()`, in the
  application's `AUDIO_PLAYBACK_NOW_RECORD_LATER` mode) and given the master volume there,
  since the test window's device is duplex from the start.
- **Closing the session during an ordinary take, then pressing Stop, hung** (seen once,
  2026-09-26, while testing the audio check; not looked into). `closeSession()` stops a
  check's take through the Stop path, but not the user's own.
- **With `--no-sonification`, hiding the pitch track or the notes crashes**:
  `showPitchToggled()` and `showNotesToggled()` keep the Play button's state before they
  hide, and there is no Play button (`m_playPitch`, `m_playNotes` are null). Showing one
  there that the settings keep hidden switches its sonification on, over the command line,
  and writes that to the settings: the Show toggles bring Play back as it was
  (`MainWindow/playpitchwas`, on if never kept). Neither is new; not fixed.
- **At a device rate other than the reference's playback goes out about 53 frames late**
  (1.1 ms at 48 kHz): bqaudioio's resampler holds it back by that much and reports nothing.
  A round trip measured by Calibrate Audio includes it; takes placed with the reported pair
  land that much late ([recording.md](recording.md#a-device-at-another-rate)). A singing
  track loaded at another rate, and a session loaded without its reference, are in
  [takes.md](takes.md#known-limitations).

### Android and touch

The platform's own limits are in [port-android.md](port-android.md#known-limitations).

- **The GUI thread is at about 70 % of a core during takes on the phone** (the live dots'
  log line). The dots keep up, as they are handed over in batches, but little is left.
  Measured on the cloud machine at the phone's pixel ratio, most of a take's GUI time went
  to the pane's paints: the strip under the play pointer (about 50 a second) and
  `TimeValueLayer`'s cost per point, which an svgui change could cut
  ([forks.md](forks.md#changes-considered-but-not-made)). Plot Size above 100 % makes the
  pitch layer's paint slower still (pens wider than a pixel).
- **What transposing the music costs a phone has not been measured.** A stereo track takes
  3 to 14 % of a core of the cloud machine, the most two octaves up, so the reference and
  background music at most about a quarter of one, on the thread that fills the play
  source's buffers. On a phone several times slower, two may be more than that thread can
  keep up with: playback then breaks up, and what a take records after a break is late.
- **On the phone's bottom toolbar, opened out by its »**, a row can end between a group's
  label and its buttons ("Background:", at the phone's width with Linux's fonts), and 8vb
  and 8va are 21 to 24 px high, less than the buttons with icons: small for a finger.
- **No touch margin around the song scroll bar's thumb**: a press counts as on the thumb
  only within its drawn edges, and the thumb is 16 dp at its narrowest, so a finger just
  beside a thin thumb centres the panes there instead of grabbing it.
- **The song scroll bar ends with the reference**: with the panes past the reference's
  end (a take longer than the song), the thumb stays at the strip's end.
- **The vertical zoom moves in steps near its narrowest**: the range is svgui's
  spectrogram's, kept in whole Hz ([forks.md](forks.md#changes-considered-but-not-made)).
  A two-finger drag up the pane may also scroll the pane stack, if it can scroll; not
  seen.
- **The first Record press holds the GUI thread for up to a second**, as the device is
  opened again with its input, and its streams run until they can be measured; so does
  every reopening.
- **A figure calibrated before every callback read all the input** may be off by up to
  one burst (about 2 ms): calibrate again with a build that reads it all.
- **Lyrics files, layers and exports are not adapted to the phone's picker**: Import and
  Export Lyrics use Qt's file dialog with name filters, which Android turns into types by
  which a provider may grey `.ttml` and `.lrc` files out, and read and write the picked
  URI through Qt's content file engine, which fails for names with parentheses; layer
  import and the exports go through svgui's dialog the same way. None of it has been
  tried on the phone.
- **Audio copied in** (from a cloud app, or without All files access) stays in
  `imported/` in Tony's storage, which nothing empties; Save in Audio Path then saves the
  session there too, where only Tony can reach it.
- **Before Android 11** there is no All files access: no session opens or saves in place.
- **The SDK's platform and platform tools are not pinned** (`sdkmanager` takes their
  newest revision), and an APK from a cloud session has a lower version code than one
  from CI (a session's clone is shallow), so it installs over one from CI only after
  uninstalling it, which loses Tony's settings and log
  ([building.md](building.md#building-for-android)).
- **Audio Input Device on the phone has not been tried**
  ([port-android.md](port-android.md#choosing-the-input)): whether an input opened by its
  id (`setDeviceId()`) keeps the low-latency path, whether the Pixel lists several built-in
  microphones (the menu offers the first), whether a USB receiver keeps MMAP (AOSP's
  generic USB policy has none), and what unplugging the receiver during a take does (its
  stream is disconnected; the take should stop as Stop does, and the device open again
  on the phone's choice with a notice). Whether the Pixel runs the default audio policy
  engine is not known either.
- **The phone's notice that the input chosen is not plugged in** holds the status bar for
  8 s, over a take's time and notes. A longer take hears of it only at its start.
- **Input Channel on the phone has not been tried**: whether the Pixel's audio HAL
  averages a two-input USB interface into the mono input Tony asks for (likely, from
  Android's source, but the HAL is not public), and whether the input opened at the
  device's own channels, for one input chosen, keeps the low-latency path
  ([recording.md](recording.md#input-channels); the checklist's section 7).
- **Touch on a Windows touch screen** has not been tried: Windows makes its own mouse
  events from touches, and its own right click from a press and hold.

### Calibrate Audio and the dev checks

The reasons are in [calibrate-audio.md](calibrate-audio.md), §10.

- **Restart jitter.** Each start of the stream moved the offset between input and output
  by up to about 8 ms either way on the user's PC, on MME and WASAPI alike, and items 1,
  2, 7 and 13 failed on it. The stream is now kept running between takes on desktop
  ([recording.md](recording.md#latency)), and on WASAPI at 20 ms, with the microphone and
  the headphones on two sound cards, takes drift and slip within 10 ms and pass at ±6 ms
  when Calibrate Audio lands in the middle of that window (two runs of three; the user
  took that as good enough); each slip is a period of silence in the playback, about
  every 100 s
  ([audio-drivers.md](audio-drivers.md), §7). Opening the device again (a driver,
  latency or device chosen, a device menu opened, Tony started again) still moves the
  alignment, so a figure kept from an earlier session is up to about 8 ms off: calibrate
  at the start of a session. On the phone a resume after two idle minutes moves it as
  well. And the microphone shows as in use from the first take until Tony quits on
  Windows, and on the phone until the device idles or Tony goes to the background.
- **Through Bluetooth on the phone the takes drift** against the reference by about 1 ms
  a minute (+0.1 to +1.5 ms over 81 s of a dev run, the output on Bluetooth and the input
  on the phone's microphone, two clocks). A take of ten minutes or more would show whether
  it goes on growing, which would move the end of a long take off, or corrects itself.
- **Leaving Tony during a run on the phone** (the power key, a call, another app) stops
  the take being recorded, as Stop does, and holds the event loop until Tony is back: the
  run then ends wrongly. The screen is kept on during a run, so a screen timeout does not
  do it.
- **A round trip is kept per driver, not per latency**: after a latency change the kept
  figure is used unless the latencies the device reports moved by more than 1 ms. And
  before a device's first take, the menu line, Forget Measured Latency and the dialog
  do not know its rate: with figures kept at two rates for the devices they look at the
  session's, and may show the driver's figure although one is kept
  ([audio-drivers.md](audio-drivers.md), §8).
- **The menu line before the first take** compares the output latency the device reports
  while open for playback only with the duplex stream's at the check: a real device that
  reports them more than 1 ms apart has the line say "out of date" from the first file to
  the first take. The fake is duplex from the start; not yet tried on a real device
  ([manual checklist](manual-checklist.md), 2.6).
- **The check plays at the master volume**, which is kept between launches: a fader left
  low is low in the next launch's check too.
- The runner allows the reference's analysis 60 s (`kReferenceTimeoutMs`); the 4-minute
  song's took 10.4 s on the cloud machine, so a PC six times slower ends the dev run at its
  first stage. On Android every analysis limit is four times as long
  (`kAnalysisTimeFactor`): a guess at a phone three to six times slower than the cloud
  machine, not measured on one.
- The countdown at a punch-in 1 s into the song with a 3 s pre-roll reads 1, 2, 1: it is
  shown before the round trip is known.
- Live dots trail the cursor by about the round trip (and 40 ms more on the fake): the
  cursor runs with what has been recorded.
- **The live dots' own level floor is fixed at −60 dBFS**, which keeps out the room noise
  that failed item 3 on the user's run of 2026-09-27 (−66.5 dBFS, 25 dB below the quietest
  dot on a tone). A microphone noisier than −60 dBFS still gives dots in silence, unless
  the user sets the voice threshold over its noise
  ([recording.md](recording.md#the-live-tracker)). The checks' takes record with the
  threshold Off. A microphone that hears the speakers quietly, as a headset's held to an
  earcup did, has the dev reference's tones under the floor: item 3 then draws no dots,
  and says so ([calibrate-audio.md](calibrate-audio.md), §7).
- Items 3 and 5 judge the fresh punch-ins only. Item 14 cannot see an overwrite question,
  which `record()` would ask before the observer starts.
- Not in the dev run, of what the retired `test-tony-device` did: a take with no lead-in
  and not into a selection, stopped by hand; "no dialog" over every take (item 14 watches
  two stages).
- Every take logs "No such signal sv::WritableWaveFileModel::aboutToBeDeleted()", from the
  svapp fork ([forks.md](forks.md), known defects).
- The calibration's result page does not give the noise floor (Check Input Level does);
  it gives the microphone's input, and offers to choose it.

### Input channel and input level

The design is in [recording.md](recording.md#input-channels) and
[recording.md](recording.md#the-input-level).

- **The numbers are starting values**, chosen without the user's devices: a clip is 3
  samples in a row within 0.01 dB of full scale; the meter's bar and hold fall at 20 dB a
  second, the hold after 1.5 s; Check Input Level reads 2 s of silence, aims peaks at
  −10 dBFS, calls a gain within 2 dB right, and suggests a threshold 5 dB over the noise's
  peaks; an input carries the microphone within 20 dB of the louder. Each is argued for
  there; none has met the HS2 and the AI-Micro yet (the checklist's section 7).
- **The take's scan runs on the GUI thread at Stop**, after the splice: a read of what went
  into the take, a block at a time. Not timed on the phone.
- **On a phone, before its input is open**, Input Channel applies to the input device
  chosen, if it is plugged in, else to the input the driver last recorded from: a guess,
  as `LatencyCalibration::onlyRecordDevice()` is for a measured round trip. The menu's
  first line names it.
- **Choosing an input on a phone opens the device again** while its input is open, which
  moves the alignment, and the input then opens with the device's channels, which puts a
  kept round trip out of date: calibrate again after choosing.
- Untested anywhere but on the phone: `OboeAudioIO` opening its input at the device's own
  channels, and Check Input Level asking for the microphone first.

### Replace Take Audio from Recording

The design is in [takes.md](takes.md#replace-take-audio-from-recording).

- **Not tried on a real transmitter's recording.** The figures are the tests' synthetic
  singing: the same singing reads 0.997 to 0.9999 alike, another singing of the song 0.20.
  Whether a receiver's audio and its transmitter's own recording read as alike (the
  receiver may process what it sends on: a high-pass, GainAssist), and where 0.5 sits
  between them, is for the checklist's section 8. So are the other numbers: a dropout is
  5 ms or more under −100 dBFS; another session is 0.1 s of loud 20 ms windows unlike,
  ended by 0.1 s alike; where a range is not found as a whole, a session of its own is
  four quarter seconds in a row alike.
- **A dropout the receiver hides** other than with silence (repeating, fading) is not
  left out of the comparison, and reads as less alike; one of 0.1 s or more reads as
  another session, which is left as the take has it, not replaced.
- **The two ends drifting apart is reported, not put right**: the audio is not
  stretched, as asked, so a take whose ends lie 4 ms apart keeps each end up to 2 ms off.
- **A punch-in shorter than half a second** is told apart (from 0.1 s) and left as the
  take has it: too short to be looked for on its own.
- **A punch-in that holds the range's loudest half second** is where the search starts:
  the range is then found unlike it, and refused unless the punch-in is a second or more,
  four quarter seconds alike, which is split off and the rest looked for. A singer who
  punches in louder than before meets this. Anchors in several parts of the range, the
  offset most of them agree on taken, would not.
- **One take file is written per stretch replaced**, on the GUI thread, each a copy of
  the whole take: 115 MB for a five-minute take at 48 kHz in stereo, ten times over for
  ten stretches. The files between go at once, but the time stays. One pass would do: a
  `TakeAudio` call taking every stretch as a patch, each with its own source file,
  offset and gain, which would also do away with the extract step and its files.
- **The whole recording is read** for its level, and the take's range is held in memory:
  how long a long recording takes on the phone has not been timed.
- **A punch-in is tested only in the core**, on synthetic takes: the app's test records
  a take of one session.

### The voice threshold

The design is in [recording.md](recording.md#the-live-tracker) and
[takes.md](takes.md#the-voice-threshold).

- **Only ranged runs are gated.** Load Singing Track's first, whole-file analysis is not
  (Analyse Now of it is), nor is a recording made with no reference, which becomes the
  session and is analysed whole ([takes.md](takes.md#known-limitations)).
- **The gate runs on the GUI thread**, in the merge: 136 to 150 ms for 90 s of stereo take
  in `test-tony-app` on the cloud machine, most of it `level()`. Analyse Now of a take
  that covers a whole song holds the window for a few hundred ms.
- **Inside `test-tony-app`, `level()` ran five times slower than in a program of its
  own**: 7.5 µs against 1.4 µs for 1024 frames. A `vzeroupper` before it brought it back
  to 1.3 µs, so something in the process leaves the upper halves of the AVX registers
  dirty, which slows every SSE loop without VEX encoding that runs after it. Which library
  does it was not found. It may slow the live tracker's YIN in the application as well;
  with the state clean the gate would take about 50 ms per 90 s.
- **The menu's status tip is one line**, all the status bar shows, and a narrow window
  cuts it short; the Record menu shows no tooltips. How to choose a threshold, and that
  it applies from the next take and to recorded takes through Analyse Now, is in the
  README only. On a phone nothing explains the entries, unless touch shows the status tip
  (not checked).
- **Greyed out while an audio check runs** is tested only during one of the check's takes,
  as for the driver menus; nothing checks it between the check's takes.
