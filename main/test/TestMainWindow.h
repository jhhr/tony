/* -*- c-basic-offset: 4 indent-tabs-mode: nil -*-  vi:set ts=8 sts=4 sw=4: */
/*
    Tony
    An intonation analysis and annotation tool
    Centre for Digital Music, Queen Mary, University of London.

    This program is free software; you can redistribute it and/or
    modify it under the terms of the GNU General Public License as
    published by the Free Software Foundation; either version 2 of the
    License, or (at your option) any later version.  See the file
    COPYING included with this distribution for more information.
*/

#ifndef TEST_MAIN_WINDOW_H
#define TEST_MAIN_WINDOW_H

// The real MainWindow for the suites that drive it: TestRecordWorkflow,
// TestUiChecks, TestAudioCheck and TestDevChecks

#include "FakeAudioIO.h"

#include "../MainWindow.h"
#include "../Analyser.h"
#include "../AudioDriverMenus.h"
#include "../CoverageStrip.h"
#include "../SingingTakes.h"
#include "../VoiceThresholdMenu.h"
#include "../InputChannelMenu.h"
#include "../InputLevelFeed.h"
#include "../InputLevelMeter.h"
#include "../CheckInputLevelDialog.h"
#include "../StatusLine.h"
#include "../HotkeyReference.h"
#include "../HotkeyTable.h"
#include "../HotkeysDialog.h"

#ifdef TONY_DEV_CHECKS
#include "../dev/DevChecks.h"
#endif

#include "view/ViewManager.h"
#include "widgets/Fader.h"
#include "widgets/LevelPanToolButton.h"
#include "audio/AudioCallbackPlaySource.h"
#include "audio/AudioCallbackRecordTarget.h"

#include <QAction>
#include <QComboBox>
#include <QElapsedTimer>
#include <QLabel>
#include <QMenu>
#include <QSettings>
#include <QTimer>

#include <functional>

/**
 * MainWindow with the fake device in place of a real one, and the
 * protected state of the singing workflow opened up for inspection.
 */
class TestMainWindow : public MainWindow
{
public:
    // Without the spectrogram, as every test window is; without the
    // sonification as well, as --no-sonification has it, when asked
    // In the application's own audio mode when asked (playback now,
    // recording once asked for), which opens the device again for the
    // first take; the fake is duplex either way
    TestMainWindow(FakeAudioIO::Config config, bool installDevice = true,
                   bool withSonification = true,
                   AudioMode audioMode = AUDIO_PLAYBACK_AND_RECORD) :
        MainWindow(audioMode, withSonification, false),
        m_fakeConfig(config),
        m_installDevice(installDevice) { }

    FakeAudioIO *fake() { return dynamic_cast<FakeAudioIO *>(m_audioIO); }

    // The route the fake reports from the next time it is opened, and the
    // device opened again, as a phone's is when its route changes
    void setFakeRoute(const AudioRoute::Route &route) {
        m_fakeConfig.route = route;
    }
    // The inputs the fake has from the next time it is opened, as
    // another device chosen has others
    void setFakeInputChannels(int channels) {
        m_fakeConfig.inputChannels = channels;
    }
    void doRecreateAudioIO() { recreateAudioIO(); }

    // The inputs the driver lists, as a phone's AudioManager does, and
    // the one of them the phone chooses where none is chosen (or the one
    // chosen is not listed). The fake's route then records from the one
    // opened, as OboeAudioIO's reports the device Android opened. A list
    // changed is a device plugged in or out, seen at the next opening
    void setFakeListedInputs(const std::vector<AudioRoute::Device> &listed,
                             const AudioRoute::Device &phoneChoice) {
        m_listedInputs = listed;
        m_phoneChoice = phoneChoice;
    }
    QMenu *audioInputDeviceMenu() { return m_audioInputDeviceMenu; }

    // Takes > Replace Take Audio from Recording, the file it asks for
    // answered from here; true while its search runs
    void setTakeRecordingAnswer(QString path) { m_takeRecordingAnswer = path; }
    void doReplaceTakeAudioFromRecording() { replaceTakeAudioFromRecording(); }
    QAction *replaceTakeAudioAction() { return m_replaceTakeAudioAction; }
    bool searchingTakeAudio() const { return takeAudioSearchRunning(); }
    LatencyCalibration::Key doLatencyKey() { return latencyKey(44100); }

    void doRecord() { record(); }
    void doPlay() { play(); } // and again to stop
    void doAnalyseNow() { analyseNow(); }
    void doLoadBackgroundMusic(QString path) { loadBackgroundMusic(path); }

    // Another audio file under the take's pitch and notes layers
    QString doSwapSingingAudio(QString path) {
        return swapSingingAudio(path);
    }

    // Editing the singing of a take, as the two Edit menu actions do
    void doEraseSingingInSelection() { eraseSingingInSelection(); }
    void doSelectRecordingAtPlayhead() { selectRecordingAtPlayhead(); }

    // The Edit menu's commands on the reference's pitch track in the
    // selection
    void doClearPitches() { clearPitches(); }
    void doTogglePitchCandidates() { togglePitchCandidates(); }
    void doSwitchPitch(bool up) { if (up) switchPitchUp(); else switchPitchDown(); }
    void doPreferVoice(bool lower) {
        if (lower) preferLowerVoice(); else preferHigherVoice();
    }
    QAction *preferVoiceAction(bool lower) const {
        return lower ? m_preferLowerVoiceAction : m_preferHigherVoiceAction;
    }
    // Analysis > Voice to Follow, as chosen in the menu
    void doChooseVoiceToFollow(bool lower) {
        (lower ? m_followLower : m_followStrongest)->trigger();
    }
    bool followingLowerChecked() const { return m_followLower->isChecked(); }
    void doResetAnalyseOptions() { resetAnalyseOptions(); }
    // The open song's analysis options, which the analysers read
    AnalysisSettings::Values songAnalysis() const { return m_songAnalysis; }
    // One of the Analysis menu's four checkable options, by its key
    QAction *analysisOptionAction(QString key) const {
        if (key == "precision-analysis") return m_precise;
        if (key == "lowamp-analysis") return m_lowamp;
        if (key == "onset-analysis") return m_onset;
        if (key == "prune-analysis") return m_prune;
        return nullptr;
    }
    // Chosen in the menu, as the user does: triggered if not so already
    void doChooseAnalysisOption(QString key, bool on) {
        QAction *action = analysisOptionAction(key);
        if (action && action->isChecked() != on) action->trigger();
    }
    QAction *eraseSingingAction() { return m_eraseSingingAction; }
    QAction *selectRecordingAction() { return m_selectRecordingAction; }
    void doUpdateMenuStates() { updateMenuStates(); }

    // The takes of the session, as the Takes menu and the combo box do
    bool doSwitchToTake(int index) { return switchToTake(index); }
    void doChooseTakeInCombo(int index) { m_takeCombo->setCurrentIndex(index); }
    void doNewEmptyTake() { newEmptyTake(); }
    void doDuplicateTake() { duplicateTake(); }
    void doRenameTake() { renameTake(); }
    void doDeleteTake() { deleteTake(); }
    bool doDeleteTakeAt(int index) { return deleteTakeAt(index); }
    QComboBox *takeCombo() { return m_takeCombo; }
    QAction *newTakeAction() { return m_newTakeAction; }
    QAction *duplicateTakeAction() { return m_duplicateTakeAction; }
    QAction *renameTakeAction() { return m_renameTakeAction; }
    QAction *deleteTakeAction() { return m_deleteTakeAction; }
    QMenu *takesMenu() { return m_takesMenu; }

    // The two questions the take operations ask, answered from here: the
    // suite cannot answer a dialog
    void setDeleteTakeAnswer(bool yes) { m_deleteTakeAnswer = yes; }
    int deleteTakeQuestions() const { return m_deleteTakeQuestions; }
    void setTakeNameAnswer(QString name) { m_takeNameAnswer = name; }

    // True between the start of the analysis of a recorded range and the
    // merge of its result into the take's pitch and notes
    bool analysingRange() {
        return m_analyser2 && m_analyser2->isAnalysingRange();
    }
    sv::sv_frame_t analysedRangeStart() { return m_takeAnalysisRange.start; }
    sv::sv_frame_t analysedRangeEnd() { return m_takeAnalysisRange.end; }

    // Hold the merge of the analysis of each recorded range until let go,
    // in the take's analyser and in every one made after it, so that a
    // test can act while a range is being analysed: pYIN may analyse a
    // short one before Stop returns (Analyser::setRangedMergeHeld())
    void holdRangedMerges(bool hold) {
        m_holdRangedMerges = hold;
        if (m_analyser2) m_analyser2->setRangedMergeHeld(hold);
    }

    // Save As, with the file name given here instead of by a dialog: the
    // session's own file is set, so that what is recorded next goes into
    // its takes folder
    bool doSaveSessionAs(QString path) { return saveSessionToPath(path); }
    QString sessionFile() { return m_sessionFile; }

    // Save and Save As, as the File menu does them. Save As is given the
    // file here, not by a dialog, if the test has named one
    void doSaveSession() { saveSession(); }
    void doSaveSessionAsAsked() { saveSessionAs(); }
    void setSaveFileNameAnswer(QString path) { m_saveFileNameAnswer = path; }
    int saveFileNameQuestions() const { return m_saveFileNameQuestions; }

    // A session that loaded without some of its audio, and the question
    // asked before it is saved, answered from here
    bool isSessionIncomplete() const { return sessionIsIncomplete(); }
    bool doMaySaveUnasked() const { return maySaveUnasked(); }
    void setSaveIncompleteAnswer(bool yes) { m_saveIncompleteAnswer = yes; }
    int saveIncompleteQuestions() const { return m_saveIncompleteQuestions; }

    // The session's own file, as svapp's session reader would set it
    void setSessionFile(QString path) { m_sessionFile = path; }

    // As answering "No" to "do you want to save?"
    void discardModifications() { m_documentModified = false; }
    bool isDocumentModified() { return m_documentModified; }

    // As any edit does
    void markModified() { documentModified(); }
    void doCloseSession() { discardModifications(); closeSession(); }

    void setPlayReferenceWhileRecording(bool on) {
        m_playRefWhileRecording->setChecked(on);
    }
    void setPreRoll(bool on) { m_preRoll->setChecked(on); }
    void setRecordIntoSelection(bool on) {
        m_recordIntoSelection->setChecked(on);
    }
    QAction *playReferenceWhileRecordingAction() {
        return m_playRefWhileRecording;
    }
    QAction *preRollAction() { return m_preRoll; }
    QAction *recordIntoSelectionAction() { return m_recordIntoSelection; }

    // The audio check, the override it sets for its own takes, and what
    // the last take was placed with
    AudioCheckRunner *audioCheck() { return m_audioCheck; }
    bool audioCheckTakes() { return m_audioCheckTakes; }
    // Set as the runner sets it before each of its takes, and cleared as
    // it clears it: the test that sets it clears it
    void setAudioCheckTakes(bool on) { m_audioCheckTakes = on; }

    // The Record button, as the user presses it
    QAction *recordAction() { return m_recordAction; }
    // Play / Pause, as Space presses it
    QAction *playAction() { return m_playAction; }

#ifdef TONY_DEV_CHECKS
    // The development checks; deleted as the window's destructor deletes
    // them, with the window left, and then as a release build has it
    DevChecks *devChecks() { return m_devChecks; }
    void doDeleteDevChecks() {
        delete m_devChecks;
        m_devChecks = nullptr;
    }
#endif

    // Devices > Calibrate Audio, the dialog it shows once it has been
    // chosen, the lines under it, and the device menus above it
    QAction *calibrateAudioAction() { return m_calibrateAudioAction; }
    CalibrateAudioDialog *calibrateAudioDialog() {
        return m_calibrateAudioDialog;
    }
    QAction *latencyLineAction() { return m_latencyLineAction; }
    QAction *forgetLatencyAction() { return m_forgetLatencyAction; }
    QMenu *playbackMenu() { return m_playbackMenu; }
    QMenu *recordMenu() { return m_recordMenu; }
    QMenu *devicesMenu() { return m_devicesMenu; }
    QMenu *audioOutputMenu() { return m_audioDeviceMenu; }
    QMenu *audioInputMenu() { return m_audioInputDeviceMenu; }
    // An output device chosen, as Devices > Audio Output Device chooses
    // one (false where it is not), and Switch to Previous Output Device,
    // which the window holds
    bool doChooseOutputDevice(QString name) {
        return chooseAudioDevice("audio-playback-device", name);
    }
    QAction *previousOutputAction() { return m_previousOutputAction; }

    // The window's commands that have hotkeys, Edit > Configure Hotkeys
    // with its dialog while it is open, and the key reference
    HotkeyTable *hotkeys() { return m_hotkeys; }
    QAction *configureHotkeysAction() { return m_configureHotkeysAction; }
    HotkeysDialog *hotkeysDialog() { return m_hotkeysDialog; }
    HotkeyReference *hotkeyReference() { return m_keyReference; }
    // File > Open Recent, whose first file has the hotkey Re-open, and a
    // file added to it, as opening one adds it
    QMenu *recentFilesMenu() { return m_recentFilesMenu; }
    void addRecentFile(QString path) { m_recentFiles.addFile(path); }
    // The keys the settings keep given to the commands, as OK in the
    // dialog has them given
    void doApplyHotkeys() { applyHotkeys(); }

    // Devices > Audio Driver and Audio Latency, from the implementations
    // given here: none unless a test gives some, whatever the platform
    // has. Rebuilt as the app rebuilds them when they open
    void setAudioImplementations(QStringList names) {
        m_implementations = names;
    }
    AudioDriverMenus *audioDriverMenus() { return m_audioDriverMenus; }
    void doRebuildAudioDriverMenus() { m_audioDriverMenus->rebuild(); }
    // Record > Voice Threshold, which is always shown
    VoiceThresholdMenu *voiceThresholdMenu() { return m_voiceThresholdMenu; }
    // Devices > Input Channel, likewise, and the device it is kept for
    InputChannelMenu *inputChannelMenu() { return m_inputChannelMenu; }
    InputChannel::Key doInputChannelKey() const { return inputChannelKey(); }
    // The input meters' levels, the meter beside Record, and Record >
    // Check Input Level with its dialog (made the first time it opens)
    InputLevelFeed *inputLevels() { return m_inputLevels; }
    InputLevelMeterAction *inputMeterAction() { return m_inputMeterAction; }
    QAction *checkInputLevelAction() { return m_checkInputLevelAction; }
    CheckInputLevelDialog *checkInputLevelDialog() {
        return m_checkInputLevelDialog;
    }
    void doRescanAudioDevices() { rescanAudioDevices(); }

    // Whether Stop, and the end of a take, leave the device running, as
    // the application has them do. Not unless a test asks:
    // the fake starts its programmed input again at every resume, and
    // many tests rely on each take resuming it once
    void keepAudioRunning(bool on) { m_keepAudioRunning = on; }
    // What the application itself chooses, whatever this window does
    bool applicationSuspendsAudioOnStop() const {
        return MainWindow::suspendAudioOnStop();
    }

    // How long the device kept running may idle before it is suspended,
    // in ms: never, unless a test asks, whatever the platform has
    void setAudioIdleSuspendMillis(int ms) { m_audioIdleSuspendMillis = ms; }
    int applicationAudioIdleSuspendMillis() const {
        return MainWindow::audioIdleSuspendMillis();
    }

    // How often a device has been opened, and the driver and devices the
    // Preferences named for the last one
    int audioIOOpened() const { return m_audioIOOpened; }
    LatencyCalibration::Key audioIOOpenedFor() const {
        return m_audioIOOpenedFor;
    }
    TakeLatency takeLatency() { return m_takeLatency; }
    QAction *playSingingAudioAction() { return m_playSingingAudio; }
    QAction *showSingingPitchAction() { return m_showSingingPitch; }
    QAction *showSingingNotesAction() { return m_showSingingNotes; }
    QAction *playAudioAction() { return m_playAudio; }
    QAction *playPitchAction() { return m_playPitch; }
    QAction *playNotesAction() { return m_playNotes; }

    // The toolbar's level and pan controls of the reference's tracks
    sv::LevelPanToolButton *audioLevelControl() { return m_audioLPW; }
    sv::LevelPanToolButton *pitchLevelControl() { return m_pitchLPW; }
    sv::LevelPanToolButton *notesLevelControl() { return m_notesLPW; }

    // The master volume's fader
    sv::Fader *fader() { return m_fader; }

    Analyser *analyser() { return m_analyser; }
    Analyser *analyser2() { return m_analyser2; }
    sv::Document *document() { return m_document; }
    sv::PaneStack *paneStack() { return m_paneStack; }
    sv::Layer *timeRuler() { return m_timeRulerLayer; }
    sv::AudioCallbackRecordTarget *recordTarget() { return m_recordTarget; }
    sv::AudioCallbackPlaySource *playSource() { return m_playSource; }
    sv::ModelId mainModelId() { return getMainModelId(); }

    RealtimePitchTracker *realtimeTracker() { return m_realtimePitchTracker; }
    sv::TimeValueLayer *realtimeLayer() { return m_realtimePitchLayer; }
    sv::ModelId realtimeModelId() { return m_realtimePitchModelId; }
    sv::ModelId currentRecordingModelId() { return m_currentRecordingModelId; }
    sv::WaveformLayer *recordingLayer() { return m_recordingLayer; }
    SingingTakes *takes() { return m_takes; }
    sv::sv_frame_t takePosition() { return m_takePosition; }
    sv::sv_frame_t takePreRoll() { return m_takePreRoll; }
    sv::sv_frame_t takeEnd() { return m_takeEnd; }
    double takeVoiceThreshold() { return m_takeVoiceThreshold; }
    int takeInputChannel() { return m_takeInputChannel; }
    bool takeTimerRunning() { return m_takeTimer && m_takeTimer->isActive(); }

    void seekTo(sv::sv_frame_t frame) {
        m_viewManager->setPlaybackFrame(frame);
    }
    sv::sv_frame_t playbackFrame() { return m_viewManager->getPlaybackFrame(); }

    void selectRange(sv::sv_frame_t start, sv::sv_frame_t end) {
        m_viewManager->addSelection(sv::Selection(start, end));
    }
    // Instead of what is selected, where the above adds to it
    void selectOnly(sv::sv_frame_t start, sv::sv_frame_t end) {
        m_viewManager->setSelection(sv::Selection(start, end));
    }
    void clearSelections() { m_viewManager->clearSelections(); }
    void setLooping(bool on) { m_viewManager->setPlayLoopMode(on); }
    // Playback goes round and round from start to end, as with Play
    // Selection and Loop switched on. They are this window's, and go
    // with it
    void loopOver(sv::sv_frame_t start, sv::sv_frame_t end) {
        clearSelections();
        selectRange(start, end);
        m_viewManager->setPlaySelectionMode(true);
        m_viewManager->setPlayLoopMode(true);
    }
    sv::MultiSelection::SelectionList selections() {
        return m_viewManager->getSelections();
    }

    // The question about recording over singing that is there is answered
    // from here: the suite cannot answer a dialog
    void setRecordOverAnswer(bool yes) { m_recordOverAnswer = yes; }
    int recordOverQuestions() const { return m_recordOverQuestions; }
    void clearRecordOverQuestions() { m_recordOverQuestions = 0; }

    // ... or by MainWindow's own dialog, for a test that answers it by
    // pressing its buttons
    void setRecordOverAskedInDialog(bool on) { m_recordOverInDialog = on; }

    sv::ModelId pendingSingingModelId() { return m_pendingSingingModelId; }
    sv::ModelId backgroundMusicModelId() { return m_backgroundMusicModelId; }
    sv::WaveformLayer *backgroundMusicLayer() { return m_backgroundMusicLayer; }
    QAction *playBackgroundMusicAction() { return m_playBackgroundMusic; }
    sv::LevelPanToolButton *backgroundMusicLevelPan() { return m_bgMusicLPW; }
    bool recordingInProgress() { return m_recordingInProgress; }
    bool recordingAsSingingTrack() { return m_recordingAsSingingTrack; }
    sv::sv_frame_t recordingLatencyFrames() { return m_recordingLatencyFrames; }
    int pendingExtraPaneCount() { return int(m_pendingExtraPanes.size()); }

    CoverageStrip *coverageStrip() { return m_coverageStrip; }

    AlternatePitchTrack *alternatePitch() { return m_alternatePitch; }
    void doToggleAlternatePitch() { alternatePitchToggled(); }
    void doStepAlternatePitch(bool up) {
        if (up) alternatePitchUp(); else alternatePitchDown();
    }
    QAction *alternatePitchAction() { return m_showAlternatePitch; }
    QAction *alternatePitchUpAction() { return m_alternatePitchUpAction; }
    QAction *alternatePitchDownAction() { return m_alternatePitchDownAction; }

    // The take's transposition: by the actions the menu and the toolbar
    // have for it
    QAction *transposeUpAction() { return m_transposeUpAction; }
    QAction *transposeDownAction() { return m_transposeDownAction; }
    QAction *transposeUpOctaveAction() { return m_transposeUpOctaveAction; }
    QAction *transposeDownOctaveAction() { return m_transposeDownOctaveAction; }
    QAction *transposeToOriginalAction() { return m_transposeToOriginalAction; }
    void doTransposeTo(int semitones) { transposeTo(semitones); }

    void doAbout() { about(); }
    void doWhatsNew() { whatsNew(); }
    QMenu *transposeMenu() { return m_transposeMenu; }
    QLabel *transpositionLabel() { return m_transpositionLabel; }
    QString transpositionShown() { return m_transpositionLabel->text(); }

    // The timed lyrics, and the four menu actions that act on them
    LyricsTrack *lyrics() { return m_lyrics; }
    bool doImportLyricsFrom(QString path) { return importLyricsFrom(path); }
    bool doExportLyricsTo(QString path) { return exportLyricsTo(path); }
    QAction *importLyricsAction() { return m_importLyricsAction; }
    QAction *exportLyricsAction() { return m_exportLyricsAction; }
    QAction *removeLyricsAction() { return m_removeLyricsAction; }
    QAction *showLyricsAction() { return m_showLyrics; }

    // Edit > Edit Lyrics, and the editor it switches on; Edit > Shift
    // Lyrics...
    QAction *editLyricsAction() { return m_editLyricsAction; }
    QAction *shiftLyricsAction() { return m_shiftLyricsAction; }
    LyricsEditor *lyricsEditor() { return m_lyricsEditor; }

    // The file Import Lyrics asks for, answered from here: "" is Cancel
    void setLyricsFileAnswer(QString path) { m_lyricsFileAnswer = path; }
    int lyricsFileQuestions() const { return m_lyricsFileQuestions; }

    // The file Export Lyrics asks for, likewise, and the path it offered
    void setLyricsExportAnswer(QString path) { m_lyricsExportAnswer = path; }
    int lyricsExportQuestions() const { return m_lyricsExportQuestions; }
    QString lyricsExportSuggestion() const { return m_lyricsExportSuggestion; }

    // The texts the lyrics editor asks for, answered from here in turn.
    // A question with no answer left is cancelled
    void answerWordText(QString text) { m_wordTextAnswers.push_back({true, text}); }
    void cancelWordText() { m_wordTextAnswers.push_back({false, QString()}); }
    int wordTextQuestions() const { return m_wordTextQuestions; }
    int wordTextAnswersLeft() const { return int(m_wordTextAnswers.size()); }
    // The text the last question offered, and whether it was for a new word
    QString wordTextOffered() const { return m_wordTextOffered; }
    bool wordTextWasNew() const { return m_wordTextWasNew; }
    // Done while the next question is open, as anything can be while its
    // dialog runs an event loop
    void whileAskingWordText(std::function<void()> f) { m_whileAskingWordText = f; }

    // The seconds Shift Lyrics asks for, answered from here in turn, as
    // the texts are.  A question with no answer left is cancelled
    void answerLyricsShift(double seconds) { m_shiftAnswers.push_back({true, seconds}); }
    void cancelLyricsShift() { m_shiftAnswers.push_back({false, 0.0}); }
    int lyricsShiftQuestions() const { return m_shiftQuestions; }
    void whileAskingLyricsShift(std::function<void()> f) { m_whileAskingShift = f; }

    // An estimate of the live tracker's, handed to the window as the
    // live dots feed does, in a batch of its own
    void doRealtimePitchDetected(sv::sv_frame_t frame, double hz) {
        onRealtimePitchDetected({ { frame, hz } });
    }

    // A GUI thread that takes this long, on top of the real work, each
    // time the live dots are handed to it: a phone, several times slower
    // than the machine the tests run on
    void setLiveDotsDelay(int ms) { m_liveDotsDelayMs = ms; }
    QString statusText() { return getStatusLabel()->text(); }
    StatusLine *statusLine() { return m_statusLine; }
    void setStatusText(QString text) { getStatusLabel()->setText(text); }

protected:
    void onRealtimePitchDetected
    (const RealtimePitchTracker::Estimates &estimates) override {
        if (m_liveDotsDelayMs > 0) {
            QElapsedTimer timer;
            timer.start();
            while (timer.elapsed() < m_liveDotsDelayMs) { }
        }
        MainWindow::onRealtimePitchDetected(estimates);
    }

    // MainWindow::createAudioIO() has named the driver and applied its
    // latency by now; the fake is opened in place of the device svapp
    // would open, and what that would have been asked for is kept
    void openAudioIO() override {
        if (m_audioIO || m_playTarget) return;
        if (!m_installDevice) return;
        ++m_audioIOOpened;
        QSettings settings;
        m_audioIOOpenedFor = LatencyCalibration::currentKey(settings, 0);
        m_fakeConfig.inputIsKept = [this]() {
            return m_recordTarget->isRecording();
        };
        if (!m_listedInputs.empty() && m_fakeConfig.route.hasInput) {
            m_fakeConfig.route.input = m_phoneChoice;
            const int id = inputDeviceIdToOpen(m_listedInputs);
            for (const AudioRoute::Device &d : m_listedInputs) {
                if (id > 0 && d.id == id) m_fakeConfig.route.input = d;
            }
        }
        // As svapp opens it: with its input once recording has been
        // asked for, else for playback only
        if (m_audioMode == AUDIO_PLAYBACK_AND_RECORD) {
            m_audioIO = new FakeAudioIO
                (m_recordTarget, m_playSource->getApplicationPlaybackSource(),
                 m_fakeConfig);
            m_playSource->setSystemPlaybackTarget(m_audioIO);
        } else {
            m_playTarget = new FakeAudioIO
                (nullptr, m_playSource->getApplicationPlaybackSource(),
                 m_fakeConfig);
            m_playSource->setSystemPlaybackTarget(m_playTarget);
        }
    }

    QStringList audioImplementationNames() const override {
        return m_implementations;
    }

    QString askForTakeRecordingFile() override {
        return m_takeRecordingAnswer;
    }

    bool listsInputDevices() const override {
        return !m_listedInputs.empty();
    }

    std::vector<AudioRoute::Device> listedInputDevices() const override {
        return m_listedInputs;
    }

    bool suspendAudioOnStop() const override {
        return !m_keepAudioRunning;
    }

    int audioIdleSuspendMillis() const override {
        return m_audioIdleSuspendMillis;
    }

    bool confirmRecordingOverTake() override {
        ++m_recordOverQuestions;
        if (m_recordOverInDialog) {
            return MainWindow::confirmRecordingOverTake();
        }
        return m_recordOverAnswer;
    }

    bool confirmDeleteTake(QString) override {
        ++m_deleteTakeQuestions;
        return m_deleteTakeAnswer;
    }

    QString askForTakeName(QString current) override {
        return m_takeNameAnswer == "" ? current : m_takeNameAnswer;
    }

    bool askToSaveIncompleteSession() override {
        ++m_saveIncompleteQuestions;
        return m_saveIncompleteAnswer;
    }

    QString getSaveFileName(sv::FileFinder::FileType type) override {
        if (m_saveFileNameAnswer == "") return MainWindow::getSaveFileName(type);
        ++m_saveFileNameQuestions;
        return m_saveFileNameAnswer;
    }

    // Every take analyser is made here, for a take's first recording and
    // for each swap of its audio, before its range is analysed
    void setupSingingTrackAnalyser(sv::ModelId singingModelId,
                                   bool deferAnalysis = false) override {
        MainWindow::setupSingingTrackAnalyser(singingModelId, deferAnalysis);
        if (m_analyser2 && m_holdRangedMerges) {
            m_analyser2->setRangedMergeHeld(true);
        }
    }

    QString askForLyricsFile() override {
        ++m_lyricsFileQuestions;
        return m_lyricsFileAnswer;
    }

    QString askForLyricsExportFile(QString suggested) override {
        ++m_lyricsExportQuestions;
        m_lyricsExportSuggestion = suggested;
        return m_lyricsExportAnswer;
    }

    bool askForLyricsWordText(QString &text, bool isNew) override {
        ++m_wordTextQuestions;
        m_wordTextOffered = text;
        m_wordTextWasNew = isNew;
        if (m_whileAskingWordText) {
            auto during = m_whileAskingWordText;
            m_whileAskingWordText = nullptr;
            during();
        }
        if (m_wordTextAnswers.isEmpty()) return false;
        auto answer = m_wordTextAnswers.takeFirst();
        if (!answer.first) return false;
        text = answer.second;
        return true;
    }

    bool askForLyricsShift(double &seconds) override {
        ++m_shiftQuestions;
        if (m_whileAskingShift) {
            auto during = m_whileAskingShift;
            m_whileAskingShift = nullptr;
            during();
        }
        if (m_shiftAnswers.isEmpty()) return false;
        auto answer = m_shiftAnswers.takeFirst();
        if (!answer.first) return false;
        seconds = answer.second;
        return true;
    }

    // The base class deleteAudioIO() deletes m_audioIO or m_playTarget,
    // which is right for the fake as well

private:
    FakeAudioIO::Config m_fakeConfig;
    bool m_installDevice;
    QStringList m_implementations;
    bool m_keepAudioRunning = false;
    int m_audioIdleSuspendMillis = 0;
    int m_audioIOOpened = 0;
    std::vector<AudioRoute::Device> m_listedInputs;
    QString m_takeRecordingAnswer;
    AudioRoute::Device m_phoneChoice;
    LatencyCalibration::Key m_audioIOOpenedFor;
    int m_liveDotsDelayMs = 0;
    bool m_recordOverAnswer = true;
    bool m_recordOverInDialog = false;
    int m_recordOverQuestions = 0;
    bool m_deleteTakeAnswer = true;
    int m_deleteTakeQuestions = 0;
    QString m_takeNameAnswer;
    bool m_saveIncompleteAnswer = false;
    int m_saveIncompleteQuestions = 0;
    QString m_saveFileNameAnswer;
    int m_saveFileNameQuestions = 0;
    bool m_holdRangedMerges = false;
    QString m_lyricsFileAnswer;
    int m_lyricsFileQuestions = 0;
    QString m_lyricsExportAnswer;
    int m_lyricsExportQuestions = 0;
    QString m_lyricsExportSuggestion;
    QList<QPair<bool, QString>> m_wordTextAnswers;
    int m_wordTextQuestions = 0;
    QString m_wordTextOffered;
    bool m_wordTextWasNew = false;
    std::function<void()> m_whileAskingWordText;
    QList<QPair<bool, double>> m_shiftAnswers;
    int m_shiftQuestions = 0;
    std::function<void()> m_whileAskingShift;
};

#endif
