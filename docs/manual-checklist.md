# Manual checklist: what no automated test can tell

The suites run against a fake audio device and an offscreen window. Most of what used to
be on this page is now checked automatically:

- **`TestUiChecks`** (in `test-tony-app`) shows the real window, drives it with key
  presses, mouse gestures and its own dialogs, and judges pane 0 by the pixels on the
  screen. Each of its tests begins with a comment `// Checklist:` quoting the item it
  replaced; `grep -n "Checklist:" main/test/*.h` lists them. With `TONY_TEST_SHOT_DIR` set
  it saves what it looked at as PNG files.
- **Calibrate Audio**, carrying on into the development checks, tries the real device in
  the app itself: section 1.

What is left needs a real device, real ears, or a decision. When an item has been checked,
note the date and the result next to it; when a change touches an area, the items of that
area are what to ask the user to try. Launch with `.\build.bat run`.

## 1. The device check: Calibrate Audio with the dev checks

Once per machine and driver, and again for each output device sung with (Bluetooth
headphones have a latency of their own). It covers: latency on this machine; several
recordings in one take, each in time; nothing of the take coming back out of the speakers;
how long Stop takes on a four-minute song; live dots from whichever input the microphone
is on; and a device that records nothing. Besides those: recording over part of a take,
the lead-in, the pre-roll near the start, two takes meeting inside a note, and Record into
Selection stopping by itself.

It calibrates, then records test references of sweeps and tones through the air, placing
the takes with the round trip it has just measured, for the run only: a four-minute song
with two takes far apart, then a shorter reference with punch-ins, a re-recording over one
of them, a take near the start and two takes that meet. It finds each sweep in the take's
file, and compares the take before and after each punch-in.

1. A development build: any build type but `release` (`build.bat` builds
   `debugoptimized`).
2. On Windows, choose the driver and the latency under **Devices > Audio Driver** and
   **Audio Latency** (section 2). Then the devices under **Devices > Audio Output
   Device** and **Audio Input Device**, which list that driver's (or leave the system
   default): the run records with them, as any take does.
3. With wired headphones, hold one earcup against the microphone, off your ears; with
   speakers, a moderate volume and the microphone where it hears them. A quiet room. A
   headset's microphone needs the earcup right against it: item 3 needs the tones over
   the live tracker's floor (−60 dBFS) where they reach the microphone, and when they
   were under it, it says so and gives their level.
4. **Devices > Calibrate Audio...**, with **Run the dev checks after calibrating** on (it
   is by default), then **Start**. A few minutes; leave the window alone meanwhile (Cancel
   stops the run). The dev checks run only after a calibration that can be used (verdict
   Ok or Unsteady, whatever the device's rate). No signal, or a fading one,
   means the microphone did not hear the sweeps, or Windows' audio enhancements took them
   out. The stored latency changes only through **Use this latency**.
5. The report is on the dialog's result page and in `DevChecks.txt` in Tony's application
   data folder (`%APPDATA%\sonic-visualiser\Tony` on Windows). The test session is saved
   beside it in a `dev-checks-<n>` folder and left open, to be looked at and played.

**On the phone** (every APK is a development build), the same with these differences:

- There are no device menus: Tony uses whatever route the phone has, and Calibrate Audio
  keeps a figure for each. Plug in what you will sing with first; the first page names
  the route once a file is open.
- The loop: wired headphones with one earcup held to the phone's microphone (usually at
  its bottom edge), off your ears; with Bluetooth earphones, an earbud held there; with
  nothing plugged in, the phone's own speaker and microphone, lying in a quiet room. A
  headset with a microphone of its own records from that microphone: hold the earcup to
  it.
- Allow the microphone when asked. The screen stays on while the run lasts; do not leave
  Tony meanwhile (the power key, a call, another app), which ends the run wrongly.
- While it runs the dialog shrinks to a bar in the status bar; a tap on it opens the
  progress page again, with Cancel.
- `DevChecks.txt` cannot be reached on a phone: **Save Report...** on the result page saves
  the result and the dev checks' report through the file picker (**Copy** takes them too),
  and **Help > Save Log...** saves the log. Send both.

The report's header names the devices, the driver and the latency asked of it, the audio
drivers built in, the playback and record latencies the device reports, and the round trip
used. Then, item by item:

- **1** `latency_on_this_machine`: where each sweep of each punch-in landed against the
  reference, in ms (+ is late), within ±6 ms; the same after saving and reopening.
- **2** `several_phrases_in_one_take`: each punch-in's median offset and measured start
  gap; every punch-in of one take within ±6 ms.
- **3** `live_dots`: the dots drawn in each punch-in (more than 10, lying on the reference's
  tones), and how far they trail the cursor, median and spread.
- **4** `nothing_of_the_take_in_the_speakers`: a second arrival of the sweeps (the input
  played back out and heard again), and the loudest output while the reference is silent;
  it passes with neither.
- **5** `mic_on_input_2`: each input's peak, and which one carries the microphone. Judged
  only when that is input 2, where the dots must still be drawn; measured otherwise. With a
  stereo interface, run it once with the microphone on input 2.
- **7** `record_from_a_position`: a re-recording's placement; the take's audio outside its
  range the same bit for bit, its pitch and notes beyond ±0.25 s unchanged.
- **9** `stop_on_a_long_song`: the whole song's analysis time, and each punch-in's time
  from Stop to its pitch merged, which must be under half of it.
- **10** `the_joins`: where two punch-ins meet inside a held tone, the step in the samples
  (dB), the largest gap in the pitch, and one note across the join.
- **12** `nothing_heard_or_changed_in_the_lead_in`: the output in the silent gaps of a
  re-recording's lead-in, and the take before the punch-in unchanged; "not judged" when the
  window stalled over every gap.
- **13** `pre_roll_near_the_start`: a punch-in at 1 s asking for a 3 s pre-roll: playback
  from the song's start and never before it, a countdown no longer than the lead-in there
  is, and placement.
- **14** `record_into_selection_stops_by_itself`: how far past its selection each take
  recorded before it stopped itself, the coverage it added, and no dialog during it.

**What failed before the stream was kept running, and why.** Every take restarted the
audio stream, and each start moved the offset between input and output by up to about 8 ms
either way (13 ms on MME at first), on MME and WASAPI alike, while the sweeps within one
take agreed to 0.3 ms; the start gap does not see it. No one round trip then placed every
take within ±2 ms: items 1, 2, 7 and 13 failed. Item 10 shows two punch-ins that landed
apart only in its number "second punch-in against the first": the join is a 10 ms dip,
which hides a jump. The stream now runs on between takes, from the first take until the
device is opened again, so a calibration and the dev run after it share one alignment.
With the microphone and the headphones on two sound cards that alignment still drifts, and
slips back by a period, which the headphones hear as a period of silence: takes lie within
10 ms of each other, and items 1, 2, 7 and 13 allow ±6 ms
([audio-drivers.md](audio-drivers.md), §7). A run that fails them by a few
ms more was likely calibrated near a slip: calibrate again.

**The alignment moves when the device is opened again**: choosing a driver, a latency or a
device, opening either device menu (which opens the device again to list what is connected
now), and starting Tony again. A figure kept from an earlier session is therefore up to
about 8 ms off: calibrate at the start of a session, with **Use this latency**, for the
best placement, and do not open the device menus between the calibration and the run or
the singing. Windows shows the microphone in use from the first take until Tony quits.

**On each driver (Windows).** Runs 1 to 3 were made on 2026-09-26; their results, and the
default they decided, are in [audio-drivers.md](audio-drivers.md), §7. The same setup each time, wired
headphones with one earcup against the microphone:

1. **MME at 200 ms**: what Tony has always asked for.
2. **WASAPI at 20 ms.**
3. **WASAPI at 10 ms.**
4. **WASAPI at 20 ms again**, with a build that keeps the stream running between takes:
   Calibrate Audio carrying on into a whole dev run, as the others. Made twice
   (2026-09-26 and 2026-09-27): items 1, 2, 7 and 13 pass at ±6 ms.

Each is steps 2 to 5 above, with that driver and latency and the devices chosen under it:
Calibrate Audio carrying on into the dev checks. After each, select and copy the result
page's text, and copy `DevChecks.txt` to a name that says which run it was
(`DevChecks-wasapi-20.txt`, say): the next run writes over it. Send back each pair,
and whether anything crackled or dropped out during a run. Press **Use this latency** on
the driver and latency you will sing with: the figure is kept for that driver only.
Runs 1 to 3 were before the stream was kept running between takes, run 4 after, three
times. Its second time failed item 3 on four dots from the room's noise, which the live
tracker's level floor (−60 dBFS) now keeps out; its third passed item 3, and failed items
1 and 2, calibrated near a slip. The user took that as good enough (2026-09-27). Not
tried: a run with the microphone and the headphones on one sound card, which should
neither drift nor slip; and, on two cards, whether the playback's gap at a slip (about
every 100 s once a take has been made) is heard.

With the HS2 on the AI-Micro (section 7), on 2026-10-06, the PC's run and the phone's
passed every item but 3, which drew no dots on the PC and a few on the phone, more than
half of them off the tones (the first of each an octave low): the tones reached the HS2
at about the tracker's floor ([calibrate-audio.md](calibrate-audio.md), §14). **To
try**: the run again with the earcup right against the HS2 and the volume up, or the
AI-Micro's gain raised (in RØDE's software). Item 3 now gives the levels the tracker met,
and should pass once the tones are well over −60 dBFS.

A device that opens but delivers nothing ends the run with "The audio device delivered no
input" once the take's lead-in and range and 2 s more have gone by without one frame, and
leaves no take; a device that cannot be opened ends it with "The take did not start".
`TestAudioCheck` checks both on the fake device.

User's PC, 2026-09-26 (MME, wired microphone and headphones, one earcup to the microphone):
Calibrate Audio measured 301 and 295 ms, verdict Unsteady; with the microphone between both
cups, Scattered. A dev run with items 1 and 2 only: round trip 303.5 ms, the two punch-ins
at +0.6 and -12.9 ms, the sweeps of each within 0.3 ms. **The whole dev run not yet.**

Cloud run, 2026-09-25 (Linux, no sound card, with the test executable this replaced): with
no device at all Record does no harm and the next file is analysed (the "Couldn't open
audio device" warning comes back once per file opened); with a device that opens but
delivers nothing the take is dropped quietly, no harm.

## 2. The audio driver and latency menus (Windows)

Only on Windows, where the menus are shown. The design is in
[audio-drivers.md](audio-drivers.md).

1. **The first start** with a build that has them: **Devices > Audio Driver** lists MME,
   DirectSound and WASAPI with WASAPI ticked, and **Audio Latency** lists 10 to 200 ms with
   20 ms ticked. (A driver chosen before, in an earlier build, stays ticked instead.)
   **Audio Output Device** and **Audio Input Device** tick the devices chosen before. One
   shown as "(not connected)" is a name the driver does not have: its default device is
   used instead, until the device is chosen again from the list. The line under Calibrate Audio reads "Latency: driver's
   figure, …": a round trip measured before is not carried over, so calibrate again.
2. **WASAPI lists its own devices.** Choose WASAPI while the reference plays: playback
   stops. The device menus now list WASAPI's names, whole, with (System Default) ticked.
   Choose the headphones and the microphone, play and record a short take: sound comes
   out, and the take sits in time by ear. Back to MME: MME's choices are ticked again.
3. **A latency change opens the device again.** On WASAPI choose 20 ms, then 10 ms: each
   time what was playing stops, and the next play and take work. Note the figure in
   "Latency: driver's figure, …" at each latency, and whether 10 ms crackles.
4. **Greyed out during a take**: while recording, and while Calibrate Audio runs, Audio
   Driver, Audio Latency, Audio Output Device and Audio Input Device cannot be opened, and
   O does nothing; after the take they open again, and the take plays back whole.
5. **The reports name the driver.** Calibrate Audio's first page and its result page
   show "Driver: WASAPI"; `DevChecks.txt` has "Audio driver: WASAPI" and "Latency asked
   for: 20.0 ms" under the devices at its head.
6. **After Use this latency on WASAPI** the latency line gives the measured figure. Quit
   and launch Tony again (`.\build.bat launch`): the line gives the same "measured N ms,
   date" before any file is opened, with a file open, and after the first take; so it
   does after the driver is chosen again. If it reads "(the measured one is out of date)"
   with a file open and "measured" after the first take, the device, open for playback
   only, reports another output latency than it did at the check: note both lines
   ([audio-drivers.md](audio-drivers.md), §8).

Not tried yet.

## 3. Still by hand

1. **A device in use**: another program holding the microphone exclusively. Record does
   nothing harmful, and the next file opened is analysed as usual.
2. **The practice loop**, the one this is all for: select, Record, hear the lead-in, sing,
   and be back with nothing to press; Play hears it, and it sits in time by ear. Is
   anything else needed to make repeating that pleasant?
3. **Is a 3 s pre-roll right, and is the countdown readable while singing?** (QSettings
   `MainWindow/prerollseconds`; there is deliberately no UI yet.)
4. **Looks**, from the screenshots (`TONY_TEST_SHOT_DIR=../tmp/shots` on a run of
   `test-tony-app`) and in the app: the band along the bottom over waveform and dots; the
   faded and dark brown of the alternate pitch track and the `8vb` / `8va` buttons (in the
   `alternate_pitch_track_colours-window` shot).
   Cloud review, 2026-09-25: the band is a clear orange strip over the grey waveform at
   every zoom; faded brown reads as secondary to the black reference; during a take the
   reference pitch is hidden, so dark brown only has to stand out from the dots, which it
   does.
   The bottom toolbar: on Linux, offscreen and with three fonts (2026-12-23), all of it
   fits from a window about 1250 to 1410 px wide on; in a narrower one its last buttons go
   behind the » at its end. On Windows it has not been looked at: at the window size and
   the display scaling you use, is anything behind the »? As the window gets narrower the
   gaps between the groups close first: are the groups still told apart then?
5. **Take operations clear the undo history with no prompt** (all but Rename): acceptable
   in use?
6. **Log out with unsaved takes** on Windows: its test does not run there, because
   `commitData()` writes into the real profile. Afterwards `~/.sv1/tmp-*.ton` is on the
   Recent Files list, opens, and its takes play.
7. **Live dots on this machine**: during a take the dots keep up with the cursor and grow
   smoothly, and neither they nor the cursor stutter, in a maximised window. None appear
   between phrases, and none are lost on soft singing: with Voice Threshold Off the
   tracker ignores only what is quieter than −60 dBFS.
8. **The bottom bar after a relaunch.** With a song open, a take recorded and background
   music loaded (File > Load Background Music...), set each of these away from its
   default: the reference's Show and Play toggles (hiding a track also stops its Play,
   and showing it brings Play back as it was), Show Singing Pitch Track, Show Singing
   Notes and Play Singing Audio; the level and pan of the reference's audio, pitch track
   and notes (the wheel, Ctrl with the wheel for the pan, or a click, which pops both
   up); the master volume fader on the Playback Controls bar; Mix Background Music, its
   level and pan. Change the playback speed, Loop Playback and Constrain Playback to
   Selection too. Quit (the session need not be saved) and launch again (`.\build.bat
   launch`, or `run`). Before any file the fader, and Mix Background Music and its level
   (greyed out), are as left. Open the song's audio file, not a session (File > Open
   Recent): the reference's toggles, levels and pans are as left, though a new file's
   tracks are made at fixed levels, playback sounds as it did, the master volume
   included, and nothing moves on its own once the analysis is done. Record a short take:
   after it the singing toggles are as left. Load the background music again: mixed or
   not, at the level and pan left. A session opened shows the reference's the same,
   whatever levels it was saved with; background music saved in a session comes back
   as the session has it (item 9). The speed dial, Loop and Constrain are back at their
   defaults on purpose: they belong to a song or a moment.
9. **Background music in a session**: load it, turn its level down, save, close and open
   the session: it plays with the reference at that level, and during a take. Move the
   music file and open the session again: Tony asks where it is, and Locate file... finds
   it.
10. **Music on speakers: Record > Voice Threshold.** With the reference or the
   background music on speakers, at the volume you sing with, and the threshold Off:
   record the music alone, not singing, and see its dots and, after Stop, its pitch.
   Raise the threshold a step at a time, recording the music alone each time, until the
   music gives no dots. Then sing, close to the microphone: the dots appear where the
   voice is and not between phrases, and after Stop the pitch and notes are only where
   the voice is, not where the music played alone. Is the voice well over the threshold
   with this microphone, and is soft singing kept? Then lower or raise it and choose
   Analysis > Analyse Now!: the take's pitch and notes change to match, and Play still
   plays what was recorded, the music included. The menu cannot be opened during a take.
   Then Record > Check Input Level with the music playing in its silence: is the
   threshold it suggests over the music, and under soft singing?
11. **Hovering over notes.** Open a song, drag a selection and click away from it, then
   hover over the reference's notes inside and outside where it was: the box at the top
   right gives each note's time, pitch and duration, and the note is lit up with its
   frequency and duration beside it. Record a take and do the same over the reference's
   notes and the take's, where one lies above the other, and with the alternate pitch
   track on; with the Edit tool (2) only the take's notes are lit. With a long take in
   view, does the pane keep up with the pointer on a note of the reference, while
   stopped and while playing?
12. **The window after a restart** (Windows). Maximise Tony, quit and start it again: it
   comes back maximised, all of it on the screen. Restore it to a smaller size, move it,
   quit and start: it comes back there, as large. With two screens, closed on the second
   it comes back on the second. The first start of a build with this has nothing kept,
   and opens at its first-time size once.
13. **Switch to Previous Output Device (O)**, with headphones and speakers. Just after
   starting, O does nothing. Choose the headphones under Devices > Audio Output Device,
   then the speakers: O plays through the headphones again and O again through the
   speakers, the status bar naming each. Record after switching back to the headphones:
   the take sits in time by ear, as before. During a take O does nothing.
14. **Edit > Configure Hotkeys.** Give Play / Pause the key P and press OK: P plays and
   Space no longer does, and Help > Key and Mouse Reference lists P. Give Loop Playback the
   key S: both rows turn red, a line names them, and OK is greyed until one is changed.
   Quit and start Tony: the keys are as they were left. Restore Defaults, then OK, puts
   every key back. A key typed with AltGr on the Finnish keyboard: is it taken, and does it
   work? Is the dialog's size and wording right?
15. **The voices of a song with harmonies.** Open a song whose vocals have a harmony
   part. While it is analysed, Edit > Prefer Lower Voice and Prefer Higher Voice are
   greyed out; once it is done, select a passage where two voices sing and show the pitch
   candidates: they are there at once, an orange line on each voice. Choose Higher and
   Choose Lower Pitch step between them, and Prefer Lower and Higher Voice put each voice
   into every selection. Do they hold the voice you hear, where the harmony comes in and
   where the two cross? Save, close and open the session: the candidates are there at once
   again. The analysis takes a quarter to a third longer than before (the log's "voice
   tracks are made" line comes with its end).
16. **The takes folder of a synced song.** First, with every machine synced and Tony
    closed everywhere, run `python tools/remove-unused-take-audio.py <songs folder>` once:
    does it list only old `take-*.wav` files, and is each song's current take still there
    after it deletes them? Then open a song, record into a take a few times, save, record
    again, save, and look in `<song>.takes` before and after closing Tony: before, the
    file the song was opened with and the first save's are there too; after, one file per
    take. Open the song on the other machine once the sync is done: only those files come
    down, and every take plays. Then copy the song's `.ton` in the file manager (`<song> -
    Copy.ton`), record into the song and save it, and close Tony: the file the copy names
    is still in the folder, and the copy opens with every take playing.
17. **Transposing the music**, by ear, with a real song and its background music: − and +
    after "Transpose:" in the bottom toolbar, or Takes > Transpose. It has been run on
    Linux against a fake device only.
    - At +1, +5, −5 and +12: is the pitch right, and does the music sound good enough to
      sing to, voices and drums alike? And how is it at −12, +24 and −24, the furthest it
      goes?
    - Play starts as promptly as in the song's own key, from the start of the song and
      from its middle.
    - Change the key while it plays, and while a selection plays in a loop; move the
      reference's level too. The change is heard within a moment, with no gap, no click
      and nothing repeated. (A small click where a loop goes back to its start would be an
      older fault: [forks.md](forks.md#known-defects-in-the-forks-not-fixed).)
    - Record a take at +1 and play it back: it lines up with the music as takes in the
      song's own key do, and the voice sounds as it was sung. Switch between it and a take
      at 0: the music follows. Save, close and open the session: each take has its key.
    - The black pitch track, the notes and the spectrogram move up and down with the
      music, and the scale along the left stays: do they show what you hear, in each take
      as you switch between two in different keys? Drag a note and outline a region with
      Shift held, transposed: both act on what is under the pointer.

## 4. Lyrics

1.  **Legibility**: the words, dark on light boxes along the bottom of the pane, are
    readable over the waveform, the pitch tracks, the alternate pitch track and the live
    dots low in the range. The waveform is pale grey (225, 225, 225) while the lyrics are
    on show: faint enough for the words, still enough to see where the singing is? Where
    a word is longer than its box it runs over the box's edges with a light halo: still
    readable over the waveform, and still clearly that box's word?
2.  **Box edges and rows** at the zoom used while singing: each box's edges are the
    word's start and end, never widened, and words next to each other share an edge. Do
    the words stay in one row, and is the space between two labels enough to tell them
    apart? The font grows as you zoom in (twice the usual size up to four times, never
    more than an eighth of the pane's height), more slowly than the boxes: does zooming in
    put the words that were in the second row back in the first?
3.  **Density**: zoom out until words go to the second row, above the boxes, and then
    drop out (their boxes stay; the highlighted one's word is still drawn) and back in
    (they return). At the zoom you sing at, how many words leave the first row on a fast
    song?
4.  **Bold line starts**: do they read as the start of a phrase, or as noise?
5.  **The left edge**: a word in the first ~30 px of the view is under the pane's vertical
    scale, at the bottom left (scroll so that a word is at the left edge). How much does
    that matter in use?
6.  **Inferred ends**, with an LRC file, which has no end times (the exporter's TTML has
    them). With word timing the last word of a line ends at the next line but at most 2 s
    after it starts, unless a `♪` line marks the end; with line timing a line lasts until
    the next one, and the last line 5 s. Do those boxes mislead, and does the last word of
    a line stay highlighted too long? The start times are exact.
7.  **Hover readout**: with the lyrics shown, hovering over the pitch tracks gives the same
    readout and the same vertical scale as without them, also after turning the alternate
    pitch track off and after deleting a take.
8.  **A real Moises export** of one of your songs, as TTML, word by word, offset 0,
    imported onto the Moises stem or the original mix: the words line up with the vocal, by
    eye and while playing, each box ends where the word does, and the highlight moves with
    the voice and goes off in the gaps. A word Moises split into syllables is one box;
    punctuation is on its word. All early or late by the same amount means the reference
    is not the recording Moises timed, or the exporter's offset was not 0: Shift Lyrics
    (section 4) moves them all. Compare with an LRC export of the same song, gap
    threshold low.
9.  **Finnish text**: ä and ö come out right in the pane, and again after save and reopen.
10. **Show Lyrics and Remove Lyrics**: hiding keeps the words for later, Remove takes them
    out, a second import replaces the first; each makes Close ask whether to save. The
    waveform is pale while the words are on show and grey again when they are hidden or
    removed. The status bar after an import counts words and lines and names anything
    skipped (a TTML file's background vocals and translations, say). Edit Lyrics goes off
    and is greyed out when the words are hidden or removed.
11. **Session**: save and reopen: the same words, hidden or shown as saved, and the
    waveform pale or grey to match; playback still ends at the end of the song, even with
    words past it.
12. **During a take**: the words stay on show and readable while recording, with the
    countdown and the live dots, and the take's waveform is pale as well; Import Lyrics
    and Edit Lyrics are greyed out while recording, and Edit Lyrics is off after it.
13. **The highlight while playing**: the word being sung turns amber as the reference
    reaches it and light again when it ends, in step with the voice, without flicker or
    visible lag. With playback stopped, a click or seek into a word highlights it at once,
    and one into a gap highlights nothing. Is amber readable, and distinct enough?
14. **The highlight while recording**: with a pre-roll, the highlight runs with the
    reference through the lead-in, while the countdown is on the status bar, and on
    through the take from its position; after Stop it is back on the word at the take's
    position. The same with Play Reference While Recording off.

## 5. Lyrics: import and export dialogs, editing

1.  **The file dialogs on Windows.** Import Lyrics opens beside the reference and offers
    "Lyrics (*.ttml *.lrc)" first, then TTML, LRC and all files. Export Lyrics offers
    the reference's name with `.ttml`, beside it; a name typed without `.ttml` gets it
    from the dialog (Tony adds none); replacing a file asks first. A folder that cannot
    be written gives "Could not export lyrics" and leaves any file there as it was. After
    an export the status bar says how many words and lines, and Close does not ask to
    save because of it.
2.  **Export after edits, imported again**: edit a few words, Export Lyrics, Remove
    Lyrics, import the file: the same words, times, bold line starts and title. Does
    another tool (AMLL TTML Tool, say) read the file?
3.  **Edit mode**: with Edit > Edit Lyrics on, the pointer over a box edge in the row
    shows the horizontal-resize cursor and nowhere else; the status bar says what the
    mouse does there and clears when the pointer leaves the row. A click still moves the
    playback cursor, and above the row, or with edit mode off, the mouse does what it
    always did. Is Edit Lyrics easy to find? Ctrl+L switches it on and off.
4.  **Dragging an edge**: where two words touch, just left of the line moves the earlier
    word's end and just right of it the later word's start. Is the grab (6 px each side)
    right? An edge stops at the neighbouring word and a word at 20 ms, without jumping;
    the words, their labels and the highlight follow the pointer; one Ctrl+Z takes back
    one whole drag, and Close asks whether to save.
5.  **The text dialog and the words' menu**: a double-click in a word asks for its text
    (the first click of it also moves the playback cursor there: acceptable?); empty text
    or Cancel changes nothing. A right-click in the row gives "Edit Word Text..." and
    "Delete Word" on a word, "Add Word..." between words (greyed where the gap is under
    20 ms); a new word is 0.5 s long or reaches the next word, joins the nearer
    neighbour's line and is bold if it starts it. A right-click above the row still gives
    Tony's own menu. Is the wording right?
6.  **High-DPI**: on a screen scaled to 150 % or 200 %, the resize cursor appears exactly
    over the box edges, the row the mouse edits is the row of boxes (not above or below
    it), and a drag keeps the edge under the pointer.
7.  **Drag smoothness**: with a whole song's words (hundreds) in view, and again while the
    reference plays, a drag follows the pointer without stutter and playback does not
    break up.
8.  **Shifting the whole song**: on a real Moises file that is all early or late, with
    Edit Lyrics on, Shift-drag anywhere in the row (on a word, an edge or a gap): the
    cursor is a closed hand, all the words and the highlight follow the pointer, none
    goes before the start of the song, and one Ctrl+Z takes the whole drag back. Is
    lining them up by eye and ear while playing easy enough, and does a whole song's worth
    move without stutter? Then Edit > Shift Lyrics... with a known offset (0.2 for an
    export made with the exporter's default offset, -0.2 the other way): the words move
    by that much, the status bar says how far and which way, and an Export writes the
    shifted times. Is the dialog's wording clear about which sign is earlier?

## 6. On the phone (Android)

The APK is installed as the top-level README's "On Android" says. **Help > Save Log...**
saves Tony's log, to send with anything that went wrong: its first line names the build.
The design is in [port-android.md](port-android.md) and
[mobile-port.md](mobile-port.md).

**Tried** on the user's Pixel 9a, 2026-09-26 and 2026-09-27, with the APK of the day:

- Opening, analysis and playback: a WAV, an M4A, and a desktop session in a folder a sync
  app keeps on the phone, which found its reference beside it; pitch track and notes
  drawn; playback stops when Tony goes into the background.
- The All files access prompt, and Save Session As with a suggested name.
- Menus scrolled by a finger; pinch zoom and two-finger scrolling in time, and the zoom of
  the pitch range.
- Live dots in real time and in their place during a take, with the reference in time;
  the cursor keeping to the take on the phone's 48 kHz device.
- Plot Size at 150 %: pitch and notes easier to see.
- Help > Save Log... and the result page's Save Report..., to Google Drive and the phone's
  Music folder: whole files (the report's log line "wrote the report, 9809 bytes ... its
  provider says the document holds 9809 bytes").
- Calibrate Audio and dev runs through Bluetooth (earphones on A2DP out, the phone's
  microphone in, an earbud held to it): the calibration steady at 276 ms. With the stream
  kept running between takes, the calibration's punch-ins lay within 0.5 ms and every
  placement check passed; item 3 failed on dots an octave under the tones, which the live
  tracker now drops. Across that run the takes drifted by about 1 ms a minute.
- The song scroll bar: the user judged its size right.

**Not tried yet**:

1. **A dev run with the octave slips dropped**: item 3 through Bluetooth, and the rest as
   before.
2. **A take of ten minutes or more through Bluetooth**, placed against the reference at
   its start and at its end: does the drift of about 1 ms a minute go on growing, or
   correct itself?
3. **Other routes**: wired or USB headphones with the phone's microphone, and the phone's
   own speaker and microphone in a quiet room. Calibrate Audio keeps a figure for each
   route: the Devices menu's latency line changes with the route, and each figure places
   its takes.
4. **Headphones plugged in or out** during playback and during a take: the take is kept as
   Stop keeps it, and the next Play or Record works on the new route.
5. **The background and the idle suspend**: go to the home screen during a take (the take
   is kept), with a changed session that has a file (it is saved: the log says
   "saveWhenSuspended: saving"), and with a session that loaded incomplete (not saved);
   come back, and Play and Record work. After a take and then two minutes of neither
   playing nor recording, the phone's microphone indicator goes off, and the next Play or
   Record starts again.
6. **Files from other places**: audio from Google Drive (copied in), a session from Drive
   (refused, with a message naming the app it came from), a file from Downloads and from
   the picker's Recent and Audio, a name with parentheses, and Open Recent after a file
   has moved.
7. **Lyrics Size at 50 %**, the default on Android: the words over the take, at least a
   verse on screen and still readable. The first smaller size (65 %) was not small
   enough.
8. **An M4A reference of a desktop session**: the log's "decoded N frames" for it against
   the length the desktop gives it (the user's session with an M4A reference has 9352192
   frames from Windows, a whole number of AAC frames). If they differ, the session's pitch
   is out of line with the reference on one of them.
9. **The Calibrate Audio dialog** on the phone's screen: every page fits with its buttons
   on screen, the texts scroll by a finger, the indicator in the status bar expands on a
   tap, and Make Small collapses it again. Used in the dev runs, but not reported on.
10. **The other dialogs**: the take name, message boxes, Edit Display Extents and the
    lyrics' dialogs should fit, and so should About and What's New, whose texts scroll by
    a finger. Each has a thin dark line around it. The Key and Mouse Reference, which has
    none, is placed by Qt: does it matter on a phone?
11. **By finger**: the take box in the toolbar, the long-press menu (it waits for a tap),
    a selection dragged in the ruler strip, and the song scroll bar's thumb when it is at
    its narrowest (16 dp: a press just beside it centres the panes there instead of
    grabbing it).
12. **A take longer than the phone's screen timeout**: nothing keeps the screen on outside
    a check, and a screen that goes off ends the take as Stop does. Does that get in the
    way in use?
13. **Voice Threshold on the phone's own speaker**: from the compact layout's menu button,
    Record > Voice Threshold opens, shows which is ticked, and takes a tap; then
    section 3, item 10, with the reference on the phone's speaker. Nothing on the phone
    explains the entries: are "Off" and the dBFS figures clear enough there?
14. **A synced song's takes folder after the phone ends Tony.** Open a saved song in the
    sync app's folder, record into a take, go to the home screen (saved), come back,
    record again, go to the home screen again, and swipe Tony away. The takes folder
    still holds the file the song was opened with and the first save's. Open the song on
    the desktop once the sync is done, or on the phone again: those two go, and the log
    says "deleted 2 take audio file(s) the session no longer names".
15. **Transposing on the phone**: section 3, item 17, with the reference alone, then with
    background music as well, and then during a take with the reference playing. Does
    playback break up, or start late? (A take made while it broke up is not in time after
    that.) Does half an hour of it warm the phone, or drain the battery faster than in the
    song's own key? What it costs there has not been measured.
16. **The toolbars by finger**: with the Show and Play controls open, are −, + and the » at
    the end of the bar easy to hit, and 8vb and 8va, which are smaller? In the toolbar of
    large buttons, is the last one, which shows and hides those controls, on the screen or
    behind that toolbar's »? With Linux's fonts it is behind it at the phone's width.
17. **The welcome**, the first time a build with it is started: all of it is on screen, or
    scrolls by a finger (with a large font in Android's settings), clear of the bars; OK
    and Back both close it, and it does not come again.

A Windows touch screen has not been tried either: Windows makes its own mouse events from
touches, and its own right click from a press and hold.

The questions the automated checks raised, and the facts they established for the
decisions above, are in [open-points.md](open-points.md).

## 7. A headset on an interface: input channel and levels

For a headset microphone on one input of a two-input interface: the user's Rode HS2 on
input 1 of a Rode AI-Micro, on Windows (WASAPI) and on the phone. The design is in
[recording.md](recording.md#input-channels) and
[recording.md](recording.md#the-input-level). The dev runs of 2026-10-06
([calibrate-audio.md](calibrate-audio.md), §14) answered part of steps 1 and 4: on Windows
the AI-Micro gives the HS2 to both inputs at the same level, so Both Inputs is right
there; on the phone its input opened mono, through AAudio's MMAP path. The rest has not
been tried on a device yet.

**On Windows**, with the AI-Micro chosen under Devices > Audio Input Device:

1. **Which input the HS2 is on.** Calibrate Audio, an earcup held to the HS2: the result
   page says "The microphone is on input 1 alone" and offers **Use Input 1**; its
   "Inputs:" line gives each input's peak (with the dev checks, item 5's "the mic is on"
   says the same). If it names neither, the AI-Micro feeds the one microphone to both
   inputs, and Both Inputs is right as it is.
2. **Input Channel** (Devices > Input Channel): its first line names the AI-Micro (or
   "(System Default)" if that is what Audio Input Device has ticked). Choose Input 1,
   record a short take and play it back: the voice in both ears, equally. Then a take with
   Both Inputs into a new take: the voice in the left ear only.
3. **The level.** With Input 1, sing at the volume you practise at: the live dots come
   through with the voice threshold at the same setting they did before with Both, or one
   step (5 dB) higher. Choosing another input device and coming back keeps Input 1 for
   the AI-Micro.

**On the phone**, with the AI-Micro plugged in:

4. Record a take with Both Inputs, then **Help > Save Log...**: the line "OboeAudioIO:
   input: 1 channel(s), the hardware N, ..." says whether Android averaged the AI-Micro's
   two inputs (the hardware 2) or opened it with one (the hardware 1, or not said before
   Android 14), and the "input" stream line before it whether it got the low-latency
   path ("MMAP", "LowLatency").
5. Devices > Input Channel names the AI-Micro (after a take, or as the input recorded
   from last). Choose Input 1: the log says "the input opened at the device's own 2
   channels" (or why not). Record and play back: the voice in both ears; the dots as above.
   The latency line then says the measured figure is out of date: run Calibrate Audio
   again on this route.
6. Unplug the AI-Micro: the phone's own microphone keeps Both Inputs, and records as
   before.
7. After a fresh install (or with Tony's data cleared), before the first take: Devices >
   Input Channel says the input is known once a take has started, its entries shut. After
   a take it names the input, and a choice made then is kept for it.

**The input level, on Windows** (the design: [recording.md](recording.md#the-input-level)):

8. **Check Input Level** (Record menu) before the first take of a launch: the meter in
   the dialog moves with the room in the two quiet seconds, and with your loudest phrase
   after them. Set the AI-Micro's gain as it says (in RØDE's own software, with Windows'
   input volume for it at 100) and check again until it says the gain is right. Is the
   noise floor it gives plausible, and the threshold it suggests (Off, likely, for a
   headset in a quiet room)? Then a take at full voice: the status bar's "Take: peak"
   near −10 dBFS. With the music on speakers: press Play in the dialog during the two
   seconds: they start again, the button says Stop, and the threshold suggested is over
   the music's level at the microphone.
9. **The meter beside Record** during a take follows the voice without lag you can see,
   and shows input 1 with Input 1 chosen; between takes it shows the input as well. The
   tick sits at the voice threshold when one is set: are the voice's peaks well over it
   where dots come, as the tooltip says?
10. **Clipping**: turn the gain up until full voice clips. The light turns red, the status
    bar says "clipped at" with the times, and playing those places back the distortion is
    heard there. A click on the meter puts the light out, and so does the next take. Then
    sing at full voice with the gain right: if the take sounds distorted with nothing
    reported, the HS2 itself is overloading (it is rated to about 122 dB SPL), which no
    meter can see; move it a little further from the mouth.
11. **The interface's processing**: in RØDE's software and in Windows' sound settings, no
    automatic gain, noise reduction or enhancements for the AI-Micro; the noise floor
    Check Input Level gives stays the same with them off.

**On the phone**:

12. Check Input Level from the compact layout's menu button, before any take: the
    microphone is asked for if it has not been allowed, and the dialog fits the screen,
    its buttons in reach. Leave it open past two minutes: the device is not suspended
    under it. After Close, Record starts at once.
13. The meter in the compact toolbar fits beside Record and reads as on the desktop. In
    the log's live dots lines during a take, the GUI thread's share of a core
    ("GUI thread ...% of a core") is no higher than before the meter (about 70 %).


## 8. A wireless microphone: the input device, its channels, and Replace Take Audio

For a Rode HS2 on a RØDE Wireless PRO (or Wireless GO Gen 3) transmitter, its receiver
plugged in by USB-C as a USB microphone: on the Windows desktop, on the Surface Pro on its
stand with the singer up to a few metres away, and on the phone. At home, possibly the
receiver's analog output into the AI-Micro instead. The designs:
[port-android.md](port-android.md#choosing-the-input),
[recording.md](recording.md#input-channels),
[takes.md](takes.md#replace-take-audio-from-recording).

**The receiver as a USB microphone, on Windows (the desktop and the Surface)**:

1. Devices > Audio Input Device lists the receiver under WASAPI. Choose it, and the
   headphones' device as the output. In merged mode with no safety channel, Both Inputs:
   the take plays in both ears, and Check Input Level reads your voice. Then split mode
   with one transmitter: with Both, the take plays in one ear and reads 6 dB low;
   Input 1 (or 2, whichever the transmitter is on) puts it right. Then merged with the
   safety channel: with Both the take leans to one ear and reads about 3.6 dB low;
   Input 1 puts it right. Does Calibrate Audio's result page say which input the
   microphone is on?
2. GainAssist off and any high-pass at its lowest (in RØDE Central or the receiver's
   menu): sing your lowest note; the dots and the take's pitch follow it down to about
   80 Hz.
3. Calibrate Audio for the wireless chain, the earcup against the HS2 (off your ears):
   the round trip, against the one through the AI-Micro (with the radio's latency on top,
   it should be longer). Note both.
4. **Two clocks**: the receiver as the input and the headphones on another device. A dev
   run, or a take of five minutes or more against the reference: do the takes drift
   (Calibrate Audio's punch-ins, or the take's pitch against the reference at its end)?
   Then the receiver's analog output into the AI-Micro, headphones on the AI-Micro too,
   for comparison.
5. **On the Surface, a few metres away**: sing with the transmitter at the front of your
   body, then on your back, or turn away from the Surface. Are there dropouts (gaps of
   silence in the take, the status bar's take report, the waveform)? Note the distance
   and position where they start.

**Replace Take Audio from Recording**, on Windows:

6. With the transmitter recording on its own, record a take with some dropouts (turn
   away, as in 5). Copy the transmitter's WAV over (RØDE Central), then Takes > Replace
   Take Audio from Recording... and pick it. Note how long the search took for the
   file's length, the confidence the report gives (0.9 or more is expected), and how far
   apart the ends are said to lie over the take's length. Play the take: no gaps, the
   voice at the level it had, no click or dip where the gaps were; the pitch is there
   now. Undo puts the gaps back; Redo replaces them again.
7. A take with a punch-in (Record into Selection over part of it), the transmitter
   recording through both: the report lists the parts, each found at its own place in
   the recording; the punch-in sounds as sung, not as the take under it was. Then a
   punch-in of under a second: the report says it was "sung at another time, too short
   to look for, left as it was", and the take sounds as it was there, the rest replaced.
8. Pick a transmitter file of another day: refused, "not found", and the take as it was.
9. Start the transmitter's recording a few seconds after Record, or stop it a few
   seconds before the take ends: the report says the stretch outside it is "not in the
   recording, which began later or ended sooner, left as it was", and the rest is
   replaced; no click at either edge of the replaced part.

**On the phone**:

10. Plug the receiver in, with Bluetooth earphones on, then with the speaker: Devices >
    Audio Input Device's first line ("In use:") names the receiver once a take has
    started (Android's choice, as the research says). Choose the phone's microphone: the
    next take records from it (the log's route line), the receiver plugged in or not.
    Choose the receiver again.
11. Unplug the receiver, then Record: the status bar says it is not plugged in and that
    the phone's microphone records instead, for about 8 s; the menu shows the receiver
    "(not connected)", ticked. Plug it in again: the next take records from it. Unplug
    it during a take: the take stops as Stop would, and Tony goes on with the phone's
    microphone.
12. With the receiver chosen: the log's input stream line (MMAP or not, its burst and
    buffer), and the round trip Calibrate Audio measures, Bluetooth out and receiver in.
    In split mode, Input 1 opens the input at the receiver's own channels (the log).
13. Replace Take Audio from Recording on the phone, with the transmitter's file copied to
    the phone: the picker, the time the search takes, and the result as in 6.
