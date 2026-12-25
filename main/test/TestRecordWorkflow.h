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

#ifndef TEST_RECORD_WORKFLOW_H
#define TEST_RECORD_WORKFLOW_H

// Tier 5: the real MainWindow, recording from a fake audio device
// (FakeAudioIO.h) that runs in real time. Takes are about a second
// each, so this suite is the slow one.
//
// A take that works end to end shows no dialog, and a dialog would
// block the test for ever. A watchdog timer dismisses any modal
// dialog and records it; each test then fails in cleanup().

#include "TestSignals.h"
#include "TestMainWindow.h"

#include "../MainWindow.h"
#include "../Analyser.h"
#include "../CoverageStrip.h"
#include "../Lyrics.h"
#include "../LyricsEditor.h"
#include "../LyricsTrack.h"
#include "../LyricsTtml.h"
#include "../PlaybackSettings.h"
#include "../SingingTakes.h"
#include "../TakeLayers.h"
#include "../TakesFile.h"
#include "../VoiceThreshold.h"
#include "../Hotkeys.h"
#include "../InputChannel.h"
#include "../InputDevice.h"
#include "../InputChannelMenu.h"
#include "../InputLevelFeed.h"
#include "../InputLevelMeter.h"
#include "../CheckInputLevelDialog.h"

#include "version.h"

#include "framework/Document.h"
#include "view/Pane.h"
#include "view/PaneStack.h"
#include "view/ViewManager.h"
#include "layer/Layer.h"
#include "layer/SpectrogramLayer.h"
#include "layer/ColourDatabase.h"
#include "layer/SingleColourLayer.h"
#include "layer/TimeValueLayer.h"
#include "layer/FlexiNoteLayer.h"
#include "layer/RegionLayer.h"
#include "layer/WaveformLayer.h"
#include "audio/AudioCallbackPlaySource.h"
#include "audio/AudioCallbackRecordTarget.h"
#include "data/model/WritableWaveFileModel.h"
#include "data/model/SparseTimeValueModel.h"
#include "data/model/NoteModel.h"
#include "data/model/RegionModel.h"
#include "data/fileio/BZipFileDevice.h"
#include "data/fileio/FileSource.h"
#include "data/fileio/WavFileReader.h"
#include "data/fileio/WavFileWriter.h"
#include "base/Command.h"
#include "base/PlayParameters.h"
#include "base/RecordDirectory.h"
#include "transform/ModelTransformerFactory.h"
#include "transform/TransformFactory.h"
#include "widgets/CommandHistory.h"
#include "widgets/InteractiveFileFinder.h"
#include "widgets/LevelPanToolButton.h"

#include <QProgressDialog>
#include <QObject>
#include <QtTest>
#include <QSignalSpy>
#include <QAbstractButton>
#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QComboBox>
#include <QElapsedTimer>
#include <QFile>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QToolBar>
#include <QTemporaryDir>
#include <QTextEdit>
#include <QTimer>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <vector>

class TestRecordWorkflow : public QObject
{
    Q_OBJECT

    static constexpr double rate = 44100.0;
    static constexpr int hop = 256; // as set in Analyser::addAnalyses()

    // Whole numbers of samples per period: see TestSingingAnalysis.h
    static constexpr double lowHz = 220.5;
    static constexpr double highHz = 294.0;

    // A third tone for the audio a swap puts in, no harmonic of either of
    // the other two, so that what is in the output says which file it is
    static constexpr double swapHz = 490.0;

    QTemporaryDir m_dir;
    int m_fileCounter = 0;
    TestMainWindow *m_window = nullptr;
    QTimer m_watchdog;
    QStringList m_dialogs;

    static std::vector<float> tone(double hz, double seconds) {
        return TestSignals::sawtooth(hz, rate, int(seconds * rate), 0.5f);
    }

    // A low note then a high one. The step between them is the event
    // whose position the latency test compares across the two tracks
    static std::vector<float> melody(double secondsPerNote) {
        auto m = tone(lowHz, secondsPerNote);
        auto high = tone(highHz, secondsPerNote);
        m.insert(m.end(), high.begin(), high.end());
        return m;
    }

    // Singing as a function of time, so that the same singing can be had
    // at any rate: six notes of a few harmonics over 3 s, and a little
    // breath, from a bank of sinusoids
    static double singingAt(double t) {
        if (t < 0.0 || t >= 3.0) return 0.0;
        const double pi = 3.14159265358979323846;
        const double hz[] = { 220.0, 262.0, 294.0, 330.0, 262.0, 196.0 };
        const double amp[] = { 0.3, 0.45, 0.35, 0.5, 0.4, 0.3 };
        double v = 0.0;
        const int note = int(t / 0.5);
        const double tau = t - 0.5 * note;
        if (tau < 0.45) {
            const double env = std::min({ 1.0, tau / 0.02, (0.45 - tau) / 0.04 });
            for (int h = 1; h <= 4; ++h) {
                v += amp[note] * env * std::sin(2 * pi * h * hz[note] * tau +
                                                0.7 * h * note) / h;
            }
        }
        unsigned seed = 12345;
        for (int k = 0; k < 12; ++k) {
            seed = seed * 1103515245u + 12345u;
            const double f = 400.0 + double(seed % 6000);
            v += 0.004 * std::sin(2 * pi * f * t + 0.37 * k);
        }
        return v;
    }

    static std::vector<float> singing(double seconds, double atRate,
                                      double from = 0.0, float gain = 1.f) {
        std::vector<float> v(size_t(seconds * atRate));
        for (size_t i = 0; i < v.size(); ++i) {
            v[i] = gain * float(singingAt(double(i) / atRate - from));
        }
        return v;
    }

    QString writeWav(const std::vector<float> &data, double atRate) {
        QString path = m_dir.filePath
            (QString("audio-%1.wav").arg(++m_fileCounter));
        sv::WavFileWriter writer(path, atRate, 1,
                                 sv::WavFileWriter::WriteToTarget);
        const float *ptr = data.data();
        if (!writer.isOK() ||
            !writer.writeSamples(&ptr, sv::sv_frame_t(data.size())) ||
            !writer.close()) {
            return {};
        }
        return path;
    }

    QString writeWav(const std::vector<float> &data) {
        QString path = m_dir.filePath
            (QString("audio-%1.wav").arg(++m_fileCounter));
        sv::WavFileWriter writer(path, rate, 1,
                                 sv::WavFileWriter::WriteToTarget);
        const float *ptr = data.data();
        if (!writer.isOK() ||
            !writer.writeSamples(&ptr, sv::sv_frame_t(data.size())) ||
            !writer.close()) {
            return {};
        }
        return path;
    }

    void makeWindow(FakeAudioIO::Config config, bool installDevice = true,
                    bool withSonification = true) {
        delete m_window;
        m_window = new TestMainWindow(config, installDevice, withSonification);
    }

    // As a relaunch: the session closed as cleanup() closes it, and a
    // new window, which starts from the settings the old one left
    void relaunch(FakeAudioIO::Config config, bool withSonification = true) {
        QTRY_VERIFY_WITH_TIMEOUT
            (!sv::ModelTransformerFactory::getInstance()
             ->haveRunningTransformers(), 30000);
        m_window->doCloseSession();
        makeWindow(config, true, withSonification);
    }

    // A toolbar level control's wheel turned by that many steps, as the
    // user turns it: its level moves that many notches, or with Ctrl its
    // pan that many places, and the control says so to the window
    static void turnWheel(sv::LevelPanToolButton *control, int steps,
                          bool pan) {
        const QPointF at(control->width() / 2.0, control->height() / 2.0);
        for (int i = 0; i < std::abs(steps); ++i) {
            QWheelEvent wheel(at, control->mapToGlobal(at), QPoint(),
                              QPoint(0, steps > 0 ? 120 : -120),
                              Qt::NoButton,
                              pan ? Qt::ControlModifier : Qt::NoModifier,
                              Qt::NoScrollPhase, false);
            QApplication::sendEvent(control, &wheel);
        }
    }

    // The master volume's fader dragged sideways by that many pixels, as
    // the user drags it: pressed, moved and let go. (Its wheel says so
    // to the window but moves nothing)
    static void dragFader(sv::Fader *fader, int pixels) {
        const QPointF from(fader->width() / 2.0, fader->height() / 2.0);
        const QPointF to = from + QPointF(pixels, 0);
        QMouseEvent press(QEvent::MouseButtonPress, from,
                          fader->mapToGlobal(from), Qt::LeftButton,
                          Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(fader, &press);
        QMouseEvent move(QEvent::MouseMove, to, fader->mapToGlobal(to),
                         Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(fader, &move);
        QMouseEvent release(QEvent::MouseButtonRelease, to,
                            fader->mapToGlobal(to), Qt::LeftButton,
                            Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(fader, &release);
    }

    // Complete, and with the transform threads gone as well. A model
    // released while a transform thread still holds it is destroyed
    // on that thread, which is review finding 15; no test but the one
    // about that finding should depend on it
    static bool analysed(Analyser *a) {
        return a && a->getLayer(Analyser::PitchTrack) &&
            a->getLayer(Analyser::Notes) &&
            a->getInitialAnalysisCompletion() >= 100 &&
            !a->isAnalysingRange() &&
            !sv::ModelTransformerFactory::getInstance()
            ->haveRunningTransformers();
    }

    // Open path as the reference, replacing whatever is loaded, and
    // wait for pYIN
    void openReference(QString path) {
        QVERIFY(!path.isEmpty());
        m_window->discardModifications();
        QCOMPARE(m_window->openPath(path, MainWindow::ReplaceSession),
                 MainWindow::FileOpenSucceeded);
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser()), 30000);
    }

    void startTake() {
        QVERIFY(!m_window->recordTarget()->isRecording());
        m_window->doRecord();
        QVERIFY(m_window->recordTarget()->isRecording());
    }

    // Stop, then wait for pYIN on the take
    void stopTake() {
        QVERIFY(m_window->recordTarget()->isRecording());
        m_window->doRecord();
        QVERIFY(!m_window->recordTarget()->isRecording());
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser2()), 30000);
    }

    // For a test that stops a take as soon as it has looked at something:
    // stopped at once, under load the take can have nothing in it, and
    // then there is no take for stopTake() to wait for
    void waitForSomethingRecorded() {
        QTRY_VERIFY_WITH_TIMEOUT
            (m_window->recordTarget()->getRecordDuration() > rate / 2, 5000);
    }

    void take(int ms) {
        startTake();
        if (QTest::currentTestFailed()) return;
        QTest::qWait(ms);
        stopTake();
    }

    // A take stopped while the reference plays for it, with Play / Pause
    // (as Space presses it) or with Record: after Stop nothing more is
    // heard, and the cursor is back at the take's position, from where
    // Record records the same part again.  The GUI thread is held in the
    // middle of Stop, at the push of the take's command, as long as the
    // splice of a long take holds it; the device runs on after Stop, as
    // the application's does, so that anything the play source hands it
    // meanwhile is in its output.  The reference sounds only for a moment
    // from the take's position and is silent where the take stops, so
    // that what the output has after Stop can only be the reference
    // played again from there
    void verifyStopWhileTheReferencePlays(bool withSpace) {
        const sv::sv_frame_t P = sv::sv_frame_t(1.0 * rate);
        std::vector<float> reference(size_t(P), 0.f);
        auto sound = tone(lowHz, 0.3);
        reference.insert(reference.end(), sound.begin(), sound.end());
        reference.resize(size_t(6.0 * rate), 0.f);

        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        m_window->keepAudioRunning(true);
        m_window->setPlayReferenceWhileRecording(true);
        openReference(writeWav(reference));
        if (QTest::currentTestFailed()) return;

        m_window->seekTo(P);
        startTake();
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY_WITH_TIMEOUT(m_window->playSource()->isPlaying(), 2000);
        QTest::qWait(1000);
        QVERIFY2(m_window->fake()->getPlayStartFrame() >= 0,
                 "the reference was not heard during the take");

        bool held = false;
        auto hold = connect(sv::CommandHistory::getInstance(),
                            qOverload<>(&sv::CommandHistory::commandExecuted),
                            this, [&held]() {
                                if (held) return;
                                held = true;
                                QThread::msleep(500);
                            });

        QAction *stop = withSpace ? m_window->playAction()
            : m_window->recordAction();
        QVERIFY(stop && stop->isEnabled());
        size_t pressed = m_window->fake()->getCapturedOutput().size();
        stop->trigger();
        disconnect(hold);

        QVERIFY(!m_window->recordTarget()->isRecording());
        QVERIFY2(held, "no command was pushed at Stop, so the GUI thread "
                 "was not held in the middle of it");
        QVERIFY2(!m_window->playSource()->isPlaying(),
                 "the reference plays on after Stop");
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser2()), 30000);

        auto output = m_window->fake()->getCapturedOutput();
        QVERIFY2(output.size() > pressed + size_t(0.5 * rate),
                 qPrintable(QString("only %1 frames were played after Stop")
                            .arg(qint64(output.size()) - qint64(pressed))));
        float peak = 0.f;
        size_t loudest = pressed;
        for (size_t i = pressed; i < output.size(); ++i) {
            if (std::fabs(output[i]) > peak) {
                peak = std::fabs(output[i]);
                loudest = i;
            }
        }
        QVERIFY2(peak < 1e-4f,
                 qPrintable(QString("%1 s after Stop the output reached %2: "
                                    "the reference was played again from "
                                    "the take's position")
                            .arg(double(loudest - pressed) / rate)
                            .arg(peak)));

        QCOMPARE(m_window->playbackFrame(), P);
    }

    // Record pressed while the reference plays, as Ctrl+Space presses it
    // during playback, the device kept running as the application keeps
    // it. Playback runs from a second in for a while first, so that where
    // it stops is not where it started. Gives the frame playback had
    // reached just before the press, and where the output was then
    void recordDuringPlayback(bool playReference, sv::sv_frame_t &reached,
                              size_t &pressed) {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 4.0);
        makeWindow(config);
        m_window->keepAudioRunning(true);
        m_window->setPlayReferenceWhileRecording(playReference);
        openReference(writeWav(tone(lowHz, 8.0)));
        if (QTest::currentTestFailed()) return;

        const sv::sv_frame_t from = sv::sv_frame_t(1.0 * rate);
        m_window->seekTo(from);
        m_window->doPlay();
        QVERIFY(m_window->playSource()->isPlaying());
        QTest::qWait(700);
        QVERIFY(m_window->playSource()->isPlaying());

        reached = m_window->playbackFrame();
        QVERIFY2(reached > from + sv::sv_frame_t(0.3 * rate),
                 qPrintable(QString("playback from frame %1 was only at %2")
                            .arg(from).arg(reached)));

        QAction *record = m_window->recordAction();
        QVERIFY(record && record->isEnabled());
        pressed = m_window->fake()->getCapturedOutput().size();
        record->trigger();
        QVERIFY(m_window->recordTarget()->isRecording());
        QVERIFY2(!m_window->playAction()->isChecked(),
                 "Play / Pause still shows playback after Record");
    }

    // The take started during playback starts where playback stopped, as
    // it would from there with playback stopped first
    void verifyTakeFromWherePlaybackStopped(sv::sv_frame_t reached) {
        const sv::sv_frame_t P = m_window->takePosition();
        QVERIFY2(P >= reached && P < reached + sv::sv_frame_t(0.3 * rate),
                 qPrintable(QString("playback was at frame %1 just before "
                                    "Record, and the take starts at %2")
                            .arg(reached).arg(P)));
        auto ranges = m_window->takes()->getCoverage().getRanges();
        QCOMPARE(int(ranges.size()), 1);
        QCOMPARE(ranges[0].start, P);
        QCOMPARE(m_window->playbackFrame(), P);
    }

    // A round trip as the audio check would have kept it for the fake
    // device (the default devices, the Preferences naming none) recording
    // at deviceRate, 44.1 kHz unless given, measured while the device
    // reported the given latencies, in frames at that rate. cleanup()
    // forgets it
    static void storeRoundTrip(int roundTrip, int reportedOutput,
                               int reportedInput, double deviceRate = rate) {
        LatencyCalibration::Figure figure;
        figure.roundTrip = roundTrip / deviceRate;
        figure.date = QDateTime::currentDateTimeUtc();
        figure.reportedOutput = reportedOutput / deviceRate;
        figure.reportedInput = reportedInput / deviceRate;
        QSettings settings;
        LatencyCalibration::store
            (settings, LatencyCalibration::currentKey(settings, deviceRate),
             figure);
    }

    // The Devices menu's line about the latency, as it reads when the
    // menu is opened
    QString latencyLine() {
        emit m_window->devicesMenu()->aboutToShow();
        return m_window->latencyLineAction()->text();
    }

    static sv::EventVector pitchEvents(sv::Layer *layer) {
        if (!layer) return {};
        auto model = sv::ModelById::getAs<sv::SparseTimeValueModel>
            (layer->getModel());
        if (!model) return {};
        return model->getAllEvents();
    }

    static sv::EventVector pitchEvents(Analyser *a) {
        return a ? pitchEvents(a->getLayer(Analyser::PitchTrack))
            : sv::EventVector();
    }

    static sv::EventVector noteEvents(sv::Layer *layer) {
        if (!layer) return {};
        auto model = sv::ModelById::getAs<sv::NoteModel>(layer->getModel());
        if (!model) return {};
        return model->getAllEvents();
    }

    static sv::EventVector eventsBetween(const sv::EventVector &events,
                                         sv::sv_frame_t from,
                                         sv::sv_frame_t to) {
        sv::EventVector result;
        for (const auto &e : events) {
            if (e.getFrame() >= from && e.getFrame() < to) {
                result.push_back(e);
            }
        }
        return result;
    }

    // The audio of the take: one file, starting at frame 0 of the
    // reference's timeline, silent where nothing has been recorded
    std::shared_ptr<sv::WaveFileModel> takeAudio() {
        Analyser *a2 = m_window->analyser2();
        if (!a2) return nullptr;
        return sv::ModelById::getAs<sv::WaveFileModel>(a2->getMainModelId());
    }

    // What is in the take's audio file itself over [from, to), rather
    // than what a model makes of it
    double takeAudioRms(sv::sv_frame_t from, sv::sv_frame_t to) {
        QString path = m_window->takes()->getAudioPath();
        if (path.isEmpty() || to <= from) return -1.0;
        sv::WavFileReader reader { sv::FileSource(path) };
        if (!reader.isOK()) return -1.0;
        auto data = reader.getInterleavedFrames(from, to - from);
        if (data.empty()) return -1.0;
        double sum = 0.0;
        for (float v : data) sum += double(v) * double(v);
        return std::sqrt(sum / double(data.size()));
    }

    static double medianHz(const sv::EventVector &events) {
        std::vector<double> values;
        for (const auto &e : events) values.push_back(e.getValue());
        if (values.empty()) return 0.0;
        std::sort(values.begin(), values.end());
        return values[values.size() / 2];
    }

    // Frame of the first event above the midpoint of the two notes,
    // or -1
    static sv::sv_frame_t stepFrame(const sv::EventVector &events) {
        double mid = std::sqrt(lowHz * highHz);
        for (const auto &e : events) {
            if (e.getValue() > mid) return e.getFrame();
        }
        return -1;
    }

    static int colourOf(sv::Layer *layer) {
        auto scl = qobject_cast<sv::SingleColourLayer *>(layer);
        return scl ? scl->getBaseColour() : -1;
    }

    static int colourNamed(QString name) {
        return sv::ColourDatabase::getInstance()->getColourIndex(name);
    }

    // Amplitude of the hz component of data[from, from+n)
    static double amplitudeAt(const std::vector<float> &data,
                              size_t from, size_t n, double hz) {
        if (from + n > data.size()) return -1.0;
        double re = 0.0, im = 0.0;
        for (size_t i = 0; i < n; ++i) {
            double phase = 2.0 * TestSignals::kPi * hz * double(i) / rate;
            re += data[from + i] * std::cos(phase);
            im += data[from + i] * std::sin(phase);
        }
        return 2.0 * std::sqrt(re * re + im * im) / double(n);
    }

    // Every model the play source holds is alive and in use by a layer
    // (review finding 6)
    void verifyPlaySourceClean() {
        for (sv::ModelId id : m_window->playSource()->getModels()) {
            QVERIFY2(sv::ModelById::get(id),
                     qPrintable(QString("the play source holds model %1, "
                                        "which no longer exists")
                                .arg(id.untyped)));
            QVERIFY2(layersOnModel(id) > 0,
                     qPrintable(QString("the play source holds model %1, "
                                        "which no layer uses")
                                .arg(id.untyped)));
        }
    }

    int layersOnModel(sv::ModelId id) {
        int n = 0;
        for (sv::Layer *layer : m_window->document()->getLayers()) {
            if (layer->getModel() == id) ++n;
        }
        return n;
    }

    int backgroundMusicLayersInDocument() {
        int n = 0;
        for (sv::Layer *layer : m_window->document()->getLayers()) {
            if (layer->objectName() == "Background Music") ++n;
        }
        return n;
    }

    // One for the reference and one for the take: a second pair for the
    // take means its layers were analysed again instead of being claimed
    int noteLayersInPane0() {
        int n = 0;
        sv::Pane *pane = m_window->paneStack()->getPane(0);
        if (!pane) return 0;
        for (int i = 0; i < pane->getLayerCount(); ++i) {
            if (qobject_cast<sv::FlexiNoteLayer *>(pane->getLayer(i))) ++n;
        }
        return n;
    }

    bool paneHasLayer(int paneIndex, sv::Layer *layer) {
        sv::Pane *pane = m_window->paneStack()->getPane(paneIndex);
        if (!pane) return false;
        for (int i = 0; i < pane->getLayerCount(); ++i) {
            if (pane->getLayer(i) == layer) return true;
        }
        return false;
    }

    bool documentHasLayer(sv::Layer *layer) {
        for (sv::Layer *l : m_window->document()->getLayers()) {
            if (l == layer) return true;
        }
        return false;
    }

    // Save a session holding only the reference, and open it again.
    // Only a session load sets MainWindowBase::m_timeRulerLayer, which
    // is what puts the shared ruler into the extra panes
    void reopenAsSession() {
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;
        QString session = m_dir.filePath
            (QString("session-%1.ton").arg(++m_fileCounter));
        QVERIFY(m_window->saveSessionFile(session));
        m_window->doCloseSession();
        openReference(session);
        if (QTest::currentTestFailed()) return;
        QVERIFY2(m_window->timeRuler(),
                 "the session load did not find the time ruler");
        QVERIFY(paneHasLayer(1, m_window->timeRuler()));
    }

    // Open a session that has just been saved, with the reference analysed
    // (claimed, in fact: a restored session has its layers) and the takes
    // of the session read from the file
    void reopenSession(QString path) {
        m_window->doCloseSession();
        m_window->discardModifications();
        QCOMPARE(m_window->openPath(path, MainWindow::ReplaceSession),
                 MainWindow::FileOpenSucceeded);
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser()), 30000);
    }

    // Take the <takes> element out of a saved session file, making it what
    // a .ton written before phase 7b is: the same document with no takes in
    // it.  The file is bzip2, as the session reader and writer leave it
    // "" on success, else what went wrong
    QString removeTakesElement(QString path) {
        return removeFromSession(path, "<takes", "</takes>");
    }

    // The same for the <analysis> element: a .ton written before the
    // analysis options were kept
    QString removeAnalysisElement(QString path) {
        return removeFromSession(path, "<analysis ", "/>");
    }

    // Take what runs from the first start to the end of the first end
    // after it out of a saved session file
    QString removeFromSession(QString path, QByteArray start, QByteArray end) {
        QByteArray document;
        {
            sv::BZipFileDevice file(path);
            if (!file.open(QIODevice::ReadOnly)) {
                return "could not read " + path + ": " + file.errorString();
            }
            document = file.readAll();
            file.close();
        }
        if (document.isEmpty()) return "read nothing from " + path;

        int from = document.indexOf(start);
        int to = from < 0 ? -1 : document.indexOf(end, from);
        if (from < 0 || to < from) {
            return "no " + QString(start) + " in " + path;
        }
        document.remove(from, to + int(end.size()) - from);

        sv::BZipFileDevice out(path);
        if (!out.open(QIODevice::WriteOnly)) {
            return "could not write " + path + ": " + out.errorString();
        }
        qint64 written = out.write(document);
        out.close();
        if (written != document.size()) {
            return QString("wrote %1 of %2 bytes to ").arg(written)
                .arg(document.size()) + path;
        }
        return "";
    }

    // A file's bytes, as they are on disk
    static QByteArray fileContents(QString path) {
        QFile f(path);
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    }

    // A saved session's document, which is bzip2 on disk
    static QByteArray sessionDocument(QString path) {
        sv::BZipFileDevice file(path);
        if (!file.open(QIODevice::ReadOnly)) return QByteArray();
        QByteArray document = file.readAll();
        file.close();
        return document;
    }

    // The names of the audio files in a folder, in order
    static QStringList wavsIn(QString folder) {
        return QDir(folder).entryList(QStringList { "*.wav" }, QDir::Files,
                                      QDir::Name);
    }

    static QString nameOf(QString path) {
        return QFileInfo(path).fileName();
    }

    // Put text into a saved session file before the first occurrence of
    // another, as removeTakesElement() takes some out.  "" on success,
    // else what went wrong
    QString insertIntoSession(QString path, QByteArray before,
                              QByteArray text) {
        QByteArray document;
        {
            sv::BZipFileDevice file(path);
            if (!file.open(QIODevice::ReadOnly)) {
                return "could not read " + path + ": " + file.errorString();
            }
            document = file.readAll();
            file.close();
        }
        int at = document.indexOf(before);
        if (at < 0) return "no " + QString(before) + " in " + path;
        document.insert(at, text);

        sv::BZipFileDevice out(path);
        if (!out.open(QIODevice::WriteOnly)) {
            return "could not write " + path + ": " + out.errorString();
        }
        qint64 written = out.write(document);
        out.close();
        if (written != document.size()) {
            return QString("wrote %1 of %2 bytes to ").arg(written)
                .arg(document.size()) + path;
        }
        return "";
    }

    // The dialogs the watchdog has dismissed so far, taken off the list so
    // that cleanup() does not fail the test with them: for a test that
    // expects one
    QStringList takeDialogs() {
        QStringList dialogs = m_dialogs;
        m_dialogs.clear();
        return dialogs;
    }

    // The dialogs seen so far whose text holds this, taken off the list
    // along with the ones before them: for a test that expects one of its
    // own among the dialogs another part of the application showed first
    QStringList dialogsMatching(QString text) {
        QStringList matching;
        for (const QString &dialog : takeDialogs()) {
            if (dialog.contains(text)) matching.push_back(dialog);
        }
        return matching;
    }

    // As dialogsMatching(), for message boxes with this title as well.
    // Not on macOS, which shows no title on a message box, and Qt keeps
    // none there: the text alone must tell the box apart
    QStringList messagesMatching(QString title, QString text) {
        QStringList matching;
        for (const QString &dialog : dialogsMatching(text)) {
#ifdef Q_OS_MACOS
            Q_UNUSED(title);
            matching.push_back(dialog);
#else
            if (dialog.startsWith(title + ": ")) matching.push_back(dialog);
#endif
        }
        return matching;
    }

    // Audio in the session besides the reference: one model per take that
    // is on show, and nothing left over from a session load
    int audioModelsBesidesReference() {
        int n = 0;
        for (sv::ModelId id : m_window->document()->getModels()) {
            if (id == m_window->mainModelId()) continue;
            if (sv::ModelById::isa<sv::WaveFileModel>(id)) ++n;
        }
        return n;
    }

    int waveformLayersInPane0() {
        int n = 0;
        sv::Pane *pane = m_window->paneStack()->getPane(0);
        if (!pane) return 0;
        for (int i = 0; i < pane->getLayerCount(); ++i) {
            if (qobject_cast<sv::WaveformLayer *>(pane->getLayer(i))) ++n;
        }
        return n;
    }

    // The same events after a session round trip. Frames, durations and
    // labels come back exactly; a value goes through QString::arg(float)
    // in Event::toXml(), which keeps six significant figures
    void verifyEventsSurvived(const sv::EventVector &before,
                              const sv::EventVector &after,
                              const char *what) {
        QVERIFY2(before.size() == after.size(),
                 qPrintable(QString("%1: %2 events before, %3 after")
                            .arg(what).arg(before.size()).arg(after.size())));
        for (size_t i = 0; i < before.size(); ++i) {
            QVERIFY2(before[i].getFrame() == after[i].getFrame(),
                     qPrintable(QString("%1: event %2 was at frame %3, is at %4")
                                .arg(what).arg(i)
                                .arg(before[i].getFrame())
                                .arg(after[i].getFrame())));
            QCOMPARE(after[i].getDuration(), before[i].getDuration());
            double value = before[i].getValue();
            QVERIFY2(std::fabs(after[i].getValue() - value) <=
                     1e-5 * std::fabs(value) + 1e-6,
                     qPrintable(QString("%1: event %2 had the value %3, has %4")
                                .arg(what).arg(i).arg(value)
                                .arg(after[i].getValue())));
        }
    }

    void verifyRulerIntact() {
        QVERIFY(m_window->timeRuler());
        QVERIFY2(documentHasLayer(m_window->timeRuler()),
                 "the shared time ruler was deleted from the document");
        QVERIFY2(paneHasLayer(1, m_window->timeRuler()),
                 "the shared time ruler is no longer in the ruler pane");
    }

    // The coverage strip: the layer in pane 0 whose regions are the
    // ranges of the take that hold recorded singing

    sv::RegionLayer *stripLayer() {
        return m_window->coverageStrip()->getLayer();
    }

    // The strips of the active take, and of every take: each take of the
    // session has one, and only the active take's is on show
    int stripLayersInPane0() {
        return stripLayersNamed
            (CoverageStrip::layerName(m_window->takes()->getActiveName()));
    }

    int allStripLayersInPane0() {
        return stripLayersNamed("");
    }

    int stripLayersNamed(QString name) {
        int n = 0;
        sv::Pane *pane = m_window->paneStack()->getPane(0);
        if (!pane) return 0;
        for (int i = 0; i < pane->getLayerCount(); ++i) {
            QString takeName;
            TakeLayers::Kind kind;
            if (!TakeLayers::parse(pane->getLayer(i)->objectName(),
                                   takeName, kind)) continue;
            if (kind != TakeLayers::Coverage) continue;
            if (name != "" && pane->getLayer(i)->objectName() != name) continue;
            ++n;
        }
        return n;
    }

    // The layers of the take of this name, found the way MainWindow and
    // (from 7b) a session restore find them: by their object names
    TakeLayers::Found takeLayers(QString name) {
        return TakeLayers::find(m_window->paneStack()->getPane(0), name);
    }

    // What a take that is not the active one has to be: hidden, silent and
    // out of the play source, so that it is neither seen nor heard and
    // cannot hold playback open past the end of the active take's audio
    void verifyTakeIsPutAway(QString name) {
        sv::Pane *pane = m_window->paneStack()->getPane(0);
        QVERIFY(pane);
        TakeLayers::Found found = takeLayers(name);
        auto models = m_window->playSource()->getModels();
        for (sv::Layer *layer : { static_cast<sv::Layer *>(found.pitch),
                                  static_cast<sv::Layer *>(found.notes),
                                  static_cast<sv::Layer *>(found.coverage) }) {
            if (!layer) continue;
            QVERIFY2(layer->isLayerDormant(pane),
                     qPrintable(QString("%1 is not hidden")
                                .arg(layer->objectName())));
            auto params = layer->getPlayParameters();
            QVERIFY2(!params || !params->isPlayAudible(),
                     qPrintable(QString("%1 can be heard")
                                .arg(layer->objectName())));
            QVERIFY2(!models.count(layer->getModel()),
                     qPrintable(QString("%1 is still in the play source")
                                .arg(layer->objectName())));
            auto model = sv::ModelById::get(layer->getModel());
            QVERIFY2(model && model->getSourceModel().isNone(),
                     qPrintable(QString("%1 still has a source model, so an "
                                        "analyser could claim it")
                                .arg(layer->objectName())));
        }
    }

    // What the strip shows, from the regions of its model rather than
    // from the object that keeps it
    sv::EventVector stripEvents() {
        sv::RegionLayer *layer = stripLayer();
        if (!layer) return {};
        auto model = sv::ModelById::getAs<sv::RegionModel>(layer->getModel());
        if (!model) return {};
        return model->getAllEvents();
    }

    // The topmost note layer of pane 0: what Pane::getTopFlexiNoteLayer()
    // finds, and what NoteEditMode -- the only editing mode Tony sets for
    // that pane -- acts on
    sv::Layer *topNoteLayerInPane0() {
        sv::Pane *pane = m_window->paneStack()->getPane(0);
        if (!pane) return nullptr;
        for (int i = pane->getLayerCount() - 1; i >= 0; --i) {
            if (qobject_cast<sv::FlexiNoteLayer *>(pane->getLayer(i))) {
                return pane->getLayer(i);
            }
        }
        return nullptr;
    }

    // One strip, its regions the take's coverage, and out of reach of the
    // editing tools: not the pane's selected layer, and the layer the
    // note tool acts on is still the take's notes
    void verifyStripMatchesTake() {
        QCOMPARE(stripLayersInPane0(), 1);
        QVERIFY(stripLayer());
        QCOMPARE(stripEvents(),
                 m_window->takes()->getCoverage().toEvents());

        sv::Pane *pane = m_window->paneStack()->getPane(0);
        QVERIFY(pane && pane->getLayerCount() > 0);
        QVERIFY2(pane->getSelectedLayer() != stripLayer(),
                 "the coverage strip is the pane's selected layer");
        QVERIFY(m_window->analyser2());
        QCOMPARE(topNoteLayerInPane0(),
                 m_window->analyser2()->getLayer(Analyser::Notes));
    }

    // The take has its sound: there is audio under it, and the file the
    // take names holds the singing
    void verifyTakeHasSound() {
        QVERIFY(m_window->takes()->haveTake());
        QVERIFY(takeAudio());
        Coverage::Ranges ranges = m_window->takes()->getCoverage().getRanges();
        QVERIFY(!ranges.empty());
        QVERIFY2(takeAudioRms(ranges[0].start + 1000, ranges[0].end - 1000) >
                 0.01, "the file the take names holds no sound");
    }

    // Undo and redo, and what they say they did.  CommandHistory has no
    // accessor for the top of its stack, and the name of the command it
    // unexecutes is the same thing; "" means there was nothing to undo
    QString undoOnce() {
        QString name;
        auto *history = sv::CommandHistory::getInstance();
        auto conn = connect(history, &sv::CommandHistory::commandUnexecuted,
                            this, [&name](sv::Command *c) {
                                if (c) name = c->getName();
                            });
        history->undo();
        disconnect(conn);
        return name;
    }

    QString redoOnce() {
        QString name;
        auto *history = sv::CommandHistory::getInstance();
        auto conn = connect(history,
                            qOverload<sv::Command *>
                            (&sv::CommandHistory::commandExecuted),
                            this, [&name](sv::Command *c) {
                                if (c) name = c->getName();
                            });
        history->redo();
        disconnect(conn);
        return name;
    }

    // A layer's voiced pitches within the selection
    static std::vector<double> pitchesIn(sv::Layer *layer, sv::Selection sel) {
        std::vector<double> hz;
        auto model = layer ?
            sv::ModelById::getAs<sv::SparseTimeValueModel>(layer->getModel()) :
            nullptr;
        if (!model) return hz;
        for (const sv::Event &e : model->getEventsStartingWithin
                 (sel.getStartFrame(), sel.getEndFrame() - sel.getStartFrame())) {
            if (e.getValue() > 0) hz.push_back(e.getValue());
        }
        return hz;
    }

    // The analyser's pitch candidates in its pane
    static std::vector<sv::Layer *> candidateLayers(Analyser *a) {
        std::vector<sv::Layer *> found;
        sv::Pane *pane = a->getPane();
        for (int i = 0; i < pane->getLayerCount(); ++i) {
            sv::Layer *layer = pane->getLayer(i);
            if (layer->getLayerPresentationName() == "candidate") {
                found.push_back(layer);
            }
        }
        return found;
    }

    // Two voices a just major third apart (whole numbers of samples per
    // period), the upper the louder for the first two seconds and the
    // lower for the last two, so that the strongest changes voice at 2 s
    static constexpr double thirdHz = lowHz * 5 / 4;
    static std::vector<float> crossingThird() {
        std::vector<float> lower = tone(lowHz, 4.0), upper = tone(thirdHz, 4.0);
        std::vector<float> m(lower.size());
        for (size_t i = 0; i < m.size(); ++i) {
            const bool first = i < m.size() / 2;
            m[i] = (first ? 0.25f : 0.6f) * lower[i] + (first ? 0.6f : 0.25f) * upper[i];
        }
        return m;
    }

    // The share of pitches near hz
    static double shareNear(const std::vector<double> &pitches, double hz) {
        if (pitches.empty()) return 0.0;
        int onIt = 0;
        for (double p : pitches) {
            if (std::abs(TestSignals::centsBetween(p, hz)) < 50.0) ++onIt;
        }
        return double(onIt) / pitches.size();
    }

    // Selects from start to end, in seconds, alone, as the user does
    sv::Selection selectSeconds(double start, double end) {
        m_window->clearSelections();
        m_window->selectRange(sv::sv_frame_t(start * rate),
                              sv::sv_frame_t(end * rate));
        auto selections = m_window->selections();
        return selections.empty() ? sv::Selection() : *selections.begin();
    }

    // Everything about the singing of a take that an undo or a redo has
    // to restore exactly
    struct TakeSnapshot {
        QString path;
        Coverage::Ranges coverage;
        sv::EventVector strip;
        sv::EventVector pitch;
        sv::EventVector notes;
        sv::sv_frame_t frames = -1;
    };

    TakeSnapshot snapshotTake() {
        TakeSnapshot s;
        s.path = m_window->takes()->getAudioPath();
        s.coverage = m_window->takes()->getCoverage().getRanges();
        s.strip = stripEvents();
        Analyser *a2 = m_window->analyser2();
        s.pitch = pitchEvents(a2);
        s.notes = a2 ? noteEvents(a2->getLayer(Analyser::Notes))
            : sv::EventVector();
        // Waited for, as verifyTakeMatches() waits: the model of a file
        // just opened (as after an erase) says 0 frames until it has read
        // the file, and under load that can outlast the call
        if (auto audio = takeAudio()) {
            QElapsedTimer waited;
            waited.start();
            while (!audio->isReady() && waited.elapsed() < 30000) {
                QTest::qWait(10);
            }
            s.frames = audio->getFrameCount();
        }
        return s;
    }

    // The same take again, down to every pitch event and note.  A model
    // of a file that has just been opened takes a moment to say how long
    // it is, so the frame count is the one thing worth waiting for
    void verifyTakeMatches(const TakeSnapshot &s) {
        QCOMPARE(m_window->takes()->getAudioPath(), s.path);
        QCOMPARE(m_window->takes()->getCoverage().getRanges(), s.coverage);
        QCOMPARE(stripEvents(), s.strip);
        Analyser *a2 = m_window->analyser2();
        QCOMPARE(pitchEvents(a2), s.pitch);
        QCOMPARE(a2 ? noteEvents(a2->getLayer(Analyser::Notes))
                 : sv::EventVector(), s.notes);
        if (s.frames >= 0) {
            QTRY_VERIFY(takeAudio() &&
                        takeAudio()->getFrameCount() == s.frames);
        }
    }

    // The transposition of a take (Takes > Transpose): the music, and the
    // pitch to follow with it, some semitones up or down

    // How loud a tone at hz is in what one ear heard, over 0.6 s from
    // "from" on
    double heard(int channel, size_t from, double hz) {
        return amplitudeAt(m_window->fake()->getCapturedOutput(channel),
                           from, 26400, hz);
    }

    static double transposed(double hz, int semitones) {
        return hz * std::pow(2.0, semitones / 12.0);
    }

    // A low note and then a high one, with a silence between them: the
    // high one begins "first" seconds in. A note that begins out of
    // silence says when it was heard to within 3 ms, a few semitones off;
    // the bare step of melody(), which the shifter blurs, to within 10
    static std::vector<float> partedNotes(double first, double then) {
        auto notes = tone(lowHz, first - 0.1);
        notes.resize(size_t(first * rate), 0.f);
        auto high = tone(highHz, then);
        notes.insert(notes.end(), high.begin(), high.end());
        return notes;
    }

    // The take's audio, from the start of the song on
    std::vector<float> takeSound() {
        auto wave = takeAudio();
        if (!wave) return {};
        auto data = wave->getData(0, 0, wave->getFrameCount());
        return std::vector<float>(data.begin(), data.end());
    }

    // Where the note begins that is to begin about "around": where the
    // level over 10 ms first passes half of its highest there, or -1 for
    // silence. The search starts in the silence before the note
    static sv::sv_frame_t noteStart(const std::vector<float> &data,
                                    double around) {
        const size_t window = size_t(0.01 * rate);
        const size_t from = size_t((around - 0.05) * rate);
        const size_t to = size_t((around + 0.1) * rate);
        if (to + window > data.size()) return -1;
        std::vector<double> levels;
        for (size_t at = from; at < to; at += 16) {
            double sum = 0.0;
            for (size_t i = 0; i < window; ++i) {
                sum += double(data[at + i]) * data[at + i];
            }
            levels.push_back(std::sqrt(sum / double(window)));
        }
        const double highest = *std::max_element(levels.begin(), levels.end());
        if (highest < 0.05) return -1;
        size_t i = 0;
        while (levels[i] < highest / 2) ++i;
        return sv::sv_frame_t(from + 16 * i + window / 2);
    }

    // What is loudest from 50 Hz to 1000 in 0.15 s of data: of a sawtooth
    // its own pitch, whichever octave that is in. 0 past the end of data
    static double loudestHz(const std::vector<float> &data, double from) {
        const size_t start = size_t(from * rate), n = size_t(0.15 * rate);
        double loudest = 0.0, level = 0.0;
        auto tryHz = [&](double hz) {
            double here = amplitudeAt(data, start, n, hz);
            if (here > level) { level = here; loudest = hz; }
        };
        double step = rate / double(2 * n);
        for (double hz = 50.0; hz < 1000.0; hz += step) tryHz(hz);
        for (; step > 0.01; step /= 2) {
            const double around = loudest;
            tryHz(around - step);
            tryHz(around + step);
        }
        return loudest;
    }

    // How many frames the device has asked for, which is where the
    // captured output ends
    size_t playedFrames() {
        return size_t(std::llround(m_window->fake()->getCurrentTime() * rate));
    }

    // To within a block or so of the device's, which QTRY_VERIFY, looking
    // every 50 ms, is not
    void waitUntilPlayed(size_t frame) {
        QElapsedTimer waited;
        waited.start();
        while (playedFrames() < frame) {
            QVERIFY2(waited.elapsed() < 8000, "playback does not get on");
            QCoreApplication::processEvents();
            QThread::msleep(1);
        }
    }

    // Play from a frame of the song on, and wait until it is heard.
    // "began" is where in the output that is, and "waitedMs" how long it
    // took from the call, by the clock on the wall
    void playFrom(sv::sv_frame_t frame, size_t &began, qint64 &waitedMs) {
        size_t looked = playedFrames();
        m_window->seekTo(frame);
        QElapsedTimer waited;
        waited.start();
        m_window->doPlay();
        QVERIFY(m_window->playSource()->isPlaying());
        while (true) {
            waitedMs = waited.elapsed();
            const auto output = m_window->fake()->getCapturedOutput(0);
            while (looked < output.size() &&
                   std::fabs(output[looked]) < 0.01f) ++looked;
            if (looked < output.size()) break;
            QVERIFY2(waitedMs < 3000, "nothing is heard");
            QCoreApplication::processEvents();
            QThread::msleep(1);
        }
        began = looked;
    }

    void playFrom(sv::sv_frame_t frame, size_t &began) {
        qint64 waitedMs = 0;
        playFrom(frame, began, waitedMs);
    }

    // The longest silence in data[from, to), in frames
    static size_t longestSilence(const std::vector<float> &data,
                                 size_t from, size_t to) {
        size_t quiet = 0, longest = 0;
        for (size_t i = from; i < to && i < data.size(); ++i) {
            quiet = (std::fabs(data[i]) < 1e-3f ? quiet + 1 : 0);
            longest = std::max(longest, quiet);
        }
        return longest;
    }

    // A note in every half second of a song, half as long as that, from
    // 0.1 s on in it: 'l' for a low one, 'h' for a high one and '-' for
    // none. Each says by its start where in the song playback is, and by
    // its pitch a little more
    static std::vector<float> notesHalfASecondApart(const char *pitches) {
        std::vector<float> song;
        for (const char *p = pitches; *p; ++p) {
            song.resize(song.size() + size_t(0.1 * rate), 0.f);
            const auto note = TestSignals::sine(*p == 'l' ? lowHz : highHz,
                                                rate, int(0.25 * rate),
                                                *p == '-' ? 0.0 : 0.3);
            song.insert(song.end(), note.begin(), note.end());
            song.resize(song.size() + size_t(0.15 * rate), 0.f);
        }
        return song;
    }

    // What was heard of such a song, note by note from the first, which
    // is at "began" in the output: how many ms late (or early, below 0)
    // each came by the first one, and its pitch. Infinitely late, and no
    // pitch, where none was heard from 50 ms before to 100 ms after
    struct HeardNote { double lateMs; double hz; };
    static std::vector<HeardNote> notesHeard(const std::vector<float> &output,
                                             size_t began, int count) {
        std::vector<HeardNote> notes;
        const auto first = noteStart(output, double(began) / rate);
        for (int i = 0; i < count; ++i) {
            const double due = double(first) / rate + 0.5 * i;
            const auto start = noteStart(output, due);
            if (first < 0 || start < 0) {
                notes.push_back({ INFINITY, 0.0 });
                continue;
            }
            const double at = double(start) / rate;
            notes.push_back({ 1000.0 * (at - due),
                              loudestHz(output, at + 0.03) });
        }
        return notes;
    }

    // The stretches of sound in data from "from" on, between silences of
    // 2 ms or more, and the pitch of each by how often it crosses zero.
    // Not one to a note where playback runs dry on a slow machine: a note
    // is then in pieces, which are still as long together. What is too
    // short to have a pitch is left out
    struct Stretch { size_t from; size_t to; double hz; };
    static std::vector<Stretch> stretchesOfSound(const std::vector<float> &data,
                                                 size_t from) {
        const size_t silence = size_t(0.002 * rate);
        const size_t shortest = size_t(0.01 * rate);
        std::vector<Stretch> stretches;
        for (size_t i = from; i < data.size(); ) {
            if (std::fabs(data[i]) < 0.01f) { ++i; continue; }
            size_t end = i, quiet = 0, first = 0, last = 0;
            int crossings = 0;
            size_t at = i;
            for (; at < data.size() && quiet < silence; ++at) {
                quiet = (std::fabs(data[at]) < 0.01f ? quiet + 1 : 0);
                if (quiet == 0) end = at + 1;
                if (at > i && data[at-1] <= 0.f && data[at] > 0.f) {
                    if (crossings++ == 0) first = at;
                    last = at;
                }
            }
            if (end - i >= shortest && crossings > 1) {
                stretches.push_back({ i, end, (crossings - 1) * rate /
                                      double(last - first) });
            }
            i = at;
        }
        return stretches;
    }

    // For how long there was sound from a frame of the output on
    size_t soundSince(size_t from) {
        size_t frames = 0;
        for (const auto &stretch :
                 stretchesOfSound(m_window->fake()->getCapturedOutput(0), from)) {
            frames += stretch.to - stretch.from;
        }
        return frames;
    }

    static QString describe(const std::vector<HeardNote> &notes) {
        QStringList list;
        for (const auto &note : notes) {
            list << QString("%1 Hz %2 ms late")
                .arg(note.hz, 0, 'f', 1).arg(note.lateMs, 0, 'f', 1);
        }
        return list.join(", ");
    }

    // The reference's level, as its fader on the toolbar moves it but for
    // the user's settings
    void moveReferenceLevel(float gain) {
        auto params = m_window->analyser()->getLayer(Analyser::Audio)
            ->getPlayParameters();
        QVERIFY(params);
        params->setPlayGain(gain);
    }

    // The largest jump in a sine of the given pitch in data[from, to):
    // how far a frame is from where the two before it lead. The tone
    // itself has none, a step in its level one of that size at most
    static double largestJump(const std::vector<float> &data, size_t from,
                              size_t to, double hz) {
        const double c = 2.0 * std::cos(2.0 * TestSignals::kPi * hz / rate);
        double largest = 0.0;
        for (size_t i = from + 2; i < to && i < data.size(); ++i) {
            largest = std::max(largest, std::fabs
                               (data[i] - c * data[i-1] + data[i-2]));
        }
        return largest;
    }

    // A window with this song in sixteen channels. They make any machine
    // slow at transposing, for what only shows on one that is
    void openInSixteenChannels(const std::vector<float> &song) {
        FakeAudioIO::Config config;
        config.channels = 16;
        makeWindow(config, true, false);
        const QString path = m_dir.filePath
            (QString("audio-%1.wav").arg(++m_fileCounter));
        {
            sv::WavFileWriter writer(path, rate, 16,
                                     sv::WavFileWriter::WriteToTarget);
            const std::vector<const float *> channels(16, song.data());
            QVERIFY(writer.isOK() &&
                    writer.writeSamples(channels.data(),
                                        sv::sv_frame_t(song.size())) &&
                    writer.close());
        }
        openReference(path);
    }

    // Two seconds of a low tone and then a high one, and playback that has
    // been in the high one and is stopped: what is played next is played
    // from standstill, but not from nothing
    static std::vector<float> lowThenHigh() {
        auto song = TestSignals::sine(lowHz, rate, int(2 * rate), 0.3);
        const auto then = TestSignals::sine(highHz, rate, int(3 * rate), 0.3);
        song.insert(song.end(), then.begin(), then.end());
        return song;
    }

    void openLowThenHigh() {
        makeWindow(FakeAudioIO::Config(), true, false);
        openReference(writeWav(lowThenHigh()));
    }

    void stopInTheHighTone() {
        size_t began = 0;
        playFrom(sv::sv_frame_t(3.0 * rate), began);
        if (QTest::currentTestFailed()) return;
        waitUntilPlayed(began + size_t(0.2 * rate));
        if (QTest::currentTestFailed()) return;
        m_window->doPlay();
        QVERIFY(!m_window->playSource()->isPlaying());
    }

    // The song from its start, which "semitones" up is a low tone. What
    // was heard in the first 0.15 s has to be that, and within a time
    // that means nothing in sixteen channels: those are there to be slow
    void playTheLowTone(int semitones, int withinMs = 500) {
        size_t began = 0;
        qint64 waited = 0;
        playFrom(0, began, waited);
        if (QTest::currentTestFailed()) return;
        const size_t n = size_t(0.15 * rate);
        waitUntilPlayed(began + n);
        if (QTest::currentTestFailed()) return;
        m_window->doPlay();
        const auto output = m_window->fake()->getCapturedOutput(0);
        const double start = amplitudeAt(output, began, n,
                                         transposed(lowHz, semitones));
        const double other = amplitudeAt(output, began, n,
                                         transposed(highHz, semitones));
        const QString detail =
            QString("at %1 semitones it was heard after %2 ms, the start of "
                    "the song at %3, where playback had stopped at %4")
            .arg(semitones).arg(waited).arg(start).arg(other);
        QVERIFY2(waited < withinMs, qPrintable(detail));
        QVERIFY2(start > 0.5 && other < 0.2 * start, qPrintable(detail));
    }

    // What the pane shows of the reference is drawn as high as it is
    // heard, that many semitones from the pitch it has, and so is the
    // alternate pitch track where there is one. The singing is not
    QString notShownAt(int semitones) {
        const double ratio = transposed(1.0, semitones);
        sv::Pane *pane = m_window->paneStack()->getPane(0);
        const sv::CoordinateScale scale = pane->getEffectiveVerticalExtents("Hz");
        auto rowIn = [&](sv::Layer *layer, double hz) {
            return pane->getEffectiveVerticalExtentsForLayer(layer)
                .getCoordForValue(pane, hz);
        };

        Analyser *a = m_window->analyser();
        std::vector<sv::Layer *> music {
            a->getLayer(Analyser::PitchTrack), a->getLayer(Analyser::Notes) };
        if (auto alternate = m_window->alternatePitch()->getLayer()) {
            music.push_back(alternate);
        }
        for (sv::Layer *layer : music) {
            if (!layer) return "a layer of the reference is missing";
            const double off = rowIn(layer, 220.0) -
                scale.getCoordForValue(pane, 220.0 * ratio);
            if (std::fabs(off) > 0.01) {
                return QString("%1 is drawn %2 pixels off, at a ratio of %3")
                    .arg(layer->getLayerPresentationName()).arg(off)
                    .arg(layer->getDisplayRatio());
            }
        }
        auto spectrogram = qobject_cast<sv::SpectrogramLayer *>
            (a->getLayer(Analyser::Spectrogram));
        if (!spectrogram) return "there is no spectrogram";
        if (std::fabs(spectrogram->getYForFrequency(pane, 220.0) -
                      scale.getCoordForValue(pane, 220.0 * ratio)) > 0.01) {
            return "the spectrogram is not with them";
        }
        // Which a zoom of the range by touch keeps in view
        std::vector<double> onShow, held;
        a->getPitchOnShow(0, sv::sv_frame_t(0.5 * rate), onShow);
        for (const auto &e : eventsBetween(pitchEvents(a), 0,
                                           sv::sv_frame_t(0.5 * rate))) {
            held.push_back(e.getValue());
        }
        if (onShow.empty() || held.empty() ||
            std::fabs(onShow[0] / held[0] - ratio) > 0.001) {
            return "the pitch on show is given at another pitch";
        }
        if (Analyser *singing = m_window->analyser2()) {
            for (Analyser::Component c : { Analyser::PitchTrack,
                                           Analyser::Notes }) {
                sv::Layer *layer = singing->getLayer(c);
                if (layer && layer->getDisplayRatio() != 1.0) {
                    return "the singing is moved";
                }
            }
        }
        return "";
    }

    int layersInDocument() {
        return int(m_window->document()->getLayers().size());
    }

    int alternateLayersInDocument() {
        int n = 0, octaves = 0;
        for (sv::Layer *layer : m_window->document()->getLayers()) {
            if (AlternatePitchTrack::octavesFromLayerName
                (layer->objectName(), octaves)) ++n;
        }
        return n;
    }

    // True once the alternate track is the reference's, note for note
    bool alternateMatchesReference() {
        auto alt = pitchEvents(m_window->alternatePitch()->getLayer());
        auto ref = pitchEvents(m_window->analyser());
        int octaves = m_window->alternatePitch()->getOctaves();
        if (ref.empty() || alt.size() != ref.size()) return false;
        for (size_t i = 0; i < ref.size(); ++i) {
            if (alt[i].getFrame() != ref[i].getFrame()) return false;
            double want = AlternatePitchTrack::shifted
                (ref[i].getValue(), octaves);
            if (std::fabs(alt[i].getValue() - want) > 1e-3 * want) {
                return false;
            }
        }
        return true;
    }

    // The timed lyrics.  The layers are counted by the name a session
    // knows the lyrics by, spelled out here: it is part of the file format

    int lyricsLayersInDocument() {
        int n = 0;
        for (sv::Layer *layer : m_window->document()->getLayers()) {
            if (layer->objectName() == "Lyrics") ++n;
        }
        return n;
    }

    int lyricsLayersInPane0() {
        int n = 0;
        sv::Pane *pane = m_window->paneStack()->getPane(0);
        if (!pane) return 0;
        for (int i = 0; i < pane->getLayerCount(); ++i) {
            if (pane->getLayer(i)->objectName() == "Lyrics") ++n;
        }
        return n;
    }

    // Found by name, as a session load finds it, and not from LyricsTrack:
    // the point is often whether that still has the layer the pane shows
    sv::Layer *lyricsLayerInPane0() {
        sv::Pane *pane = m_window->paneStack()->getPane(0);
        if (!pane) return nullptr;
        for (int i = 0; i < pane->getLayerCount(); ++i) {
            if (pane->getLayer(i)->objectName() == "Lyrics") {
                return pane->getLayer(i);
            }
        }
        return nullptr;
    }

    sv::EventVector lyricsEvents() {
        sv::RegionLayer *layer = m_window->lyrics()->getLayer();
        if (!layer) return {};
        auto model = sv::ModelById::getAs<sv::RegionModel>(layer->getModel());
        return model ? model->getAllEvents() : sv::EventVector();
    }

    // The lyrics are the very layer and model they were, with the same
    // words, on show, under the top layer and out of the play source.  The
    // model id is what proves the layer is the same one: a model id is
    // never used twice, unlike the address of a layer
    void verifyLyricsUntouched(sv::Layer *layer, sv::ModelId model,
                               const sv::EventVector &events, QString when) {
        sv::Pane *pane = m_window->paneStack()->getPane(0);
        QVERIFY(pane);
        QVERIFY2(lyricsLayersInDocument() == 1 && lyricsLayersInPane0() == 1,
                 qPrintable(when + ": not one lyrics layer"));
        sv::Layer *found = lyricsLayerInPane0();
        QVERIFY2(found && found == layer && found->getModel() == model,
                 qPrintable(when + ": the lyrics layer was replaced"));
        QVERIFY2(m_window->lyrics()->getLayer() == found,
                 qPrintable(when + ": LyricsTrack has let go of the layer"));
        QVERIFY2(lyricsEvents() == events,
                 qPrintable(when + ": the words have changed"));
        QVERIFY2(!found->isLayerDormant(pane) && m_window->lyrics()->isVisible(),
                 qPrintable(when + ": the lyrics are hidden"));
        QVERIFY2(pane->getTopLayer() != found,
                 qPrintable(when + ": the lyrics are the pane's top layer"));
        QVERIFY2(m_window->playSource()->getModels().count(model) == 0,
                 qPrintable(when + ": the lyrics are in the play source"));

        // and the waveforms under them faded, the take's as well: a new
        // take, a switch and a session load each make the take's analyser
        // and its waveform again
        QString colour = waveformColour(m_window->analyser());
        QVERIFY2(colour == "Pale Grey",
                 qPrintable(when + ": the reference's waveform is " + colour));
        Analyser *a2 = m_window->analyser2();
        if (a2 && a2->getLayer(Analyser::Audio)) {
            colour = waveformColour(a2);
            QVERIFY2(colour == "Pale Grey",
                     qPrintable(when + ": the take's waveform is " + colour));
        }
    }

    // The name of the colour of an analyser's waveform, "" if it has none
    static QString waveformColour(Analyser *a) {
        int colour = colourOf(a ? a->getLayer(Analyser::Audio) : nullptr);
        if (colour < 0) return {};
        return sv::ColourDatabase::getInstance()->getColourName(colour);
    }

    // The word the lyrics layer has highlighted, "" for none
    QString highlightedWord() {
        sv::RegionLayer *layer = m_window->lyrics()->getLayer();
        sv::Event e(0);
        if (!layer || !layer->getHighlightedEvent(e)) return {};
        return e.getLabel();
    }

    // --- Editing the lyrics with the mouse in pane 0 ---

    sv::Pane *pane0() { return m_window->paneStack()->getPane(0); }

    // The lyrics' box row in pane 0, the pane painted first: the layer
    // knows where the row is only once it has painted it there
    QRect lyricsBoxRow() {
        sv::Pane *pane = pane0();
        sv::RegionLayer *layer = m_window->lyrics()->getLayer();
        if (!pane || !layer) return {};
        pane->grab();
        return layer->getLyricsBoxRow(pane);
    }

    // The word with this text as the model holds it now; frame -1 if
    // there is none
    sv::Event lyricsWord(QString text) {
        for (const sv::Event &e : lyricsEvents()) {
            if (e.getLabel() == text) return e;
        }
        return sv::Event(-1);
    }

    static sv::sv_frame_t endOf(const sv::Event &e) {
        return e.getFrame() + e.getDuration();
    }

    // The column of pane 0 that a frame falls in: a word's box runs from
    // the column of its start to the one before the column of its end
    int columnOf(sv::sv_frame_t frame) { return pane0()->getXForFrame(frame); }

    // A mouse event as Qt gives it to the pane: to its event filters
    // first, then to the pane.  Not QTest::mouseMove, which does not
    // carry the buttons held
    void sendMouse(QEvent::Type type, QPoint pos, Qt::MouseButton button,
                   Qt::MouseButtons buttons,
                   Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        sv::Pane *pane = pane0();
        QVERIFY(pane);
        QMouseEvent event(type, QPointF(pos), QPointF(pane->mapToGlobal(pos)),
                          button, buttons, modifiers);
        QApplication::sendEvent(pane, &event);
    }

    void hoverAt(QPoint pos) {
        sendMouse(QEvent::MouseMove, pos, Qt::NoButton, Qt::NoButton);
    }
    void pressAt(QPoint pos) {
        sendMouse(QEvent::MouseButtonPress, pos, Qt::LeftButton, Qt::LeftButton);
    }
    void moveHeldTo(QPoint pos) {
        sendMouse(QEvent::MouseMove, pos, Qt::NoButton, Qt::LeftButton);
    }
    void releaseAt(QPoint pos) {
        sendMouse(QEvent::MouseButtonRelease, pos, Qt::LeftButton, Qt::NoButton);
    }

    // The same with Shift held
    void shiftPressAt(QPoint pos) {
        sendMouse(QEvent::MouseButtonPress, pos, Qt::LeftButton, Qt::LeftButton,
                  Qt::ShiftModifier);
    }
    void shiftMoveHeldTo(QPoint pos) {
        sendMouse(QEvent::MouseMove, pos, Qt::NoButton, Qt::LeftButton,
                  Qt::ShiftModifier);
    }
    void shiftReleaseAt(QPoint pos) {
        sendMouse(QEvent::MouseButtonRelease, pos, Qt::LeftButton,
                  Qt::NoButton, Qt::ShiftModifier);
    }

    // Press at one point, move to the other a few pixels at a time with
    // the button held, and let go there
    void dragFromTo(QPoint from, QPoint to) {
        pressAt(from);
        int steps = std::max(1, std::abs(to.x() - from.x()) / 3);
        for (int i = 1; i <= steps; ++i) {
            moveHeldTo(QPoint(from.x() + (to.x() - from.x()) * i / steps,
                              from.y() + (to.y() - from.y()) * i / steps));
        }
        releaseAt(to);
    }

    // The same with Shift held throughout
    void shiftDragFromTo(QPoint from, QPoint to) {
        shiftPressAt(from);
        int steps = std::max(1, std::abs(to.x() - from.x()) / 3);
        for (int i = 1; i <= steps; ++i) {
            shiftMoveHeldTo(QPoint(from.x() + (to.x() - from.x()) * i / steps,
                                   from.y() + (to.y() - from.y()) * i / steps));
        }
        shiftReleaseAt(to);
    }

    // The words, every one moved by the same number of frames
    static sv::EventVector shiftedBy(const sv::EventVector &words,
                                     sv::sv_frame_t by) {
        sv::EventVector moved;
        for (const sv::Event &e : words) {
            moved.push_back(e.withFrame(e.getFrame() + by));
        }
        return moved;
    }

    // A reference with the gapped lyrics on it, painted.  Yksi and kaksi
    // share an edge at 0.6 s; kolme comes after a gap.  The row's middle
    // is where the tests point, at the columns the words are in.
    //
    // The window is never shown, and its layout gives pane 0 what a
    // 640x480 window leaves over, a few pixels high, or never lays a new
    // pane out at all.  A size of its own, then, and a zoom at which the
    // whole reference is in view and a word is about a hundred pixels
    // wide
    QRect m_row;
    void showEditableLyrics() {
        openReference(writeWav(tone(lowHz, 2.0)));
        if (QTest::currentTestFailed()) return;
        QVERIFY(m_window->doImportLyricsFrom(writeLrc(gappedLyrics())));

        sv::Pane *pane = pane0();
        pane->setFixedSize(1000, 120);
        pane->setZoomLevel(sv::ZoomLevel(sv::ZoomLevel::FramesPerPixel, 128));
        pane->setCentreFrame(sv::sv_frame_t(rate * 1.0));
        m_row = lyricsBoxRow();
        QVERIFY2(!m_row.isEmpty(), "the lyrics were not painted");
        QVERIFY2(m_row.top() > 12 && m_row.bottom() < pane->height(),
                 qPrintable(QString("the box row is at %1 to %2 of %3")
                            .arg(m_row.top()).arg(m_row.bottom())
                            .arg(pane->height())));

        // All in view, and wide enough for the grab not to reach across
        // a word
        int x0 = columnOf(lyricsWord("Yksi").getFrame());
        int x1 = columnOf(endOf(lyricsWord("kolme")));
        QVERIFY2(x0 > 100 && x1 < pane->width() - 100,
                 qPrintable(QString("the words are at %1 to %2")
                            .arg(x0).arg(x1)));
        int width = columnOf(endOf(lyricsWord("kaksi"))) -
            columnOf(lyricsWord("kaksi").getFrame());
        QVERIFY2(width >= 80, qPrintable(QString("kaksi is %1 pixels wide")
                                        .arg(width)));

        m_window->discardModifications();
    }

    // Edit > Edit Lyrics, as the user switches it on
    void switchLyricsEditingOn() {
        QAction *edit = m_window->editLyricsAction();
        QVERIFY(edit->isEnabled());
        QVERIFY(!edit->isChecked());
        edit->trigger();
        QVERIFY(edit->isChecked());
        QVERIFY(m_window->lyricsEditor()->isEnabled());
    }

    void lyricsEditFixture(FakeAudioIO::Config config = FakeAudioIO::Config()) {
        makeWindow(config);
        showEditableLyrics();
        if (QTest::currentTestFailed()) return;
        switchLyricsEditingOn();
    }

    // A drag from the shared edge, which with edit mode off is the pane's
    // own: it moves the view, and no word
    void dragIsThePanes(const sv::EventVector &before) {
        int edge = columnOf(lyricsWord("kaksi").getFrame());
        dragFromTo(inRow(edge), inRow(edge + 30));
        QCOMPARE(lyricsEvents(), before);
        QVERIFY2(columnOf(lyricsWord("kaksi").getFrame()) != edge,
                 "the pane did not get the drag");
    }

    // How far the pane's frames move for a move of the pointer from one
    // column to another
    sv::sv_frame_t framesBetween(int x0, int x1) {
        return pane0()->getFrameForX(x1) - pane0()->getFrameForX(x0);
    }

    QPoint inRow(int x) { return QPoint(x, m_row.center().y()); }

    // A double-click as Qt gives it: a press and a release, then the
    // second press as the double-click, and its release
    void doubleClickAt(QPoint pos) {
        pressAt(pos);
        releaseAt(pos);
        sendMouse(QEvent::MouseButtonDblClick, pos, Qt::LeftButton,
                  Qt::LeftButton);
        releaseAt(pos);
    }

    void rightPressAt(QPoint pos) {
        sendMouse(QEvent::MouseButtonPress, pos, Qt::RightButton,
                  Qt::RightButton);
    }

    // The texts of the entries of the words' menu at a point, with a "-"
    // in front of a disabled one; none where the menu would not open
    QStringList menuAt(QPoint pos) {
        QStringList texts;
        for (const auto &e : m_window->lyricsEditor()->menuEntriesAt(pos)) {
            texts << (e.enabled ? "" : "-") + e.text;
        }
        return texts;
    }

    // The entry of the words' menu at a point with this text, chosen as a
    // click on it chooses it; false if there is none
    bool chooseAt(QPoint pos, QString text) {
        for (const auto &e : m_window->lyricsEditor()->menuEntriesAt(pos)) {
            if (e.text == text) {
                m_window->lyricsEditor()->choose(e);
                return true;
            }
        }
        return false;
    }

    // The words' menu the editor has popped up over pane 0, if it is on
    // show
    QMenu *wordsMenu() {
        for (QMenu *menu : pane0()->findChildren<QMenu *>()) {
            if (menu->isVisible()) return menu;
        }
        return nullptr;
    }

    static QStringList actionTexts(QMenu *menu) {
        QStringList texts;
        if (menu) for (QAction *a : menu->actions()) texts << a->text();
        return texts;
    }

    // Close every menu on show, the words' and Tony's own: both are
    // popped up, with no event loop of their own to end.  How many
    int closeMenus() {
        int n = 0;
        for (QWidget *w : QApplication::topLevelWidgets()) {
            QMenu *menu = qobject_cast<QMenu *>(w);
            if (menu && menu->isVisible()) {
                menu->close();
                ++n;
            }
        }
        return n;
    }

    // The lyrics' model, to change the words straight in it, as a test's
    // setup: no command, and nothing marked modified
    std::shared_ptr<sv::RegionModel> lyricsModel() {
        return sv::ModelById::getAs<sv::RegionModel>
            (m_window->lyrics()->getModelId());
    }

    // One word in the model replaced by another, and the pane painted
    // again: the editor goes by the boxes as painted
    void replaceWord(const sv::Event &from, const sv::Event &to) {
        auto model = lyricsModel();
        QVERIFY(model && model->containsEvent(from));
        model->remove(from);
        model->add(to);
        m_row = lyricsBoxRow();
    }

    // Every key of the settings, with its value, in the form the test
    // messages show
    static QMap<QString, QString> allSettings() {
        QSettings settings;
        QMap<QString, QString> all;
        for (const QString &key : settings.allKeys()) {
            all[key] = settings.value(key).toString();
        }
        return all;
    }

    static QStringList settingsChanged(const QMap<QString, QString> &before,
                                       const QMap<QString, QString> &after) {
        QStringList changed;
        for (auto i = after.begin(); i != after.end(); ++i) {
            if (!before.contains(i.key())) {
                changed << i.key() + " added: " + i.value();
            } else if (before[i.key()] != i.value()) {
                changed << i.key() + ": " + before[i.key()] + " -> " + i.value();
            }
        }
        for (auto i = before.begin(); i != before.end(); ++i) {
            if (!after.contains(i.key())) changed << i.key() + " removed";
        }
        return changed;
    }

    // As settingsChanged() up to now, but for what opening a file keeps
    // of where the user has been: the folder it is in, for the next Open
    // (the file finder's keys), and the file, in Open Recent.  svcore
    // leaves a file in a temporary directory out of Open Recent, as the
    // tests' are, but it knows one only by its name: /tmp and Windows'
    // Temp, not macOS's /var/folders/.../T, where every new file opened
    // goes to the top of the list
    static QStringList settingsChangedByOpening
    (const QMap<QString, QString> &before) {
        QStringList changed;
        for (const QString &change : settingsChanged(before, allSettings())) {
            if (!change.startsWith("FileFinder/") &&
                !change.startsWith("RecentFiles/")) {
                changed << change;
            }
        }
        return changed;
    }

    static QString lyricsFixture(const char *name) {
        return QString(TONY_TEST_DATA_DIR) + "/lyrics/" + name;
    }

    // As the import reads it: TTML or LRC
    static Lyrics lyricsIn(QString path) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) return {};
        return parseLyrics(file.readAll()).lyrics;
    }

    // What an import of this file has to put in the model: the words on
    // the reference's timeline
    sv::EventVector expectedLyricsEvents(QString path) {
        auto reference = sv::ModelById::get(m_window->mainModelId());
        if (!reference) return {};
        return lyricsToEvents(lyricsIn(path), reference->getSampleRate());
    }

    QString writeLrc(const QByteArray &text, const char *suffix = "lrc") {
        QString path = m_dir.filePath
            (QString("lyrics-%1.%2").arg(++m_fileCounter).arg(suffix));
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly) ||
            file.write(text) != text.size()) {
            return {};
        }
        return path;
    }

    // Two words and a gap, then one more: every word with its end given
    static QByteArray gappedLyrics() {
        return "[00:00.20]<00:00.20>Yksi <00:00.60>kaksi <00:00.90>\n"
               "[00:01.40]<00:01.40>kolme <00:01.80>\n";
    }

    // The pre-roll's length has no UI: it is read from the settings when
    // Record is pressed. These are the test suite's own settings
    // (tony-app-test), not the user's
    static void setPreRollSeconds(double seconds) {
        QSettings settings;
        settings.beginGroup("MainWindow");
        settings.setValue("prerollseconds", seconds);
        settings.endGroup();
    }

    // A recording of two notes, the first as long as "first" seconds and
    // the second as long as "then": what is sung during a lead-in, or
    // after the end of a selection, is the one the take must not hold
    static std::vector<float> twoNotes(double first, double then) {
        auto signal = tone(lowHz, first);
        auto second = tone(highHz, then);
        signal.insert(signal.end(), second.begin(), second.end());
        return signal;
    }

    // --- A device that does not run at the reference's rate ---

    // What phones run at. The reference is a model at 44.1 kHz whatever
    // its file was, and the device records at its own rate
    static constexpr int otherDeviceRate = 48000;

    // Sung at the device's rate: lowHz and highHz, as sines. pYIN gets
    // the take at 44.1 kHz, where these two have whole numbers of samples
    // per period; tones without (240 and 320 Hz, sines or sawtooths) came
    // out as subharmonics. Sines, because a sawtooth made at 48 kHz that
    // is not whole there aliases into partials that are not harmonics,
    // and the sawtooths whole at both rates (100, 150, 300 Hz) came out
    // an octave low after a step, or not, as the step fell between frames
    static std::vector<float> toneAt(double hz, double seconds,
                                     int sampleRate) {
        return TestSignals::sine(hz, sampleRate, int(seconds * sampleRate));
    }

    static std::vector<float> twoTonesAt(double firstHz, double first,
                                         double thenHz, double then,
                                         int sampleRate) {
        auto signal = toneAt(firstHz, first, sampleRate);
        auto second = toneAt(thenHz, then, sampleRate);
        signal.insert(signal.end(), second.begin(), second.end());
        return signal;
    }

    // Record from P for ms milliseconds. recordedFrames receives the
    // length of the recording the device made, which must be at its
    // rate
    void recordAt(sv::sv_frame_t P, int ms, int deviceRate,
                  sv::sv_frame_t &recordedFrames) {
        recordedFrames = -1;
        m_window->seekTo(P);
        startTake();
        if (QTest::currentTestFailed()) return;
        QString path;
        {
            // Not held past this: the recording is to be released, and
            // its file closed, when the take stops
            auto recording = sv::ModelById::getAs<sv::WritableWaveFileModel>
                (m_window->currentRecordingModelId());
            QVERIFY(recording);
            path = recording->getLocation();
        }
        QTest::qWait(ms);
        stopTake();
        if (QTest::currentTestFailed()) return;
        sv::WavFileReader reader { sv::FileSource(path) };
        QVERIFY(reader.isOK());
        QCOMPARE(int(reader.getSampleRate()), deviceRate);
        recordedFrames = reader.getFrameCount();
    }

    // The first and the last frame of [from, to) at which the take's
    // audio model is louder than a whisper, or -1 for both. The model,
    // not the file: it is what is played and what pYIN is given, and it
    // is on the reference's timeline whatever the file is
    void soundInTake(sv::sv_frame_t from, sv::sv_frame_t to,
                     sv::sv_frame_t &first, sv::sv_frame_t &last) {
        first = last = -1;
        auto wave = takeAudio();
        if (!wave || to <= from) return;
        auto data = wave->getData(0, from, to - from);
        for (size_t i = 0; i < data.size(); ++i) {
            if (std::fabs(data[i]) > 0.05f) {
                if (first < 0) first = from + sv::sv_frame_t(i);
                last = from + sv::sv_frame_t(i);
            }
        }
    }

    // Where the singing of a recording made at deviceRate has to be:
    // from P, for as long as it was sung, in the take's coverage, audio
    // and pitch alike. The coverage range holding P is returned in range
    void verifyRecordingPlaced(sv::sv_frame_t P, sv::sv_frame_t recordedFrames,
                               int deviceRate, Coverage::Range &range) {
        const sv::sv_frame_t margin = sv::sv_frame_t(0.1 * rate);
        const sv::sv_frame_t close = sv::sv_frame_t(0.01 * rate);

        range = Coverage::Range();
        for (const auto &r : m_window->takes()->getCoverage().getRanges()) {
            if (r.start <= P && P < r.end) range = r;
        }
        QVERIFY2(range.length() > 0,
                 qPrintable(QString("no coverage holds the position %1")
                            .arg(P)));

        // As many seconds as the device recorded, at the reference's rate
        sv::sv_frame_t want = sv::sv_frame_t
            (std::llround(double(recordedFrames) * rate / deviceRate));
        QCOMPARE(range.start, P);
        QVERIFY2(std::llabs(range.length() - want) <= 1,
                 qPrintable(QString("%1 frames were recorded at %2 Hz, which "
                                    "is %3 at %4 Hz; the take covers %5")
                            .arg(recordedFrames).arg(deviceRate).arg(want)
                            .arg(rate).arg(range.length())));

        // The file is at the reference's rate, so its frames are the
        // reference's frames
        QString path = m_window->takes()->getAudioPath();
        sv::WavFileReader file { sv::FileSource(path) };
        QVERIFY(file.isOK());
        QVERIFY2(file.getSampleRate() == rate,
                 qPrintable(QString("the take's audio file is at %1 Hz, not "
                                    "the reference's %2")
                            .arg(file.getSampleRate()).arg(rate)));

        // The sound is where the coverage says it is
        auto wave = takeAudio();
        QVERIFY(wave);
        QTRY_VERIFY(wave->isReady());
        sv::sv_frame_t first = -1, last = -1;
        soundInTake(std::max(sv::sv_frame_t(0), P - margin),
                    range.end + margin, first, last);
        QVERIFY2(std::llabs(first - range.start) <= close &&
                 std::llabs(last - range.end) <= close,
                 qPrintable(QString("the take's audio is loud over [%1,%2]; "
                                    "the recording went into [%3,%4)")
                            .arg(first).arg(last)
                            .arg(range.start).arg(range.end)));

        // and so is the pitch, at the pitch that was sung
        auto events = eventsBetween(pitchEvents(m_window->analyser2()),
                                    range.start - margin, range.end + margin);
        QVERIFY(!events.empty());
        QVERIFY2(std::llabs(events.front().getFrame() - range.start) <= margin &&
                 std::llabs(events.back().getFrame() - range.end) <= margin,
                 qPrintable(QString("the take's pitch runs from %1 to %2; the "
                                    "recording went into [%3,%4)")
                            .arg(events.front().getFrame())
                            .arg(events.back().getFrame())
                            .arg(range.start).arg(range.end)));
    }

    // A first recording at P1 and a second in the gap after it, from a
    // device at deviceRate against the reference at 44.1 kHz
    void verifyTakesPlacedFromDeviceAt(int deviceRate) {
        const double sungHz = highHz;
        FakeAudioIO::Config config;
        config.sampleRate = deviceRate;
        config.input = toneAt(sungHz, 3.0, deviceRate);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 5.0)));
        if (QTest::currentTestFailed()) return;

        const sv::sv_frame_t P1 = sv::sv_frame_t(1.0 * rate);
        const sv::sv_frame_t P2 = sv::sv_frame_t(3.0 * rate);
        const sv::sv_frame_t margin = sv::sv_frame_t(0.1 * rate);

        // As recordAt() does, with a look at the cursor on the way: while
        // the take records, it runs from the position at the reference's
        // rate
        m_window->seekTo(P1);
        startTake();
        if (QTest::currentTestFailed()) return;
        QString firstPath;
        {
            auto recording = sv::ModelById::getAs<sv::WritableWaveFileModel>
                (m_window->currentRecordingModelId());
            QVERIFY(recording);
            firstPath = recording->getLocation();
        }
        QTest::qWait(500);
        sv::sv_frame_t during = m_window->playbackFrame();
        sv::sv_frame_t recordedSoFar =
            m_window->recordTarget()->getRecordDuration();
        sv::sv_frame_t cursorWant = P1 + sv::sv_frame_t
            (std::llround(double(recordedSoFar) * rate / deviceRate));
        QVERIFY2(std::llabs(during - cursorWant) <= 1,
                 qPrintable(QString("%1 frames at %2 Hz into a take from "
                                    "frame %3, the cursor is at %4, not %5")
                            .arg(recordedSoFar).arg(deviceRate).arg(P1)
                            .arg(during).arg(cursorWant)));
        QTest::qWait(500);
        stopTake();
        if (QTest::currentTestFailed()) return;

        sv::sv_frame_t firstFrames = -1;
        {
            sv::WavFileReader reader { sv::FileSource(firstPath) };
            QVERIFY(reader.isOK());
            QCOMPARE(int(reader.getSampleRate()), deviceRate);
            firstFrames = reader.getFrameCount();
        }

        Coverage::Range first;
        verifyRecordingPlaced(P1, firstFrames, deviceRate, first);
        if (QTest::currentTestFailed()) return;

        auto wave = takeAudio();
        QVERIFY(wave);
        QCOMPARE(wave->getFrameCount(), first.end);
        QVERIFY2(std::fabs(TestSignals::centsBetween
                           (medianHz(pitchEvents(m_window->analyser2())),
                            sungHz)) < 10.0,
                 qPrintable(QString("the take's median pitch is %1 Hz; it "
                                    "was sung at %2")
                            .arg(medianHz(pitchEvents(m_window->analyser2())))
                            .arg(sungHz)));
        sv::sv_frame_t loudFirst = -1, loudLast = -1;
        soundInTake(0, P1 - margin, loudFirst, loudLast);
        QVERIFY2(loudFirst < 0, "the take's audio is not silent before the "
                 "position it was recorded at");

        // A second recording, into the gap after the first: the take so
        // far is at the reference's rate, whatever the recording is at
        sv::sv_frame_t secondFrames = -1;
        recordAt(P2, 800, deviceRate, secondFrames);
        if (QTest::currentTestFailed()) return;

        auto ranges = m_window->takes()->getCoverage().getRanges();
        QCOMPARE(int(ranges.size()), 2);
        QCOMPARE(ranges[0], first);

        Coverage::Range second;
        verifyRecordingPlaced(P2, secondFrames, deviceRate, second);
        if (QTest::currentTestFailed()) return;

        wave = takeAudio();
        QVERIFY(wave);
        QTRY_COMPARE(wave->getFrameCount(), second.end);

        soundInTake(first.end + margin, P2 - margin, loudFirst, loudLast);
        QVERIFY2(loudFirst < 0,
                 "the gap between the two recordings is not silent");
        QVERIFY2(eventsBetween(pitchEvents(m_window->analyser2()),
                               first.end + margin, P2 - margin).empty(),
                 "the pitch track has something in the gap between the two "
                 "recordings");
    }

    // The voice threshold, as Record > Voice Threshold sets it
    static void setVoiceThreshold(double dbfs) {
        QSettings settings;
        VoiceThreshold::setThreshold(settings, dbfs);
    }

    static double storedVoiceThreshold() {
        QSettings settings;
        return VoiceThreshold::threshold(settings);
    }

    // Record > Voice Threshold opened, as the user does before choosing
    void openVoiceThresholdMenu() {
        emit m_window->voiceThresholdMenu()->menu()->aboutToShow();
    }

    // Its entry ticked, if any
    QAction *voiceThresholdTicked() {
        for (QAction *a : m_window->voiceThresholdMenu()->menu()->actions()) {
            if (a->isChecked()) return a;
        }
        return nullptr;
    }

    // It opened, and the entry of the threshold chosen, by its text
    void chooseVoiceThreshold(double dbfs) {
        openVoiceThresholdMenu();
        const QString label = VoiceThreshold::label(dbfs);
        for (QAction *a : m_window->voiceThresholdMenu()->menu()->actions()) {
            if (a->text() == label) {
                a->trigger();
                return;
            }
        }
        QFAIL(qPrintable(label + " not in the menu"));
    }

    // A tone as quiet as music heard from speakers across the room, and a
    // threshold over it and under tone(), as a singer close to the
    // microphone.  A tone's RMS is its peak over root 3
    static constexpr float quietGain = 0.05f;        // -30.8 dBFS
    static constexpr double voiceThreshold = -20.0;  // tone() is -10.8

    static std::vector<float> quietTone(double hz, double seconds) {
        return TestSignals::sawtooth(hz, rate, int(seconds * rate), quietGain);
    }

    // The live dots of the take being recorded, or -1 if there are none
    int liveDots() {
        auto model = sv::ModelById::getAs<sv::SparseTimeValueModel>
            (m_window->realtimeModelId());
        return model ? model->getEventCount() : -1;
    }

    // The meter beside Record, in the window's own toolbar
    InputLevelMeter *toolbarMeter() {
        for (InputLevelMeter *meter : m_window->findChildren<InputLevelMeter *>()) {
            if (qobject_cast<QToolBar *>(meter->parentWidget())) return meter;
        }
        return nullptr;
    }

    // The meter's bar now, in dBFS: under the last peak read by as much
    // as it has fallen since, up to 1 dB between two readings
    double meterBar() {
        InputLevelFeed *levels = m_window->inputLevels();
        return levels ? levels->meter().bar(levels->now()) : -1000.0;
    }

    // The meter's bar at its highest over the next ms, read as each of
    // the feed's readings lands, when it is the level read. It falls at
    // 20 dB a second between them, 20 a second or fewer, and a read
    // waiting its turn came 26 ms after one on CI's macOS runner
    double meterBarAtMost(int ms) {
        InputLevelFeed *levels = m_window->inputLevels();
        if (!levels) return -1000.0;
        double most = -1000.0;
        const auto connection = connect
            (levels, &InputLevelFeed::levelRead, this, [&]() {
                most = std::max(most, levels->meter().bar(levels->now()));
            });
        QTest::qWait(ms);
        disconnect(connection);
        return most;
    }

    // The meter's hold now: the highest peak in the last 1.5 s
    double meterHold() {
        InputLevelFeed *levels = m_window->inputLevels();
        return levels ? levels->meter().hold(levels->now()) : -1000.0;
    }

    // A meter of the window's levels, drawn, as a toolbar's is
    QImage drawnMeter(QSize size) {
        InputLevelMeter meter(m_window->inputLevels());
        meter.resize(size);
        return meter.grab().toImage();
    }

    // The seconds of the first place a status message says the take
    // clipped at, "m:ss.s", or -1
    static double clippedAt(QString status) {
        QRegularExpression re("clipped at (\\d+):(\\d+\\.\\d)");
        auto m = re.match(status);
        if (!m.hasMatch()) return -1.0;
        return m.captured(1).toDouble() * 60.0 + m.captured(2).toDouble();
    }

    // Devices > Input Channel, as the user chooses from it
    void chooseInputChannel(int channel) {
        InputChannelMenu *menu = m_window->inputChannelMenu();
        QVERIFY(menu);
        menu->tick();
        for (QAction *action : menu->menu()->actions()) {
            if (action->isCheckable() && action->data().toInt() == channel) {
                QVERIFY(action->isEnabled());
                action->trigger();
                return;
            }
        }
        QFAIL(qPrintable(QString("no entry for input %1").arg(channel)));
    }

    // The entry of Devices > Input Channel that is ticked, or -2 for none
    int inputChannelTicked() {
        InputChannelMenu *menu = m_window->inputChannelMenu();
        if (!menu) return -2;
        menu->tick();
        for (QAction *action : menu->menu()->actions()) {
            if (action->isCheckable() && action->isChecked()) {
                return action->data().toInt();
            }
        }
        return -2;
    }

    // Devices > Audio Input Device, as a phone lists it: its entries
    QStringList inputDeviceEntries() {
        m_window->doRescanAudioDevices();
        QStringList texts;
        for (QAction *a : m_window->audioInputDeviceMenu()->actions()) {
            if (!a->isSeparator()) texts << a->text();
        }
        return texts;
    }

    // Its entry that is ticked, "" for none
    QString inputDeviceTicked() {
        m_window->doRescanAudioDevices();
        for (QAction *a : m_window->audioInputDeviceMenu()->actions()) {
            if (a->isCheckable() && a->isChecked()) return a->text();
        }
        return {};
    }

    // An entry chosen, as the user chooses it
    void chooseInputDevice(QString text) {
        m_window->doRescanAudioDevices();
        for (QAction *a : m_window->audioInputDeviceMenu()->actions()) {
            if (a->isCheckable() && a->text() == text) {
                QVERIFY(a->isEnabled());
                a->trigger();
                return;
            }
        }
        QFAIL(qPrintable(QString("no entry \"%1\"").arg(text)));
    }

    static AudioRoute::Device phoneDevice(int id, int type, QString name) {
        AudioRoute::Device d;
        d.id = id;
        d.type = type;
        d.productName = name;
        return d;
    }

    // The menu's line naming the device the choice is kept for
    QString inputChannelDeviceLine() {
        InputChannelMenu *menu = m_window->inputChannelMenu();
        if (!menu) return {};
        menu->tick();
        for (QAction *action : menu->menu()->actions()) {
            if (!action->isSeparator() && !action->isCheckable()) {
                return action->text();
            }
        }
        return {};
    }

    static std::vector<float> silence(double seconds) {
        return std::vector<float>(size_t(seconds * rate), 0.f);
    }

    static double energy(const std::vector<float> &data, size_t from) {
        double sum = 0.0;
        for (size_t i = from; i < data.size(); ++i) {
            sum += double(data[i]) * double(data[i]);
        }
        return sum;
    }

    // The take played back from its start, the reference silent: as much
    // of it in the left ear as in the right
    void verifyTakePlaysInBothEars() {
        FakeAudioIO *fake = m_window->fake();
        QVERIFY(fake);
        const size_t from = fake->getCapturedOutput(0).size();
        m_window->seekTo(0);
        m_window->doPlay();
        QVERIFY(m_window->playSource()->isPlaying());
        QTest::qWait(1000);
        m_window->doPlay();
        const double left = energy(fake->getCapturedOutput(0), from);
        const double right = energy(fake->getCapturedOutput(1), from);
        QVERIFY2(left > 10.0 && right > 10.0 &&
                 std::fabs(left - right) <= 0.01 * std::max(left, right),
                 qPrintable(QString("the take played with an energy of %1 "
                                    "in the left ear and %2 in the right")
                            .arg(left).arg(right)));
    }

    // The channels of the take's audio file, and the RMS of one of them
    // over [from, to) in seconds; 0 channels if it cannot be read
    struct TakeFile {
        int channels = 0;
        std::vector<std::vector<float>> samples;
        double rms(int channel, double from, double to) const {
            if (channel >= channels) return -1.0;
            const auto &c = samples[size_t(channel)];
            size_t a = size_t(from * rate), b = size_t(to * rate);
            b = std::min(b, c.size());
            if (b <= a) return -1.0;
            double sum = 0.0;
            for (size_t i = a; i < b; ++i) sum += double(c[i]) * double(c[i]);
            return std::sqrt(sum / double(b - a));
        }
    };
    TakeFile takeFile() {
        TakeFile f;
        sv::WavFileReader reader
            { sv::FileSource(m_window->takes()->getAudioPath()) };
        if (!reader.isOK()) return f;
        f.channels = reader.getChannelCount();
        auto data = reader.getInterleavedFrames(0, reader.getFrameCount());
        f.samples.resize(size_t(f.channels));
        for (size_t i = 0; i < data.size(); ++i) {
            f.samples[i % size_t(f.channels)].push_back(data[i]);
        }
        return f;
    }


    // Steps between one live dot and the next that are not one hop: the
    // dots missing from a sound that goes on
    int liveDotGaps() {
        auto model = sv::ModelById::getAs<sv::SparseTimeValueModel>
            (m_window->realtimeModelId());
        if (!model) return -1;
        auto events = model->getAllEvents();
        int gaps = 0;
        for (size_t i = 1; i < events.size(); ++i) {
            if (events[i].getFrame() - events[i-1].getFrame() !=
                RealtimePitchTracker::kHopSize) {
                ++gaps;
            }
        }
        return gaps;
    }

    // Of events, those within 50 cents of hz
    static sv::EventVector eventsAt(const sv::EventVector &events, double hz) {
        sv::EventVector result;
        for (const auto &e : events) {
            if (std::fabs(TestSignals::centsBetween(e.getValue(), hz)) < 50.0) {
                result.push_back(e);
            }
        }
        return result;
    }

    // The text of Help > Key and Mouse Reference, as it is shown. Not
    // a slot: QtTest would take it for a test
    static QString keyReferenceText() {
        for (QWidget *w : QApplication::topLevelWidgets()) {
            auto dialog = qobject_cast<QDialog *>(w);
            if (!dialog || !dialog->isVisible() ||
                !dialog->windowTitle().endsWith("Key and Mouse Reference")) {
                continue;
            }
            if (auto text = dialog->findChild<QTextEdit *>()) {
                return text->toPlainText();
            }
        }
        return "(not shown)";
    }

    // Not a slot: QtTest would run it as a test
    void dismissDialog() {
        QWidget *modal = QApplication::activeModalWidget();
        if (!modal) return;
        // Check Input Level is opened, driven and closed by its tests,
        // and runs no event loop of its own; nor does the progress of
        // Replace Take Audio from Recording, which its search closes
        if (qobject_cast<CheckInputLevelDialog *>(modal)) return;
        if (qobject_cast<QProgressDialog *>(modal)) return;
        // Configure Hotkeys likewise is opened, driven and closed by its
        // tests
        if (qobject_cast<HotkeysDialog *>(modal)) return;
        QString description = modal->windowTitle();
        if (auto box = qobject_cast<QMessageBox *>(modal)) {
            description += ": " + box->text();
            m_dialogs.push_back(description);
            // A question with buttons of its own is not answered by
            // rejecting it: the session reader's "do you want to locate
            // this file?" asks again until one of its buttons is pressed
            // (InteractiveFileFinder::locateInteractive()).  That question
            // names its Cancel as the escape button, and Cancel is not the
            // last of its buttons; in every other question Tony can show
            // there is no escape button named and the last is Cancel
            QAbstractButton *cancel = box->escapeButton();
            QList<QAbstractButton *> buttons = box->buttons();
            if (!cancel && !buttons.isEmpty()) cancel = buttons.last();
            if (cancel) {
                cancel->click();
                return;
            }
        } else {
            m_dialogs.push_back(description);
        }
        if (auto dialog = qobject_cast<QDialog *>(modal)) {
            dialog->reject();
        } else {
            modal->close();
        }
    }

private slots:
    void initTestCase() {
        QVERIFY(m_dir.isValid());

        QSettings().clear();

        // Otherwise the MainWindow constructor asks, in a dialog
        QSettings settings;
        settings.beginGroup("Preferences");
        settings.setValue(QString("network-permission-%1").arg(TONY_VERSION),
                          false);
        settings.endGroup();

        // As main() does; without it a .ton file is not a session
        sv::InteractiveFileFinder::getInstance()
            ->setApplicationSessionExtension("ton");

        // Takes go here and not among the user's recordings
        sv::RecordDirectory::setRecordContainerDirectory
            (m_dir.filePath("recorded"));

        connect(&m_watchdog, &QTimer::timeout,
                this, [this]() { dismissDialog(); });
        m_watchdog.start(50);
    }

    void init() {
        m_dialogs.clear();
        QSettings settings;
        settings.beginGroup("MainWindow");
        settings.setValue("playrefwhilerecording", false);
        // The toolbar toggles of the recording behaviour, and the length
        // of the pre-roll: a test that switched one on must not leave it
        // on for the next
        settings.setValue("preroll", false);
        settings.setValue("recordintoselection", false);
        settings.remove("prerollseconds");
        // The master volume and the background music as a new user has
        // them
        settings.remove("mastervolume");
        settings.remove("backgroundmusicmix");
        settings.remove("backgroundmusicgain");
        settings.remove("backgroundmusicpan");
        settings.endGroup();

        // No voice threshold, whatever a test that set one left behind
        VoiceThreshold::setThreshold(settings, VoiceThreshold::kOff);
        // Nor an input channel: takes are made of both inputs. Nor a
        // phone's input device
        settings.remove("InputChannel");
        settings.remove("InputDevice");
        // Nor hotkeys chosen: a test that failed half way must not leave
        // the next suite's keys changed
        Hotkeys::forgetAll(settings);

        // The toggles of the reference's tracks and the singing track's;
        // a test that failed half way must not leave the next one's
        // tracks muted
        settings.beginGroup("Analyser");
        settings.remove("");
        settings.endGroup();
        settings.beginGroup("SingingAnalyser");
        settings.remove("");
        settings.endGroup();

        // Asking before recording over existing singing is the default,
        // whatever a test that switched it off did
        SingingTakes::setOverwriteConfirmationWanted(true);
    }

    void cleanup() {
        // A round trip a test stored would place the next test's takes.
        // First, as the waits below return early when they fail
        QSettings().remove("LatencyCalibration");
        // Nor an analysis option chosen in the menu: the other suites
        // analyse references and takes
        for (const auto &option : Analyser::getAnalysisSettings()) {
            QSettings().remove("Analyser/" + option.first);
        }
        // Nor a voice threshold: the other suites of this process record
        setVoiceThreshold(VoiceThreshold::kOff);
        // Nor an input channel, for the same reason, nor input device
        QSettings().remove("InputChannel");
        QSettings().remove("InputDevice");

        if (m_window) {
            if (m_window->recordTarget()->isRecording()) {
                m_window->doRecord();
            }
            QTRY_VERIFY_WITH_TIMEOUT
                (!sv::ModelTransformerFactory::getInstance()
                 ->haveRunningTransformers(), 30000);
            m_window->doCloseSession();
            delete m_window;
            m_window = nullptr;
        }
        QVERIFY2(m_dialogs.isEmpty(),
                 qPrintable("unexpected dialog: " + m_dialogs.join(" | ")));
    }

    void cleanupTestCase() {
        m_watchdog.stop();
        sv::RecordDirectory::setRecordContainerDirectory("");
    }

    void record_creates_singing_track() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        int panes = m_window->paneStack()->getPaneCount();
        QCOMPARE(panes, 2); // analysis pane and ruler strip
        QVERIFY(!m_window->analyser2());

        take(1000);
        if (QTest::currentTestFailed()) return;

        QCOMPARE(m_window->paneStack()->getPaneCount(), panes);
        QCOMPARE(m_window->paneStack()->getHiddenPaneCount(), 0);
        QCOMPARE(m_window->pendingExtraPaneCount(), 0);

        Analyser *a2 = m_window->analyser2();
        QVERIFY(a2);
        sv::ModelId singing = a2->getMainModelId();
        QVERIFY(singing != m_window->mainModelId());

        // The singing track is the take's own audio file, which the
        // recording was spliced into: a plain wave file starting at frame
        // 0, not the recording itself
        auto wave = sv::ModelById::getAs<sv::WaveFileModel>(singing);
        QVERIFY2(wave, "the singing model is not a wave file model");
        QVERIFY2(!sv::ModelById::isa<sv::WritableWaveFileModel>(singing),
                 "the singing model is the recording, not the take's audio");
        QCOMPARE(wave->getStartFrame(), sv::sv_frame_t(0));
        QVERIFY(wave->getFrameCount() > sv::sv_frame_t(0.8 * rate));

        // and the recording has been let go of
        QVERIFY(!m_window->recordingLayer());
        QVERIFY(m_window->currentRecordingModelId().isNone());

        // The take covers what was recorded, from frame 0 here
        QVERIFY(m_window->takes()->haveTake());
        auto ranges = m_window->takes()->getCoverage().getRanges();
        QCOMPARE(int(ranges.size()), 1);
        QCOMPARE(ranges[0].start, sv::sv_frame_t(0));
        QCOMPARE(ranges[0].end, wave->getFrameCount());

        QCOMPARE(colourOf(a2->getLayer(Analyser::PitchTrack)),
                 colourNamed("Orange"));
        QCOMPARE(colourOf(a2->getLayer(Analyser::Notes)),
                 colourNamed("Bright Purple"));
        QVERIFY(paneHasLayer(0, a2->getLayer(Analyser::PitchTrack)));
        QVERIFY(paneHasLayer(0, a2->getLayer(Analyser::Notes)));

        auto events = pitchEvents(a2);
        QVERIFY(events.size() > 50);
        QVERIFY(std::fabs(TestSignals::centsBetween
                          (medianHz(events), highHz)) < 10.0);

        // and the reference was left alone
        QVERIFY(std::fabs(TestSignals::centsBetween
                          (medianHz(pitchEvents(m_window->analyser())),
                           lowHz)) < 10.0);
    }

    // Kept running between takes, as the application keeps it, the
    // device runs on after a take and after playback, and is suspended
    // once it has idled for audioIdleSuspendMillis(): not before, not
    // while it plays however long that is, and the next take resumes
    // it. The application idles it for ever on desktop. The input meter
    // reads it only while it runs
    void a_kept_running_device_is_suspended_once_idle() {
        const int idle = 1500;
        FakeAudioIO::Config config;
        config.input = tone(highHz, 6.0);
        makeWindow(config);
        QCOMPARE(m_window->applicationAudioIdleSuspendMillis(), 0);
        m_window->keepAudioRunning(true);
        m_window->setAudioIdleSuspendMillis(idle);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;
        FakeAudioIO *fake = m_window->fake();
        QVERIFY(fake);
        InputLevelFeed *levels = m_window->inputLevels();
        QVERIFY(!levels->isRunning());

        startTake();
        if (QTest::currentTestFailed()) return;
        QVERIFY(levels->isRunning());
        waitForSomethingRecorded();
        // Timed from before Stop: the take's splice, which Stop runs
        // before it returns, comes after the idle time has started
        QElapsedTimer stopped;
        stopped.start();
        m_window->doRecord();
        QVERIFY(!m_window->recordTarget()->isRecording());
        QVERIFY(!fake->isSuspended());
        QVERIFY(levels->isRunning());
        const int resumes = fake->getResumeCount();
        QTRY_VERIFY_WITH_TIMEOUT(fake->isSuspended(), 10000);
        QVERIFY(!levels->isRunning());
        QVERIFY2(stopped.elapsed() >= idle * 9 / 10,
                 qPrintable(QString("suspended %1 ms after the take")
                            .arg(stopped.elapsed())));
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser2()), 30000);

        m_window->doPlay();
        QVERIFY(m_window->playSource()->isPlaying());
        QCOMPARE(fake->getResumeCount(), resumes + 1);
        QVERIFY(levels->isRunning());
        QTest::qWait(idle + 700);
        QVERIFY(m_window->playSource()->isPlaying());
        QVERIFY(!fake->isSuspended());
        m_window->doPlay();
        QVERIFY(!m_window->playSource()->isPlaying());
        QVERIFY(!fake->isSuspended());
        QTRY_VERIFY_WITH_TIMEOUT(fake->isSuspended(), 10000);
        QVERIFY(!levels->isRunning());

        take(500);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(fake->getResumeCount(), resumes + 2);
    }

    void live_dots_appear() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        startTake();
        if (QTest::currentTestFailed()) return;
        QTest::qWait(1000);

        QVERIFY(m_window->realtimeTracker());
        QVERIFY(m_window->realtimeLayer());
        QVERIFY(paneHasLayer(0, m_window->realtimeLayer()));
        // Drawn by itself as dots come, not with every layer of the pane
        QVERIFY(!m_window->realtimeLayer()->isCachedInView());
        auto model = sv::ModelById::getAs<sv::SparseTimeValueModel>
            (m_window->realtimeModelId());
        QVERIFY(model);
        // One dot per hop (review finding 12)
        QCOMPARE(int(model->getResolution()),
                 int(RealtimePitchTracker::kHopSize));
        auto events = model->getAllEvents();
        QVERIFY2(events.size() > 20,
                 qPrintable(QString("only %1 live dots after a second")
                            .arg(events.size())));
        QVERIFY(std::fabs(TestSignals::centsBetween
                          (medianHz(events), highHz)) < 10.0);

        stopTake();
    }

    // A microphone on input 2 of an interface, nothing on input 1: the
    // dots and the take's pitch come from the mixdown, so they are there
    void live_dots_from_the_second_input() {
        FakeAudioIO::Config config;
        config.channels = 2;
        config.inputChannel = 1;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        startTake();
        if (QTest::currentTestFailed()) return;
        QTest::qWait(1000);
        auto model = sv::ModelById::getAs<sv::SparseTimeValueModel>
            (m_window->realtimeModelId());
        QVERIFY(model);
        auto events = model->getAllEvents();
        QVERIFY2(events.size() > 20,
                 qPrintable(QString("only %1 live dots after a second of "
                                    "singing into input 2")
                            .arg(events.size())));
        QVERIFY(std::fabs(TestSignals::centsBetween
                          (medianHz(events), highHz)) < 10.0);

        stopTake();
        if (QTest::currentTestFailed()) return;
        auto pitch = pitchEvents(m_window->analyser2());
        QVERIFY2(pitch.size() > 20, "the take of input 2 has no pitch track");
        QVERIFY(std::fabs(TestSignals::centsBetween
                          (medianHz(pitch), highHz)) < 10.0);
    }

    // A take is listened back to for how the voice sounds: it plays in
    // both ears alike, mono or stereo. (Panned hard left, as the
    // reference is, it was heard in the left ear only)
    void a_take_plays_in_both_ears() {
        for (int inputs : { 1, 2 }) {
            FakeAudioIO::Config config;
            config.channels = 2;
            config.inputChannels = inputs;
            config.input = tone(highHz, 3.0);
            makeWindow(config);
            openReference(writeWav(silence(3.0)));
            if (QTest::currentTestFailed()) return;
            take(1200);
            if (QTest::currentTestFailed()) return;
            QCOMPARE(takeFile().channels, inputs);
            verifyTakePlaysInBothEars();
            if (QTest::currentTestFailed()) return;
            QTRY_VERIFY_WITH_TIMEOUT
                (!sv::ModelTransformerFactory::getInstance()
                 ->haveRunningTransformers(), 30000);
            m_window->doCloseSession();
        }
    }

    // A microphone on one input of two, the other input hearing
    // something else, and that input chosen (Devices > Input Channel):
    // the take is mono, made of that input alone; the live dots and the
    // analysis hear it alone; and it plays in both ears. With both
    // inputs a take of a microphone on input 2 alone played silent
    void one_input_chosen_makes_a_mono_take_of_it() {
        for (int channel : { 0, 1 }) {
            FakeAudioIO::Config config;
            config.channels = 2;
            config.inputChannel = channel;
            config.input = tone(highHz, 3.0);
            config.otherInput = TestSignals::sawtooth
                (lowHz, rate, int(3.0 * rate), 0.3);
            makeWindow(config);
            openReference(writeWav(silence(3.0)));
            if (QTest::currentTestFailed()) return;
            chooseInputChannel(channel);
            if (QTest::currentTestFailed()) return;
            QCOMPARE(inputChannelTicked(), channel);

            startTake();
            if (QTest::currentTestFailed()) return;
            QCOMPARE(m_window->takeInputChannel(), channel);
            QTest::qWait(1200);
            auto dots = sv::ModelById::getAs<sv::SparseTimeValueModel>
                (m_window->realtimeModelId());
            QVERIFY(dots);
            const double dotsHz = medianHz(dots->getAllEvents());
            QVERIFY2(std::fabs(TestSignals::centsBetween(dotsHz, highHz))
                     < 10.0,
                     qPrintable(QString("input %1: the live dots are at %2 "
                                        "Hz, not the microphone's %3 Hz")
                                .arg(channel + 1).arg(dotsHz).arg(highHz)));
            stopTake();
            if (QTest::currentTestFailed()) return;

            const TakeFile file = takeFile();
            QCOMPARE(file.channels, 1);
            QVERIFY(file.rms(0, 0.2, 1.0) > 0.2);
            const auto pitch = pitchEvents(m_window->analyser2());
            QVERIFY(pitch.size() > 20);
            QVERIFY2(std::fabs(TestSignals::centsBetween
                               (medianHz(pitch), highHz)) < 10.0,
                     qPrintable(QString("input %1: the take's pitch is at "
                                        "%2 Hz").arg(channel + 1)
                                .arg(medianHz(pitch))));
            verifyTakePlaysInBothEars();
            if (QTest::currentTestFailed()) return;
            QTRY_VERIFY_WITH_TIMEOUT
                (!sv::ModelTransformerFactory::getInstance()
                 ->haveRunningTransformers(), 30000);
            m_window->doCloseSession();
        }
    }

    // A microphone on one input of two, singing 3 dB over the voice
    // threshold on its input: with both inputs the channels' average
    // reads it 3 dB under, and it gets no dots and no pitch; with that
    // input chosen, it is heard at its own level
    void one_input_chosen_is_heard_at_its_own_level() {
        FakeAudioIO::Config config;
        config.channels = 2;
        config.inputChannel = 0;
        // -17 dBFS RMS
        config.input = TestSignals::sawtooth(highHz, rate, int(3.0 * rate),
                                             0.2447);
        makeWindow(config);
        openReference(writeWav(silence(3.0)));
        if (QTest::currentTestFailed()) return;
        setVoiceThreshold(-20.0);

        for (int channel : { InputChannel::kBoth, 0 }) {
            chooseInputChannel(channel);
            if (QTest::currentTestFailed()) return;
            m_window->seekTo(0);
            startTake();
            if (QTest::currentTestFailed()) return;
            QTest::qWait(1200);
            const int dots = liveDots();
            stopTake();
            if (QTest::currentTestFailed()) return;
            const auto pitch = pitchEvents(m_window->analyser2());
            if (channel == InputChannel::kBoth) {
                QVERIFY2(dots == 0 && pitch.empty(),
                         qPrintable(QString("both inputs: %1 dots and %2 "
                                            "pitch events")
                                    .arg(dots).arg(pitch.size())));
            } else {
                QVERIFY2(dots > 20 && pitch.size() > 20,
                         qPrintable(QString("input 1: %1 dots and %2 pitch "
                                            "events")
                                    .arg(dots).arg(pitch.size())));
            }
        }
    }

    // A take made of both inputs before one was chosen keeps its two
    // channels: what is recorded into it then goes into both of them,
    // from the input chosen, and the rest of it stays as it was
    void a_stereo_take_takes_one_input_into_both_channels() {
        FakeAudioIO::Config config;
        config.channels = 2;
        config.inputChannel = 0;
        config.input = tone(highHz, 2.0);
        config.otherInput = TestSignals::sawtooth
            (lowHz, rate, int(2.0 * rate), 0.3);
        makeWindow(config);
        openReference(writeWav(silence(5.0)));
        if (QTest::currentTestFailed()) return;

        take(1200);
        if (QTest::currentTestFailed()) return;
        TakeFile before = takeFile();
        QCOMPARE(before.channels, 2);
        const double otherBefore = before.rms(1, 0.2, 0.9);
        QVERIFY(otherBefore > 0.1);

        chooseInputChannel(0);
        if (QTest::currentTestFailed()) return;
        m_window->seekTo(sv::sv_frame_t(3.0 * rate));
        take(1200);
        if (QTest::currentTestFailed()) return;

        TakeFile after = takeFile();
        QCOMPARE(after.channels, 2);
        // The new part: input 1 in both channels
        const double left = after.rms(0, 3.2, 3.9);
        QVERIFY(left > 0.2);
        QCOMPARE(after.rms(1, 3.2, 3.9), left);
        // The old part as it was, input 2 in its second channel
        QCOMPARE(after.rms(1, 0.2, 0.9), otherBefore);
        QCOMPARE(after.rms(0, 0.2, 0.9), before.rms(0, 0.2, 0.9));
        const auto pitch = pitchEvents(m_window->analyser2());
        const auto newPart = eventsBetween(pitch, sv::sv_frame_t(3.2 * rate),
                                           sv::sv_frame_t(3.9 * rate));
        QVERIFY(newPart.size() > 20);
        QVERIFY(std::fabs(TestSignals::centsBetween(medianHz(newPart),
                                                    highHz)) < 10.0);
    }

    // A wireless receiver with a safety channel: the microphone on input
    // 1, a copy of it 10 dB quieter on input 2 (RØDE's figure). With
    // both inputs the take is stereo, its second channel 10 dB down, and
    // the levels are the channels' average, 3.6 dB under input 1's:
    // singing 2 dB over the voice threshold on input 1 gets no dots and
    // no pitch. With input 1 chosen it is heard at its own level
    void a_safety_channel_reads_low_with_both_inputs() {
        FakeAudioIO::Config config;
        config.channels = 2;
        config.inputChannel = 0;
        // -17 dBFS RMS, and its safety copy at -27
        config.input = TestSignals::sawtooth(highHz, rate, int(3.0 * rate),
                                             0.2447);
        config.otherInput = config.input;
        for (float &s : config.otherInput) s *= 0.3162f;
        makeWindow(config);
        openReference(writeWav(silence(3.0)));
        if (QTest::currentTestFailed()) return;
        setVoiceThreshold(-19.0);

        for (int channel : { InputChannel::kBoth, 0 }) {
            chooseInputChannel(channel);
            if (QTest::currentTestFailed()) return;
            m_window->doNewEmptyTake();
            m_window->seekTo(0);
            startTake();
            if (QTest::currentTestFailed()) return;
            QTest::qWait(1200);
            const int dots = liveDots();
            stopTake();
            if (QTest::currentTestFailed()) return;
            const TakeFile file = takeFile();
            const auto pitch = pitchEvents(m_window->analyser2());
            if (channel == InputChannel::kBoth) {
                QCOMPARE(file.channels, 2);
                const double ratio = file.rms(1, 0.2, 0.9) /
                    file.rms(0, 0.2, 0.9);
                QVERIFY2(std::fabs(ratio - 0.3162) < 0.002,
                         qPrintable(QString("the second channel is %1 of "
                                            "the first").arg(ratio)));
                QVERIFY2(dots == 0 && pitch.empty(),
                         qPrintable(QString("both inputs: %1 dots and %2 "
                                            "pitch events")
                                    .arg(dots).arg(pitch.size())));
            } else {
                QCOMPARE(file.channels, 1);
                QVERIFY2(dots > 20 && pitch.size() > 20,
                         qPrintable(QString("input 1: %1 dots and %2 pitch "
                                            "events")
                                    .arg(dots).arg(pitch.size())));
            }
        }
    }

    // A device with two inputs opened after one with one input gives
    // both: the device is asked for two whatever the last one gave
    // (svapp's record target), else the second input of an interface
    // chosen after a one-input microphone could not be had until Tony
    // was started again
    void a_device_after_a_one_input_one_records_both_inputs() {
        FakeAudioIO::Config config;
        config.channels = 2;
        config.inputChannels = 1;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(silence(3.0)));
        if (QTest::currentTestFailed()) return;
        take(700);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(takeFile().channels, 1);

        m_window->setFakeInputChannels(2);
        m_window->doRecreateAudioIO();
        m_window->doNewEmptyTake();
        take(700);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(takeFile().channels, 2);
    }

    // The meter beside Record shows the take's input as it is recorded,
    // its peak in dBFS: the louder of the two inputs, or the one chosen
    // alone. After the take, the take's peak is in the status bar
    void the_input_meter_shows_the_takes_input() {
        FakeAudioIO::Config config;
        config.channels = 2;
        config.reportLevels = true;
        config.inputChannel = 0;
        // -6.0 dBFS on input 1, -20 dBFS on input 2, for as long as the
        // second take may wait for the meter
        config.input = TestSignals::sine(highHz, rate, int(6.0 * rate), 0.5);
        config.otherInput = TestSignals::sine(lowHz, rate, int(6.0 * rate),
                                              0.1);
        makeWindow(config);
        openReference(writeWav(silence(3.0)));
        if (QTest::currentTestFailed()) return;
        QVERIFY(m_window->inputLevels());
        QVERIFY2(toolbarMeter(), "no input meter in the toolbar");

        startTake();
        if (QTest::currentTestFailed()) return;
        QTest::qWait(800);
        double bar = meterBarAtMost(300);
        QVERIFY2(std::fabs(meterHold() + 6.02) < 0.3 &&
                 std::fabs(bar + 6.02) < 0.5,
                 qPrintable(QString("both inputs: the meter reads at most "
                                    "%1 dBFS, held at %2").arg(bar)
                            .arg(meterHold())));
        stopTake();
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_window->statusText(),
                 QString("Take: peak %1").arg(QChar(0x2212)) + "6.0 dBFS");

        chooseInputChannel(1);
        if (QTest::currentTestFailed()) return;
        m_window->seekTo(0);
        startTake();
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_window->inputLevels()->getChannel(), 1);
        // Past the hold of the first take's louder input, its last level
        // reported late on a slow machine
        QTRY_VERIFY_WITH_TIMEOUT(std::fabs(meterHold() + 20.0) < 0.3, 5000);
        bar = meterBarAtMost(300);
        QVERIFY2(std::fabs(meterHold() + 20.0) < 0.3 &&
                 std::fabs(bar + 20.0) < 0.5,
                 qPrintable(QString("input 2: the meter reads at most %1 "
                                    "dBFS, held at %2").arg(bar)
                            .arg(meterHold())));
        stopTake();
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_window->statusText(),
                 QString("Take: peak %1").arg(QChar(0x2212)) + "20.0 dBFS");
    }

    // A take that clipped says where in the status bar and lights the
    // clip light, which a click on the meter puts out, and the next take's
    // start too
    void a_clipped_take_says_where() {
        FakeAudioIO::Config config;
        config.inputChannels = 1;
        config.reportLevels = true;
        // Overdriven from 1.5 s to 1.8 s, held at full scale as a
        // converter holds it
        config.input = TestSignals::sine(highHz, rate, int(2.5 * rate), 0.3);
        for (int i = int(1.5 * rate); i < int(1.8 * rate); ++i) {
            float &v = config.input[size_t(i)];
            v = std::max(-1.f, std::min(1.f, v * 6.f));
        }
        makeWindow(config);
        openReference(writeWav(silence(4.0)));
        if (QTest::currentTestFailed()) return;
        InputLevelFeed *levels = m_window->inputLevels();
        QVERIFY(!levels->isClipped());

        take(2300);
        if (QTest::currentTestFailed()) return;
        const QString status = m_window->statusText();
        const double at = clippedAt(status);
        QVERIFY2(at >= 1.3 && at <= 1.6,
                 qPrintable("the status bar says: " + status));
        QVERIFY(levels->isClipped());

        const QSize size(240, 30);
        InputLevelMeter probe(levels);
        probe.resize(size);
        const QPoint light = probe.clipLightRect().center();
        QCOMPARE(drawnMeter(size).pixelColor(light),
                 InputLevelMeter::clipColour());

        InputLevelMeter *meter = toolbarMeter();
        QVERIFY(meter);
        QTest::mouseClick(meter, Qt::LeftButton);
        QVERIFY(!levels->isClipped());
        QVERIFY(drawnMeter(size).pixelColor(light) !=
                InputLevelMeter::clipColour());

        levels->setClipped(true);
        startTake();
        if (QTest::currentTestFailed()) return;
        QVERIFY(!levels->isClipped());
        waitForSomethingRecorded();
        stopTake();
    }

    // The voice threshold, as it is chosen, is the meters' tick
    void the_input_meter_ticks_the_voice_threshold() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 1.0);
        makeWindow(config);
        InputLevelFeed *levels = m_window->inputLevels();
        QVERIFY(levels);
        QCOMPARE(levels->getThreshold(), VoiceThreshold::kOff);

        const QSize size(240, 30);
        InputLevelMeter probe(levels);
        probe.resize(size);
        const QPoint at(probe.xFor(-30.0), 4);
        QVERIFY(drawnMeter(size).pixelColor(at) !=
                InputLevelMeter::thresholdColour());

        chooseVoiceThreshold(-30.0);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(levels->getThreshold(), -30.0);
        QCOMPARE(drawnMeter(size).pixelColor(at),
                 InputLevelMeter::thresholdColour());

        chooseVoiceThreshold(VoiceThreshold::kOff);
        if (QTest::currentTestFailed()) return;
        QVERIFY(drawnMeter(size).pixelColor(at) !=
                InputLevelMeter::thresholdColour());
    }

    // Record > Check Input Level: the input opened and run with nothing
    // recorded, two seconds of silence read as the noise floor, then the
    // loudest phrase; Done gives the peak, the gain to change, the noise
    // floor and a voice threshold, which a button sets. The device is
    // left running, as after a take
    void check_input_level() {
        FakeAudioIO::Config config;
        config.inputChannels = 1;
        config.reportLevels = true;
        // -50.5 dBFS of hiss for 2.6 s, then a phrase peaking at -3.1
        config.input = TestSignals::whiteNoise(int(2.6 * rate), 7, 0.003);
        auto loud = TestSignals::sine(highHz, rate, int(3.0 * rate), 0.7);
        config.input.insert(config.input.end(), loud.begin(), loud.end());
        makeWindow(config);
        openReference(writeWav(silence(2.0)));
        if (QTest::currentTestFailed()) return;

        QAction *action = m_window->checkInputLevelAction();
        QVERIFY(action && action->isEnabled());
        action->trigger();
        CheckInputLevelDialog *dialog = m_window->checkInputLevelDialog();
        QVERIFY(dialog && dialog->isVisible());
        QCOMPARE(dialog->stage(), CheckInputLevelDialog::Stage::Quiet);
        QVERIFY(!dialog->doneButton()->isEnabled());
        QVERIFY(!m_window->fake()->isSuspended());
        QVERIFY(!m_window->recordTarget()->isRecording());

        QElapsedTimer sinceCheck;
        sinceCheck.start();
        const double ranBefore = m_window->fake()->getCurrentTime();
        QTRY_VERIFY_WITH_TIMEOUT
            (dialog->stage() == CheckInputLevelDialog::Stage::Singing, 5000);
        QVERIFY(dialog->doneButton()->isEnabled());

        // The phrase heard, by the loudest the dialog has read, which only
        // rises: the meter's bar falls between the device's reports, and a
        // read of it can miss them on a slow runner
        QTRY_VERIFY2_WITH_TIMEOUT
            (dialog->peakDbfs() > -4.0, qPrintable
             (QString("loudest %1 dBFS; the device ran %2 s of the %3 s "
                      "since the check began")
              .arg(dialog->peakDbfs())
              .arg(m_window->fake()->getCurrentTime() - ranBefore)
              .arg(sinceCheck.elapsed() / 1000.0)), 30000);
        QTest::qWait(300);
        dialog->doneButton()->click();
        QCOMPARE(dialog->stage(), CheckInputLevelDialog::Stage::Result);

        QVERIFY2(std::fabs(dialog->peakDbfs() + 3.1) < 0.3,
                 qPrintable(QString("peak %1").arg(dialog->peakDbfs())));
        QVERIFY(!dialog->clipped());
        QVERIFY2(std::fabs(dialog->noiseFloorDbfs() + 50.5) < 1.5,
                 qPrintable(QString("noise floor %1")
                            .arg(dialog->noiseFloorDbfs())));
        QCOMPARE(dialog->suggestedThreshold(), -45.0);
        QVERIFY2(dialog->text().contains("down by about 7 dB"),
                 qPrintable(dialog->text()));

        QVERIFY(dialog->useThresholdButton()->isVisible());
        dialog->useThresholdButton()->click();
        QCOMPARE(storedVoiceThreshold(), -45.0);
        QCOMPARE(m_window->inputLevels()->getThreshold(), -45.0);

        dialog->reject();
        QVERIFY(!dialog->isVisible());
        QVERIFY(!m_window->fake()->isSuspended());
        QVERIFY(action->isEnabled());
    }

    // In the application's audio mode the device is open for playback
    // only until recording is asked for. Check Input Level opens it again
    // with its input, as the first take would, and the first take after
    // it opens nothing again: the takes share the alignment the check's
    // opening made
    void check_input_level_opens_the_input_as_the_first_take_would() {
        FakeAudioIO::Config config;
        config.inputChannels = 1;
        config.reportLevels = true;
        config.input = TestSignals::sine(highHz, rate, int(4.0 * rate), 0.5);
        delete m_window;
        m_window = new TestMainWindow(config, true, true,
                                      MainWindow::AUDIO_PLAYBACK_NOW_RECORD_LATER);
        openReference(writeWav(silence(3.0)));
        if (QTest::currentTestFailed()) return;
        const int opened = m_window->audioIOOpened();
        QVERIFY(opened >= 1);
        // Open for playback only, there is no input to read, playing or
        // not
        QVERIFY(!m_window->inputLevels()->isRunning());
        m_window->doPlay();
        QVERIFY(m_window->playSource()->isPlaying());
        QVERIFY(!m_window->inputLevels()->isRunning());

        m_window->checkInputLevelAction()->trigger();
        CheckInputLevelDialog *dialog = m_window->checkInputLevelDialog();
        QVERIFY(dialog && dialog->isVisible());
        QCOMPARE(m_window->audioIOOpened(), opened + 1);
        QVERIFY(m_window->inputLevels()->isRunning());
        QTRY_VERIFY_WITH_TIMEOUT(meterHold() > -7.0, 5000);
        dialog->reject();

        m_window->keepAudioRunning(true);
        take(700);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_window->audioIOOpened(), opened + 1);
        QCOMPARE(m_window->fake()->getResumeCount(), 1);
    }

    // A device that delivers nothing is said to, and Check Again starts
    // from the silence once it does
    void check_input_level_with_no_input() {
        FakeAudioIO::Config config;
        config.neverCallsBack = true;
        config.reportLevels = true;
        makeWindow(config);
        m_window->checkInputLevelAction()->trigger();
        CheckInputLevelDialog *dialog = m_window->checkInputLevelDialog();
        QVERIFY(dialog);
        QTRY_VERIFY_WITH_TIMEOUT
            (dialog->stage() == CheckInputLevelDialog::Stage::NoInput, 6000);
        QVERIFY(dialog->againButton()->isVisible());
        QVERIFY(dialog->text().contains("delivered nothing"));

        // Closed during the silence, it waits no more for input that
        // does not come: its clock stops with it
        dialog->againButton()->click();
        QCOMPARE(dialog->stage(), CheckInputLevelDialog::Stage::Quiet);
        dialog->reject();
        QTest::qWait(CheckInputLevelDialog::kNoInputMs + 300);
        QCOMPARE(dialog->stage(), CheckInputLevelDialog::Stage::Quiet);
    }

    // An input that starts after the dialog has said it delivered
    // nothing: the silence is read for two seconds from when it came, by
    // the clock started again with it
    void check_input_level_after_a_late_input() {
        FakeAudioIO::Config config;
        config.inputChannels = 1;
        config.reportLevels = true;
        config.firstCallbackMs = CheckInputLevelDialog::kNoInputMs + 500;
        config.input = TestSignals::whiteNoise(int(10.0 * rate), 7, 0.003);
        makeWindow(config);
        m_window->checkInputLevelAction()->trigger();
        CheckInputLevelDialog *dialog = m_window->checkInputLevelDialog();
        QVERIFY(dialog);
        QTRY_VERIFY_WITH_TIMEOUT
            (dialog->stage() == CheckInputLevelDialog::Stage::NoInput, 6000);
        QTRY_VERIFY_WITH_TIMEOUT
            (dialog->stage() == CheckInputLevelDialog::Stage::Quiet, 3000);
        QElapsedTimer quiet;
        quiet.start();
        QTRY_VERIFY_WITH_TIMEOUT
            (dialog->stage() == CheckInputLevelDialog::Stage::Singing, 8000);
        QVERIFY2(quiet.elapsed() < CheckInputLevelDialog::kQuietMs + 1000,
                 qPrintable(QString("the silence was read for %1 ms")
                            .arg(quiet.elapsed())));
        dialog->reject();
    }

    // The window behind is shut while the dialog is open: its Play plays
    // the music, and the silence is read again, all of it with the music
    void check_input_level_plays_the_music() {
        FakeAudioIO::Config config;
        config.inputChannels = 1;
        config.reportLevels = true;
        config.input = TestSignals::whiteNoise(int(10.0 * rate), 7, 0.003);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 8.0)));
        if (QTest::currentTestFailed()) return;

        m_window->checkInputLevelAction()->trigger();
        CheckInputLevelDialog *dialog = m_window->checkInputLevelDialog();
        QVERIFY(dialog && dialog->isVisible());
        QCOMPARE(dialog->stage(), CheckInputLevelDialog::Stage::Quiet);
        QPushButton *play = dialog->playButton();
        QVERIFY(play->isVisible() && play->isEnabled());
        QCOMPARE(play->text(), QString("Play"));

        QTest::qWait(1000);
        QCOMPARE(dialog->stage(), CheckInputLevelDialog::Stage::Quiet);
        play->click();
        QElapsedTimer quiet;
        quiet.start();
        QTRY_VERIFY_WITH_TIMEOUT(m_window->playSource()->isPlaying(), 2000);
        QCOMPARE(play->text(), QString("Stop"));
        QTRY_VERIFY_WITH_TIMEOUT
            (dialog->stage() == CheckInputLevelDialog::Stage::Singing, 5000);
        QVERIFY2(quiet.elapsed() >= CheckInputLevelDialog::kQuietMs - 200,
                 qPrintable(QString("the silence was read for %1 ms with "
                                    "the music").arg(quiet.elapsed())));

        // Stopped while singing, nothing is read again
        play->click();
        QTRY_VERIFY_WITH_TIMEOUT(!m_window->playSource()->isPlaying(), 2000);
        QCOMPARE(play->text(), QString("Play"));
        QCOMPARE(dialog->stage(), CheckInputLevelDialog::Stage::Singing);
        dialog->reject();
    }

    // The device opened again under the check, as a phone's that failed
    // is: it runs, and the check reads the silence again from it
    void check_input_level_after_the_device_is_opened_again() {
        FakeAudioIO::Config config;
        config.inputChannels = 1;
        config.reportLevels = true;
        config.input = TestSignals::whiteNoise(int(10.0 * rate), 7, 0.003);
        makeWindow(config);
        m_window->checkInputLevelAction()->trigger();
        CheckInputLevelDialog *dialog = m_window->checkInputLevelDialog();
        QVERIFY(dialog);
        QTRY_VERIFY_WITH_TIMEOUT
            (dialog->stage() == CheckInputLevelDialog::Stage::Singing, 5000);

        const int opened = m_window->audioIOOpened();
        m_window->doRecreateAudioIO();
        QCOMPARE(m_window->audioIOOpened(), opened + 1);
        QCOMPARE(dialog->stage(), CheckInputLevelDialog::Stage::Quiet);
        QVERIFY(m_window->fake() && !m_window->fake()->isSuspended());
        QTRY_VERIFY_WITH_TIMEOUT
            (dialog->stage() == CheckInputLevelDialog::Stage::Singing, 5000);
        dialog->reject();
    }

    // Devices > Input Channel is kept for the input device the
    // Preferences name, which its first line names; another device has
    // its own; it is shut during a take; and the audio check's takes are
    // made of both inputs whatever is chosen, as the runner sets them
    void input_channel_is_kept_per_input_device() {
        FakeAudioIO::Config config;
        config.channels = 2;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        QCOMPARE(inputChannelDeviceLine(), QString("For: (System Default)"));
        QCOMPARE(inputChannelTicked(), InputChannel::kBoth);
        chooseInputChannel(1);
        if (QTest::currentTestFailed()) return;
        QSettings settings;
        QCOMPARE(InputChannel::channel(settings, { "", "" }), 1);
        QCOMPARE(inputChannelTicked(), 1);

        settings.setValue("Preferences/audio-record-device", "Other Mic");
        QCOMPARE(inputChannelDeviceLine(), QString("For: Other Mic"));
        QCOMPARE(inputChannelTicked(), InputChannel::kBoth);
        settings.setValue("Preferences/audio-record-device", "");
        QCOMPARE(inputChannelTicked(), 1);

        QVERIFY(m_window->inputChannelMenu()->menu()->menuAction()
                ->isEnabled());
        startTake();
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_window->takeInputChannel(), 1);
        QVERIFY(!m_window->inputChannelMenu()->menu()->menuAction()
                ->isEnabled());
        waitForSomethingRecorded();
        stopTake();
        if (QTest::currentTestFailed()) return;
        QVERIFY(m_window->inputChannelMenu()->menu()->menuAction()
                ->isEnabled());

        m_window->setAudioCheckTakes(true);
        m_window->seekTo(sv::sv_frame_t(2.0 * rate));
        startTake();
        QCOMPARE(m_window->takeInputChannel(), InputChannel::kBoth);
        QCOMPARE(m_window->inputLevels()->getChannel(), InputChannel::kBoth);
        waitForSomethingRecorded();
        stopTake();
        m_window->setAudioCheckTakes(false);
        // After it the meter shows the input chosen again
        QCOMPARE(m_window->inputLevels()->getChannel(), 1);
    }

    // On a phone the input device is the route's (the fake reports one,
    // as OboeAudioIO does), and while the device is open for playback
    // only, the input its driver last recorded from
    void input_channel_of_a_route() {
        AudioRoute::Route route;
        route.driver = "oboe";
        route.output.id = 3;
        route.output.type = 22;
        route.output.productName = "AI-Micro";
        route.hasInput = true;
        route.input.id = 4;
        route.input.type = 22;
        route.input.productName = "AI-Micro";
        FakeAudioIO::Config config;
        config.channels = 2;
        config.route = route;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 2.0)));
        if (QTest::currentTestFailed()) return;

        const QString name = AudioRoute::deviceName(route.input);
        QCOMPARE(m_window->doInputChannelKey().driver, QString("oboe"));
        QCOMPARE(m_window->doInputChannelKey().recordDevice, name);
        chooseInputChannel(0);
        if (QTest::currentTestFailed()) return;
        QSettings settings;
        QCOMPARE(InputChannel::channel(settings, { "oboe", name }), 0);

        // Opened for playback only, it names the input it had
        route.hasInput = false;
        m_window->setFakeRoute(route);
        m_window->doRecreateAudioIO();
        QCOMPARE(m_window->doInputChannelKey().recordDevice, name);
        QCOMPARE(inputChannelTicked(), 0);
        QCOMPARE(inputChannelDeviceLine(), QString("For: %1").arg(name));
    }

    // A phone before its first take, with no input chosen and none
    // recorded from, cannot say which input the take will open: Input
    // Channel waits for it, its entries shut, and says so. The first
    // take names the input, and a choice is kept for that
    void a_phone_offers_input_channels_once_its_input_is_known() {
        AudioRoute::Route route;
        route.driver = "oboe";
        route.output = phoneDevice(2, 2, "Pixel 9a");
        route.hasInput = false;
        FakeAudioIO::Config config;
        config.channels = 2;
        config.route = route;
        config.input = tone(highHz, 3.0);
        delete m_window;
        m_window = new TestMainWindow(config, true, true,
                                      MainWindow::AUDIO_PLAYBACK_NOW_RECORD_LATER);
        openReference(writeWav(tone(lowHz, 3.0)));
        if (QTest::currentTestFailed()) return;

        QCOMPARE(inputChannelDeviceLine(),
                 QString("For: the input, known once a take has started"));
        int entries = 0;
        for (QAction *action :
                 m_window->inputChannelMenu()->menu()->actions()) {
            if (!action->isCheckable()) continue;
            QVERIFY(!action->isEnabled());
            ++entries;
        }
        QCOMPARE(entries, 3);

        // The take opens the route's input
        route.hasInput = true;
        route.input = phoneDevice(4, 22, "AI-Micro");
        m_window->setFakeRoute(route);
        m_window->keepAudioRunning(true);
        take(500);
        if (QTest::currentTestFailed()) return;
        const QString name = AudioRoute::deviceName(route.input);
        QCOMPARE(inputChannelDeviceLine(), QString("For: %1").arg(name));
        chooseInputChannel(0);
        if (QTest::currentTestFailed()) return;
        QSettings settings;
        QCOMPARE(InputChannel::channel(settings, { "oboe", name }), 0);
        QCOMPARE(InputChannel::channel(settings, { "oboe", "" }),
                 InputChannel::kBoth);
    }

    // Open for playback only, as a phone's device is until its first
    // take, a device chosen opens nothing again: the music plays on, and
    // the take opens its input on the device chosen
    void an_input_chosen_leaves_playback_alone() {
        const AudioRoute::Device mic = phoneDevice(12, 15, "Pixel 9a");
        const AudioRoute::Device usb = phoneDevice(40, 11, "Wireless PRO RX");
        const QString usbName = "USB device (Wireless PRO RX)";
        AudioRoute::Route route;
        route.driver = "oboe";
        route.output = phoneDevice(2, 2, "Pixel 9a");
        route.hasInput = false;
        FakeAudioIO::Config config;
        config.channels = 2;
        config.route = route;
        config.input = tone(highHz, 3.0);
        delete m_window;
        m_window = new TestMainWindow(config, true, true,
                                      MainWindow::AUDIO_PLAYBACK_NOW_RECORD_LATER);
        m_window->setFakeListedInputs({ mic, usb }, mic);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        const int opened = m_window->audioIOOpened();
        m_window->doPlay();
        QVERIFY(m_window->playSource()->isPlaying());
        chooseInputDevice(usbName);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_window->audioIOOpened(), opened);
        QVERIFY(m_window->playSource()->isPlaying());
        m_window->doPlay();

        route.hasInput = true;
        m_window->setFakeRoute(route);
        m_window->keepAudioRunning(true);
        take(300);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_window->audioRoute().input.id, 40);
    }

    // A phone's Devices > Audio Input Device: the inputs Android lists
    // that a singer records from (not a Bluetooth call microphone), each
    // name once, the one in use named. A choice is kept by type and name
    // and opened by the id the device has now; unplugged, the phone's
    // choice is opened, and the status bar says so through the take that
    // starts then. The measured round trip and the input channel are
    // kept for the input chosen
    void a_phone_records_from_the_input_device_chosen() {
        const AudioRoute::Device mic = phoneDevice(12, 15, "Pixel 9a");
        const AudioRoute::Device mic2 = phoneDevice(13, 15, "Pixel 9a");
        AudioRoute::Device usb = phoneDevice(40, 11, "Wireless PRO RX");
        const AudioRoute::Device sco = phoneDevice(51, 7, "WF-1000XM6");
        const QString micName = "Built-in microphone (Pixel 9a)";
        const QString usbName = "USB device (Wireless PRO RX)";
        AudioRoute::Route route;
        route.driver = "oboe";
        route.output = phoneDevice(2, 2, "Pixel 9a");
        route.hasInput = true;
        route.input = usb;
        FakeAudioIO::Config config;
        config.channels = 2;
        config.route = route;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        m_window->setFakeListedInputs({ mic, mic2, usb, sco }, usb);
        openReference(writeWav(tone(lowHz, 3.0)));
        if (QTest::currentTestFailed()) return;

        QCOMPARE(inputDeviceEntries(),
                 QStringList({ "In use: " + usbName, "(System Default)",
                               micName, usbName }));
        QCOMPARE(inputDeviceTicked(), QString("(System Default)"));

        const int opened = m_window->audioIOOpened();
        chooseInputDevice(micName);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_window->audioIOOpened(), opened + 1);
        QCOMPARE(m_window->audioRoute().input.id, 12);
        QCOMPARE(inputDeviceTicked(), micName);
        QCOMPARE(m_window->doLatencyKey().recordDevice, micName);
        QCOMPARE(m_window->doInputChannelKey().recordDevice, micName);
        {
            QSettings settings;
            AudioRoute::Device kept;
            QVERIFY(InputDevice::chosen(settings, "oboe", kept));
            QCOMPARE(AudioRoute::deviceName(kept), micName);
        }

        // Plugged in again, the receiver has another id, and is opened
        // by that
        usb.id = 77;
        m_window->setFakeListedInputs({ mic, mic2, usb }, usb);
        chooseInputDevice(usbName);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_window->audioRoute().input.id, 77);
        QCOMPARE(inputDeviceTicked(), usbName);
        QVERIFY(!m_window->statusText().contains("not plugged in"));

        // Unplugged, the phone's choice records, the choice stays, and
        // the status bar says so, a take's notes and time held off
        m_window->setFakeListedInputs({ mic, mic2 }, mic);
        m_window->doRecreateAudioIO();
        QCOMPARE(m_window->audioRoute().input.id, 12);
        const QString notice = usbName + " is not plugged in: recording "
            "from " + micName + ", the phone's choice";
        QCOMPARE(m_window->statusText(), notice);
        QCOMPARE(inputDeviceTicked(), usbName + " (not connected)");
        QCOMPARE(m_window->doLatencyKey().recordDevice, micName);
        m_window->seekTo(0);
        startTake();
        if (QTest::currentTestFailed()) return;
        // Read often: the recorded time is written every 10 ms and the
        // sung note with each batch of dots, and either would replace it
        for (int i = 0; i < 100; ++i) {
            QTest::qWait(5);
            QCOMPARE(m_window->statusText(), notice);
        }
        QVERIFY(liveDots() > 10);
        stopTake();
        if (QTest::currentTestFailed()) return;

        chooseInputDevice("(System Default)");
        if (QTest::currentTestFailed()) return;
        QSettings settings;
        AudioRoute::Device kept;
        QVERIFY(!InputDevice::chosen(settings, "oboe", kept));
    }

    // A notice about the device runs out by itself, and what was under
    // it comes back: the last take's level, held until something the
    // user does replaces it
    void a_notice_runs_out_to_the_take_level() {
        const AudioRoute::Device mic = phoneDevice(12, 15, "Pixel 9a");
        const AudioRoute::Device usb = phoneDevice(40, 11, "Wireless PRO RX");
        const QString usbName = "USB device (Wireless PRO RX)";
        AudioRoute::Route route;
        route.driver = "oboe";
        route.output = phoneDevice(2, 2, "Pixel 9a");
        route.hasInput = true;
        route.input = usb;
        FakeAudioIO::Config config;
        config.channels = 2;
        config.route = route;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        m_window->setFakeListedInputs({ mic, usb }, usb);
        m_window->statusLine()->setNoticeMs(500);
        openReference(writeWav(tone(lowHz, 3.0)));
        if (QTest::currentTestFailed()) return;
        chooseInputDevice(usbName);
        if (QTest::currentTestFailed()) return;

        take(500);
        if (QTest::currentTestFailed()) return;
        const QString level = m_window->statusText();
        QVERIFY2(level.startsWith("Take: peak"), qPrintable(level));

        m_window->setFakeListedInputs({ mic }, mic);
        m_window->doRecreateAudioIO();
        QVERIFY(m_window->statusText().contains("not plugged in"));
        QTRY_COMPARE_WITH_TIMEOUT(m_window->statusText(), level, 3000);
    }

    // Open for playback only, as a phone's device is until its first
    // take, the device a round trip is looked up for is the input chosen,
    // not the one a figure was kept with for the output
    void the_latency_key_before_a_take_is_the_input_chosen() {
        const AudioRoute::Device mic = phoneDevice(12, 15, "Pixel 9a");
        const AudioRoute::Device usb = phoneDevice(40, 11, "Wireless PRO RX");
        AudioRoute::Route route;
        route.driver = "oboe";
        route.output = phoneDevice(2, 2, "Pixel 9a");
        route.hasInput = true;
        route.input = mic;
        {
            QSettings settings;
            LatencyCalibration::Figure figure;
            figure.roundTrip = 0.05;
            figure.date = QDateTime::currentDateTime();
            LatencyCalibration::store
                (settings, LatencyCalibration::routeKey(route, 44100), figure);
        }
        route.hasInput = false;
        FakeAudioIO::Config config;
        config.route = route;
        makeWindow(config);
        m_window->setFakeListedInputs({ mic, usb }, usb);
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        QCOMPARE(m_window->doLatencyKey().recordDevice,
                 AudioRoute::deviceName(mic));
        chooseInputDevice(AudioRoute::deviceName(usb));
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_window->doLatencyKey().recordDevice,
                 AudioRoute::deviceName(usb));
        QCOMPARE(m_window->doInputChannelKey().recordDevice,
                 AudioRoute::deviceName(usb));
    }

    // The take's runs of digital silence of 5 ms or more between its
    // first sound and its last, as a radio's dropouts leave, and the
    // first sound's frame
    static int dropoutsIn(const TakeFile &file, sv::sv_frame_t &first) {
        const auto &c = file.samples[0];
        size_t a = 0, b = c.size();
        while (a < b && c[a] == 0.f) ++a;
        while (b > a && c[b - 1] == 0.f) --b;
        first = sv::sv_frame_t(a);
        int runs = 0;
        size_t run = 0;
        for (size_t i = a; i < b; ++i) {
            if (c[i] == 0.f) {
                if (++run == size_t(0.005 * rate)) ++runs;
            } else {
                run = 0;
            }
        }
        return runs;
    }

    // Takes > Replace Take Audio from Recording: a take whose radio
    // dropped out five times, and the transmitter's own recording of the
    // singing, at 48 kHz, half as loud, 4.3 s into it. The take's audio
    // is the recording's over its coverage, at the take's level, with no
    // gaps; its pitch is analysed in again where the gaps were; one undo
    // puts it back as it was, and a redo replaces it again
    void replace_take_audio_from_a_transmitters_recording() {
        std::vector<float> input = singing(3.0, rate);
        for (auto gap : { std::make_pair(0.40, 0.50), { 0.90, 0.95 },
                          { 1.30, 1.60 }, { 2.00, 2.05 }, { 2.40, 2.60 } }) {
            for (size_t i = size_t(gap.first * rate);
                 i < size_t(gap.second * rate); ++i) input[i] = 0.f;
        }
        FakeAudioIO::Config config;
        config.input = input;
        makeWindow(config);
        openReference(writeWav(silence(5.0)));
        if (QTest::currentTestFailed()) return;
        take(3300);
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY_WITH_TIMEOUT(!m_window->analysingRange(), 30000);

        const QString pathBefore = m_window->takes()->getAudioPath();
        const auto coverageBefore = m_window->takes()->getCoverage();
        const TakeFile before = takeFile();
        sv::sv_frame_t start = 0;
        QCOMPARE(dropoutsIn(before, start), 5);
        const double sungAt = double(start) / rate;
        const auto inGap = [&](Analyser *a) {
            return eventsBetween(pitchEvents(a),
                                 sv::sv_frame_t((sungAt + 1.35) * rate),
                                 sv::sv_frame_t((sungAt + 1.55) * rate)).size();
        };
        QCOMPARE(int(inGap(m_window->analyser2())), 0);
        QVERIFY(m_window->replaceTakeAudioAction()->isEnabled());

        const QString recording =
            writeWav(singing(12.0, 48000.0, 4.3, 0.5f), 48000.0);
        m_window->setTakeRecordingAnswer(recording);
        m_window->doReplaceTakeAudioFromRecording();
        QVERIFY(m_window->searchingTakeAudio());
        QVERIFY(!m_window->replaceTakeAudioAction()->isEnabled());
        QTRY_VERIFY_WITH_TIMEOUT(!m_window->searchingTakeAudio(), 30000);
        const QStringList reports =
            messagesMatching("Take audio replaced", "was replaced from");
        QCOMPARE(reports.size(), 1);
        QVERIFY2(reports[0].contains("alike") &&
                 reports[0].contains("brought up by 6.0 dB"),
                 qPrintable(reports[0]));
        QTRY_VERIFY_WITH_TIMEOUT(!m_window->analysingRange(), 30000);

        const QString replaced = m_window->takes()->getAudioPath();
        QVERIFY(replaced != pathBefore);
        QCOMPARE(m_window->takes()->getCoverage(), coverageBefore);
        const TakeFile after = takeFile();
        sv::sv_frame_t startAfter = 0;
        QCOMPARE(dropoutsIn(after, startAfter), 0);
        // The singing where it was, at its level: the first note alike
        const double level = before.rms(0, sungAt + 0.05, sungAt + 0.35);
        const double levelAfter = after.rms(0, sungAt + 0.05, sungAt + 0.35);
        QVERIFY2(std::fabs(20.0 * std::log10(levelAfter / level)) < 0.5,
                 qPrintable(QString("%1 then %2").arg(level).arg(levelAfter)));
        QVERIFY(after.rms(0, sungAt + 1.35, sungAt + 1.55) > 0.05);
        QVERIFY2(inGap(m_window->analyser2()) > 5,
                 qPrintable(QString::number(inGap(m_window->analyser2()))));

        QCOMPARE(undoOnce(), QString("Replace Take Audio"));
        QCOMPARE(m_window->takes()->getAudioPath(), pathBefore);
        QCOMPARE(int(inGap(m_window->analyser2())), 0);
        QCOMPARE(redoOnce(), QString("Replace Take Audio"));
        QTRY_VERIFY_WITH_TIMEOUT(!m_window->analysingRange(), 30000);
        QCOMPARE(m_window->takes()->getAudioPath(), replaced);
        QVERIFY(inGap(m_window->analyser2()) > 5);
    }

    // Cancelled from its dialog, the take is as it was; and a window
    // closed while it searches waits for the search to stop
    void replace_take_audio_can_be_cancelled() {
        FakeAudioIO::Config config;
        config.input = singing(3.0, rate);
        makeWindow(config);
        openReference(writeWav(silence(5.0)));
        if (QTest::currentTestFailed()) return;
        take(3300);
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY_WITH_TIMEOUT(!m_window->analysingRange(), 30000);
        const QString pathBefore = m_window->takes()->getAudioPath();
        const QString recording =
            writeWav(singing(60.0, 48000.0, 40.0, 0.5f), 48000.0);

        m_window->setTakeRecordingAnswer(recording);
        m_window->doReplaceTakeAudioFromRecording();
        auto *progress = m_window->findChild<QProgressDialog *>();
        QVERIFY(progress);
        QVERIFY(progress->isVisible());
        auto *cancel = progress->findChild<QPushButton *>();
        QVERIFY(cancel);
        cancel->click();
        QTRY_VERIFY_WITH_TIMEOUT(!m_window->searchingTakeAudio(), 30000);
        QCOMPARE(m_window->takes()->getAudioPath(), pathBefore);
        QVERIFY(takeDialogs().isEmpty());
        QVERIFY(m_window->replaceTakeAudioAction()->isEnabled());

        m_window->doReplaceTakeAudioFromRecording();
        QVERIFY(m_window->searchingTakeAudio());
        m_window->doCloseSession();
        makeWindow(config);
    }

    // A recording that does not hold the take's singing: refused, the
    // take as it was, nothing to undo but the take itself
    void replace_take_audio_refuses_another_recording() {
        FakeAudioIO::Config config;
        config.input = singing(3.0, rate);
        makeWindow(config);
        openReference(writeWav(silence(5.0)));
        if (QTest::currentTestFailed()) return;
        take(3300);
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY_WITH_TIMEOUT(!m_window->analysingRange(), 30000);
        const QString pathBefore = m_window->takes()->getAudioPath();

        const QString other = writeWav(melody(2.0));
        m_window->setTakeRecordingAnswer(other);
        m_window->doReplaceTakeAudioFromRecording();
        QTRY_VERIFY_WITH_TIMEOUT(!m_window->searchingTakeAudio(), 30000);
        QCOMPARE(messagesMatching("Take audio not replaced",
                                  "was not found in").size(), 1);
        QCOMPARE(m_window->takes()->getAudioPath(), pathBefore);
        QCOMPARE(undoOnce(), QString("Record Singing"));
    }

    void live_dots_removed() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        startTake();
        if (QTest::currentTestFailed()) return;
        QTest::qWait(800);
        sv::ModelId liveModel = m_window->realtimeModelId();
        QVERIFY(!liveModel.isNone());
        stopTake();
        if (QTest::currentTestFailed()) return;

        // The dots go when pYIN finishes, and the application hears of
        // that an event-loop turn after the models say so
        QTRY_VERIFY(!m_window->realtimeLayer());
        QVERIFY(!m_window->realtimeTracker());
        QVERIFY(m_window->realtimeModelId().isNone());
        QVERIFY2(!sv::ModelById::get(liveModel),
                 "the live pitch model outlived its layer");
        QVERIFY(!m_window->recordingInProgress());
        QVERIFY(!m_window->recordingAsSingingTrack());
    }

    // Review finding 9: the pitch track replaces the dots. Between Stop
    // and the end of pYIN the dots are all the singer has to look at
    void live_dots_stay_until_analysis() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        startTake();
        if (QTest::currentTestFailed()) return;
        QTest::qWait(1000);
        sv::ModelId liveModel = m_window->realtimeModelId();
        QVERIFY(!liveModel.isNone());

        // Stop. pYIN has been started and cannot have finished: its
        // completion arrives through the event loop, which has not run
        m_window->doRecord();
        QVERIFY(!m_window->recordTarget()->isRecording());
        QVERIFY(!analysed(m_window->analyser2()));

        QVERIFY2(m_window->realtimeLayer(),
                 "the live dots went at Stop, before pYIN had anything "
                 "to show in their place");
        QVERIFY(paneHasLayer(0, m_window->realtimeLayer()));
        auto model = sv::ModelById::getAs<sv::SparseTimeValueModel>(liveModel);
        QVERIFY(model);
        int dots = model->getEventCount();
        QVERIFY(dots > 20);

        // The take is over all the same: nothing is tracking it, and
        // the state is that of a finished take
        QVERIFY(!m_window->realtimeTracker());
        QVERIFY(!m_window->recordingInProgress());
        QVERIFY(!m_window->recordingAsSingingTrack());

        // and they go no sooner than the pitch track is complete
        QTRY_VERIFY_WITH_TIMEOUT(!m_window->realtimeLayer(), 30000);
        QVERIFY(m_window->analyser2()->getInitialAnalysisCompletion() >= 100);
        QVERIFY(!pitchEvents(m_window->analyser2()).empty());
        QVERIFY2(!sv::ModelById::get(liveModel),
                 "the live pitch model outlived its layer");
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser2()), 30000);
    }

    // Review finding 10: pitch events still queued when the take ends
    // must not draw dots or write to the status bar
    void stale_pitch_event_ignored() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        startTake();
        if (QTest::currentTestFailed()) return;
        QTest::qWait(600);
        sv::ModelId liveModel = m_window->realtimeModelId();

        // The real case: an event queued before the take ends and
        // delivered after it. Frame 20000 is well inside the take, and
        // with no reference playing there is no latency to take off
        // it, so it would make a dot. The tracker may have queued
        // events of its own as well; the same goes for them
        QCOMPARE(m_window->recordingLatencyFrames(), sv::sv_frame_t(0));
        // Queued as a functor: invoking the slot by name depends on the
        // Qt version matching "sv::sv_frame_t" against what moc recorded,
        // and Qt 6.4 does not
        TestMainWindow *window = m_window;
        QVERIFY2(QMetaObject::invokeMethod
                 (m_window, [window]() {
                      window->doRealtimePitchDetected(20000, 440.0);
                  }, Qt::QueuedConnection),
                 "the pitch event could not be queued");
        m_window->doRecord();
        QVERIFY(!m_window->recordTarget()->isRecording());

        auto model = sv::ModelById::getAs<sv::SparseTimeValueModel>(liveModel);
        QVERIFY(model);
        int dots = model->getEventCount();
        m_window->setStatusText("after the take");
        QCoreApplication::processEvents();
        QVERIFY2(model->getEventCount() == dots,
                 qPrintable(QString("a pitch event queued during the take "
                                    "and delivered after it drew a dot: %1 "
                                    "dots, there were %2")
                            .arg(model->getEventCount()).arg(dots)));
        QVERIFY2(m_window->statusText() == QString("after the take"),
                 qPrintable(QString("a pitch event queued during the take "
                                    "and delivered after it wrote \"%1\" to "
                                    "the status bar")
                            .arg(m_window->statusText())));

        // and one that arrives later still
        m_window->doRealtimePitchDetected(20000, 440.0);
        QCOMPARE(model->getEventCount(), dots);
        QCOMPARE(m_window->statusText(), QString("after the take"));

        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser2()), 30000);
        QTRY_VERIFY(!m_window->realtimeLayer());
        m_window->setStatusText("after the analysis");
        m_window->doRealtimePitchDetected(20000, 440.0);
        QCOMPARE(m_window->statusText(), QString("after the analysis"));
    }

    // A phone's GUI thread is several times slower than this machine's.
    // Made slower than the tracker finds pitch (an estimate a hop, 5.8
    // ms), it must still keep the dots up with the singing: given the
    // dots one at a time it would fall further behind for as long as the
    // take lasted
    void live_dots_keep_up_with_a_slow_gui() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 5.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 5.0)));
        if (QTest::currentTestFailed()) return;

        m_window->setLiveDotsDelay(10);
        startTake();
        if (QTest::currentTestFailed()) return;

        // With no reference playing there is no latency, so a dot is at
        // the frame of the recording its window was centred on. The most
        // the newest may trail what the device has recorded: half a
        // window, a record update, the tracker's poll, the wait for the
        // next batch and the slow GUI thread, with room to spare. Per
        // estimate, this GUI thread is 0.4 s behind after a second, 1.2 s
        // after three
        const sv::sv_frame_t bound = sv::sv_frame_t(0.4 * rate);
        QElapsedTimer timer;
        timer.start();
        sv::sv_frame_t worst = 0;
        int looked = 0;
        QString detail;
        while (timer.elapsed() < 3000) {
            QTest::qWait(100);
            // (the tracker starts an event-loop turn after the take)
            if (timer.elapsed() < 500) continue;
            auto model = sv::ModelById::getAs<sv::SparseTimeValueModel>
                (m_window->realtimeModelId());
            QVERIFY(model);
            auto events = model->getAllEvents();
            if (events.empty()) continue;
            ++looked;
            sv::sv_frame_t recorded =
                m_window->recordTarget()->getFramesReceived();
            sv::sv_frame_t behind = recorded - events.back().getFrame();
            if (behind > worst) {
                worst = behind;
                detail = QString("%1 ms into the take the newest dot is at "
                                 "%2 s, %3 ms behind the %4 s recorded")
                    .arg(timer.elapsed())
                    .arg(double(events.back().getFrame()) / rate, 0, 'f', 2)
                    .arg(1000.0 * double(behind) / rate, 0, 'f', 0)
                    .arg(double(recorded) / rate, 0, 'f', 2);
            }
        }
        m_window->setLiveDotsDelay(0);
        qInfo("%s", qPrintable(detail));
        QVERIFY2(worst <= bound, qPrintable(detail));
        QVERIFY2(looked >= 10, "hardly any live dots");

        stopTake();
    }

    // Review finding 8: during the take, the dots sit where the pitch
    // track will. Same device and singer as latency_end_to_end, but
    // looked at before Stop
    void live_dots_compensated() {
        const int K = 3 * 4096;
        FakeAudioIO::Config config;
        config.playbackLatency = 2 * 4096;
        config.recordLatency = 4096;
        config.input = melody(0.75);
        config.inputDelay = K;
        config.inputFollowsPlayback = true;
        makeWindow(config);
        m_window->setPlayReferenceWhileRecording(true);
        openReference(writeWav(melody(0.75)));
        if (QTest::currentTestFailed()) return;

        startTake();
        if (QTest::currentTestFailed()) return;
        QTest::qWait(2200);

        auto model = sv::ModelById::getAs<sv::SparseTimeValueModel>
            (m_window->realtimeModelId());
        QVERIFY(model);
        auto dots = model->getAllEvents();
        stopTake();
        if (QTest::currentTestFailed()) return;

        sv::sv_frame_t refStep = stepFrame(pitchEvents(m_window->analyser()));
        sv::sv_frame_t dotStep = stepFrame(dots);
        QVERIFY(refStep > 0);
        QVERIFY2(dotStep > 0, "the live dots never reached the second note");

        // The dots are coarser than pYIN: allow them a YIN window
        sv::sv_frame_t error = dotStep - refStep;
        QVERIFY2(std::llabs(error) <= 2048,
                 qPrintable(QString("live step at %1, reference step at %2: "
                                    "%3 frames (%4 ms) apart; the round trip "
                                    "is %5 frames and the reference started "
                                    "%6 frames into the take")
                            .arg(dotStep).arg(refStep).arg(error)
                            .arg(1000.0 * double(error) / rate, 0, 'f', 1)
                            .arg(K)
                            .arg(m_window->fake()
                                 ->getFramesBeforePlayStart())));
    }

    // The automated latency test. The device reports a round trip of K
    // frames, and its input is the reference melody starting K frames
    // after the first reference sample is played: a singer exactly on
    // time. After the take the two pitch tracks should line up.
    void latency_end_to_end() {
        const int K = 3 * 4096;
        FakeAudioIO::Config config;
        config.playbackLatency = 2 * 4096;
        config.recordLatency = 4096;
        config.input = melody(0.75);
        config.inputDelay = K;
        config.inputFollowsPlayback = true;
        makeWindow(config);
        // The take's pitch steps against the reference's, both from
        // pYIN's own analysis (Analyser::setPlainAnalysis())
        m_window->analyser()->setPlainAnalysis(true);
        m_window->setPlayReferenceWhileRecording(true);
        openReference(writeWav(melody(0.75)));
        if (QTest::currentTestFailed()) return;

        take(2200);
        if (QTest::currentTestFailed()) return;

        QVERIFY2(m_window->fake()->getPlayStartFrame() >= 0,
                 "the reference was never played");

        auto wave = takeAudio();
        QVERIFY(wave);
        // The compensation is in the audio: the recording was read from
        // the frame the latency points at, so the take's own file starts
        // at frame 0 of the reference's timeline
        QCOMPARE(wave->getStartFrame(), sv::sv_frame_t(0));

        // The compensation is the round trip plus what the application
        // took the start gap to be (review finding 14). The device knows
        // what the gap really was. The application counts in whole
        // blocks, in the audio callback, so the two agree to within a
        // few samples; an estimate made on the GUI thread is out by a
        // block or more
        sv::sv_frame_t gap = m_window->fake()->getFramesBeforePlayStart();
        sv::sv_frame_t assumedGap = m_window->recordingLatencyFrames() - K;
        QVERIFY2(std::llabs(assumedGap - gap) <= 16,
                 qPrintable(QString("the application took the start gap to "
                                    "be %1 frames; it was %2")
                            .arg(assumedGap).arg(gap)));

        sv::sv_frame_t refStep = stepFrame(pitchEvents(m_window->analyser()));
        sv::sv_frame_t sungStep = stepFrame(pitchEvents(m_window->analyser2()));
        QVERIFY(refStep > 0);
        QVERIFY2(sungStep > 0, "the take never reached the second note");

        sv::sv_frame_t error = sungStep - refStep;
        QString detail = QString("sung step at %1, reference step at %2: "
                                 "%3 frames (%4 ms) apart; the reference "
                                 "started %5 frames into the take, and the "
                                 "application took that to be %6")
            .arg(sungStep).arg(refStep).arg(error)
            .arg(1000.0 * double(error) / rate, 0, 'f', 1)
            .arg(gap).arg(assumedGap);

        QVERIFY2(std::llabs(error) <= 2 * hop, qPrintable(detail));
    }

    // latency_end_to_end with a device that reports 50 ms less than its
    // round trip of K frames, and the round trip the audio check measured
    // kept for it: the take is placed with the measured figure, and the
    // two pitch tracks line up
    void latency_measured_round_trip_used() {
        const int K = 3 * 4096;
        const int reportedOut = 2 * 4096;
        const int reportedIn = 4096 - 2205;
        FakeAudioIO::Config config;
        config.playbackLatency = reportedOut;
        config.recordLatency = reportedIn;
        config.input = melody(0.75);
        config.inputDelay = K;
        config.inputFollowsPlayback = true;
        storeRoundTrip(K, reportedOut, reportedIn);
        makeWindow(config);
        // The take's pitch steps against the reference's, both from
        // pYIN's own analysis (Analyser::setPlainAnalysis())
        m_window->analyser()->setPlainAnalysis(true);
        m_window->setPlayReferenceWhileRecording(true);
        openReference(writeWav(melody(0.75)));
        if (QTest::currentTestFailed()) return;

        take(2200);
        if (QTest::currentTestFailed()) return;

        sv::sv_frame_t refStep = stepFrame(pitchEvents(m_window->analyser()));
        sv::sv_frame_t sungStep = stepFrame(pitchEvents(m_window->analyser2()));
        QVERIFY(refStep > 0);
        QVERIFY2(sungStep > 0, "the take never reached the second note");
        sv::sv_frame_t error = sungStep - refStep;
        QVERIFY2(std::llabs(error) <= 2 * hop,
                 qPrintable(QString("sung step at %1, reference step at %2: "
                                    "%3 frames (%4 ms) apart; the take was "
                                    "placed with a round trip of %5 frames")
                            .arg(sungStep).arg(refStep).arg(error)
                            .arg(1000.0 * double(error) / rate, 0, 'f', 1)
                            .arg(m_window->takeLatency().roundTrip)));

        TakeLatency used = m_window->takeLatency();
        QVERIFY(used.measured);
        QCOMPARE(used.roundTrip, sv::sv_frame_t(K));
        QCOMPARE(used.reportedOutput, reportedOut / rate);
        QCOMPARE(used.reportedInput, reportedIn / rate);
    }

    // A round trip measured while the device reported other latencies
    // (its buffers have been changed since) is stale: the take is placed
    // with the reported pair. With the latencies it was measured with,
    // the same figure would be in use
    void latency_stale_round_trip_ignored() {
        const int reportedOut = 2 * 4096;
        const int reportedIn = 4096;
        FakeAudioIO::Config config;
        config.playbackLatency = reportedOut;
        config.recordLatency = reportedIn;
        config.input = tone(highHz, 2.0);
        const int stale = reportedOut +
            int(2 * LatencyCalibration::kStaleToleranceSeconds * rate);
        storeRoundTrip(15000, stale, reportedIn);
        makeWindow(config);
        m_window->setPlayReferenceWhileRecording(true);
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        take(800);
        if (QTest::currentTestFailed()) return;

        TakeLatency used = m_window->takeLatency();
        QVERIFY(!used.measured);
        QCOMPARE(used.roundTrip, sv::sv_frame_t(reportedOut + reportedIn));

        LatencyCalibration::InUse inUse = m_window->latencyInUse();
        QVERIFY(inUse.source == LatencyCalibration::Source::Reported);
        QVERIFY(inUse.stale);
        QCOMPARE(inUse.roundTrip, (reportedOut + reportedIn) / rate);

        storeRoundTrip(15000, reportedOut, reportedIn);
        inUse = m_window->latencyInUse();
        QVERIFY(inUse.source == LatencyCalibration::Source::Measured);
        QCOMPARE(inUse.roundTrip, 15000 / rate);
    }

    // A device at 48 kHz reporting 2 x 4096 frames out and 4096 in: the
    // take is placed with those 3 x 4096 frames of the recording,
    // although the play source has the output latency in frames of the
    // session, converted as it resamples; the take keeps each latency in
    // seconds, the output's from those converted frames
    void latency_reported_at_the_device_rate() {
        const double deviceRate = 48000.0;
        const int reportedOut = 2 * 4096;
        const int reportedIn = 4096;
        FakeAudioIO::Config config;
        config.sampleRate = int(deviceRate);
        config.playbackLatency = reportedOut;
        config.recordLatency = reportedIn;
        config.input = tone(highHz, 2.0);
        makeWindow(config);
        m_window->setPlayReferenceWhileRecording(true);
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        take(800);
        if (QTest::currentTestFailed()) return;

        TakeLatency used = m_window->takeLatency();
        QCOMPARE(used.recordingRate, deviceRate);
        QVERIFY(!used.measured);
        QCOMPARE(used.reportedOutput,
                 std::lround(reportedOut * rate / deviceRate) / rate);
        QCOMPARE(used.reportedInput, reportedIn / deviceRate);
        QVERIFY2(std::llabs(used.roundTrip - (reportedOut + reportedIn)) <= 2,
                 qPrintable(QString("placed with %1 frames at %2 Hz; the "
                                    "device reports %3 + %4")
                            .arg(used.roundTrip).arg(used.recordingRate)
                            .arg(reportedOut).arg(reportedIn)));
    }

    // The same device, chosen before any file is open, as from the audio
    // device menu at startup. The play source has no rate yet, so its
    // resampler passes the output latency on as the device counts it,
    // and tells the play source the device's rate is 0: the round trip
    // is the same, and so is the output latency in seconds
    void latency_reported_with_device_opened_first() {
        const double deviceRate = 48000.0;
        const int reportedOut = 2 * 4096;
        const int reportedIn = 4096;
        FakeAudioIO::Config config;
        config.sampleRate = int(deviceRate);
        config.playbackLatency = reportedOut;
        config.recordLatency = reportedIn;
        config.input = tone(highHz, 2.0);
        makeWindow(config);
        m_window->recreateAudioIO();
        QVERIFY(m_window->fake());
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;
        m_window->setPlayReferenceWhileRecording(true);

        take(800);
        if (QTest::currentTestFailed()) return;

        TakeLatency used = m_window->takeLatency();
        QCOMPARE(used.recordingRate, deviceRate);
        QCOMPARE(used.reportedOutput, reportedOut / deviceRate);
        QVERIFY2(std::llabs(used.roundTrip - (reportedOut + reportedIn)) <= 2,
                 qPrintable(QString("placed with %1 frames at %2 Hz; the "
                                    "device reports %3 + %4")
                            .arg(used.roundTrip).arg(used.recordingRate)
                            .arg(reportedOut).arg(reportedIn)));
    }

    void latency_zero_when_toggle_off() {
        FakeAudioIO::Config config;
        config.playbackLatency = 4096;
        config.recordLatency = 4096;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        m_window->setPlayReferenceWhileRecording(false);
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        take(800);
        if (QTest::currentTestFailed()) return;

        QCOMPARE(m_window->recordingLatencyFrames(), sv::sv_frame_t(0));
        auto wave = takeAudio();
        QVERIFY(wave);
        QCOMPARE(wave->getStartFrame(), sv::sv_frame_t(0));
        QCOMPARE(m_window->fake()->getPlayStartFrame(), -1L);
        // Nothing to compensate for, so the take is where it was recorded
        auto ranges = m_window->takes()->getCoverage().getRanges();
        QCOMPARE(int(ranges.size()), 1);
        QCOMPARE(ranges[0].start, sv::sv_frame_t(0));
    }

    // Record starts the take at the playback position: what is sung lands
    // there on the reference's timeline, and the take's audio file is
    // silence up to it
    // The cursor, which the view follows, runs from where the take is being
    // recorded and not from frame 0
    void take_cursor_runs_from_position() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        const sv::sv_frame_t P = sv::sv_frame_t(2.0 * rate);
        m_window->seekTo(P);
        startTake();
        if (QTest::currentTestFailed()) return;
        QTest::qWait(500);
        sv::sv_frame_t during = m_window->playbackFrame();
        stopTake();
        if (QTest::currentTestFailed()) return;

        QVERIFY2(during > P && during < P + sv::sv_frame_t(2.0 * rate),
                 qPrintable(QString("half a second into a take recorded from "
                                    "frame %1 the cursor was at frame %2")
                            .arg(P).arg(during)));
        QCOMPARE(m_window->playbackFrame(), P);
    }

    // The cursor goes back to the take's position while the reference
    // still plays: moved so, a playing source is sent there too
    // (ViewManager::setPlaybackFrame()), and it played the reference from
    // the take's position for as long as the splice took, the longer the
    // longer the take, and left the cursor somewhere past the position
    void stop_with_space_plays_nothing_more() {
        verifyStopWhileTheReferencePlays(true);
    }

    void stop_with_record_plays_nothing_more() {
        verifyStopWhileTheReferencePlays(false);
    }

    // Record pressed during playback stops it first: with Play Reference
    // off nothing is heard during the take, and the take starts where
    // playback stopped
    void record_during_playback_stops_it() {
        sv::sv_frame_t reached = -1;
        size_t pressed = 0;
        recordDuringPlayback(false, reached, pressed);
        if (QTest::currentTestFailed()) return;

        QVERIFY2(!m_window->playSource()->isPlaying(),
                 "the reference plays on under the take");
        QTest::qWait(1000);
        QVERIFY2(!m_window->playSource()->isPlaying(),
                 "the reference plays during a take without Play Reference");

        // The play source reads ahead, and what it had handed the device
        // before the press may still come out just after it
        auto output = m_window->fake()->getCapturedOutput();
        const size_t settled = pressed + size_t(0.1 * rate);
        QVERIFY(output.size() > settled + size_t(0.5 * rate));
        float peak = 0.f;
        for (size_t i = settled; i < output.size(); ++i) {
            peak = std::max(peak, std::fabs(output[i]));
        }
        QVERIFY2(peak < 1e-4f,
                 qPrintable(QString("the output reached %1 during the take: "
                                    "the reference played on").arg(peak)));

        stopTake();
        if (QTest::currentTestFailed()) return;
        verifyTakeFromWherePlaybackStopped(reached);
    }

    // With Play Reference on, the take plays the reference itself, from
    // where playback stopped, as it does from a standstill: so it measures
    // the start gap it is placed with
    void record_during_playback_plays_the_reference_for_the_take() {
        sv::sv_frame_t reached = -1;
        size_t pressed = 0;
        recordDuringPlayback(true, reached, pressed);
        if (QTest::currentTestFailed()) return;

        QTRY_VERIFY_WITH_TIMEOUT(m_window->playSource()->isPlaying(), 2000);
        QTest::qWait(1000);
        stopTake();
        if (QTest::currentTestFailed()) return;

        TakeLatency latency = m_window->takeLatency();
        QVERIFY2(latency.recordingRate > 0 && latency.startGapMeasured,
                 "the take did not start the reference itself: its start "
                 "gap was not measured");
        verifyTakeFromWherePlaybackStopped(reached);
    }

    void take_at_playback_position() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        const sv::sv_frame_t P = sv::sv_frame_t(2.0 * rate);
        m_window->seekTo(P);
        take(1000);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_window->takePosition(), P);
        QCOMPARE(m_window->recordOverQuestions(), 0);

        auto wave = takeAudio();
        QVERIFY(wave);
        QCOMPARE(wave->getStartFrame(), sv::sv_frame_t(0));
        QVERIFY2(wave->getFrameCount() > P + sv::sv_frame_t(0.7 * rate) &&
                 wave->getFrameCount() < P + sv::sv_frame_t(1.6 * rate),
                 qPrintable(QString("the take's audio is %1 frames long; a "
                                    "second recorded at frame %2 should make "
                                    "it about %3")
                            .arg(wave->getFrameCount()).arg(P)
                            .arg(P + sv::sv_frame_t(rate))));

        auto ranges = m_window->takes()->getCoverage().getRanges();
        QCOMPARE(int(ranges.size()), 1);
        QCOMPARE(ranges[0].start, P);
        QCOMPARE(ranges[0].end, wave->getFrameCount());

        // The file holds the singing where it was sung and nothing before
        const sv::sv_frame_t margin = sv::sv_frame_t(0.1 * rate);
        QVERIFY2(takeAudioRms(0, P - margin) < 0.001,
                 "the take's audio is not silent before the position it was "
                 "recorded at");
        QVERIFY(takeAudioRms(P + margin, ranges[0].end - margin) > 0.05);

        // and so does its pitch track
        auto events = pitchEvents(m_window->analyser2());
        QVERIFY(!events.empty());
        QVERIFY2(std::llabs(events.front().getFrame() - P) < margin,
                 qPrintable(QString("the take's pitch track starts at frame "
                                    "%1; it was recorded from frame %2")
                            .arg(events.front().getFrame()).arg(P)));
        QVERIFY(std::fabs(TestSignals::centsBetween
                          (medianHz(events), highHz)) < 10.0);

        // and the reference is where it was
        QVERIFY(std::fabs(TestSignals::centsBetween
                          (medianHz(pitchEvents(m_window->analyser())),
                           lowHz)) < 10.0);
    }

    // The latency is taken off the front of the recording as it is
    // spliced in, rather than carried by the model's start frame. The
    // device reports a round trip of K frames and delivers a singer who
    // is exactly that late, singing a low note and then a high one; the
    // step between them must land 0.75 s after the take's position.
    void take_latency_removed_by_splice() {
        const int K = 3 * 4096;
        FakeAudioIO::Config config;
        config.playbackLatency = 2 * 4096;
        config.recordLatency = 4096;
        config.input = melody(0.75);
        config.inputDelay = K;
        config.inputFollowsPlayback = true;
        makeWindow(config);
        m_window->setPlayReferenceWhileRecording(true);
        openReference(writeWav(tone(lowHz, 5.0)));
        if (QTest::currentTestFailed()) return;

        const sv::sv_frame_t P = sv::sv_frame_t(1.5 * rate);
        m_window->seekTo(P);
        take(2200);
        if (QTest::currentTestFailed()) return;

        QVERIFY2(m_window->fake()->getPlayStartFrame() >= 0,
                 "the reference was never played");
        QVERIFY(m_window->recordingLatencyFrames() >= K);

        auto wave = takeAudio();
        QVERIFY(wave);
        QVERIFY2(wave->getStartFrame() == sv::sv_frame_t(0),
                 "the take's audio is shifted for the latency instead of "
                 "being spliced with it taken off");

        auto ranges = m_window->takes()->getCoverage().getRanges();
        QCOMPARE(int(ranges.size()), 1);
        QCOMPARE(ranges[0].start, P);

        auto events = pitchEvents(m_window->analyser2());
        sv::sv_frame_t step = stepFrame(events);
        sv::sv_frame_t want = P + sv::sv_frame_t(0.75 * rate);
        QVERIFY2(step > 0, "the take never reached the second note");
        sv::sv_frame_t error = step - want;
        QVERIFY2(std::llabs(error) <= 4 * hop,
                 qPrintable(QString("the sung step is at frame %1, %2 frames "
                                    "(%3 ms) from where it was sung (%4); the "
                                    "round trip is %5 frames and the "
                                    "application compensated %6")
                            .arg(step).arg(error)
                            .arg(1000.0 * double(error) / rate, 0, 'f', 1)
                            .arg(want).arg(K)
                            .arg(m_window->recordingLatencyFrames())));

        QVERIFY(!events.empty());
        QVERIFY2(events.front().getFrame() >= P - 4 * hop,
                 qPrintable(QString("the take's pitch track starts at frame "
                                    "%1, before the position %2 it was "
                                    "recorded from")
                            .arg(events.front().getFrame()).arg(P)));
    }

    // Recording into the middle of a take replaces what is there from
    // that point on and leaves the rest. The singer sings a low note and
    // then a high one; recording the melody again from inside the high
    // note leaves the high note only where the second recording did not
    // reach.
    void take_over_existing_replaces_it() {
        FakeAudioIO::Config config;
        config.input = melody(0.75);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        take(1600);
        if (QTest::currentTestFailed()) return;
        sv::sv_frame_t step = stepFrame(pitchEvents(m_window->analyser2()));
        QVERIFY2(step > 0 && std::llabs(step - sv::sv_frame_t(0.75 * rate)) <
                 sv::sv_frame_t(0.1 * rate),
                 qPrintable(QString("the first recording's step to the high "
                                    "note is at frame %1, not about %2")
                            .arg(step).arg(sv::sv_frame_t(0.75 * rate))));
        QString before = m_window->takes()->getAudioPath();
        sv::sv_frame_t firstEnd =
            m_window->takes()->getCoverage().getEndFrame();

        const sv::sv_frame_t P = sv::sv_frame_t(1.1 * rate);
        m_window->seekTo(P);
        m_window->clearRecordOverQuestions();
        take(700);
        if (QTest::currentTestFailed()) return;

        // The playhead was inside the singing, so the user was asked
        QCOMPARE(m_window->recordOverQuestions(), 1);

        // One range still, and it reaches further than the first take did
        auto ranges = m_window->takes()->getCoverage().getRanges();
        QCOMPARE(int(ranges.size()), 1);
        QCOMPARE(ranges[0].start, sv::sv_frame_t(0));
        QVERIFY(ranges[0].end >= P + sv::sv_frame_t(0.6 * rate));
        QVERIFY(ranges[0].end > firstEnd);

        // A new file, with the one before kept for undo
        QVERIFY(m_window->takes()->getAudioPath() != before);
        QCOMPARE(m_window->takes()->getSupersededPaths(),
                 QStringList { before });
        QVERIFY2(QFileInfo::exists(before),
                 "the audio file the take had before was not kept");

        auto events = pitchEvents(m_window->analyser2());
        double mid = std::sqrt(lowHz * highHz);

        auto opening = eventsBetween(events, sv::sv_frame_t(0.1 * rate),
                                     sv::sv_frame_t(0.6 * rate));
        QVERIFY(!opening.empty());
        QVERIFY2(medianHz(opening) < mid,
                 "the low note the first recording opened with is gone");

        auto kept = eventsBetween(events, sv::sv_frame_t(0.85 * rate),
                                  sv::sv_frame_t(1.05 * rate));
        QVERIFY(!kept.empty());
        QVERIFY2(medianHz(kept) > mid,
                 "the high note is gone from before the second recording, "
                 "which should not have touched it");

        auto replaced = eventsBetween(events, P + sv::sv_frame_t(0.1 * rate),
                                      P + sv::sv_frame_t(0.6 * rate));
        QVERIFY(!replaced.empty());
        QVERIFY2(medianHz(replaced) < mid,
                 "the high note is still there where the second recording "
                 "sang a low one over it");
    }

    // A recording in a gap leaves the gap a gap: the file grows to hold
    // it, with silence in between
    void take_in_a_gap_grows_the_file() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 5.0)));
        if (QTest::currentTestFailed()) return;

        take(800);
        if (QTest::currentTestFailed()) return;
        sv::sv_frame_t firstEnd =
            m_window->takes()->getCoverage().getEndFrame();
        QVERIFY(firstEnd > sv::sv_frame_t(0.6 * rate));

        const sv::sv_frame_t P = sv::sv_frame_t(2.5 * rate);
        m_window->seekTo(P);
        m_window->clearRecordOverQuestions();
        take(800);
        if (QTest::currentTestFailed()) return;

        // Recording in a gap takes nothing away, so nothing is asked
        QCOMPARE(m_window->recordOverQuestions(), 0);

        auto ranges = m_window->takes()->getCoverage().getRanges();
        QCOMPARE(int(ranges.size()), 2);
        QCOMPARE(ranges[0], Coverage::Range(0, firstEnd));
        QCOMPARE(ranges[1].start, P);

        auto wave = takeAudio();
        QVERIFY(wave);
        QCOMPARE(wave->getFrameCount(), ranges[1].end);

        const sv::sv_frame_t margin = sv::sv_frame_t(0.1 * rate);
        QVERIFY(takeAudioRms(margin, firstEnd - margin) > 0.05);
        QVERIFY2(takeAudioRms(firstEnd + margin, P - margin) < 0.001,
                 "the gap between the two recordings is not silent");
        QVERIFY(takeAudioRms(P + margin, ranges[1].end - margin) > 0.05);

        auto events = pitchEvents(m_window->analyser2());
        QVERIFY(!eventsBetween(events, 0, firstEnd).empty());
        QVERIFY(!eventsBetween(events, P, ranges[1].end).empty());
        QVERIFY2(eventsBetween(events, firstEnd + margin, P - margin).empty(),
                 "the pitch track has something in the gap between the two "
                 "recordings");
    }

    // A device at 48 kHz, as phones are, against a reference that is a
    // 44.1 kHz model: the recording is made at the device's rate and the
    // take is on the reference's timeline. Two recordings, the second in
    // the gap after the first, must each land where and be as long as
    // they were sung. The same at 44.1 kHz, where nothing is converted
    void takes_placed_from_a_device_at_44100() {
        verifyTakesPlacedFromDeviceAt(44100);
    }

    void takes_placed_from_a_device_at_48000() {
        verifyTakesPlacedFromDeviceAt(otherDeviceRate);
    }

    // The singer of take_latency_removed_by_splice, exactly on time, on a
    // device at 48 kHz: the round trip and the start gap are counted in
    // the device's frames, the reference in its own, and the step the
    // singer sings has to land where the reference steps all the same,
    // in the live dots and in the pitch track
    void latency_with_a_device_at_48000() {
        const int K = 3 * 4096;
        FakeAudioIO::Config config;
        config.sampleRate = otherDeviceRate;
        config.playbackLatency = 2 * 4096;
        config.recordLatency = 4096;
        config.input = twoTonesAt(lowHz, 0.75, highHz, 0.75,
                                  otherDeviceRate);
        config.inputDelay = K;
        config.inputFollowsPlayback = true;
        // The play source hands the device the reference in blocks counted
        // at the reference's rate, and a block of the device's is 8% more
        // of them at 48 kHz: big enough a block for that to show in the
        // start gap
        config.blockSize = 2048;
        makeWindow(config);
        // The take's pitch steps against the reference's, both from
        // pYIN's own analysis (Analyser::setPlainAnalysis())
        m_window->analyser()->setPlainAnalysis(true);
        m_window->setPlayReferenceWhileRecording(true);

        // The reference steps 0.75 s after the take's position, as the
        // singer does 0.75 s after hearing it there
        const sv::sv_frame_t P = sv::sv_frame_t(1.5 * rate);
        openReference(writeWav(twoNotes(1.5 + 0.75, 0.75)));
        if (QTest::currentTestFailed()) return;

        m_window->seekTo(P);
        startTake();
        if (QTest::currentTestFailed()) return;
        QTest::qWait(2200);
        auto model = sv::ModelById::getAs<sv::SparseTimeValueModel>
            (m_window->realtimeModelId());
        QVERIFY(model);
        // The dots are on the reference's timeline, and at its rate
        QCOMPARE(model->getSampleRate(), sv::sv_samplerate_t(rate));
        auto dots = model->getAllEvents();
        stopTake();
        if (QTest::currentTestFailed()) return;

        QVERIFY2(m_window->fake()->getPlayStartFrame() >= 0,
                 "the reference was never played");

        // The compensation is in the device's frames: the round trip it
        // reports, and the start gap it knows the real length of. Not to
        // within a few frames, as at 44.1 kHz: bqaudioio's ResamplerWrapper,
        // which brings the reference to the device's rate, holds it back by
        // some tens of frames of its own that nothing reports (about 25 by
        // the first audible sample, half a millisecond)
        sv::sv_frame_t gap = m_window->fake()->getFramesBeforePlayStart();
        sv::sv_frame_t assumedGap = m_window->recordingLatencyFrames() - K;
        QVERIFY2(std::llabs(assumedGap - gap) <= 64,
                 qPrintable(QString("the application took the start gap to "
                                    "be %1 frames; it was %2")
                            .arg(assumedGap).arg(gap)));

        sv::sv_frame_t refStep = stepFrame(pitchEvents(m_window->analyser()));
        sv::sv_frame_t dotStep = stepFrame(dots);
        sv::sv_frame_t sungStep =
            stepFrame(pitchEvents(m_window->analyser2()));
        QVERIFY(refStep > P);
        QVERIFY2(dotStep > 0, "the live dots never reached the second note");
        QVERIFY2(sungStep > 0, "the take never reached the second note");

        // The dots are coarser than pYIN: allow them a YIN window
        QVERIFY2(std::llabs(dotStep - refStep) <= 2048,
                 qPrintable(QString("live step at %1, reference step at %2: "
                                    "%3 frames apart")
                            .arg(dotStep).arg(refStep)
                            .arg(dotStep - refStep)));
        QVERIFY2(std::llabs(sungStep - refStep) <= 2 * hop,
                 qPrintable(QString("sung step at %1, reference step at %2: "
                                    "%3 frames (%4 ms) apart")
                            .arg(sungStep).arg(refStep)
                            .arg(sungStep - refStep)
                            .arg(1000.0 * double(sungStep - refStep) / rate,
                                 0, 'f', 1)));

        auto ranges = m_window->takes()->getCoverage().getRanges();
        QCOMPARE(int(ranges.size()), 1);
        QCOMPARE(ranges[0].start, P);
        auto events = pitchEvents(m_window->analyser2());
        QVERIFY(!events.empty());
        QVERIFY(events.front().getFrame() >= P - 4 * hop);
    }

    // Record into Selection with a pre-roll, on a device at 48 kHz: the
    // lead-in and the selection are on the reference's timeline and the
    // frames the device delivers are at its own rate. The take has to
    // wait for the whole of the selection before it stops itself, and
    // keep exactly the selection
    void preroll_and_punch_out_with_a_device_at_48000() {
        const double leadIn = 0.5;
        FakeAudioIO::Config config;
        config.sampleRate = otherDeviceRate;
        // High during the lead-in, low for a little longer than the
        // selection, then high again: only the low note belongs in the take
        config.input = twoTonesAt(highHz, leadIn, lowHz, 0.85,
                                  otherDeviceRate);
        auto after = toneAt(highHz, 0.8, otherDeviceRate);
        config.input.insert(config.input.end(), after.begin(), after.end());
        makeWindow(config);
        m_window->setPlayReferenceWhileRecording(false);
        m_window->setRecordIntoSelection(true);
        setPreRollSeconds(leadIn);
        m_window->setPreRoll(true);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        const sv::sv_frame_t P = sv::sv_frame_t(1.0 * rate);
        const sv::sv_frame_t E = sv::sv_frame_t(1.8 * rate);
        m_window->selectRange(P, E);
        m_window->seekTo(P);
        startTake();
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_window->takePosition(), P);
        QCOMPARE(m_window->takeEnd(), E);
        QCOMPARE(m_window->takePreRoll(), sv::sv_frame_t(leadIn * rate));
        QString path;
        {
            auto recording = sv::ModelById::getAs<sv::WritableWaveFileModel>
                (m_window->currentRecordingModelId());
            QVERIFY(recording);
            path = recording->getLocation();
        }

        // Once the lead-in is over, the cursor has run through it from
        // its start at the reference's pace, not at the device's faster
        // one. The record target's duration is the GUI thread's, as the
        // cursor's is, so the two are read at the same point
        QTRY_VERIFY_WITH_TIMEOUT(m_window->recordTarget()->getRecordDuration()
                                 > sv::sv_frame_t(leadIn * otherDeviceRate),
                                 5000);
        QVERIFY(m_window->recordTarget()->isRecording());
        sv::sv_frame_t during = m_window->playbackFrame();
        sv::sv_frame_t recordedSoFar =
            m_window->recordTarget()->getRecordDuration();
        sv::sv_frame_t cursorWant = P - m_window->takePreRoll() +
            sv::sv_frame_t(std::llround(double(recordedSoFar) * rate /
                                        otherDeviceRate));
        QVERIFY2(std::llabs(during - cursorWant) <= 1,
                 qPrintable(QString("%1 frames at %2 Hz into a take whose "
                                    "lead-in starts at frame %3, the cursor "
                                    "is at %4, not %5")
                            .arg(recordedSoFar).arg(otherDeviceRate)
                            .arg(P - m_window->takePreRoll())
                            .arg(during).arg(cursorWant)));
        QVERIFY(during >= P);

        QTRY_VERIFY_WITH_TIMEOUT(!m_window->recordTarget()->isRecording(), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser2()), 30000);

        // It stopped once the lead-in, the selection and most of the
        // margin had been recorded, counted at the device's rate
        sv::WavFileReader reader { sv::FileSource(path) };
        QVERIFY(reader.isOK());
        sv::sv_frame_t needed = sv::sv_frame_t
            ((leadIn + double(E - P) / rate +
              0.8 * TakeTiming::autoStopMarginSeconds()) * otherDeviceRate);
        QVERIFY2(reader.getFrameCount() >= needed,
                 qPrintable(QString("the take stopped itself after %1 frames "
                                    "at %2 Hz; the lead-in, the selection "
                                    "and the margin are %3")
                            .arg(reader.getFrameCount()).arg(otherDeviceRate)
                            .arg(needed)));

        auto ranges = m_window->takes()->getCoverage().getRanges();
        QCOMPARE(int(ranges.size()), 1);
        QCOMPARE(ranges[0], Coverage::Range(P, E));

        auto wave = takeAudio();
        QVERIFY(wave);
        QTRY_VERIFY(wave->isReady());
        QCOMPARE(wave->getFrameCount(), E);
        sv::sv_frame_t first = -1, last = -1;
        soundInTake(0, E + sv::sv_frame_t(0.1 * rate), first, last);
        const sv::sv_frame_t close = sv::sv_frame_t(0.01 * rate);
        QVERIFY2(std::llabs(first - P) <= close &&
                 std::llabs(last - E) <= close,
                 qPrintable(QString("the take's audio is loud over [%1,%2]; "
                                    "the selection is [%3,%4)")
                            .arg(first).arg(last).arg(P).arg(E)));

        // What it kept is the note sung inside the selection, not the one
        // of the lead-in or the one after its end
        auto events = pitchEvents(m_window->analyser2());
        QVERIFY(!events.empty());
        QVERIFY2(std::fabs(TestSignals::centsBetween
                           (medianHz(events), lowHz)) < 10.0,
                 qPrintable(QString("the take's median pitch is %1 Hz; the "
                                    "selection was sung at %2, the lead-in "
                                    "and what came after at %3")
                            .arg(medianHz(events)).arg(lowHz).arg(highHz)));
    }

    // Stop no longer analyses the whole of the take's audio: the new
    // audio goes under the pitch and notes layers that are there and only
    // the range the recording went into is analysed and merged into them.
    // So a second take elsewhere leaves the first recording's events
    // exactly as they were, in the very same layers and models.
    void take_analyses_only_the_new_range() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 4.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 5.0)));
        if (QTest::currentTestFailed()) return;

        take(900);
        if (QTest::currentTestFailed()) return;

        Analyser *a2 = m_window->analyser2();
        QVERIFY(a2);
        sv::Layer *pitch = a2->getLayer(Analyser::PitchTrack);
        sv::Layer *notes = a2->getLayer(Analyser::Notes);
        QVERIFY(pitch && notes);
        sv::ModelId pitchModel = pitch->getModel();
        sv::ModelId notesModel = notes->getModel();
        sv::ModelId audio = a2->getMainModelId();
        auto before = pitchEvents(pitch);
        auto notesBefore = noteEvents(notes);
        QVERIFY(before.size() > 50);
        QVERIFY(!notesBefore.empty());

        // Two seconds on: further than the half second of context the
        // analysis of the second recording takes for itself
        const sv::sv_frame_t P = sv::sv_frame_t(2.5 * rate);
        m_window->seekTo(P);
        startTake();
        if (QTest::currentTestFailed()) return;
        QTest::qWait(700);

        // Stop splices the recording in and asks for the analysis of the
        // range it went into.  The range is read here, while that run is
        // held: it is remembered only until the merge
        m_window->holdRangedMerges(true);
        m_window->doRecord();
        QVERIFY(!m_window->recordTarget()->isRecording());
        QVERIFY(m_window->analysingRange());
        QCOMPARE(m_window->analysedRangeStart(), P);
        m_window->holdRangedMerges(false);
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser2()), 30000);

        // The analysis of the take was not thrown away and run again: the
        // layers, and the models under them, are the same objects
        Analyser *after = m_window->analyser2();
        QVERIFY(after);
        QCOMPARE(after->getLayer(Analyser::PitchTrack), pitch);
        QCOMPARE(after->getLayer(Analyser::Notes), notes);
        QCOMPARE(pitch->getModel(), pitchModel);
        QCOMPARE(notes->getModel(), notesModel);
        QVERIFY2(after->getMainModelId() != audio,
                 "the take's audio is not the file the splice wrote");
        QVERIFY2(!sv::ModelById::get(audio),
                 "the audio the take had before was not released");

        // and every event before the second recording is the very same
        // event, frame and value: nothing there was analysed again
        auto keptPitch = eventsBetween(pitchEvents(pitch), 0, P);
        auto wasPitch = eventsBetween(before, 0, P);
        QCOMPARE(keptPitch.size(), wasPitch.size());
        for (size_t i = 0; i < wasPitch.size(); ++i) {
            QCOMPARE(keptPitch[i].getFrame(), wasPitch[i].getFrame());
            QCOMPARE(keptPitch[i].getValue(), wasPitch[i].getValue());
        }

        auto keptNotes = eventsBetween(noteEvents(notes), 0, P);
        auto wasNotes = eventsBetween(notesBefore, 0, P);
        QCOMPARE(keptNotes.size(), wasNotes.size());
        for (size_t i = 0; i < wasNotes.size(); ++i) {
            QCOMPARE(keptNotes[i].getFrame(), wasNotes[i].getFrame());
            QCOMPARE(keptNotes[i].getDuration(), wasNotes[i].getDuration());
            QCOMPARE(keptNotes[i].getValue(), wasNotes[i].getValue());
        }

        // The second recording was analysed, and in the right place
        QVERIFY(!eventsBetween(pitchEvents(pitch), P,
                               P + sv::sv_frame_t(0.6 * rate)).empty());
        verifyPlaySourceClean();
    }

    // Two punch-ins that meet at J inside a note held through both. The
    // first's note ends at J, where its recording stopped; the analysis
    // of the second starts half a second before J, inside the note, so
    // the note it finds begins before the window the merge replaces. It
    // is the same note going on, and the take has one note through J.
    // Undoing the second punch-in gives the first's note back exactly
    void join_inside_a_held_note_keeps_one_note() {
        FakeAudioIO::Config config;
        config.input = tone(lowHz, 3.0);
        makeWindow(config);
        m_window->setPlayReferenceWhileRecording(false);
        m_window->setRecordIntoSelection(true);
        openReference(writeWav(tone(highHz, 3.5)));
        if (QTest::currentTestFailed()) return;

        const sv::sv_frame_t P = sv::sv_frame_t(0.5 * rate);
        const sv::sv_frame_t J = sv::sv_frame_t(1.5 * rate);
        const sv::sv_frame_t E = sv::sv_frame_t(2.5 * rate);

        // Record into Selection, so that each punch-in stops exactly at
        // the end of its selection and the two meet at J
        auto punchIn = [this](sv::sv_frame_t from, sv::sv_frame_t to) {
            m_window->clearSelections();
            m_window->selectRange(from, to);
            m_window->seekTo(from);
            startTake();
            if (QTest::currentTestFailed()) return;
            QTRY_VERIFY_WITH_TIMEOUT
                (!m_window->recordTarget()->isRecording(), 5000);
            QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser2()), 30000);
        };
        auto describe = [](const sv::EventVector &notes) {
            QStringList out;
            for (const auto &e : notes) {
                out << QString("%1 to %2 s at %3 Hz")
                    .arg(double(e.getFrame()) / rate, 0, 'f', 3)
                    .arg(double(e.getFrame() + e.getDuration()) / rate,
                         0, 'f', 3)
                    .arg(double(e.getValue()), 0, 'f', 1);
            }
            return "[" + out.join(", ") + "]";
        };

        punchIn(P, J);
        if (QTest::currentTestFailed()) return;
        TakeSnapshot first = snapshotTake();
        QCOMPARE(int(first.coverage.size()), 1);
        QCOMPARE(first.coverage[0], Coverage::Range(P, J));

        // The first punch-in's note runs to the join
        QVERIFY2(first.notes.size() == 1, qPrintable(describe(first.notes)));
        const sv::Event held = first.notes[0];
        QVERIFY2(std::llabs(held.getFrame() - P) <= 4 * hop &&
                 std::llabs(held.getFrame() + held.getDuration() - J)
                 <= 4 * hop, qPrintable(describe(first.notes)));

        punchIn(J, E);
        if (QTest::currentTestFailed()) return;
        TakeSnapshot second = snapshotTake();
        QCOMPARE(int(second.coverage.size()), 1);
        QCOMPARE(second.coverage[0], Coverage::Range(P, E));

        // One note, the first's carried on through J to the end of the
        // second punch-in: its onset, pitch and label as they were
        QVERIFY2(second.notes.size() == 1 &&
                 second.notes[0].getFrame() == held.getFrame() &&
                 second.notes[0].getValue() == held.getValue() &&
                 second.notes[0].getLabel() == held.getLabel() &&
                 std::llabs(second.notes[0].getFrame() +
                            second.notes[0].getDuration() - E) <= 4 * hop,
                 qPrintable(QString("the notes after the second punch-in "
                                    "are %1; the first's was %2, the join "
                                    "is at %3 s")
                            .arg(describe(second.notes))
                            .arg(describe(first.notes))
                            .arg(double(J) / rate, 0, 'f', 3)));

        // Undo gives the first punch-in's note back, exactly as it was,
        // and redo the one note again
        QCOMPARE(undoOnce(), QString("Record Singing"));
        verifyTakeMatches(first);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(redoOnce(), QString("Record Singing"));
        verifyTakeMatches(second);
    }

    // Recording again while the analysis of the range just recorded is
    // still running. That analysis is lost -- the swap releases the models
    // it was to be merged into -- so the analysis that follows has to
    // cover both ranges, or the first recording would have no pitch track
    // at all (the first recording of a take starts from empty models).
    void take_analysis_covers_the_range_it_lost() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 4.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 5.0)));
        if (QTest::currentTestFailed()) return;

        // The merges are held until both takes have stopped: pYIN may
        // analyse the first range before its Stop returns, and then there
        // is nothing left to lose
        m_window->holdRangedMerges(true);

        startTake();
        if (QTest::currentTestFailed()) return;
        QTest::qWait(900);

        // Stop splices the recording in and starts the analysis of the
        // range it went into there and then
        m_window->doRecord();
        QVERIFY(!m_window->recordTarget()->isRecording());
        QVERIFY2(m_window->analysingRange(),
                 "the race was not set up: no range was being analysed when "
                 "the second take started");
        QCOMPARE(m_window->analysedRangeStart(), sv::sv_frame_t(0));
        sv::sv_frame_t firstEnd = m_window->analysedRangeEnd();
        QVERIFY(firstEnd > sv::sv_frame_t(0.7 * rate));

        // A second take in a gap, recorded without letting the event
        // loop run, as it was before the merges could be held. (The
        // device records from a thread of its own, and the record
        // target's ring buffer holds ten seconds.)
        const sv::sv_frame_t P = sv::sv_frame_t(3.0 * rate);
        m_window->seekTo(P);
        startTake();
        if (QTest::currentTestFailed()) return;
        QThread::msleep(250);
        QVERIFY2(m_window->analysingRange(),
                 "the first range's analysis finished before the second take "
                 "stopped");
        m_window->doRecord();
        QVERIFY(!m_window->recordTarget()->isRecording());

        // The analysis now running covers both recordings
        QVERIFY(m_window->analysingRange());
        QCOMPARE(m_window->analysedRangeStart(), sv::sv_frame_t(0));
        QVERIFY(m_window->analysedRangeEnd() > P);

        m_window->holdRangedMerges(false);
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser2()), 30000);
        auto events = pitchEvents(m_window->analyser2());
        QVERIFY2(!eventsBetween(events, 0, firstEnd).empty(),
                 "the first recording was left without a pitch track when "
                 "the second one interrupted its analysis");
        QVERIFY(!eventsBetween(events, P,
                               P + sv::sv_frame_t(0.2 * rate)).empty());
        verifyPlaySourceClean();
    }

    // The models the analysis of a recorded range is to be merged into,
    // torn down while it is still running: by another singing track, and
    // by the session going. A regression guard for the area this fork has
    // crashed in before -- a crash is the failure.
    void range_analysis_torn_down_while_running() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 3.0)));
        if (QTest::currentTestFailed()) return;

        // Held, so that each merge is still to come when its models go,
        // however quickly pYIN analyses the range. Never let go: it is
        // torn down each time
        m_window->holdRangedMerges(true);

        startTake();
        if (QTest::currentTestFailed()) return;
        QTest::qWait(900);
        m_window->doRecord();
        QVERIFY2(m_window->analysingRange(),
                 "the race was not set up: nothing was being analysed after "
                 "Stop");

        // Another singing track over it
        m_window->loadSingingTrack(writeWav(tone(lowHz, 1.0)));
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser2()), 30000);
        QVERIFY(!m_window->analysingRange());
        verifyPlaySourceClean();
        if (QTest::currentTestFailed()) return;

        // and the same again, with the session closed under it
        m_window->seekTo(0);
        startTake();
        if (QTest::currentTestFailed()) return;
        QTest::qWait(700);
        m_window->doRecord();
        QVERIFY(m_window->analysingRange());

        m_window->doCloseSession();
        QVERIFY(!m_window->analyser2());
        QVERIFY(!m_window->takes()->haveTake());
        QCOMPARE(m_window->paneStack()->getPaneCount(), 0);
        QCOMPARE(m_window->paneStack()->getHiddenPaneCount(), 0);
        QTest::qWait(300);  // anything still queued arrives here

        // and the window still works
        openReference(writeWav(tone(highHz, 1.0)));
    }

    // The question asked before recording over singing that is there, and
    // what the answer does. The dialog itself is not shown here:
    // TestMainWindow answers it (the real one has "Don't ask again").
    void record_over_existing_question() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        take(700);
        if (QTest::currentTestFailed()) return;
        // There was nothing to record over
        QCOMPARE(m_window->recordOverQuestions(), 0);
        sv::sv_frame_t end = m_window->takes()->getCoverage().getEndFrame();

        // In a gap after it: nothing asked
        m_window->seekTo(end + sv::sv_frame_t(1.0 * rate));
        take(400);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_window->recordOverQuestions(), 0);

        // Inside it, answered no: no recording, and nothing changed
        QString audio = m_window->takes()->getAudioPath();
        m_window->setRecordOverAnswer(false);
        m_window->seekTo(sv::sv_frame_t(0.2 * rate));
        m_window->doRecord();
        QCOMPARE(m_window->recordOverQuestions(), 1);
        QVERIFY2(!m_window->recordTarget()->isRecording(),
                 "the recording started although the question was answered "
                 "with no");
        QVERIFY(!m_window->recordingAsSingingTrack());
        QVERIFY(!m_window->realtimeLayer());
        QCOMPARE(m_window->takes()->getAudioPath(), audio);

        // Answered yes: it records
        m_window->setRecordOverAnswer(true);
        take(400);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_window->recordOverQuestions(), 2);
        QVERIFY(m_window->takes()->getAudioPath() != audio);

        // "Don't ask again", and it is not asked
        SingingTakes::setOverwriteConfirmationWanted(false);
        m_window->seekTo(sv::sv_frame_t(0.2 * rate));
        take(400);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_window->recordOverQuestions(), 2);
    }

    // Pre-roll: the reference is played from before the take's position
    // and the singer comes in with it, but nothing sung during that
    // lead-in goes into the take. The singer here sings a low note
    // through the lead-in and a high one after it: the take is to hold
    // the high note only, and to be the lead-in shorter than what the
    // device recorded.
    void preroll_lead_is_not_recorded() {
        const double leadIn = 0.5;
        FakeAudioIO::Config config;
        config.input = twoNotes(0.6, 1.0);
        makeWindow(config);
        // Nothing to hear, so the round trip is zero and the lead-in is
        // the whole of what the splice skips (spec 5.1)
        m_window->setPlayReferenceWhileRecording(false);
        setPreRollSeconds(leadIn);
        m_window->setPreRoll(true);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        const sv::sv_frame_t P = sv::sv_frame_t(2.0 * rate);
        const sv::sv_frame_t R = sv::sv_frame_t(leadIn * rate);
        m_window->seekTo(P);
        take(1300);
        if (QTest::currentTestFailed()) return;

        QCOMPARE(m_window->takePosition(), P);
        QCOMPARE(m_window->takePreRoll(), R);
        QCOMPARE(m_window->recordOverQuestions(), 0);

        // The take starts where it was told to, whatever came before
        auto ranges = m_window->takes()->getCoverage().getRanges();
        QCOMPARE(int(ranges.size()), 1);
        QCOMPARE(ranges[0].start, P);

        // and holds the lead-in less than the 1.3 s that was recorded
        sv::sv_frame_t length = ranges[0].length();
        QVERIFY2(length > sv::sv_frame_t(0.45 * rate) &&
                 length < sv::sv_frame_t(0.95 * rate),
                 qPrintable(QString("1.3 s was recorded with a lead-in of "
                                    "%1 frames, and %2 frames of it went "
                                    "into the take")
                            .arg(R).arg(length)));

        const sv::sv_frame_t margin = sv::sv_frame_t(0.1 * rate);
        QVERIFY2(takeAudioRms(0, P - margin) < 0.001,
                 "the take's audio is not silent before the position it was "
                 "recorded at");

        // The note sung during the lead-in is not in the take: what is at
        // its position is the note that came after the lead-in
        auto events = pitchEvents(m_window->analyser2());
        QVERIFY(!events.empty());
        auto sung = eventsBetween(events, P + margin, ranges[0].end - margin);
        QVERIFY(!sung.empty());
        QVERIFY2(std::fabs(TestSignals::centsBetween
                           (medianHz(sung), highHz)) < 10.0,
                 qPrintable(QString("the take's median pitch at its position "
                                    "is %1 Hz; the lead-in was sung at %2 and "
                                    "the take itself at %3")
                            .arg(medianHz(sung)).arg(lowHz).arg(highHz)));
    }

    // What the lead-in looks and sounds like while it runs: the reference
    // is played from S, the cursor runs with it from there, the status bar
    // counts down, and no dot is drawn until the take's position
    void preroll_counts_down_before_the_position() {
        const double leadIn = 1.2;
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        m_window->setPlayReferenceWhileRecording(true);
        setPreRollSeconds(leadIn);
        m_window->setPreRoll(true);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        const sv::sv_frame_t P = sv::sv_frame_t(2.0 * rate);
        const sv::sv_frame_t R = sv::sv_frame_t(leadIn * rate);
        m_window->seekTo(P);
        startTake();
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_window->takePreRoll(), R);
        QTest::qWait(400);

        QVERIFY2(m_window->fake()->getPlayStartFrame() >= 0,
                 "the reference was never played");

        sv::sv_frame_t during = m_window->playbackFrame();
        QVERIFY2(during >= P - R && during < P,
                 qPrintable(QString("0.4 s into a take at frame %1 with a "
                                    "lead-in of %2 frames, the cursor is at "
                                    "frame %3; it should be running through "
                                    "the lead-in")
                            .arg(P).arg(R).arg(during)));

        QVERIFY2(m_window->statusText().startsWith("Recording in "),
                 qPrintable(QString("the status bar says \"%1\" during the "
                                    "lead-in, rather than counting down")
                            .arg(m_window->statusText())));

        auto model = sv::ModelById::getAs<sv::SparseTimeValueModel>
            (m_window->realtimeModelId());
        QVERIFY(model);
        QVERIFY2(model->getEventCount() == 0,
                 qPrintable(QString("%1 live dots were drawn during the "
                                    "lead-in, before the take's position")
                            .arg(model->getEventCount())));

        // Past the lead-in the dots come, none of them before the take's
        // position, and there is nothing left to count down
        QTest::qWait(1400);
        QVERIFY(model->getEventCount() > 10);
        for (const auto &e : model->getAllEvents()) {
            QVERIFY2(e.getFrame() >= P,
                     qPrintable(QString("a live dot at frame %1, before the "
                                        "take's position %2")
                                .arg(e.getFrame()).arg(P)));
        }
        QVERIFY(!m_window->statusText().startsWith("Recording in "));

        stopTake();
        if (QTest::currentTestFailed()) return;
        auto ranges = m_window->takes()->getCoverage().getRanges();
        QCOMPARE(int(ranges.size()), 1);
        QCOMPARE(ranges[0].start, P);
    }

    // Record into Selection: the selection says where the take starts and
    // where it ends, the take stops by itself there, and nothing sung
    // afterwards is used. Then a second one over the first, which is not
    // asked about, into the selection the playhead is in, and with a
    // pre-roll as well.
    void punch_out_stops_at_the_end_of_the_selection() {
        FakeAudioIO::Config config;
        // Low note for a little longer than the selection, then high: the
        // high note is what must not reach the take
        config.input = twoNotes(0.85, 0.8);
        makeWindow(config);
        m_window->setPlayReferenceWhileRecording(false);
        m_window->setRecordIntoSelection(true);
        openReference(writeWav(tone(highHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        const sv::sv_frame_t P = sv::sv_frame_t(1.0 * rate);
        const sv::sv_frame_t E = sv::sv_frame_t(1.8 * rate);
        m_window->selectRange(P, E);
        m_window->seekTo(sv::sv_frame_t(0.3 * rate)); // outside the selection
        startTake();
        if (QTest::currentTestFailed()) return;

        // The selection is recorded into whatever the playhead says
        QCOMPARE(m_window->takePosition(), P);
        QCOMPARE(m_window->takeEnd(), E);
        QVERIFY(m_window->takeTimerRunning());

        // Nobody presses Stop: the take ends itself once the singing for
        // the end of the selection has arrived
        QTRY_VERIFY_WITH_TIMEOUT(!m_window->recordTarget()->isRecording(), 5000);
        QVERIFY2(!m_window->takeTimerRunning(),
                 "the timer that watches the take is still running after it");
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser2()), 30000);

        // What it kept is exactly the selection, margin and all discarded
        auto ranges = m_window->takes()->getCoverage().getRanges();
        QCOMPARE(int(ranges.size()), 1);
        QCOMPARE(ranges[0], Coverage::Range(P, E));

        auto wave = takeAudio();
        QVERIFY(wave);
        QCOMPARE(wave->getFrameCount(), E);

        // and what it kept is the note sung inside the selection, not the
        // one that came after its end
        auto events = pitchEvents(m_window->analyser2());
        QVERIFY(!events.empty());
        QVERIFY2(std::fabs(TestSignals::centsBetween
                           (medianHz(events), lowHz)) < 10.0,
                 qPrintable(QString("the take's median pitch is %1 Hz; the "
                                    "selection was sung at %2 and what came "
                                    "after its end at %3")
                            .arg(medianHz(events)).arg(lowHz).arg(highHz)));

        // A second punch, over the singing that is now there: the
        // selection is the consent, so nothing is asked (spec 5.1). It is
        // the selection the playhead is in that is recorded into, and the
        // lead-in of the pre-roll is not taken out of it.
        const sv::sv_frame_t P2 = sv::sv_frame_t(1.2 * rate);
        const sv::sv_frame_t E2 = sv::sv_frame_t(1.9 * rate);
        setPreRollSeconds(0.5);
        m_window->setPreRoll(true);
        m_window->clearSelections();
        m_window->selectRange(sv::sv_frame_t(0.2 * rate),
                              sv::sv_frame_t(0.5 * rate));
        m_window->selectRange(P2, E2);
        m_window->seekTo(sv::sv_frame_t(1.5 * rate)); // in the second one
        m_window->clearRecordOverQuestions();
        startTake();
        if (QTest::currentTestFailed()) return;

        QCOMPARE(m_window->recordOverQuestions(), 0);
        QCOMPARE(m_window->takePosition(), P2);
        QCOMPARE(m_window->takeEnd(), E2);
        QCOMPARE(m_window->takePreRoll(), sv::sv_frame_t(0.5 * rate));

        QTRY_VERIFY_WITH_TIMEOUT(!m_window->recordTarget()->isRecording(), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser2()), 30000);

        // The two ranges join, and the second one reached its end: had the
        // lead-in been counted as part of what was recorded, the take
        // would have stopped short of it
        ranges = m_window->takes()->getCoverage().getRanges();
        QCOMPARE(int(ranges.size()), 1);
        QCOMPARE(ranges[0], Coverage::Range(P, E2));
    }

    // Stop can still be pressed before the end of the selection; the take
    // is then as short as what was sung, and nothing is left watching it
    void punch_early_stop_is_shorter() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        m_window->setPlayReferenceWhileRecording(false);
        m_window->setRecordIntoSelection(true);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        const sv::sv_frame_t P = sv::sv_frame_t(1.0 * rate);
        const sv::sv_frame_t E = sv::sv_frame_t(3.0 * rate);
        m_window->selectRange(P, E);
        m_window->seekTo(P + sv::sv_frame_t(0.5 * rate)); // inside it
        startTake();
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_window->takePosition(), P);
        QCOMPARE(m_window->takeEnd(), E);

        QTest::qWait(700);
        QVERIFY2(m_window->recordTarget()->isRecording(),
                 "the take stopped by itself well before the end of the "
                 "selection");
        stopTake();
        if (QTest::currentTestFailed()) return;
        QVERIFY(!m_window->takeTimerRunning());

        auto ranges = m_window->takes()->getCoverage().getRanges();
        QCOMPARE(int(ranges.size()), 1);
        QCOMPARE(ranges[0].start, P);
        QVERIFY2(ranges[0].end > P + sv::sv_frame_t(0.4 * rate) &&
                 ranges[0].end < E,
                 qPrintable(QString("0.7 s was recorded into the selection "
                                    "[%1,%2) before Stop, and the take covers "
                                    "[%3,%4)")
                            .arg(P).arg(E)
                            .arg(ranges[0].start).arg(ranges[0].end)));

        auto wave = takeAudio();
        QVERIFY(wave);
        QCOMPARE(wave->getFrameCount(), ranges[0].end);
    }

    // The take and the live pitch model are both in the play source
    // while the reference plays (review finding 3), and neither is to be
    // heard. This test holds that in place for the whole path, from the
    // input to the device output. It does not by itself show that the
    // take is muted: the play source fills its buffers seconds ahead of
    // the playback position, the take has no audio that far ahead yet,
    // and so a take this short is silent even unmuted. For the mute see
    // take_muted_while_recording and take_silent_in_output_after_reseek.
    //
    // Pure tones here, so that the reference has nothing at the
    // frequency of the input. 26400 samples is a whole number of
    // periods of both.
    void no_self_monitoring() {
        FakeAudioIO::Config config;
        config.input = TestSignals::sine(highHz, rate, int(3 * rate), 0.5);
        makeWindow(config);
        m_window->setPlayReferenceWhileRecording(true);
        openReference(writeWav(TestSignals::sine(lowHz, rate,
                                                 int(3 * rate), 0.5)));
        if (QTest::currentTestFailed()) return;

        take(1500);
        if (QTest::currentTestFailed()) return;

        auto output = m_window->fake()->getCapturedOutput();
        long start = m_window->fake()->getPlayStartFrame();
        QVERIFY2(start >= 0, "the reference was never played");
        size_t from = size_t(start) + size_t(0.5 * rate);
        double reference = amplitudeAt(output, from, 26400, lowHz);
        double input = amplitudeAt(output, from, 26400, highHz);
        QVERIFY2(reference > 0.1,
                 qPrintable(QString("reference amplitude in the output is %1")
                            .arg(reference)));
        QVERIFY2(input < 0.005,
                 qPrintable(QString("the output has the input's frequency "
                                    "in it, at amplitude %1").arg(input)));
    }

    // Review finding 3. The test above finds the take silent in the
    // output, but that much is true even unmuted, because the play
    // source reads ahead of what has been recorded. Nothing of the take
    // is to be audible while it is being recorded, whatever the buffers
    // do: neither the recording, nor the live pitch model, nor the
    // singing that is already there. This test checks the play
    // parameters, and the next one the output.
    void take_muted_while_recording() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 4.0);
        makeWindow(config);
        m_window->setPlayReferenceWhileRecording(true);
        openReference(writeWav(tone(lowHz, 2.0)));
        if (QTest::currentTestFailed()) return;

        auto takeParams = [this]() {
            return m_window->analyser2()->getLayer(Analyser::Audio)
                ->getPlayParameters();
        };

        // The first recording: there is no singing track yet, only the
        // recording itself and the dots
        startTake();
        if (QTest::currentTestFailed()) return;
        QVERIFY2(m_window->recordingLayer(),
                 "the recording has no layer to hold it in the document");
        auto recordingParams =
            m_window->recordingLayer()->getPlayParameters();
        QVERIFY(recordingParams);
        QVERIFY2(!recordingParams->isPlayAudible(),
                 "the recording is audible while it is being made");
        QTRY_VERIFY_WITH_TIMEOUT(m_window->realtimeLayer(), 2000);
        auto liveParams = m_window->realtimeLayer()->getPlayParameters();
        QVERIFY(liveParams);
        QVERIFY2(!liveParams->isPlayAudible(),
                 "the live pitch model is audible during the take");

        // The button goes on saying what the user asked for
        QVERIFY(m_window->playSingingAudioAction()->isChecked());

        QTest::qWait(800);
        stopTake();
        if (QTest::currentTestFailed()) return;
        QVERIFY2(!m_window->recordingLayer(),
                 "the recording was still held after it had been spliced in");
        QVERIFY2(takeParams()->isPlayAudible(),
                 "the take was left muted after recording");
        QVERIFY(m_window->playSingingAudioAction()->isChecked());

        // Recording into the take that is now there: its pitch and notes
        // are kept (put out of sight, see the next test), and its audio
        // is kept out of the mix
        auto events = pitchEvents(m_window->analyser2());
        QVERIFY(!events.empty());

        startTake();
        if (QTest::currentTestFailed()) return;
        QVERIFY2(m_window->analyser2(),
                 "the singing track was torn down for the take");
        QVERIFY2(pitchEvents(m_window->analyser2()).size() == events.size(),
                 "the singing pitch track lost its events during the take");
        QVERIFY2(!takeParams()->isPlayAudible(),
                 "the singing that is there is audible while it is being "
                 "recorded into");

        // Switched off during a take, it stays muted afterwards
        m_window->playSingingAudioAction()->trigger();
        QVERIFY(!m_window->playSingingAudioAction()->isChecked());
        QVERIFY(!takeParams()->isPlayAudible());
        QTest::qWait(800);
        stopTake();
        if (QTest::currentTestFailed()) return;
        QVERIFY(!takeParams()->isPlayAudible());
        QVERIFY(!m_window->playSingingAudioAction()->isChecked());

        // The reference was not touched by any of this
        QVERIFY(m_window->analyser()->isAudible(Analyser::Audio));
    }

    // Play Audio switched off is off after a relaunch, and on again once
    // switched on. The spectrogram plays through the reference's play
    // parameters, and the audible setting it used to keep of its own,
    // read after the audio's, is not what the audio comes back as
    void play_audio_off_survives_a_relaunch() {
        QSettings().setValue(QString("%1/audible-%2")
                             .arg(PlaybackSettings::kReferenceGroup)
                             .arg(int(Analyser::Spectrogram)), true);
        makeWindow(FakeAudioIO::Config());
        const QString reference = writeWav(tone(lowHz, 1.0));
        openReference(reference);
        if (QTest::currentTestFailed()) return;
        QVERIFY(m_window->analyser()->isAudible(Analyser::Audio));

        m_window->playAudioAction()->trigger();
        QVERIFY(!m_window->analyser()->isAudible(Analyser::Audio));

        relaunch(FakeAudioIO::Config());
        if (QTest::currentTestFailed()) return;
        openReference(reference);
        if (QTest::currentTestFailed()) return;
        QVERIFY2(!m_window->analyser()->isAudible(Analyser::Audio),
                 "Play Audio came back on after a relaunch");
        QVERIFY(!m_window->playAudioAction()->isChecked());

        m_window->playAudioAction()->trigger();
        QVERIFY(m_window->analyser()->isAudible(Analyser::Audio));
        relaunch(FakeAudioIO::Config());
        if (QTest::currentTestFailed()) return;
        openReference(reference);
        if (QTest::currentTestFailed()) return;
        QVERIFY2(m_window->analyser()->isAudible(Analyser::Audio),
                 "Play Audio came back off after a relaunch");
        QVERIFY(m_window->playAudioAction()->isChecked());
    }

    // The singing track's toggles are kept apart from the reference's.
    // The reference's Play Audio switched off does not mute the audio of
    // the next take; Show Singing Pitch Track, Show Singing Notes and
    // Play Singing Audio write the singing track's settings and none of
    // the reference's, and the first take after a relaunch has them
    void singing_toggles_kept_apart_from_the_reference() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        const QString reference = writeWav(tone(lowHz, 1.0));
        openReference(reference);
        if (QTest::currentTestFailed()) return;

        m_window->playAudioAction()->trigger();
        QVERIFY(!m_window->analyser()->isAudible(Analyser::Audio));
        startTake();
        if (QTest::currentTestFailed()) return;
        waitForSomethingRecorded();
        stopTake();
        if (QTest::currentTestFailed()) return;
        Analyser *a2 = m_window->analyser2();
        QVERIFY2(a2->isAudible(Analyser::Audio),
                 "the reference's Play Audio off muted the take");
        QVERIFY(m_window->playSingingAudioAction()->isChecked());
        QVERIFY(a2->isVisible(Analyser::PitchTrack));
        QVERIFY(a2->isVisible(Analyser::Notes));

        const auto before = allSettings();
        m_window->showSingingPitchAction()->trigger();
        m_window->showSingingNotesAction()->trigger();
        m_window->playSingingAudioAction()->trigger();
        QVERIFY(!a2->isVisible(Analyser::PitchTrack));
        QVERIFY(!a2->isVisible(Analyser::Notes));
        QVERIFY(!a2->isAudible(Analyser::Audio));
        QStringList changed = settingsChanged(before, allSettings());
        changed.sort();
        QCOMPARE(changed, QStringList()
                 << "SingingAnalyser/audible-0 added: false"
                 << "SingingAnalyser/visible-1 added: false"
                 << "SingingAnalyser/visible-2 added: false");
        Analyser *a = m_window->analyser();
        QVERIFY(a->isVisible(Analyser::PitchTrack));
        QVERIFY(a->isVisible(Analyser::Notes));
        QVERIFY(!a->isAudible(Analyser::Audio));

        relaunch(config);
        if (QTest::currentTestFailed()) return;
        openReference(reference);
        if (QTest::currentTestFailed()) return;
        a = m_window->analyser();
        QVERIFY(a->isVisible(Analyser::PitchTrack));
        QVERIFY(a->isVisible(Analyser::Notes));
        QVERIFY(!a->isAudible(Analyser::Audio));
        startTake();
        if (QTest::currentTestFailed()) return;
        waitForSomethingRecorded();
        stopTake();
        if (QTest::currentTestFailed()) return;
        a2 = m_window->analyser2();
        QVERIFY(!a2->isVisible(Analyser::PitchTrack));
        QVERIFY(!a2->isVisible(Analyser::Notes));
        QVERIFY(!a2->isAudible(Analyser::Audio));
        QVERIFY(!m_window->showSingingPitchAction()->isChecked());
        QVERIFY(!m_window->showSingingNotesAction()->isChecked());
        QVERIFY(!m_window->playSingingAudioAction()->isChecked());
    }

    // Play Singing Audio pressed while a take is being recorded, when the
    // singing that is there is muted whatever the button says, is the
    // user's setting at once, and does not unmute the take. Switched
    // off, it holds for the next take, the first after a relaunch too
    void play_singing_audio_off_during_a_take_remembered() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        const QString reference = writeWav(tone(lowHz, 1.0));
        openReference(reference);
        if (QTest::currentTestFailed()) return;
        startTake();
        if (QTest::currentTestFailed()) return;
        waitForSomethingRecorded();
        stopTake();
        if (QTest::currentTestFailed()) return;

        auto takeParams = [this]() {
            return m_window->analyser2()->getLayer(Analyser::Audio)
                ->getPlayParameters();
        };
        auto setting = []() {
            QSettings settings;
            return PlaybackSettings::audible
                (settings, PlaybackSettings::kSingingGroup, Analyser::Audio,
                 true);
        };
        QAction *play = m_window->playSingingAudioAction();
        QVERIFY(takeParams()->isPlayAudible());

        startTake();
        if (QTest::currentTestFailed()) return;
        QVERIFY(!takeParams()->isPlayAudible());
        play->trigger();
        QVERIFY(!play->isChecked());
        QVERIFY2(!setting(), "Play Singing Audio off was not kept at once");
        play->trigger();
        QVERIFY(play->isChecked());
        QVERIFY(setting());
        QVERIFY2(!takeParams()->isPlayAudible(),
                 "Play Singing Audio on unmuted the take being recorded");
        play->trigger();
        QVERIFY(!play->isChecked());
        QVERIFY(!setting());
        waitForSomethingRecorded();
        stopTake();
        if (QTest::currentTestFailed()) return;
        QVERIFY(!takeParams()->isPlayAudible());
        QVERIFY(!play->isChecked());

        // Before there is a singing track, the button says what the one
        // to come will be given, as the dev checks' punch-ins expect it to
        relaunch(config);
        if (QTest::currentTestFailed()) return;
        openReference(reference);
        if (QTest::currentTestFailed()) return;
        QVERIFY(!m_window->analyser2());
        QVERIFY(!m_window->playSingingAudioAction()->isChecked());
        startTake();
        if (QTest::currentTestFailed()) return;
        waitForSomethingRecorded();
        stopTake();
        if (QTest::currentTestFailed()) return;
        QVERIFY2(!takeParams()->isPlayAudible(),
                 "Play Singing Audio came back on after a relaunch");
        QVERIFY(!m_window->playSingingAudioAction()->isChecked());
        QVERIFY(m_window->analyser()->isAudible(Analyser::Audio));
    }

    // Play Pitch Track and Play Notes switched off are off after a
    // relaunch and its first file. The pitch and notes are made at a
    // level between two notches of their level controls; shown it, a
    // control used to move to a notch and say so, and the window took
    // that for the user's own level and switched the track on again
    void play_pitch_and_notes_off_survive_a_relaunch() {
        makeWindow(FakeAudioIO::Config());
        const QString reference = writeWav(tone(lowHz, 1.0));
        openReference(reference);
        if (QTest::currentTestFailed()) return;
        Analyser *a = m_window->analyser();
        QVERIFY(a->isAudible(Analyser::PitchTrack));
        QVERIFY(a->isAudible(Analyser::Notes));

        m_window->playPitchAction()->trigger();
        m_window->playNotesAction()->trigger();
        QVERIFY(!a->isAudible(Analyser::PitchTrack));
        QVERIFY(!a->isAudible(Analyser::Notes));

        relaunch(FakeAudioIO::Config());
        if (QTest::currentTestFailed()) return;
        openReference(reference);
        if (QTest::currentTestFailed()) return;
        a = m_window->analyser();
        QVERIFY2(!a->isAudible(Analyser::PitchTrack),
                 "Play Pitch Track was on again after the first file of a "
                 "relaunch");
        QVERIFY2(!a->isAudible(Analyser::Notes),
                 "Play Notes was on again after the first file of a "
                 "relaunch");
        QVERIFY(!m_window->playPitchAction()->isChecked());
        QVERIFY(!m_window->playNotesAction()->isChecked());
        QSettings settings;
        for (Analyser::Component c : { Analyser::PitchTrack,
                                       Analyser::Notes }) {
            QVERIFY(!PlaybackSettings::audible
                    (settings, PlaybackSettings::kReferenceGroup, c, true));
            // The level they were made at, and not the notch it is shown at
            QCOMPARE(a->getGain(c), 0.5f);
        }
    }

    // The levels and pans of the reference's audio, pitch and notes, as
    // the user sets them with the toolbar's controls, are kept at once,
    // and are what the first file after a relaunch plays at and its
    // controls show
    void levels_and_pans_survive_a_relaunch() {
        makeWindow(FakeAudioIO::Config());
        const QString reference = writeWav(tone(lowHz, 1.0));
        openReference(reference);
        if (QTest::currentTestFailed()) return;

        auto control = [this](Analyser::Component c) {
            return c == Analyser::Audio ? m_window->audioLevelControl() :
                c == Analyser::PitchTrack ? m_window->pitchLevelControl() :
                m_window->notesLevelControl();
        };
        struct Track {
            Analyser::Component component;
            int levelSteps;
            int panSteps;
            float level;
            float pan;
        };
        // Made at 1 on the left (audio), and 0.5 on the right (pitch and
        // notes): each moved off both
        Track tracks[] = {
            { Analyser::Audio, -3, 1, 0.f, 0.f },
            { Analyser::PitchTrack, 2, -2, 0.f, 0.f },
            { Analyser::Notes, -1, -4, 0.f, 0.f },
        };
        const auto before = allSettings();
        Analyser *a = m_window->analyser();
        for (Track &t : tracks) {
            sv::LevelPanToolButton *c = control(t.component);
            QVERIFY(c);
            const float madeAt = a->getGain(t.component);
            turnWheel(c, t.levelSteps, false);
            turnWheel(c, t.panSteps, true);
            t.level = c->getLevel();
            t.pan = c->getPan();
            QVERIFY(t.level != madeAt);
            QCOMPARE(a->getGain(t.component), t.level);
            QCOMPARE(a->getPan(t.component), t.pan);
        }
        QVERIFY(tracks[0].pan != -1.f && tracks[1].pan != 1.f &&
                tracks[2].pan != 1.f);

        // A level moved switches the track on, as it always did
        QStringList keys;
        for (const QString &change : settingsChanged(before, allSettings())) {
            keys << change.section(' ', 0, 0);
        }
        keys.sort();
        QCOMPARE(keys, QStringList()
                 << "Analyser/audible-0" << "Analyser/audible-1"
                 << "Analyser/audible-2" << "Analyser/gain-0"
                 << "Analyser/gain-1" << "Analyser/gain-2"
                 << "Analyser/pan-0" << "Analyser/pan-1" << "Analyser/pan-2");

        relaunch(FakeAudioIO::Config());
        if (QTest::currentTestFailed()) return;
        openReference(reference);
        if (QTest::currentTestFailed()) return;
        a = m_window->analyser();
        for (const Track &t : tracks) {
            QCOMPARE(a->getGain(t.component), t.level);
            QCOMPARE(a->getPan(t.component), t.pan);
            QVERIFY(a->isAudible(t.component));
            QCOMPARE(control(t.component)->getLevel(), t.level);
            QCOMPARE(control(t.component)->getPan(), t.pan);
        }
    }

    // A session keeps its tracks' levels and pans, but the settings are
    // the user's mixer, and win when they hold one: a session saved at
    // other levels opens at the settings'. Without them, its tracks keep
    // the session's (its waveform is taken over, not made again with the
    // level every new one is given)
    void session_opens_with_the_levels_of_the_settings() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        const Analyser::Component components[] = {
            Analyser::Audio, Analyser::PitchTrack, Analyser::Notes
        };
        // Straight on the play parameters, and so in the session only
        const float sessionGain[] = { 0.75f, 0.25f, 0.125f };
        const float sessionPan[] = { 0.5f, -0.5f, 0.f };
        Analyser *a = m_window->analyser();
        for (int i = 0; i < 3; ++i) {
            auto params = a->getLayer(components[i])->getPlayParameters();
            QVERIFY(params);
            params->setPlayGain(sessionGain[i]);
            params->setPlayPan(sessionPan[i]);
        }
        const QString session = m_dir.filePath
            (QString("session-%1.ton").arg(++m_fileCounter));
        QVERIFY(m_window->saveSessionFile(session));

        reopenSession(session);
        if (QTest::currentTestFailed()) return;
        a = m_window->analyser();
        for (int i = 0; i < 3; ++i) {
            QCOMPARE(a->getGain(components[i]), sessionGain[i]);
            QCOMPARE(a->getPan(components[i]), sessionPan[i]);
        }

        const float userGain[] = { 0.5f, 1.f, 0.375f };
        const float userPan[] = { 1.f, 0.f, -1.f };
        {
            QSettings settings;
            for (int i = 0; i < 3; ++i) {
                PlaybackSettings::setGain(settings,
                                          PlaybackSettings::kReferenceGroup,
                                          components[i], userGain[i]);
                PlaybackSettings::setPan(settings,
                                         PlaybackSettings::kReferenceGroup,
                                         components[i], userPan[i]);
            }
        }
        const auto before = allSettings();
        reopenSession(session);
        if (QTest::currentTestFailed()) return;
        for (int i = 0; i < 3; ++i) {
            QCOMPARE(a->getGain(components[i]), userGain[i]);
            QCOMPARE(a->getPan(components[i]), userPan[i]);
        }
        QCOMPARE(settingsChangedByOpening(before), QStringList());
    }

    // Opening a file writes no setting (but the folder the next Open is
    // to start in, and Open Recent): the settings are what the user
    // chose, and a load is no choice. Nor does Analyse Now, nor what the
    // command line leaves out, which the analyser keeps off through
    // Analyse Now as well: a window without the spectrogram (as every
    // test window is) keeps it hidden though the user showed it in a
    // launch that has one, and a window without the sonification keeps
    // the pitch and notes silent though the user plays them
    void opening_a_file_writes_no_settings() {
        {
            QSettings settings;
            PlaybackSettings::setVisible(settings,
                                         PlaybackSettings::kReferenceGroup,
                                         Analyser::Spectrogram, true);
        }
        makeWindow(FakeAudioIO::Config());
        const QString reference = writeWav(tone(lowHz, 1.0));
        auto before = allSettings();
        openReference(reference);
        if (QTest::currentTestFailed()) return;
        Analyser *a = m_window->analyser();
        QVERIFY2(!a->isVisible(Analyser::Spectrogram),
                 "the spectrogram is shown in a window without one");
        QVERIFY(a->isAudible(Analyser::PitchTrack));
        QVERIFY(a->isAudible(Analyser::Notes));
        QCOMPARE(settingsChangedByOpening(before), QStringList());

        m_window->doAnalyseNow();
        QTRY_VERIFY_WITH_TIMEOUT(analysed(a), 30000);
        QVERIFY2(!a->isVisible(Analyser::Spectrogram),
                 "Analyse Now showed the spectrogram in a window without one");
        QCOMPARE(settingsChangedByOpening(before), QStringList());

        relaunch(FakeAudioIO::Config(), false);
        if (QTest::currentTestFailed()) return;
        QVERIFY(!m_window->playPitchAction());
        QVERIFY(!m_window->pitchLevelControl());
        before = allSettings();
        openReference(reference);
        if (QTest::currentTestFailed()) return;
        a = m_window->analyser();
        QVERIFY2(!a->isAudible(Analyser::PitchTrack),
                 "the pitch track plays in a window without sonification");
        QVERIFY2(!a->isAudible(Analyser::Notes),
                 "the notes play in a window without sonification");
        QCOMPARE(settingsChangedByOpening(before), QStringList());

        m_window->doAnalyseNow();
        QTRY_VERIFY_WITH_TIMEOUT(analysed(a), 30000);
        QVERIFY2(!a->isAudible(Analyser::PitchTrack),
                 "Analyse Now made the pitch track play in a window "
                 "without sonification");
        QVERIFY2(!a->isAudible(Analyser::Notes),
                 "Analyse Now made the notes play in a window without "
                 "sonification");
        QCOMPARE(settingsChangedByOpening(before), QStringList());
    }

    // The master volume the user drags the fader to is kept at once, and
    // is what every device the window opens after it plays at: one
    // opened again from the menus, and a relaunch's, opened at its first
    // file. A device opens at full volume, whatever the fader shows
    void master_volume_survives_a_relaunch() {
        makeWindow(FakeAudioIO::Config());
        QVERIFY(m_window->fader());
        QCOMPARE(m_window->fader()->getValue(), 1.f);
        const QString reference = writeWav(tone(lowHz, 1.0));
        openReference(reference);
        if (QTest::currentTestFailed()) return;
        QVERIFY(m_window->fake());
        QCOMPARE(m_window->fake()->getOutputGain(), 1.f);

        auto before = allSettings();
        dragFader(m_window->fader(), -30);
        const float volume = m_window->fader()->getValue();
        QVERIFY(volume > 0.f && volume < 1.f);
        QCOMPARE(m_window->fake()->getOutputGain(), volume);
        QStringList keys;
        for (const QString &change : settingsChanged(before, allSettings())) {
            keys << change.section(' ', 0, 0);
        }
        QCOMPARE(keys, QStringList() << "MainWindow/mastervolume");
        {
            QSettings settings;
            QCOMPARE(float(PlaybackSettings::masterVolume(settings)), volume);
        }

        // Opened again as the device menus open it, to list what is
        // connected now, and as a device, driver or latency chosen does
        const int opened = m_window->audioIOOpened();
        m_window->doRescanAudioDevices();
        QCOMPARE(m_window->audioIOOpened(), opened + 1);
        QVERIFY(m_window->fake());
        QCOMPARE(m_window->fake()->getOutputGain(), volume);
        m_window->recreateAudioIO();
        QCOMPARE(m_window->audioIOOpened(), opened + 2);
        QVERIFY(m_window->fake());
        QCOMPARE(m_window->fake()->getOutputGain(), volume);

        relaunch(FakeAudioIO::Config());
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_window->fader()->getValue(), volume);
        QVERIFY(!m_window->fake());
        before = allSettings();
        openReference(reference);
        if (QTest::currentTestFailed()) return;
        QVERIFY(m_window->fake());
        QCOMPARE(m_window->fake()->getOutputGain(), volume);
        QCOMPARE(settingsChangedByOpening(before), QStringList());
    }

    // Mix Background Music, its level and its pan, as the user sets them,
    // are kept at once, and are what the next track loaded plays at, in
    // this launch or the next; before one is loaded the toggle and the
    // level control show what it will be. The level taken to nothing
    // switches the mix off and keeps the level it had, which the mix
    // switched on again brings back
    void background_music_settings_survive_a_relaunch() {
        makeWindow(FakeAudioIO::Config());
        QAction *mix = m_window->playBackgroundMusicAction();
        QVERIFY(mix && mix->isChecked() && !mix->isEnabled());
        const QString reference = writeWav(tone(lowHz, 1.0));
        const QString music = writeWav(tone(highHz, 1.0));
        openReference(reference);
        if (QTest::currentTestFailed()) return;
        m_window->doLoadBackgroundMusic(music);
        QVERIFY(m_window->backgroundMusicLayer());
        auto params = m_window->backgroundMusicLayer()->getPlayParameters();
        QVERIFY(params);
        QVERIFY(params->isPlayAudible());
        QCOMPARE(params->getPlayGain(), 1.f);
        QCOMPARE(params->getPlayPan(), 0.f);
        QVERIFY(mix->isChecked() && mix->isEnabled());

        auto before = allSettings();
        sv::LevelPanToolButton *control =
            m_window->backgroundMusicLevelPan();
        QVERIFY(control);
        turnWheel(control, -2, false);
        turnWheel(control, 3, true);
        const float level = control->getLevel();
        const float pan = control->getPan();
        QVERIFY(level > 0.f && level < 1.f);
        QVERIFY(pan > 0.f);
        QCOMPARE(params->getPlayGain(), level);
        QCOMPARE(params->getPlayPan(), pan);
        QVERIFY(params->isPlayAudible());

        // Taken to nothing, as the control's own mute sends it (its notches
        // stop short of nothing)
        emit control->levelChanged(0.f);
        QVERIFY(!params->isPlayAudible());
        QVERIFY(!mix->isChecked());

        QStringList keys;
        for (const QString &change : settingsChanged(before, allSettings())) {
            keys << change.section(' ', 0, 0);
        }
        keys.sort();
        QCOMPARE(keys, QStringList()
                 << "MainWindow/backgroundmusicgain"
                 << "MainWindow/backgroundmusicmix"
                 << "MainWindow/backgroundmusicpan");
        {
            QSettings settings;
            QVERIFY(!PlaybackSettings::backgroundMusicMix(settings));
            QCOMPARE(float(PlaybackSettings::backgroundMusicGain(settings)),
                     level);
            QCOMPARE(float(PlaybackSettings::backgroundMusicPan(settings)),
                     pan);
        }

        relaunch(FakeAudioIO::Config());
        if (QTest::currentTestFailed()) return;
        mix = m_window->playBackgroundMusicAction();
        QVERIFY2(!mix->isChecked(), "Mix Background Music was on in a new "
                 "window, with no track loaded");
        before = allSettings();
        openReference(reference);
        if (QTest::currentTestFailed()) return;
        QVERIFY2(!mix->isChecked(), "Mix Background Music was on after the "
                 "first file, with no track loaded");
        control = m_window->backgroundMusicLevelPan();
        QCOMPARE(control->getLevel(), level);
        QCOMPARE(control->getPan(), pan);
        m_window->doLoadBackgroundMusic(music);
        QVERIFY(m_window->backgroundMusicLayer());
        params = m_window->backgroundMusicLayer()->getPlayParameters();
        QVERIFY(params);
        QVERIFY2(!params->isPlayAudible(), "the background music loaded "
                 "after a relaunch was mixed in");
        QCOMPARE(params->getPlayGain(), level);
        QCOMPARE(params->getPlayPan(), pan);
        QVERIFY(!mix->isChecked() && mix->isEnabled());
        QCOMPARE(control->getLevel(), level);
        QCOMPARE(control->getPan(), pan);
        QCOMPARE(settingsChangedByOpening(before), QStringList());

        mix->trigger();
        QVERIFY(params->isPlayAudible());
        QCOMPARE(params->getPlayGain(), level);
        QSettings settings;
        QVERIFY(PlaybackSettings::backgroundMusicMix(settings));
    }

    // After a relaunch the Devices menu's line shows the figure the
    // check kept for the devices, as the takes use it, and Forget drops
    // that one. The device records at 48 kHz, as most desktop devices do,
    // and the figure is kept at that rate, which nothing says before the
    // first take: the session's is 44.1 kHz. Nor is the device open
    // before the first file, and until the first take a desktop's is open
    // for playback only (svapp's AUDIO_PLAYBACK_NOW_RECORD_LATER), its
    // input reporting a latency of 0. The test window's fake is duplex
    // from the start: "no device" is the new window before any file is
    // opened, and "input not open" the fake reporting a record latency
    // of 0 against a figure measured while the input reported 4096 frames
    void measured_latency_shown_after_a_relaunch() {
        const int reportedOut = 2 * 4096;
        storeRoundTrip(14400, reportedOut, 4096, otherDeviceRate);
        FakeAudioIO::Config config;
        config.sampleRate = otherDeviceRate;
        config.playbackLatency = reportedOut;
        config.recordLatency = 0;
        makeWindow(config);

        QVERIFY(!m_window->fake());
        QString line = latencyLine();
        QVERIFY2(line.startsWith("Latency: measured 300 ms, "),
                 qPrintable(line + ", before any file is opened"));
        QVERIFY(m_window->forgetLatencyAction()->isEnabled());

        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;
        QVERIFY(m_window->fake());
        QCOMPARE(m_window->recordTarget()->getSystemRecordLatency(), 0);
        QVERIFY(m_window->latencyInUse().reportedOutput > 0.0);
        line = latencyLine();
        QVERIFY2(line.startsWith("Latency: measured 300 ms, "),
                 qPrintable(line + ", with a file open"));
        QVERIFY(m_window->forgetLatencyAction()->isEnabled());

        // The figure the line showed is the one forgotten, and the line
        // says so: the driver's figure, 8192 frames at 48 kHz, which the
        // play source has as 7526 at 44.1
        m_window->forgetLatencyAction()->trigger();
        {
            QSettings settings;
            LatencyCalibration::Figure figure;
            QVERIFY(!LatencyCalibration::load
                    (settings,
                     LatencyCalibration::currentKey(settings, otherDeviceRate),
                     figure));
        }
        QCOMPARE(latencyLine(), QString("Latency: driver's figure, 171 ms"));
        QVERIFY(!m_window->forgetLatencyAction()->isEnabled());
    }

    // Figures kept for the devices at two rates, neither the session's:
    // before the first take which one the device will record at is not
    // known, and the line takes neither. It shows the driver's figure,
    // not known before any file is opened and the reported one after,
    // and not "out of date", with nothing to forget
    void latency_line_with_figures_at_two_rates() {
        const int reportedOut = 2 * 4096;
        storeRoundTrip(14400, reportedOut, 4096, otherDeviceRate);
        storeRoundTrip(28800, reportedOut, 4096, 96000);
        FakeAudioIO::Config config;
        config.sampleRate = otherDeviceRate;
        config.playbackLatency = reportedOut;
        config.recordLatency = 0;
        makeWindow(config);

        QCOMPARE(latencyLine(),
                 QString("Latency: driver's figure, not known yet"));
        QVERIFY(!m_window->forgetLatencyAction()->isEnabled());

        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;
        QCOMPARE(latencyLine(), QString("Latency: driver's figure, 171 ms"));
        QVERIFY(!m_window->forgetLatencyAction()->isEnabled());
    }

    // The take's stored pitch track and notes sit over the same part of
    // the pane as what is being sung now, the pitch in the same orange
    // as the live dots. While a take is being recorded they are out of
    // sight, so that the only pitch the singer sees beside the track
    // they are following is the one they are singing now; they come back
    // when the take stops.
    void singing_track_hidden_while_recording() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 4.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 2.0)));
        if (QTest::currentTestFailed()) return;

        take(800);
        if (QTest::currentTestFailed()) return;

        Analyser *a2 = m_window->analyser2();
        QVERIFY(a2);
        sv::Layer *pitch = a2->getLayer(Analyser::PitchTrack);
        sv::Layer *notes = a2->getLayer(Analyser::Notes);
        sv::Pane *pane = a2->getPane();
        QVERIFY(pitch && notes && pane);
        QVERIFY2(!pitch->isLayerDormant(pane),
                 "the take's pitch track is not shown after the take");
        QVERIFY2(!notes->isLayerDormant(pane),
                 "the take's notes are not shown after the take");
        QVERIFY(!noteEvents(notes).empty());

        m_window->setRecordOverAnswer(true);
        m_window->seekTo(0);

        startTake();
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_window->analyser2()->getLayer(Analyser::PitchTrack), pitch);
        QCOMPARE(m_window->analyser2()->getLayer(Analyser::Notes), notes);
        QVERIFY2(pitch->isLayerDormant(pane),
                 "the take's own orange pitch track is still shown while it "
                 "is being recorded over");
        QVERIFY2(notes->isLayerDormant(pane),
                 "the take's own notes are still shown while it is being "
                 "recorded over");
        // The live dots are the pitch the singer does see
        QTRY_VERIFY_WITH_TIMEOUT(m_window->realtimeLayer(), 2000);
        QVERIFY(!m_window->realtimeLayer()->isLayerDormant(pane));

        QTest::qWait(800);
        stopTake();
        if (QTest::currentTestFailed()) return;

        QVERIFY(m_window->analyser2());
        QCOMPARE(m_window->analyser2()->getLayer(Analyser::PitchTrack), pitch);
        QCOMPARE(m_window->analyser2()->getLayer(Analyser::Notes), notes);
        QVERIFY2(!pitch->isLayerDormant(pane),
                 "the take's pitch track did not come back when the take "
                 "stopped");
        QVERIFY2(!notes->isLayerDormant(pane),
                 "the take's notes did not come back when the take stopped");
    }

    // The recording is held in the pane by a hidden waveform layer
    // (setupRecordingLayer), because the document needs a layer to hold
    // the model. A hidden layer must not be the pane's work model: the
    // pane blocks off everything past that model's end frame with a pale
    // wash and a vertical line, and a recording's end frame crawls along
    // behind the playback cursor as it is written, so the pane would be
    // greyed out from there to the right for the whole take.
    void recording_does_not_grey_out_the_pane() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 4.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 2.0)));
        if (QTest::currentTestFailed()) return;

        sv::Pane *pane = m_window->paneStack()->getPane(0);
        QVERIFY(pane);
        QCOMPARE(pane->getWorkModel(), m_window->mainModelId());

        startTake();
        if (QTest::currentTestFailed()) return;
        QVERIFY(m_window->recordingLayer());
        QVERIFY(!m_window->currentRecordingModelId().isNone());
        QVERIFY2(pane->getWorkModel() != m_window->currentRecordingModelId(),
                 "the pane blocks itself off at the end of the recording");
        QCOMPARE(pane->getWorkModel(), m_window->mainModelId());

        QTest::qWait(600);
        stopTake();
        if (QTest::currentTestFailed()) return;
        QCOMPARE(pane->getWorkModel(), m_window->mainModelId());

        // And again with a take already there, whose own audio layer is
        // in the pane as well
        m_window->setRecordOverAnswer(true);
        m_window->seekTo(0);
        startTake();
        if (QTest::currentTestFailed()) return;
        QVERIFY2(pane->getWorkModel() != m_window->currentRecordingModelId(),
                 "the pane blocks itself off at the end of the recording");

        // Even with the pin taken off, the hidden layer that holds the
        // recording must not be the one the pane chooses: a layer that
        // is not shown is no part of what the pane is showing
        pane->setWorkModel({});
        QVERIFY2(pane->getWorkModel() != m_window->currentRecordingModelId(),
                 "the model of a hidden layer was chosen as the work model");
        pane->setWorkModel(m_window->mainModelId());

        QTest::qWait(600);
        stopTake();
        if (QTest::currentTestFailed()) return;
        QCOMPARE(pane->getWorkModel(), m_window->mainModelId());
    }

    // Review finding 3, at the device. The read-ahead that keeps the
    // take out of the output in no_self_monitoring is taken away here:
    // once more has been recorded than the play source buffers, playback
    // is sent back to the start, so that everything the fill thread now
    // reads is audio the take already has, and pitches the live model
    // already has. Only their being muted keeps them out.
    void take_silent_in_output_after_reseek() {
        FakeAudioIO::Config config;
        config.input = TestSignals::sine(highHz, rate, int(8 * rate), 0.5);
        makeWindow(config);
        m_window->setPlayReferenceWhileRecording(true);
        openReference(writeWav(TestSignals::sine(lowHz, rate,
                                                 int(6 * rate), 0.5)));
        if (QTest::currentTestFailed()) return;

        startTake();
        if (QTest::currentTestFailed()) return;
        QTest::qWait(3600);

        auto wave = sv::ModelById::getAs<sv::WritableWaveFileModel>
            (m_window->currentRecordingModelId());
        QVERIFY2(wave, "there is no take being recorded");
        sv::sv_frame_t recorded = wave->getFrameCount();
        QVERIFY2(recorded > sv::sv_frame_t(3.2 * rate),
                 qPrintable(QString("only %1 frames of the take exist, not "
                                    "enough to outrun the read-ahead")
                            .arg(recorded)));

        size_t reseek = m_window->fake()->getCapturedOutput().size();
        m_window->playSource()->play(0);
        QTest::qWait(1500);
        stopTake();
        if (QTest::currentTestFailed()) return;

        auto output = m_window->fake()->getCapturedOutput();
        size_t from = reseek + size_t(0.3 * rate);
        double reference = amplitudeAt(output, from, 26400, lowHz);
        double input = amplitudeAt(output, from, 26400, highHz);
        QVERIFY2(reference > 0.1,
                 qPrintable(QString("reference amplitude in the output after "
                                    "the reseek is %1").arg(reference)));
        QVERIFY2(input >= 0.0 && input < 0.005,
                 qPrintable(QString("the output has the input's frequency in "
                                    "it, at amplitude %1 (reference %2): the "
                                    "take, or a tone at the live pitch, is "
                                    "played while it is being recorded")
                            .arg(input).arg(reference)));
    }

    // Recording again before the analysis of the take just made has
    // finished. The second take's splice tears that analyser down in the
    // middle of its pYIN, which is the area this fork has crashed in
    // before; cancelAnalyses() is what keeps it safe. A regression guard,
    // not a new behaviour: run it under load, a crash is the failure.
    // The analysis is held, so that it is unmerged when the second take
    // stops however quick the machine; whether its thread is still going
    // then as well depends on the machine and its load.
    void rerecord_during_analysis() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 4.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 3.0)));
        if (QTest::currentTestFailed()) return;

        startTake();
        if (QTest::currentTestFailed()) return;
        QTest::qWait(700);

        // Stop splices the recording in and starts the analysis of the
        // result there and then
        m_window->holdRangedMerges(true);
        m_window->doRecord();
        QVERIFY(!m_window->recordTarget()->isRecording());
        QVERIFY2(sv::ModelTransformerFactory::getInstance()
                 ->haveRunningTransformers(),
                 "the race was not set up: no analysis was running when the "
                 "second take started");
        QVERIFY(m_window->analysingRange());
        QString first = m_window->takes()->getAudioPath();
        QVERIFY(!first.isEmpty());

        // In a gap, so nothing is asked
        m_window->seekTo(sv::sv_frame_t(1.5 * rate));
        startTake();
        if (QTest::currentTestFailed()) return;
        QTest::qWait(500);
        QVERIFY2(m_window->analysingRange(),
                 "the first take's analysis was over before the second one "
                 "stopped");
        m_window->doRecord();
        QVERIFY(!m_window->recordTarget()->isRecording());
        m_window->holdRangedMerges(false);
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser2()), 30000);
        QCOMPARE(m_window->recordOverQuestions(), 0);

        QVERIFY(m_window->analyser2());
        QVERIFY(!pitchEvents(m_window->analyser2()).empty());
        QVERIFY(m_window->takes()->getAudioPath() != first);
        auto ranges = m_window->takes()->getCoverage().getRanges();
        QCOMPARE(int(ranges.size()), 2);
        QCOMPARE(ranges[1].start, sv::sv_frame_t(1.5 * rate));

        QVERIFY(!m_window->recordingLayer());
        QCOMPARE(m_window->pendingExtraPaneCount(), 0);
        QCOMPARE(m_window->paneStack()->getHiddenPaneCount(), 0);
        verifyPlaySourceClean();
    }

    void rerecord_cleans_up() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;
        int panes = m_window->paneStack()->getPaneCount();

        startTake();
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY_WITH_TIMEOUT(m_window->realtimeLayer(), 2000);
        sv::ModelId firstLive = m_window->realtimeLayer()->getModel();
        QTest::qWait(800);
        stopTake();
        if (QTest::currentTestFailed()) return;
        Analyser *first = m_window->analyser2();
        sv::ModelId firstModel = first->getMainModelId();
        QVERIFY(sv::ModelById::get(firstModel));

        startTake();
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY_WITH_TIMEOUT(m_window->realtimeLayer(), 2000);
        sv::ModelId secondLive = m_window->realtimeLayer()->getModel();
        QVERIFY(secondLive != firstLive);
        QTest::qWait(800);
        stopTake();
        if (QTest::currentTestFailed()) return;

        QVERIFY(m_window->analyser2());
        sv::ModelId secondModel = m_window->analyser2()->getMainModelId();
        QVERIFY(secondModel != firstModel);
        QVERIFY2(!sv::ModelById::get(firstModel),
                 "the first take's model was not released");
        QCOMPARE(layersOnModel(firstModel), 0);
        QCOMPARE(layersOnModel(secondModel), 1);

        QCOMPARE(m_window->paneStack()->getPaneCount(), panes);
        QVERIFY(m_window->paneStack()->getHiddenPaneCount() <= 1);
        QCOMPARE(m_window->pendingExtraPaneCount(), 0);

        auto events = pitchEvents(m_window->analyser2());
        QVERIFY(events.size() > 50);

        // Nothing of the first take is left in the play source: not
        // its audio and not its live pitch model (review finding 6)
        QTRY_VERIFY_WITH_TIMEOUT(!m_window->realtimeLayer(), 5000);
        auto playing = m_window->playSource()->getModels();
        QVERIFY(!playing.count(firstModel));
        QVERIFY(!playing.count(firstLive));
        QVERIFY(!playing.count(secondLive));
        for (sv::ModelId id : playing) {
            QVERIFY2(sv::ModelById::get(id),
                     qPrintable(QString("the play source holds model %1, "
                                        "which no longer exists")
                                .arg(id.untyped)));
            QVERIFY2(layersOnModel(id) > 0,
                     qPrintable(QString("the play source holds model %1, "
                                        "which no layer uses")
                                .arg(id.untyped)));
        }
        // audio, pitch track and notes, of the reference and of the take
        QCOMPARE(int(playing.size()), 6);
    }

    // With nothing loaded the take is not a singing track: it becomes
    // the main model and the primary analyser gets it
    void record_without_reference() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);

        startTake();
        if (QTest::currentTestFailed()) return;
        QVERIFY(!m_window->recordingAsSingingTrack());
        QTRY_VERIFY_WITH_TIMEOUT(m_window->realtimeLayer(), 2000);
        QTRY_VERIFY_WITH_TIMEOUT
            (!pitchEvents(m_window->realtimeLayer()).empty(), 3000);
        QTest::qWait(800);

        m_window->doRecord();
        QVERIFY(!m_window->recordTarget()->isRecording());
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser()), 30000);

        QVERIFY(!m_window->analyser2());
        QVERIFY(!m_window->mainModelId().isNone());
        QCOMPARE(m_window->analyser()->getMainModelId(),
                 m_window->mainModelId());
        QVERIFY(std::fabs(TestSignals::centsBetween
                          (medianHz(pitchEvents(m_window->analyser())),
                           highHz)) < 10.0);

        QTRY_VERIFY_WITH_TIMEOUT(!m_window->realtimeLayer(), 5000);
        QVERIFY(!m_window->realtimeTracker());
        QVERIFY(!m_window->recordingInProgress());
        QCOMPARE(m_window->pendingExtraPaneCount(), 0);
        verifyPlaySourceClean();
    }

    // The latency of a compensated take must not outlive it. A take
    // with nothing loaded has no reference to line up with: its dots
    // belong where they were heard, the first of them at the centre
    // of the first YIN window
    void standalone_take_after_compensated_take() {
        FakeAudioIO::Config config;
        config.playbackLatency = 4096;
        config.recordLatency = 4096;
        config.input = tone(highHz, 6.0);
        makeWindow(config);
        m_window->setPlayReferenceWhileRecording(true);
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        take(800);
        if (QTest::currentTestFailed()) return;
        QVERIFY2(m_window->recordingLatencyFrames() >= 8192,
                 qPrintable(QString("the first take was compensated by %1 "
                                    "frames only; the device reports 8192")
                            .arg(m_window->recordingLatencyFrames())));
        QTRY_VERIFY_WITH_TIMEOUT(!m_window->realtimeLayer(), 5000);
        m_window->doCloseSession();

        startTake();
        if (QTest::currentTestFailed()) return;
        QVERIFY(!m_window->recordingAsSingingTrack());
        QTRY_VERIFY_WITH_TIMEOUT(m_window->realtimeLayer(), 2000);
        QTRY_VERIFY_WITH_TIMEOUT
            (!pitchEvents(m_window->realtimeLayer()).empty(), 3000);
        QTest::qWait(800);

        sv::sv_frame_t latency = m_window->recordingLatencyFrames();
        auto dots = pitchEvents(m_window->realtimeLayer());
        QVERIFY(!dots.empty());
        sv::sv_frame_t firstDot = dots.front().getFrame();

        m_window->doRecord();
        QVERIFY(!m_window->recordTarget()->isRecording());
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser()), 30000);

        QVERIFY2(latency == 0 &&
                 firstDot >= sv::sv_frame_t(RealtimePitchTracker::kWindowSize / 2),
                 qPrintable(QString("the standalone take ran with a latency "
                                    "of %1 frames and its first dot at frame "
                                    "%2; there is nothing to compensate for, "
                                    "and no dot can come before frame %3")
                            .arg(latency).arg(firstDot)
                            .arg(RealtimePitchTracker::kWindowSize / 2)));
    }

    // No device at all: the base class record() gives up quietly
    void record_failure_resets_flags() {
        makeWindow(FakeAudioIO::Config(), false);
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        m_window->doRecord();
        QVERIFY(!m_window->recordTarget()->isRecording());

        QVERIFY(!m_window->recordingAsSingingTrack());
        QVERIFY(!m_window->recordingInProgress());

        // The reference is still there, and Analyse Now is about it.
        // With the flag left set it would be routed to a singing track
        // that does not exist, and the reference left as it was. (Not
        // "the next file opened": opening one closes the session, which
        // clears the flag whatever record() did.)
        QVERIFY(analysed(m_window->analyser()));
        sv::ModelId pitchBefore =
            m_window->analyser()->getLayer(Analyser::PitchTrack)->getModel();
        QSignalSpy relayered(m_window->analyser(), SIGNAL(layersChanged()));

        m_window->doAnalyseNow();

        // The misrouted Analyse Now waits 200 ms for the singing track's
        // analyser before it gives up. Wait that out before failing, so
        // that it does not fire after this test has ended
        if (relayered.isEmpty()) QTest::qWait(300);

        sv::Layer *pitchNow =
            m_window->analyser()->getLayer(Analyser::PitchTrack);
        QVERIFY2(!relayered.isEmpty() &&
                 pitchNow && pitchNow->getModel() != pitchBefore,
                 "Analyse Now after a failed record did not re-analyse "
                 "the reference");
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser()), 30000);
        QVERIFY(std::fabs(TestSignals::centsBetween
                          (medianHz(pitchEvents(m_window->analyser())),
                           lowHz)) < 10.0);
    }

    void analyse_now_during_take() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        sv::Layer *refLayer =
            m_window->analyser()->getLayer(Analyser::PitchTrack);
        sv::ModelId refModel = refLayer->getModel();

        startTake();
        if (QTest::currentTestFailed()) return;
        QTest::qWait(600);
        m_window->doAnalyseNow();
        QTest::qWait(600);
        QVERIFY(m_window->recordTarget()->isRecording());

        // The take carries on as if nothing had been asked
        QVERIFY(m_window->recordingAsSingingTrack());
        QVERIFY(m_window->recordingInProgress());
        QVERIFY(m_window->realtimeTracker());
        QVERIFY(m_window->realtimeLayer());
        QVERIFY(pitchEvents(m_window->analyser2()).empty());

        m_window->doRecord();
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser()), 30000);
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser2()), 30000);

        sv::Layer *refLayerNow =
            m_window->analyser()->getLayer(Analyser::PitchTrack);
        QVERIFY2(refLayerNow == refLayer && refLayerNow->getModel() == refModel,
                 "the reference pitch track was replaced");
    }

    // Analyse Now takes in the singing of the take as well (spec 7): all
    // of its coverage is analysed again and merged into the pitch track
    // and notes it has, which are not thrown away and made afresh
    void analyse_now_reanalyses_the_take() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        take(700);
        if (QTest::currentTestFailed()) return;
        const sv::sv_frame_t P = sv::sv_frame_t(2.0 * rate);
        m_window->seekTo(P);
        take(600);
        if (QTest::currentTestFailed()) return;

        auto ranges = m_window->takes()->getCoverage().getRanges();
        QCOMPARE(int(ranges.size()), 2);

        Analyser *a2 = m_window->analyser2();
        sv::Layer *pitch = a2->getLayer(Analyser::PitchTrack);
        QVERIFY(pitch);
        auto model = sv::ModelById::getAs<sv::SparseTimeValueModel>
            (pitch->getModel());
        QVERIFY(model);

        // Emptied by hand, so that what comes back can only have come
        // from the analysis Analyse Now asks for
        for (const auto &e : model->getAllEvents()) model->remove(e);
        QVERIFY(pitchEvents(pitch).empty());

        // Held, so that the range is still there to be read however quick
        // the run: it is remembered only until the merge
        m_window->holdRangedMerges(true);
        m_window->doAnalyseNow();

        // One run over the span of the coverage, not one per range
        QVERIFY(m_window->analysingRange());
        QCOMPARE(m_window->analysedRangeStart(), ranges[0].start);
        QCOMPARE(m_window->analysedRangeEnd(), ranges[1].end);

        m_window->holdRangedMerges(false);
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser()), 30000);
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser2()), 30000);

        QCOMPARE(m_window->analyser2()->getLayer(Analyser::PitchTrack), pitch);
        QCOMPARE(noteLayersInPane0(), 2);

        auto events = pitchEvents(pitch);
        QVERIFY2(!eventsBetween(events, ranges[0].start, ranges[0].end).empty(),
                 "the first range of the coverage was not analysed again");
        QVERIFY2(!eventsBetween(events, ranges[1].start, ranges[1].end).empty(),
                 "the second range of the coverage was not analysed again");
        QVERIFY(std::fabs(TestSignals::centsBetween
                          (medianHz(events), highHz)) < 10.0);
    }

    // The voice threshold over what the microphone hears: no live dots,
    // and no pitch or notes from the take's analysis.  The same take with
    // it Off has both, or this would pass whatever the threshold did.
    // The take keeps the threshold it started with: set Off before its
    // Stop, it is still analysed with it
    void voice_threshold_gates_a_take_under_it() {
        FakeAudioIO::Config config;
        config.input = quietTone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        setVoiceThreshold(voiceThreshold);
        startTake();
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_window->takeVoiceThreshold(), voiceThreshold);
        waitForSomethingRecorded();
        QTest::qWait(300);
        QVERIFY(m_window->realtimeTracker());
        QVERIFY2(liveDots() == 0,
                 qPrintable(QString("%1 live dots of a take under the voice "
                                    "threshold").arg(liveDots())));
        QCOMPARE(m_window->realtimeTracker()->getMinLevel(), voiceThreshold);

        setVoiceThreshold(VoiceThreshold::kOff);
        stopTake();
        if (QTest::currentTestFailed()) return;
        QVERIFY2(pitchEvents(m_window->analyser2()).empty(),
                 qPrintable(QString("%1 pitch events from a take under the "
                                    "voice threshold")
                            .arg(pitchEvents(m_window->analyser2()).size())));
        QVERIFY(noteEvents(m_window->analyser2()->getLayer(Analyser::Notes))
                .empty());

        // The same, with it Off, somewhere else in the take
        m_window->seekTo(sv::sv_frame_t(2.0 * rate));
        startTake();
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_window->takeVoiceThreshold(), VoiceThreshold::kOff);
        waitForSomethingRecorded();
        QTest::qWait(300);
        QVERIFY(m_window->realtimeTracker());
        QCOMPARE(m_window->realtimeTracker()->getMinLevel(),
                 RealtimePitchTracker::kMinLevel);
        QVERIFY2(liveDots() > 20,
                 qPrintable(QString("only %1 live dots of the take with the "
                                    "threshold Off").arg(liveDots())));
        stopTake();
        if (QTest::currentTestFailed()) return;

        auto ranges = m_window->takes()->getCoverage().getRanges();
        QCOMPARE(int(ranges.size()), 2);
        auto pitch = pitchEvents(m_window->analyser2());
        QVERIFY(eventsBetween(pitch, 0, ranges[1].start).empty());
        auto second = eventsBetween(pitch, ranges[1].start, ranges[1].end);
        QVERIFY2(second.size() > 20,
                 qPrintable(QString("only %1 pitch events from the take with "
                                    "the threshold Off").arg(second.size())));
        QVERIFY(std::fabs(TestSignals::centsBetween
                          (medianHz(second), highHz)) < 10.0);
        QVERIFY(!noteEvents(m_window->analyser2()->getLayer(Analyser::Notes))
                .empty());
    }

    // The voice threshold under what is sung changes no dot.  The core
    // suite has it exact, frame by frame; here the takes are in real time
    // and never the same length, so the dots are compared by their being
    // there at every hop, and by their pitch.  A window at the edge of a
    // sound can lose its dot to the threshold, as meant, but these takes
    // have none: the tone is on before the recording starts, and the dots
    // are looked at while it goes on
    void voice_threshold_under_the_singing_changes_no_dot() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        std::vector<double> medians;
        int step = 0;
        for (double threshold : { VoiceThreshold::kOff, -40.0 }) {
            setVoiceThreshold(threshold);
            m_window->seekTo(sv::sv_frame_t(2.0 * rate * step++));
            startTake();
            if (QTest::currentTestFailed()) return;
            waitForSomethingRecorded();
            QTest::qWait(300);
            QCOMPARE(m_window->realtimeTracker()->getMinLevel(),
                     VoiceThreshold::liveFloor(threshold));
            int dots = liveDots();
            int gaps = liveDotGaps();
            auto model = sv::ModelById::getAs<sv::SparseTimeValueModel>
                (m_window->realtimeModelId());
            QVERIFY(model);
            medians.push_back(medianHz(model->getAllEvents()));
            QVERIFY2(dots > 20 && gaps == 0,
                     qPrintable(QString("%1 live dots with %2 gaps, the "
                                        "threshold at %3")
                                .arg(dots).arg(gaps).arg(threshold)));
            stopTake();
            if (QTest::currentTestFailed()) return;
        }
        // Each take's recording starts at its own point in the input, so
        // its windows meet the waveform at other points: near, not equal
        QVERIFY(std::fabs(TestSignals::centsBetween(medians[0], highHz)) < 10.0);
        QVERIFY(std::fabs(TestSignals::centsBetween(medians[1], medians[0])) < 1.0);
    }

    // The audio check's takes measure the device: the loopback of the
    // speakers is what they listen for, so they are recorded with no
    // voice threshold, whatever the setting.  The runner's override, as
    // it sets it for each of its takes (AudioCheckRunner)
    void voice_threshold_off_for_the_audio_checks_takes() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        setVoiceThreshold(voiceThreshold);
        m_window->setAudioCheckTakes(true);
        startTake();
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_window->takeVoiceThreshold(), VoiceThreshold::kOff);
        QTRY_VERIFY(m_window->realtimeTracker());
        QCOMPARE(m_window->realtimeTracker()->getMinLevel(),
                 RealtimePitchTracker::kMinLevel);
        waitForSomethingRecorded();
        stopTake();
        // As the runner clears it, once the take is over
        m_window->setAudioCheckTakes(false);
        if (QTest::currentTestFailed()) return;

        // The singer's own next take has it
        m_window->seekTo(sv::sv_frame_t(2.0 * rate));
        startTake();
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_window->takeVoiceThreshold(), voiceThreshold);
        QTRY_VERIFY(m_window->realtimeTracker());
        QCOMPARE(m_window->realtimeTracker()->getMinLevel(), voiceThreshold);
        waitForSomethingRecorded();
        stopTake();
    }

    // Analyse Now goes by the voice threshold as it is now, not by the one
    // the take was recorded with: a threshold set after the takes is had
    // on them by analysing again.  A take of singing close by and then of
    // the reference heard from the speakers alone, told apart by pitch
    void voice_threshold_analyse_now_uses_it_as_it_is_now() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 0.8);
        auto speakers = quietTone(lowHz, 2.0);
        config.input.insert(config.input.end(), speakers.begin(), speakers.end());
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        take(1600);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_window->takeVoiceThreshold(), VoiceThreshold::kOff);
        auto pitch = pitchEvents(m_window->analyser2());
        QVERIFY2(eventsAt(pitch, highHz).size() > 20 &&
                 eventsAt(pitch, lowHz).size() > 20,
                 qPrintable(QString("with no threshold: %1 pitch events of "
                                    "the singing and %2 of the speakers")
                            .arg(eventsAt(pitch, highHz).size())
                            .arg(eventsAt(pitch, lowHz).size())));
        size_t sung = eventsAt(pitch, highHz).size();

        setVoiceThreshold(voiceThreshold);
        m_window->doAnalyseNow();
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser()), 30000);
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser2()), 30000);

        pitch = pitchEvents(m_window->analyser2());
        QVERIFY2(eventsAt(pitch, lowHz).empty(),
                 qPrintable(QString("%1 pitch events of the speakers left "
                                    "after Analyse Now with the threshold")
                            .arg(eventsAt(pitch, lowHz).size())));
        // The singing's edge, where its window reaches into what follows,
        // may lose a hop or two
        QVERIFY2(eventsAt(pitch, highHz).size() + 4 >= sung,
                 qPrintable(QString("%1 pitch events of the singing, %2 before")
                            .arg(eventsAt(pitch, highHz).size()).arg(sung)));
        auto notes = noteEvents(m_window->analyser2()->getLayer(Analyser::Notes));
        QVERIFY(eventsAt(notes, lowHz).empty());
        QCOMPARE(int(eventsAt(notes, highHz).size()), 1);
    }

    // A redo that analyses a recording again goes by the voice threshold
    // as it is then: the command keeps no threshold of its own
    void voice_threshold_redo_uses_it_as_it_is_now() {
        FakeAudioIO::Config config;
        config.input = quietTone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        // With no threshold the take has the pitch of what it heard
        take(1000);
        if (QTest::currentTestFailed()) return;
        QVERIFY(pitchEvents(m_window->analyser2()).size() > 20);

        // A second recording, undone while its analysis runs, as in
        // undo_during_analysis_then_redo
        m_window->seekTo(sv::sv_frame_t(2.0 * rate));
        startTake();
        if (QTest::currentTestFailed()) return;
        QTest::qWait(700);
        m_window->holdRangedMerges(true);
        m_window->doRecord();
        QVERIFY(!m_window->recordTarget()->isRecording());
        QVERIFY2(m_window->analysingRange(),
                 "the race was not set up: no analysis was running after Stop");
        QCOMPARE(undoOnce(), QString("Record Singing"));
        QVERIFY(!m_window->analysingRange());

        setVoiceThreshold(voiceThreshold);
        QCOMPARE(redoOnce(), QString("Record Singing"));
        QVERIFY(m_window->analysingRange());
        m_window->holdRangedMerges(false);
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser2()), 30000);

        auto ranges = m_window->takes()->getCoverage().getRanges();
        QCOMPARE(int(ranges.size()), 2);
        auto pitch = pitchEvents(m_window->analyser2());
        QVERIFY(eventsBetween(pitch, ranges[0].start, ranges[0].end).size() > 20);
        QVERIFY2(eventsBetween(pitch, ranges[1].start,
                               ranges[1].end + 4 * hop).empty(),
                 "the redone recording was analysed without the threshold");
    }

    // A menu's entries as the user reads them: "-" for a separator, a
    // submenu by its title
    static QStringList entryNames(QMenu *menu) {
        QStringList names;
        for (QAction *a : menu->actions()) {
            names << (a->isSeparator() ? QString("-") : a->text());
        }
        return names;
    }

    // The letter underlined in a menu's or an entry's text, upper case;
    // a null QChar for none. "&&" is an ampersand, as Qt has it
    static QChar underlined(const QString &text) {
        for (int i = 0; i + 1 < text.size(); ++i) {
            if (text[i] != '&') continue;
            if (text[i + 1] == '&') {
                ++i;
                continue;
            }
            return text[i + 1].toUpper();
        }
        return QChar();
    }

    // The entries of those given, shown, that share a letter, as
    // "Input &Channel / &Calibrate Audio..."; "" where none do
    static QString letterClashes(const QList<QAction *> &actions) {
        QMap<QChar, QStringList> byLetter;
        for (QAction *a : actions) {
            if (a->isSeparator() || !a->isVisible()) continue;
            const QChar letter = underlined(a->text());
            if (!letter.isNull()) byLetter[letter] << a->text();
        }
        QStringList clashes;
        for (const QStringList &texts : byLetter) {
            if (texts.size() > 1) clashes << texts.join(" / ");
        }
        return clashes.join("; ");
    }

    // The menus by subject: Playback plays and moves about, Record is the
    // take and what is chosen for it, and Devices what Tony plays and
    // records through, with the latency measured there. Record holds the
    // bottom bar's recording buttons too, the same actions, which say
    // what they do in the status bar: a menu shows no tooltips
    void menus_by_subject() {
        makeWindow(FakeAudioIO::Config());

        QStringList titles;
        for (QAction *a : m_window->menuBar()->actions()) titles << a->text();
        QCOMPARE(titles, QStringList({ "&File", "&Edit", "&View", "&Analysis",
                                       "Ta&kes", "Play&back", "&Record",
                                       "&Devices", "&Help" }));

        QCOMPARE(entryNames(m_window->playbackMenu()),
                 QStringList({ "Play / Pause",
                               "Constrain Playback to Selection",
                               "Loop Playback", "-",
                               "Rewind", "Fast Forward", "-",
                               "Rewind to Start", "Fast Forward to End", "-",
                               "&One Note Left", "O&ne Note Right",
                               "&Select One Note Left",
                               "S&elect One Note Right", "-",
                               "Speed Up", "Slow Down",
                               "Restore Normal Speed" }));

        QMenu *record = m_window->recordMenu();
        QCOMPARE(entryNames(record),
                 QStringList({ "Record", "-",
                               "Record into Selection", "Pre-roll",
                               "Play Reference While Recording", "-",
                               "Voice &Threshold",
                               "Check Input &Level..." }));
        const QList<QAction *> recording = record->actions();
        QCOMPARE(recording[0], m_window->recordAction());
        QCOMPARE(recording[2], m_window->recordIntoSelectionAction());
        QCOMPARE(recording[3], m_window->preRollAction());
        QCOMPARE(recording[4], m_window->playReferenceWhileRecordingAction());
        QCOMPARE(recording[6],
                 m_window->voiceThresholdMenu()->menu()->menuAction());
        QCOMPARE(recording[7], m_window->checkInputLevelAction());
        for (int i : { 2, 3, 4 }) {
            QVERIFY2(!recording[i]->statusTip().isEmpty(),
                     qPrintable(recording[i]->text()));
            QCOMPARE(recording[i]->statusTip(), recording[i]->toolTip());
        }

        // The driver and its latency first (shown on Windows only), then
        // the devices, which are the driver's own, and the input channel,
        // which is kept for each input device
        const QList<QAction *> devices = m_window->devicesMenu()->actions();
        QCOMPARE(int(devices.size()), 9);
        QCOMPARE(devices[0],
                 m_window->audioDriverMenus()->driverMenu()->menuAction());
        QCOMPARE(devices[1],
                 m_window->audioDriverMenus()->latencyMenu()->menuAction());
        QCOMPARE(devices[2], m_window->audioOutputMenu()->menuAction());
        QCOMPARE(devices[3], m_window->audioInputMenu()->menuAction());
        QCOMPARE(devices[4],
                 m_window->inputChannelMenu()->menu()->menuAction());
        QVERIFY(devices[5]->isSeparator());
        QCOMPARE(devices[6], m_window->calibrateAudioAction());
        QCOMPARE(devices[7], m_window->latencyLineAction());
        QCOMPARE(devices[8], m_window->forgetLatencyAction());
    }

    // With a menu open, its entry's underlined letter chooses it, and a
    // letter two entries share only moves between them: none is shared
    // in Playback, Record or Devices, with the driver menus shown as on
    // Windows, nor between two menus of the menu bar
    void menus_have_a_letter_each() {
        makeWindow(FakeAudioIO::Config());
        m_window->setAudioImplementations({ "port", "mme", "directsound",
                                            "wasapi" });
        m_window->doRebuildAudioDriverMenus();
        QVERIFY(m_window->audioDriverMenus()->latencyMenu()->menuAction()
                ->isVisible());

        QCOMPARE(letterClashes(m_window->menuBar()->actions()), QString());
        for (QMenu *menu : { m_window->playbackMenu(), m_window->recordMenu(),
                             m_window->devicesMenu() }) {
            const QString clashes = letterClashes(menu->actions());
            QVERIFY2(clashes.isEmpty(),
                     qPrintable(menu->title() + ": " + clashes));
        }
    }

    // Every action of the window that has a hotkey, the Edit menu's Undo
    // and Redo among them, which are CommandHistory's. Static, as a slot
    // here would be taken for a test
    static QList<QAction *> hotkeyActions(QMainWindow *window) {
        QList<QAction *> all = window->findChildren<QAction *>();
        for (QAction *menu : window->menuBar()->actions()) {
            if (!menu->menu()) continue;
            for (QAction *a : menu->menu()->actions()) {
                if (!all.contains(a)) all << a;
            }
        }
        QList<QAction *> withKeys;
        for (QAction *a : all) {
            if (!a->shortcuts().isEmpty()) withKeys << a;
        }
        return withKeys;
    }

    // The recording toggles have Shift with a letter (S as S alone has
    // the selection for playback), and Edit and Shift Lyrics Ctrl+L and
    // Ctrl+Shift+L
    void recording_toggles_and_lyrics_have_hotkeys() {
        makeWindow(FakeAudioIO::Config());
        QCOMPARE(m_window->recordIntoSelectionAction()->shortcut(),
                 QKeySequence("Shift+S"));
        QCOMPARE(m_window->preRollAction()->shortcut(),
                 QKeySequence("Shift+P"));
        QCOMPARE(m_window->playReferenceWhileRecordingAction()->shortcut(),
                 QKeySequence("Shift+R"));
        QCOMPARE(m_window->editLyricsAction()->shortcut(),
                 QKeySequence("Ctrl+L"));
        QCOMPARE(m_window->shiftLyricsAction()->shortcut(),
                 QKeySequence("Ctrl+Shift+L"));
    }

    // A key two actions have does neither: Qt calls the press ambiguous
    void no_two_actions_share_a_hotkey() {
        makeWindow(FakeAudioIO::Config());
        QMap<QString, QString> owner;
        QStringList shared;
        for (QAction *a : hotkeyActions(m_window)) {
            for (const QKeySequence &key : a->shortcuts()) {
                const QString text = key.toString(QKeySequence::PortableText);
                if (owner.contains(text)) {
                    shared << QString("%1: %2 / %3")
                        .arg(text, owner[text], a->text());
                } else {
                    owner[text] = a->text();
                }
            }
        }
        QVERIFY2(shared.isEmpty(), qPrintable(shared.join("; ")));
        // From every place that holds actions: CommandHistory (Undo), a
        // toolbar (Play / Pause), the bottom bar (Record into Selection)
        // and a menu (Edit Lyrics)
        for (const char *key : { "Ctrl+Z", "Space", "Shift+S", "Ctrl+L" }) {
            QVERIFY2(owner.contains(key), key);
        }
    }

    // A command of the window's hotkey table, by its id
    static const HotkeyTable::Command *hotkeyCommand(HotkeyTable *table,
                                                     QString id) {
        for (const HotkeyTable::Command &c : table->commands()) {
            if (c.id == id) return &c;
        }
        return nullptr;
    }

    static QList<QKeySequence> keyList(std::initializer_list<const char *> keys) {
        QList<QKeySequence> list;
        for (const char *key : keys) list << QKeySequence(key);
        return list;
    }

    static QString native(const char *key) {
        return QKeySequence(key).toString(QKeySequence::NativeText);
    }

    // Every action that has a hotkey can have it changed, but for the
    // first of the recent files, which has Re-open's, a command without
    // an action of its own. No two commands have one id or one default
    // key, and the key reference lists each with its keys
    void every_hotkey_is_configurable() {
        makeWindow(FakeAudioIO::Config());
        // A URL: RecentFiles leaves out a file in a temporary directory,
        // which the tests' are
        m_window->addRecentFile("file:///hotkeys/song.wav");

        HotkeyTable *table = m_window->hotkeys();
        QList<QAction *> configurable;
        QStringList ids;
        std::vector<Hotkeys::Command> defaults;
        for (const HotkeyTable::Command &c : table->commands()) {
            QVERIFY2(!ids.contains(c.id), qPrintable(c.id));
            ids << c.id;
            QVERIFY2(!c.defaults.isEmpty(), qPrintable(c.id));
            if (c.action) configurable << c.action;
            defaults.push_back({ c.id, HotkeyTable::portable(c.defaults) });
            QVERIFY2(m_window->hotkeyReference()->listed(c.category, c.name)
                     .size() == c.defaults.size(), qPrintable(c.id));
        }
        QVERIFY(Hotkeys::clashes(defaults).empty());

        QAction *firstRecent = m_window->recentFilesMenu()->actions().value(0);
        QVERIFY(firstRecent);
        QCOMPARE(firstRecent->shortcuts(), keyList({ "Ctrl+R" }));
        for (QAction *a : hotkeyActions(m_window)) {
            if (configurable.contains(a)) continue;
            QVERIFY2(a == firstRecent, qPrintable(a->text()));
        }

        for (const char *id : { "undo", "redo", "reopen", "save-session-as",
                                "save-session-to-audio-path",
                                "clear-selection", "record-into-selection",
                                "edit-lyrics", "previous-output-device" }) {
            QVERIFY2(ids.contains(id), id);
        }
    }

    // The keys the settings keep are the commands' as the window opens:
    // one command's other key, one's none, CommandHistory's Undo's, and
    // Re-open's on the first recent file, as the key reference lists
    // them. A window opened once they are forgotten has the defaults,
    // Undo's too, which every window shares
    void saved_hotkeys_given_at_start() {
        {
            QSettings settings;
            Hotkeys::setKeys(settings, "play", { "P" }, { "Space" });
            Hotkeys::setKeys(settings, "loop", {}, { "L" });
            Hotkeys::setKeys(settings, "undo", { "Ctrl+U" }, { "Ctrl+Z" });
            Hotkeys::setKeys(settings, "reopen", { "Ctrl+Shift+E" },
                             { "Ctrl+R" });
        }
        makeWindow(FakeAudioIO::Config());
        // A URL: RecentFiles leaves out a file in a temporary directory,
        // which the tests' are
        m_window->addRecentFile("file:///hotkeys/song.wav");
        QVERIFY(!m_window->recentFilesMenu()->actions().isEmpty());

        HotkeyTable *table = m_window->hotkeys();
        const HotkeyTable::Command *play = hotkeyCommand(table, "play");
        const HotkeyTable::Command *loop = hotkeyCommand(table, "loop");
        const HotkeyTable::Command *undo = hotkeyCommand(table, "undo");
        const HotkeyTable::Command *reopen = hotkeyCommand(table, "reopen");
        QVERIFY(play && loop && undo && reopen);
        QCOMPARE(play->action.data(), m_window->playAction());
        QCOMPARE(m_window->playAction()->shortcuts(), keyList({ "P" }));
        QVERIFY(loop->action->shortcuts().isEmpty());
        QCOMPARE(undo->action->shortcuts(), keyList({ "Ctrl+U" }));
        QCOMPARE(m_window->recentFilesMenu()->actions().value(0)->shortcuts(),
                 keyList({ "Ctrl+Shift+E" }));

        HotkeyReference *reference = m_window->hotkeyReference();
        QCOMPARE(reference->listed(play->category, "Play / Pause"),
                 QStringList({ native("P") }));
        QCOMPARE(reference->listed(loop->category, "Loop Playback"),
                 QStringList());
        QCOMPARE(reference->listed(undo->category, "Undo"),
                 QStringList({ native("Ctrl+U") }));
        QCOMPARE(reference->listed(reopen->category, "Re-open"),
                 QStringList({ native("Ctrl+Shift+E") }));

        {
            QSettings settings;
            Hotkeys::forgetAll(settings);
        }
        makeWindow(FakeAudioIO::Config());
        QCOMPARE(m_window->playAction()->shortcuts(), keyList({ "Space" }));
        QCOMPARE(hotkeyCommand(m_window->hotkeys(), "undo")->action
                 ->shortcuts(), keyList({ "Ctrl+Z" }));
    }

    // Edit > Configure Hotkeys. The command chosen has its keys in the
    // boxes; a key pressed for it is its key, the first of a sequence
    // only; a key another command has too shows both in red, a line names
    // them, and OK is shut until Default puts the command's own back. OK
    // keeps the keys chosen, and only those, and gives them to the
    // commands and the key reference
    void configure_hotkeys_dialog() {
        makeWindow(FakeAudioIO::Config());
        QAction *configure = m_window->configureHotkeysAction();
        QVERIFY(configure);
        QMenu *edit = nullptr;
        for (QAction *menu : m_window->menuBar()->actions()) {
            if (menu->text() == "&Edit") edit = menu->menu();
        }
        QVERIFY(edit && edit->actions().contains(configure));

        configure->trigger();
        HotkeysDialog *dialog = m_window->hotkeysDialog();
        QVERIFY(dialog);
        QVERIFY(dialog->isVisible());
        QCOMPARE(dialog->windowModality(), Qt::WindowModal);
        QVERIFY(!dialog->keyBox(0)->isEnabled());

        dialog->choose("play");
        QVERIFY(dialog->keyBox(0)->isEnabled());
        QCOMPARE(dialog->keyBox(0)->keySequence(), QKeySequence("Space"));
        QVERIFY(dialog->keyBox(1)->keySequence().isEmpty());
        QVERIFY(!dialog->defaultButton()->isEnabled());

        dialog->pressKey(0, QKeySequence("L"));
        QVERIFY(dialog->shownClashing("play"));
        QVERIFY(dialog->shownClashing("loop"));
        QVERIFY(!dialog->shownClashing("record"));
        // The commands in the list's order, the key reference's
        QVERIFY2(dialog->clashText().contains
                 (native("L") + " is the key of Loop Playback and of Play / "
                  "Pause."), qPrintable(dialog->clashText()));
        QVERIFY(!dialog->okButton()->isEnabled());

        QVERIFY(dialog->defaultButton()->isEnabled());
        dialog->defaultButton()->click();
        QCOMPARE(dialog->keys("play"), keyList({ "Space" }));
        QVERIFY(!dialog->shownClashing("loop"));
        QVERIFY(dialog->clashText().isEmpty());
        QVERIFY(dialog->okButton()->isEnabled());

        dialog->pressKey(0, QKeySequence("Ctrl+K, Ctrl+C"));
        QCOMPARE(dialog->keys("play"), keyList({ "Ctrl+K" }));
        dialog->pressKey(0, QKeySequence("P"));
        QCOMPARE(dialog->listedKeys("play"), native("P"));

        dialog->choose("clear-selection");
        QCOMPARE(dialog->keyBox(0)->keySequence(), QKeySequence("Esc"));
        QCOMPARE(dialog->keyBox(1)->keySequence(), QKeySequence("Ctrl+Esc"));
        dialog->pressKey(1, QKeySequence());
        QCOMPARE(dialog->keys("clear-selection"), keyList({ "Esc" }));

        dialog->choose("undo");
        dialog->pressKey(0, QKeySequence("Ctrl+U"));
        dialog->choose("redo");
        dialog->pressKey(1, QKeySequence("Ctrl+Y"));
        QCOMPARE(dialog->keys("redo"), keyList({ "Ctrl+Shift+Z", "Ctrl+Y" }));
        QCOMPARE(dialog->listedKeys("redo"),
                 native("Ctrl+Shift+Z") + ", " + native("Ctrl+Y"));

        dialog->okButton()->click();
        QTRY_VERIFY_WITH_TIMEOUT(!m_window->hotkeysDialog(), 5000);

        QSettings settings;
        settings.beginGroup(Hotkeys::kGroup);
        QStringList kept = settings.childKeys();
        kept.sort();
        QCOMPARE(kept, QStringList({ "clear-selection", "play", "redo",
                                     "undo" }));
        QCOMPARE(settings.value("play").toString(), QString("P"));
        QCOMPARE(settings.value("redo").toString(),
                 QString("Ctrl+Shift+Z; Ctrl+Y"));
        settings.endGroup();

        HotkeyTable *table = m_window->hotkeys();
        const HotkeyTable::Command *clear =
            hotkeyCommand(table, "clear-selection");
        QCOMPARE(m_window->playAction()->shortcuts(), keyList({ "P" }));
        QCOMPARE(clear->action->shortcuts(), keyList({ "Esc" }));
        QCOMPARE(hotkeyCommand(table, "undo")->action->shortcuts(),
                 keyList({ "Ctrl+U" }));
        QCOMPARE(hotkeyCommand(table, "redo")->action->shortcuts(),
                 keyList({ "Ctrl+Shift+Z", "Ctrl+Y" }));
        HotkeyReference *reference = m_window->hotkeyReference();
        const HotkeyTable::Command *play = hotkeyCommand(table, "play");
        QCOMPARE(reference->listed(play->category, play->name),
                 QStringList({ native("P") }));
        QCOMPARE(reference->listed(clear->category, clear->name),
                 QStringList({ native("Esc") }));
    }

    // Help > Key and Mouse Reference lists the keys as they are, open or
    // not when they change: a command with none is not there
    void key_reference_lists_the_keys_as_they_are() {
        makeWindow(FakeAudioIO::Config());
        HotkeyReference *reference = m_window->hotkeyReference();
        reference->show();
        QString text = keyReferenceText();
        QVERIFY2(text.contains("Loop Playback"), qPrintable(text));
        QVERIFY2(!text.contains(native("Ctrl+Shift+F12")), qPrintable(text));

        {
            QSettings settings;
            Hotkeys::setKeys(settings, "loop", {}, { "L" });
            Hotkeys::setKeys(settings, "play", { "Ctrl+Shift+F12" },
                             { "Space" });
        }
        m_window->doApplyHotkeys();
        text = keyReferenceText();
        QVERIFY2(!text.contains("Loop Playback"), qPrintable(text));
        QVERIFY2(text.contains(native("Ctrl+Shift+F12")), qPrintable(text));
        reference->hide();

        // Not shown when they changed, and then shown
        {
            QSettings settings;
            Hotkeys::forgetAll(settings);
        }
        m_window->doApplyHotkeys();
        reference->show();
        text = keyReferenceText();
        QVERIFY2(text.contains("Loop Playback"), qPrintable(text));
        QVERIFY2(!text.contains(native("Ctrl+Shift+F12")), qPrintable(text));
        reference->hide();
    }

    // Restore Defaults puts back every command's own keys, which OK keeps
    // as nothing at all; Cancel keeps nothing of what was changed
    void configure_hotkeys_restore_defaults_and_cancel() {
        {
            QSettings settings;
            Hotkeys::setKeys(settings, "play", { "P" }, { "Space" });
            Hotkeys::setKeys(settings, "loop", {}, { "L" });
        }
        makeWindow(FakeAudioIO::Config());
        m_window->configureHotkeysAction()->trigger();
        HotkeysDialog *dialog = m_window->hotkeysDialog();
        QVERIFY(dialog);
        QCOMPARE(dialog->keys("play"), keyList({ "P" }));
        QVERIFY(dialog->keys("loop").isEmpty());
        QCOMPARE(dialog->listedKeys("loop"), QString());

        dialog->restoreDefaultsButton()->click();
        QCOMPARE(dialog->keys("play"), keyList({ "Space" }));
        QCOMPARE(dialog->keys("loop"), keyList({ "L" }));
        dialog->okButton()->click();
        QTRY_VERIFY_WITH_TIMEOUT(!m_window->hotkeysDialog(), 5000);
        QSettings settings;
        settings.beginGroup(Hotkeys::kGroup);
        QVERIFY(settings.childKeys().isEmpty());
        settings.endGroup();
        QCOMPARE(m_window->playAction()->shortcuts(), keyList({ "Space" }));
        QCOMPARE(hotkeyCommand(m_window->hotkeys(), "loop")->action
                 ->shortcuts(), keyList({ "L" }));

        m_window->configureHotkeysAction()->trigger();
        dialog = m_window->hotkeysDialog();
        QVERIFY(dialog);
        dialog->choose("play");
        dialog->pressKey(0, QKeySequence("P"));
        dialog->reject();
        QTRY_VERIFY_WITH_TIMEOUT(!m_window->hotkeysDialog(), 5000);
        QCOMPARE(m_window->playAction()->shortcuts(), keyList({ "Space" }));
        settings.beginGroup(Hotkeys::kGroup);
        QVERIFY(settings.childKeys().isEmpty());
        settings.endGroup();
    }

    // Record > Voice Threshold (where in the menu: menus_by_subject):
    // Off and then the thresholds, quietest first, by VoiceThreshold's
    // labels, one to be ticked at a time.  With none set, Off is
    void voice_threshold_menu_offers_the_choices() {
        makeWindow(FakeAudioIO::Config());
        QMenu *menu = m_window->voiceThresholdMenu()->menu();
        QCOMPARE(menu->title(), QString("Voice &Threshold"));
        QVERIFY(menu->menuAction()->isVisible());
        QVERIFY(menu->menuAction()->isEnabled());
        QVERIFY2(menu->menuAction()->statusTip().contains("speakers"),
                 qPrintable(menu->menuAction()->statusTip()));
        QVERIFY(m_window->recordMenu()->actions()
                .contains(menu->menuAction()));

        const std::vector<double> choices = VoiceThreshold::choices();
        const QList<QAction *> entries = menu->actions();
        QCOMPARE(int(entries.size()), int(choices.size()));
        for (int i = 0; i < int(choices.size()); ++i) {
            QAction *a = entries[i];
            QCOMPARE(a->text(), VoiceThreshold::label(choices[i]));
            QCOMPARE(a->data().toDouble(), choices[i]);
            QVERIFY(a->isCheckable());
            QVERIFY(a->actionGroup() && a->actionGroup()->isExclusive());
        }
        QCOMPARE(entries[0]->text(), QString("Off"));

        openVoiceThresholdMenu();
        QCOMPARE(voiceThresholdTicked(), entries[0]);
    }

    // The tick follows the settings, which are what the takes read, each
    // time the menu opens.  A threshold kept that is none of the choices
    // ticks none; one at or below the tracker's own floor is Off
    void voice_threshold_menu_ticks_the_stored_value() {
        setVoiceThreshold(-40.0);
        makeWindow(FakeAudioIO::Config());
        QVERIFY(voiceThresholdTicked());
        QCOMPARE(voiceThresholdTicked()->data().toDouble(), -40.0);

        setVoiceThreshold(-25.0);
        openVoiceThresholdMenu();
        QVERIFY(voiceThresholdTicked());
        QCOMPARE(voiceThresholdTicked()->data().toDouble(), -25.0);
        QCOMPARE(voiceThresholdTicked()->text(), VoiceThreshold::label(-25.0));

        setVoiceThreshold(-42.0);
        openVoiceThresholdMenu();
        QAction *ticked = voiceThresholdTicked();
        QVERIFY2(!ticked, qPrintable((ticked ? ticked->text() : QString()) +
                                     " ticked for -42 dBFS"));

        setVoiceThreshold(VoiceThreshold::kOff);
        openVoiceThresholdMenu();
        QVERIFY(voiceThresholdTicked());
        QCOMPARE(voiceThresholdTicked()->text(), QString("Off"));

        setVoiceThreshold(-35.0);
        openVoiceThresholdMenu();
        QVERIFY(voiceThresholdTicked());
        QCOMPARE(voiceThresholdTicked()->data().toDouble(), -35.0);
        QSettings().setValue("MainWindow/voicethreshold", "-70");
        openVoiceThresholdMenu();
        QVERIFY(voiceThresholdTicked());
        QCOMPARE(voiceThresholdTicked()->text(), QString("Off"));
    }

    // A choice is written to the settings, where the next take and the
    // next analysis read it; Off as no setting at all
    void voice_threshold_menu_writes_the_setting() {
        makeWindow(FakeAudioIO::Config());

        chooseVoiceThreshold(-25.0);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(storedVoiceThreshold(), -25.0);
        QVERIFY(voiceThresholdTicked());
        QCOMPARE(voiceThresholdTicked()->text(), VoiceThreshold::label(-25.0));

        chooseVoiceThreshold(-45.0);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(storedVoiceThreshold(), -45.0);

        chooseVoiceThreshold(VoiceThreshold::kOff);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(storedVoiceThreshold(), VoiceThreshold::kOff);
        QVERIFY(!QSettings().contains("MainWindow/voicethreshold"));
        QVERIFY(voiceThresholdTicked());
        QCOMPARE(voiceThresholdTicked()->text(), QString("Off"));
    }

    // Greyed out while a take is being recorded, which keeps the
    // threshold it started with, and back after Stop.  The one chosen
    // before the take is the one it has
    void voice_threshold_menu_greyed_out_during_a_take() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;
        QAction *menu = m_window->voiceThresholdMenu()->menu()->menuAction();
        QVERIFY(menu->isEnabled());

        chooseVoiceThreshold(-40.0);
        if (QTest::currentTestFailed()) return;
        startTake();
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_window->takeVoiceThreshold(), -40.0);
        QVERIFY(!menu->isEnabled());
        waitForSomethingRecorded();
        QVERIFY(!menu->isEnabled());

        stopTake();
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY_WITH_TIMEOUT(menu->isEnabled(), 10000);
    }

    void load_singing_track() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;
        int panes = m_window->paneStack()->getPaneCount();
        sv::Layer *refLayer =
            m_window->analyser()->getLayer(Analyser::PitchTrack);
        sv::ModelId refModel = refLayer->getModel();
        QSignalSpy refSetUp(m_window->analyser(), SIGNAL(layersChanged()));
        QVERIFY(refSetUp.isValid());

        m_window->loadSingingTrack(writeWav(tone(highHz, 1.0)));

        // Set up exactly once: there and then, and not again when the
        // queued calls run
        Analyser *a2 = m_window->analyser2();
        QVERIFY(a2);
        sv::ModelId singing = a2->getMainModelId();
        QVERIFY(m_window->pendingSingingModelId().isNone());
        QCoreApplication::processEvents();
        QCOMPARE(m_window->analyser2(), a2);
        QVERIFY(sv::ModelById::get(singing));
        QCOMPARE(layersOnModel(singing), 1);
        QCOMPARE(m_window->paneStack()->getPaneCount(), panes);

        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser2()), 30000);
        QCOMPARE(m_window->analyser2(), a2);
        QVERIFY(std::fabs(TestSignals::centsBetween
                          (medianHz(pitchEvents(a2)), highHz)) < 10.0);

        // The other half of finding 7: the reference is not handed to
        // its analyser a second time. That would keep its layers, but
        // forget its pitch candidates and leave them in the pane
        QCOMPARE(int(refSetUp.count()), 0);
        QCOMPARE(m_window->analyser()->getLayer(Analyser::PitchTrack),
                 refLayer);
        QCOMPARE(refLayer->getModel(), refModel);

        // The second pass used to end by marking the document unmodified
        QVERIFY(m_window->isDocumentModified());

        // A track loaded whole is a take whose singing is all of it
        QVERIFY(m_window->takes()->haveTake());
        auto ranges = m_window->takes()->getCoverage().getRanges();
        QCOMPARE(int(ranges.size()), 1);
        QCOMPARE(ranges[0],
                 Coverage::Range(0, sv::ModelById::getAs<sv::WaveFileModel>
                                 (singing)->getFrameCount()));
    }

    // Loading a singing track over one that is already there.  Since
    // phase 7a each load is a take of its own (spec 5.3): the first
    // track's audio is released, but its pitch and notes are kept as the
    // layers of the take that has been put away
    void reload_singing_track() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;
        int panes = m_window->paneStack()->getPaneCount();

        m_window->loadSingingTrack(writeWav(tone(highHz, 2.0)));
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser2()), 30000);
        sv::ModelId first = m_window->analyser2()->getMainModelId();
        sv::ModelId firstPitch = m_window->analyser2()
            ->getLayer(Analyser::PitchTrack)->getModel();

        m_window->loadSingingTrack(writeWav(tone(highHz, 1.0)));
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser2()), 30000);
        sv::ModelId second = m_window->analyser2()->getMainModelId();
        QVERIFY(second != first);

        // Two takes, and the first one's audio is gone: only the active
        // take has an audio model (spec 6.4)
        QCOMPARE(m_window->takes()->getTakeNames(),
                 QStringList({ "Take 1", "Take 2" }));
        QVERIFY2(!sv::ModelById::get(first),
                 "the first singing track's model was not released");
        QVERIFY2(sv::ModelById::get(firstPitch),
                 "the first take's pitch track went with its audio");
        QCOMPARE(layersOnModel(second), 1);
        QCOMPARE(m_window->paneStack()->getPaneCount(), panes);

        verifyTakeIsPutAway("Take 1");
        if (QTest::currentTestFailed()) return;

        auto playing = m_window->playSource()->getModels();
        QVERIFY(!playing.count(first));
        QVERIFY(!playing.count(firstPitch));
        verifyPlaySourceClean();
        if (QTest::currentTestFailed()) return;
        // audio, pitch track and notes, of the reference and of the take
        // that is on show
        QCOMPARE(int(playing.size()), 6);

        // A stale id used to keep the end of playback where the longest
        // model ever loaded had ended, and the pitch track of the take
        // that has been put away -- of the 2 s file -- would do the same
        QVERIFY(m_window->playSource()->getPlayEndFrame() <
                sv::sv_frame_t(1.2 * rate));
    }

    // Another audio file under the take's pitch and notes layers: the
    // layers, their models and everything in them are the same objects
    // afterwards, and no analysis is run
    void swap_keeps_layers_and_events() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;
        int panes = m_window->paneStack()->getPaneCount();

        m_window->loadSingingTrack(writeWav(tone(highHz, 1.0)));
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser2()), 30000);
        Analyser *before = m_window->analyser2();
        sv::Layer *pitch = before->getLayer(Analyser::PitchTrack);
        sv::Layer *notes = before->getLayer(Analyser::Notes);
        sv::ModelId oldAudio = before->getMainModelId();
        sv::ModelId pitchModel = pitch->getModel();
        sv::ModelId notesModel = notes->getModel();
        auto events = pitchEvents(pitch);
        QVERIFY(!events.empty());
        auto coverage = m_window->takes()->getCoverage().getRanges();
        QCOMPARE(int(coverage.size()), 1);

        // Twice as long as the file it replaces, so that a coverage reset
        // to "the whole of this file" would show
        QString error = m_window->doSwapSingingAudio(writeWav(tone(lowHz, 2.0)));
        QVERIFY2(error.isEmpty(), qPrintable(error));

        Analyser *after = m_window->analyser2();
        QVERIFY(after);
        // Not "after != before": the old analyser has been deleted, and a
        // new one may legitimately be built at the same address (which it
        // is, once another suite has churned the heap first). That the
        // analyser was rebuilt shows in the model it is on, below
        QCOMPARE(after->getLayer(Analyser::PitchTrack), pitch);
        QCOMPARE(after->getLayer(Analyser::Notes), notes);
        QCOMPARE(pitch->getModel(), pitchModel);
        QCOMPARE(notes->getModel(), notesModel);
        auto kept = pitchEvents(pitch);
        QCOMPARE(kept.size(), events.size());
        for (size_t i = 0; i < events.size(); ++i) {
            QCOMPARE(kept[i].getFrame(), events[i].getFrame());
            QCOMPARE(kept[i].getValue(), events[i].getValue());
        }

        // The new audio is the analyser's, and the old one is released
        sv::ModelId newAudio = after->getMainModelId();
        QVERIFY(newAudio != oldAudio);
        auto wfm = sv::ModelById::getAs<sv::WaveFileModel>(newAudio);
        QVERIFY(wfm);
        // svcore reads a file this small on a thread of its own, and its
        // length grows from 0 until it is ready: nothing here has waited,
        // as no analysis follows the swap (CI's macOS found 0 frames)
        QTRY_VERIFY(wfm->isReady());
        QCOMPARE(wfm->getFrameCount(), sv::sv_frame_t(2.0 * rate));
        QVERIFY2(!sv::ModelById::get(oldAudio),
                 "the audio that was swapped out was not released");
        QCOMPARE(layersOnModel(newAudio), 1);
        QCOMPARE(m_window->paneStack()->getPaneCount(), panes);
        QCOMPARE(m_window->paneStack()->getHiddenPaneCount(), 0);
        auto playing = m_window->playSource()->getModels();
        QVERIFY(!playing.count(oldAudio));
        QVERIFY(playing.count(newAudio));
        verifyPlaySourceClean();
        if (QTest::currentTestFailed()) return;

        // The two layers' models come from the new audio now: that is what
        // let the new analyser claim them
        QCOMPARE(sv::ModelById::get(pitchModel)->getSourceModel(), newAudio);
        QCOMPARE(sv::ModelById::get(notesModel)->getSourceModel(), newAudio);

        // Nothing was analysed, then or when the queued calls ran
        QVERIFY(!sv::ModelTransformerFactory::getInstance()
                ->haveRunningTransformers());
        QCoreApplication::processEvents();
        QCOMPARE(m_window->analyser2(), after);
        QVERIFY(!sv::ModelTransformerFactory::getInstance()
                ->haveRunningTransformers());
        QCOMPARE(pitchEvents(pitch).size(), events.size());

        // Colours, the toggles and the take's coverage as they were
        QCOMPARE(colourOf(pitch), colourNamed("Orange"));
        QCOMPARE(colourOf(notes), colourNamed("Bright Purple"));
        QVERIFY(after->isVisible(Analyser::Audio));
        QVERIFY(after->isVisible(Analyser::PitchTrack));
        QVERIFY(after->isVisible(Analyser::Notes));
        QVERIFY(after->isAudible(Analyser::Audio));
        QVERIFY(m_window->playSingingAudioAction()->isChecked());
        auto ranges = m_window->takes()->getCoverage().getRanges();
        QCOMPARE(int(ranges.size()), 1);
        QCOMPARE(ranges[0], coverage[0]);
    }

    // The swapped-in audio is what is heard afterwards, and the audio it
    // replaced is not
    void swap_plays_the_new_audio() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(TestSignals::sine(lowHz, rate,
                                                 int(2 * rate), 0.5)));
        if (QTest::currentTestFailed()) return;

        m_window->loadSingingTrack
            (writeWav(TestSignals::sine(highHz, rate, int(2 * rate), 0.5)));
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser2()), 30000);

        QString error = m_window->doSwapSingingAudio
            (writeWav(TestSignals::sine(swapHz, rate, int(2 * rate), 0.5)));
        QVERIFY2(error.isEmpty(), qPrintable(error));

        m_window->seekTo(0);
        m_window->doPlay();
        QTest::qWait(1500);
        m_window->doPlay();

        auto output = m_window->fake()->getCapturedOutput();
        long start = m_window->fake()->getPlayStartFrame();
        QVERIFY2(start >= 0, "nothing was played");
        size_t from = size_t(start) + size_t(0.3 * rate);
        double swapped = amplitudeAt(output, from, 22050, swapHz);
        double replaced = amplitudeAt(output, from, 22050, highHz);
        QVERIFY2(swapped > 0.05,
                 qPrintable(QString("the audio swapped in is not in the "
                                    "output: amplitude %1").arg(swapped)));
        QVERIFY2(replaced >= 0.0 && replaced < 0.005,
                 qPrintable(QString("the audio swapped out is still in the "
                                    "output, at amplitude %1 (the new audio "
                                    "is at %2)").arg(replaced).arg(swapped)));
    }

    // Closing the session after a swap: the layers the released analyser
    // used to own are deleted by the analyser that claimed them
    void swap_then_close_session() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        m_window->loadSingingTrack(writeWav(tone(highHz, 1.0)));
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser2()), 30000);
        sv::ModelId pitchModel = m_window->analyser2()
            ->getLayer(Analyser::PitchTrack)->getModel();

        QString error = m_window->doSwapSingingAudio(writeWav(tone(lowHz, 1.0)));
        QVERIFY2(error.isEmpty(), qPrintable(error));
        sv::ModelId audio = m_window->analyser2()->getMainModelId();

        m_window->doCloseSession();

        QVERIFY(!m_window->analyser2());
        QVERIFY2(!sv::ModelById::get(audio),
                 "the swapped-in audio outlived the session");
        QVERIFY2(!sv::ModelById::get(pitchModel),
                 "the swapped-over pitch track outlived the session");
        QCOMPARE(m_window->paneStack()->getPaneCount(), 0);
        QCOMPARE(m_window->paneStack()->getHiddenPaneCount(), 0);
        QCOMPARE(m_window->pendingExtraPaneCount(), 0);

        // and the window still works
        openReference(writeWav(tone(highHz, 1.0)));
    }

    // Recording again after a swap.  The layers the first analyser
    // released are deleted while the one that claimed them is alive: what
    // the next take does with them is not the released analyser's business
    void swap_then_record_again() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 4.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 2.0)));
        if (QTest::currentTestFailed()) return;
        int panes = m_window->paneStack()->getPaneCount();

        take(600);
        if (QTest::currentTestFailed()) return;
        QString first = m_window->takes()->getAudioPath();
        QVERIFY(!first.isEmpty());

        // Standing in for the file a splice will write in phase 4c
        QString error = m_window->doSwapSingingAudio(writeWav(tone(lowHz, 2.0)));
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QVERIFY(!pitchEvents(m_window->analyser2()).empty());

        m_window->seekTo(0);
        take(600);
        if (QTest::currentTestFailed()) return;

        QVERIFY(m_window->analyser2());
        QVERIFY(!pitchEvents(m_window->analyser2()).empty());
        QVERIFY(m_window->takes()->getAudioPath() != first);
        QVERIFY(!m_window->recordingLayer());
        QCOMPARE(m_window->paneStack()->getPaneCount(), panes);
        QCOMPARE(m_window->pendingExtraPaneCount(), 0);
        verifyPlaySourceClean();
    }

    // The swap while pYIN is still running on the audio it replaces: the
    // transforms are cancelled before any model changes hands.  A
    // regression guard, a crash is the failure
    void swap_during_analysis() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        m_window->loadSingingTrack(writeWav(tone(highHz, 4.0)));
        QVERIFY2(sv::ModelTransformerFactory::getInstance()
                 ->haveRunningTransformers(),
                 "the race was not set up: no analysis was running when the "
                 "swap started");
        Analyser *before = m_window->analyser2();
        QVERIFY(before);
        sv::Layer *pitch = before->getLayer(Analyser::PitchTrack);
        sv::Layer *notes = before->getLayer(Analyser::Notes);
        QVERIFY(pitch && notes);
        sv::ModelId oldAudio = before->getMainModelId();

        QString error = m_window->doSwapSingingAudio(writeWav(tone(lowHz, 1.0)));
        QVERIFY2(error.isEmpty(), qPrintable(error));

        // The transform threads are gone by the time the swap returns, so
        // nothing writes into the pitch track any more -- whatever pYIN
        // had got to is what stays.  (The factory only strikes a
        // transformer off its list when the event loop next runs)
        auto events = pitchEvents(pitch);
        QTRY_VERIFY_WITH_TIMEOUT(!sv::ModelTransformerFactory::getInstance()
                                 ->haveRunningTransformers(), 10000);
        QTest::qWait(300);
        QCOMPARE(pitchEvents(pitch).size(), events.size());

        Analyser *after = m_window->analyser2();
        QVERIFY(after);
        // Not "after != before": the old analyser has been deleted, and a
        // new one may legitimately be built at the same address (which it
        // is, once another suite has churned the heap first). That the
        // analyser was rebuilt shows in the model it is on, below
        QCOMPARE(after->getLayer(Analyser::PitchTrack), pitch);
        QCOMPARE(after->getLayer(Analyser::Notes), notes);
        QVERIFY(after->getMainModelId() != oldAudio);
        QVERIFY2(!sv::ModelById::get(oldAudio),
                 "the audio that was swapped out was not released");
        QCoreApplication::processEvents();
        verifyPlaySourceClean();
    }

    // Finding 7, the scenario itself: pitch candidates on the reference
    // are still the analyser's after another track has been loaded
    void reference_candidates_survive_load() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 2.0)));
        if (QTest::currentTestFailed()) return;
        Analyser *a = m_window->analyser();

        QString error = a->reAnalyseSelection
            (sv::Selection(sv::sv_frame_t(0.5 * rate),
                           sv::sv_frame_t(1.5 * rate)),
             Analyser::FrequencyRange());
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QTRY_VERIFY_WITH_TIMEOUT(a->haveHigherPitchCandidate(), 30000);

        m_window->loadSingingTrack(writeWav(tone(highHz, 1.0)));
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser2()), 30000);
        QVERIFY2(a->haveHigherPitchCandidate(),
                 "the reference analyser forgot its pitch candidates");

        m_window->doLoadBackgroundMusic(writeWav(tone(highHz, 1.0)));
        QCoreApplication::processEvents();
        QVERIFY2(a->haveHigherPitchCandidate(),
                 "the reference analyser forgot its pitch candidates");
    }

    // Bug 1: the analyser was never told of a layer deleted by someone
    // else, and went on listing deleted pitch candidates
    void candidates_deleted_from_outside() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 2.0)));
        if (QTest::currentTestFailed()) return;
        Analyser *a = m_window->analyser();

        QString error = a->reAnalyseSelection
            (sv::Selection(sv::sv_frame_t(0.5 * rate),
                           sv::sv_frame_t(1.5 * rate)),
             Analyser::FrequencyRange());
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QTRY_VERIFY_WITH_TIMEOUT(a->haveHigherPitchCandidate(), 30000);

        std::vector<sv::Layer *> candidates;
        sv::Pane *pane = a->getPane();
        for (int i = 0; i < pane->getLayerCount(); ++i) {
            sv::Layer *layer = pane->getLayer(i);
            if (layer->getLayerPresentationName() == "candidate") {
                candidates.push_back(layer);
            }
        }
        QVERIFY(!candidates.empty());

        for (sv::Layer *layer : candidates) {
            m_window->document()->deleteLayer(layer, true);
        }
        QVERIFY2(!a->haveHigherPitchCandidate() &&
                 !a->haveLowerPitchCandidate(),
                 "the analyser still lists deleted pitch candidates");

        // The same for one of its own layers
        sv::Layer *notes = a->getLayer(Analyser::Notes);
        QVERIFY(notes);
        m_window->document()->deleteLayer(notes, true);
        QVERIFY2(!a->getLayer(Analyser::Notes),
                 "the analyser still points at its deleted note layer");
    }

    // Pitch candidates are the analyser's own layers: they come and go
    // with no entry in the undo history, an undo leaves them alone, and
    // the next re-analysis deletes them. As undoable layers they could be
    // undone out of the pane while the analyser went on listing them, and
    // the next re-analysis then made a command of each that a later undo
    // crashed on
    void candidates_make_no_undo_entries() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 2.0)));
        if (QTest::currentTestFailed()) return;
        Analyser *a = m_window->analyser();
        sv::Pane *pane = a->getPane();
        auto candidates = [&]() {
            std::vector<QPointer<sv::Layer>> found;
            for (int i = 0; i < pane->getLayerCount(); ++i) {
                sv::Layer *layer = pane->getLayer(i);
                if (layer->getLayerPresentationName() == "candidate") {
                    found.push_back(layer);
                }
            }
            return found;
        };
        sv::CommandHistory::getInstance()->clear();

        std::vector<QPointer<sv::Layer>> earlier;
        for (double start : { 0.5, 0.8 }) {
            QString error = a->reAnalyseSelection
                (sv::Selection(sv::sv_frame_t(start * rate),
                               sv::sv_frame_t((start + 0.7) * rate)),
                 Analyser::FrequencyRange());
            QVERIFY2(error.isEmpty(), qPrintable(error));
            QTRY_VERIFY_WITH_TIMEOUT(a->haveHigherPitchCandidate(), 30000);
            QVERIFY(!candidates().empty());
            for (const QPointer<sv::Layer> &layer : earlier) {
                QVERIFY2(!layer, "a re-analysis left the candidates of the "
                         "one before it alive");
            }
            QString undone = undoOnce();
            QVERIFY2(undone.isEmpty(),
                     qPrintable("the re-analysis left \"" + undone +
                                "\" in the undo history"));
            QVERIFY2(a->haveHigherPitchCandidate() && !candidates().empty(),
                     "an undo took the pitch candidates away");
            earlier = candidates();
        }

        a->clearReAnalysis();
        QVERIFY2(candidates().empty(),
                 "clearing the re-analysis left candidates in the pane");
        for (const QPointer<sv::Layer> &layer : earlier) {
            QVERIFY2(!layer, "clearing the re-analysis left its candidates "
                     "alive");
        }
    }

    // A selection's pitch candidates on the reference are the reference's
    // own analysis run over the selection (Analyser::reAnalyseVoices()).
    // On two voices a fifth apart they hold a voice, where pYIN's own
    // candidates hold the period the voices share, an octave below both
    // (see TestSingingAnalysis::harmony_tracked_in_the_reference_only)
    void reference_candidates_are_its_own_analysis() {
        makeWindow(FakeAudioIO::Config());
        std::vector<float> harmony = tone(330.0, 2.0);
        const std::vector<float> upper = tone(495.0, 2.0);
        for (size_t i = 0; i < harmony.size(); ++i) {
            harmony[i] = 0.5f * (harmony[i] + upper[i]);
        }
        openReference(writeWav(harmony));
        if (QTest::currentTestFailed()) return;
        Analyser *a = m_window->analyser();

        const sv::Selection sel = selectSeconds(0.5, 1.5);
        QVERIFY(!sel.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(a->havePitchCandidatesFor(sel), 30000);

        const std::vector<sv::Layer *> candidates = candidateLayers(a);
        QVERIFY(!candidates.empty());
        const int hops = int((sel.getEndFrame() - sel.getStartFrame()) / hop);
        for (sv::Layer *layer : candidates) {
            int voiced = 0, onAVoice = 0;
            for (double hz : pitchesIn(layer, sel)) {
                ++voiced;
                if (std::abs(TestSignals::centsBetween(hz, 330.0)) < 50.0 ||
                    std::abs(TestSignals::centsBetween(hz, 495.0)) < 50.0) {
                    ++onAVoice;
                }
            }
            QVERIFY2(voiced >= hops * 9 / 10 && onAVoice == voiced,
                     qPrintable(QString("a candidate: %1 pitches in %2 hops, "
                                        "%3 on a voice")
                                .arg(voiced).arg(hops).arg(onAVoice)));
        }
    }

    // Prefer Lower Voice and Prefer Higher Voice put a voice's track
    // into the selection, as one command. The voices are the reference's
    // voice tracks, which its analysis makes as it finishes: until then
    // the two are greyed out and do nothing. A voice put in before then
    // had the analysis's own pitches added on the same frames when it got
    // there: two pitches to a frame, drawn as a zigzag and saved so. On
    // one voice the voice is the track itself, which both put back where
    // the pitches were removed
    void prefer_voice_waits_for_the_analysis() {
        makeWindow(FakeAudioIO::Config());
        m_window->discardModifications();
        QCOMPARE(m_window->openPath(writeWav(tone(lowHz, 60.0)),
                                    MainWindow::ReplaceSession),
                 MainWindow::FileOpenSucceeded);
        Analyser *a = m_window->analyser();
        QTRY_VERIFY_WITH_TIMEOUT(a->getLayer(Analyser::PitchTrack), 30000);
        sv::Layer *pitch = a->getLayer(Analyser::PitchTrack);

        // Near the end, where the analysis has not been yet
        const sv::Selection late = selectSeconds(50.0, 53.0);
        QVERIFY(!late.isEmpty());
        QVERIFY2(!a->haveVoiceTracks(),
                 "the race was not set up: the analysis had finished");
        for (bool lower : { true, false }) {
            QVERIFY(!m_window->preferVoiceAction(lower)->isEnabled());
            m_window->doPreferVoice(lower);
        }

        QTRY_VERIFY_WITH_TIMEOUT(analysed(a) && a->haveVoiceTracks(), 120000);
        auto model = sv::ModelById::getAs<sv::SparseTimeValueModel>
            (pitch->getModel());
        QVERIFY(model);
        std::map<sv::sv_frame_t, int> perFrame;
        for (const sv::Event &e : model->getEventsStartingWithin
                 (late.getStartFrame(),
                  late.getEndFrame() - late.getStartFrame())) {
            ++perFrame[e.getFrame()];
        }
        QVERIFY(!perFrame.empty());
        for (const auto &f : perFrame) {
            QVERIFY2(f.second == 1, qPrintable(QString("frame %1 holds %2 pitches")
                                               .arg(f.first).arg(f.second)));
        }

        for (bool lower : { true, false }) {
            const sv::Selection sel = lower ? selectSeconds(0.5, 1.2) :
                selectSeconds(0.8, 1.5);
            QVERIFY(!sel.isEmpty());
            QVERIFY(m_window->preferVoiceAction(lower)->isEnabled());

            m_window->doClearPitches();
            QVERIFY(pitchesIn(pitch, sel).empty());

            m_window->doPreferVoice(lower);
            QVERIFY(!pitchesIn(pitch, sel).empty());
            for (double hz : pitchesIn(pitch, sel)) {
                QVERIFY2(std::abs(TestSignals::centsBetween(hz, lowHz)) < 50.0,
                         qPrintable(QString("%1 Hz").arg(hz)));
            }

            QCOMPARE(undoOnce(), lower ? QString("Prefer Lower Voice") :
                     QString("Prefer Higher Voice"));
            QVERIFY(pitchesIn(pitch, sel).empty());
        }

        // Greyed out again without a selection
        m_window->clearSelections();
        m_window->doUpdateMenuStates();
        QVERIFY(!m_window->preferVoiceAction(true)->isEnabled());
    }

    // Choose Higher Pitch and Choose Lower Pitch go to the next candidate
    // up or down from what the track holds in the selection, and up or
    // down an octave where there is none: on one voice the only
    // candidate is the track itself
    void choose_pitch_steps_by_pitch() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 2.0)));
        if (QTest::currentTestFailed()) return;
        Analyser *a = m_window->analyser();
        sv::Layer *pitch = a->getLayer(Analyser::PitchTrack);

        const sv::Selection sel = selectSeconds(0.5, 1.5);
        QVERIFY(!sel.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(a->havePitchCandidatesFor(sel), 30000);
        m_window->doTogglePitchCandidates();
        QVERIFY(a->arePitchCandidatesShown());

        auto allNear = [&](double target) {
            std::vector<double> hz = pitchesIn(pitch, sel);
            if (hz.empty()) return false;
            for (double h : hz) {
                if (std::abs(TestSignals::centsBetween(h, target)) >= 50.0) {
                    return false;
                }
            }
            return true;
        };
        QVERIFY(allNear(lowHz));

        // No candidate above the track: an octave up
        m_window->doSwitchPitch(true);
        QVERIFY2(allNear(2 * lowHz), "Choose Higher Pitch went nowhere");
        QCOMPARE(undoOnce(), QString("Choose Higher Octave"));
        QVERIFY(allNear(lowHz));
        m_window->doSwitchPitch(true);
        QVERIFY(allNear(2 * lowHz));

        // From an octave up, the candidate is the next one down
        m_window->doSwitchPitch(false);
        QVERIFY2(allNear(lowHz), "Choose Lower Pitch did not go to the candidate");
        QCOMPARE(undoOnce(), QString("Choose Lower Pitch Candidate"));
        QVERIFY(allNear(2 * lowHz));
    }

    // A selection's candidates are cut from the voice tracks, which the
    // analysis makes as it finishes: a selection made before then has
    // none, and gets them when the tracks are made. One given up in the
    // meantime gets none, and leaves nothing pending; the next has its own
    void candidates_wait_for_the_voice_tracks() {
        makeWindow(FakeAudioIO::Config());
        m_window->discardModifications();
        QCOMPARE(m_window->openPath(writeWav(tone(lowHz, 30.0)),
                                    MainWindow::ReplaceSession),
                 MainWindow::FileOpenSucceeded);
        Analyser *a = m_window->analyser();
        QTRY_VERIFY_WITH_TIMEOUT(a->getLayer(Analyser::PitchTrack), 30000);

        const sv::Selection sel = selectSeconds(1.0, 2.0);
        QVERIFY2(!a->haveVoiceTracks(),
                 "the race was not set up: the analysis had finished");
        QVERIFY(!a->havePitchCandidatesFor(sel));
        QVERIFY(candidateLayers(a).empty());
        QVERIFY2(!a->isReAnalysing(), "a selection's candidates were analysed "
                 "rather than cut from the voice tracks");

        QTRY_VERIFY_WITH_TIMEOUT(analysed(a) && a->haveVoiceTracks(), 60000);
        QTRY_VERIFY_WITH_TIMEOUT(a->havePitchCandidatesFor(sel), 5000);
        QVERIFY(!candidateLayers(a).empty());

        // Analysed again: the voice tracks go with the analysis they were
        // of, and come with the new one
        m_window->discardModifications();
        m_window->doAnalyseNow();
        QVERIFY(!a->haveVoiceTracks());
        QVERIFY(candidateLayers(a).empty());
        const sv::Selection given = selectSeconds(3.0, 4.0);
        QVERIFY(!a->havePitchCandidatesFor(given));
        a->clearReAnalysis();
        m_window->clearSelections();
        QTRY_VERIFY_WITH_TIMEOUT(analysed(a) && a->haveVoiceTracks(), 60000);
        QCoreApplication::processEvents();
        QVERIFY2(candidateLayers(a).empty(),
                 "a selection given up on got its candidates all the same");

        const sv::Selection next = selectSeconds(5.0, 6.0);
        QVERIFY2(a->havePitchCandidatesFor(next),
                 "the candidates were not there at once with the voice tracks");
        QVERIFY(!candidateLayers(a).empty());
    }

    // Over a selection where two voices sing and the track changes voice
    // with their levels, Prefer Lower Voice and Prefer Higher Voice put
    // the one voice in all through, each in one step that an undo takes
    // back; and Choose Higher Pitch and Choose Lower Pitch go from that
    // track to the upper and the lower voice
    void prefer_voice_holds_a_voice_through_a_crossing() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(crossingThird()));
        if (QTest::currentTestFailed()) return;
        Analyser *a = m_window->analyser();
        sv::Layer *pitch = a->getLayer(Analyser::PitchTrack);

        const sv::Selection sel = selectSeconds(0.5, 3.5);
        QVERIFY(!sel.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(a->havePitchCandidatesFor(sel), 60000);

        // The reference follows the louder: both voices, each a while
        const std::vector<double> strongest = pitchesIn(pitch, sel);
        const int hops = int((sel.getEndFrame() - sel.getStartFrame()) / hop);
        QVERIFY(int(strongest.size()) >= hops * 9 / 10);
        QVERIFY2(shareNear(strongest, lowHz) > 0.3 && shareNear(strongest, thirdHz) > 0.3,
                 qPrintable(QString("the strongest: %1 on the lower, %2 on the upper")
                            .arg(shareNear(strongest, lowHz))
                            .arg(shareNear(strongest, thirdHz))));

        for (bool lower : { true, false }) {
            m_window->doPreferVoice(lower);
            const std::vector<double> preferred = pitchesIn(pitch, sel);
            const double share = shareNear(preferred, lower ? lowHz : thirdHz);
            QVERIFY2(share >= 0.9 && int(preferred.size()) >= hops * 9 / 10,
                     qPrintable(QString("prefer %1: %2 of %3 pitches on it")
                                .arg(lower ? "lower" : "higher").arg(share)
                                .arg(preferred.size())));
            QCOMPARE(undoOnce(), lower ? QString("Prefer Lower Voice") :
                     QString("Prefer Higher Voice"));
            QVERIFY(pitchesIn(pitch, sel) == strongest);
        }

        m_window->doTogglePitchCandidates();
        QVERIFY(a->arePitchCandidatesShown());
        for (bool up : { true, false }) {
            m_window->doSwitchPitch(up);
            const double share = shareNear(pitchesIn(pitch, sel), up ? thirdHz : lowHz);
            QVERIFY2(share >= 0.9, qPrintable(QString("choose %1: %2 on it")
                                              .arg(up ? "higher" : "lower").arg(share)));
            QCOMPARE(undoOnce(), up ? QString("Choose Higher Pitch Candidate") :
                     QString("Choose Lower Pitch Candidate"));
        }
    }

    // Analysis > Voice to Follow: with the lower voice chosen, the
    // reference analysed again follows the lower voice through the
    // crossing, where the strongest, the default, changes voice. The
    // choice is kept as the other analysis options are, analyses nothing
    // by itself, and Reset Options to Defaults takes it back
    void voice_to_follow_lower() {
        makeWindow(FakeAudioIO::Config());
        QVERIFY(!m_window->followingLowerChecked());
        openReference(writeWav(crossingThird()));
        if (QTest::currentTestFailed()) return;
        Analyser *a = m_window->analyser();
        const sv::Selection whole(sv::sv_frame_t(0.5 * rate),
                                  sv::sv_frame_t(3.5 * rate));
        const std::vector<double> strongest =
            pitchesIn(a->getLayer(Analyser::PitchTrack), whole);
        QVERIFY(shareNear(strongest, lowHz) < 0.7);

        m_window->doChooseVoiceToFollow(true);
        QVERIFY(m_window->followingLowerChecked());
        QCOMPARE(QSettings().value("Analyser/voice-to-follow").toInt(),
                 int(Analyser::FollowLower));
        QCOMPARE(Analyser::voiceToFollow(m_window->songAnalysis()),
                 int(Analyser::FollowLower));
        QVERIFY(pitchesIn(a->getLayer(Analyser::PitchTrack), whole) == strongest);

        m_window->discardModifications();
        m_window->doAnalyseNow();
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser()), 60000);
        a = m_window->analyser();
        const std::vector<double> lower =
            pitchesIn(a->getLayer(Analyser::PitchTrack), whole);
        QVERIFY2(shareNear(lower, lowHz) >= 0.9,
                 qPrintable(QString("following the lower: %1 on it")
                            .arg(shareNear(lower, lowHz))));

        m_window->doResetAnalyseOptions();
        QVERIFY(!m_window->followingLowerChecked());
        QCOMPARE(Analyser::voiceToFollow(m_window->songAnalysis()),
                 int(Analyser::FollowStrongest));
        QCOMPARE(Analyser::voiceToFollow(Analyser::getUserAnalysisSettings()),
                 int(Analyser::FollowStrongest));

        // Only what the menu offers: the higher voice, which the fork
        // follows but the menu does not offer, reads as the strongest
        QSettings().setValue("Analyser/voice-to-follow", int(Analyser::FollowHigher));
        QCOMPARE(Analyser::voiceToFollow(Analyser::getUserAnalysisSettings()),
                 int(Analyser::FollowStrongest));
    }

    // The reference's analysis makes its voice tracks in the same run:
    // the lower and the higher hold their voices through the crossing,
    // where the strongest, which the pitch track follows, changes voice;
    // a selection's candidates are those tracks within it, there at once
    void voice_tracks_are_the_analysis_voices() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(crossingThird()));
        if (QTest::currentTestFailed()) return;
        Analyser *a = m_window->analyser();
        QTRY_VERIFY_WITH_TIMEOUT(a->haveVoiceTracks(), 5000);
        const VoiceTracks &tracks = a->getVoiceTracks();
        const sv::Selection whole(sv::sv_frame_t(0.5 * rate),
                                  sv::sv_frame_t(3.5 * rate));
        auto hzOf = [&](VoiceTracks::Voice voice) {
            std::vector<double> hz;
            for (const auto &p : tracks.within(voice, whole.getStartFrame(),
                                               whole.getEndFrame())) {
                hz.push_back(p.hz);
            }
            return hz;
        };
        const int hops = int((whole.getEndFrame() - whole.getStartFrame()) / hop);
        QVERIFY(int(hzOf(VoiceTracks::Lower).size()) >= hops * 9 / 10);
        QVERIFY2(shareNear(hzOf(VoiceTracks::Lower), lowHz) >= 0.9,
                 qPrintable(QString::number(shareNear(hzOf(VoiceTracks::Lower), lowHz))));
        QVERIFY2(shareNear(hzOf(VoiceTracks::Higher), thirdHz) >= 0.9,
                 qPrintable(QString::number(shareNear(hzOf(VoiceTracks::Higher), thirdHz))));
        // The pitch track a frame once: fixed-lag decoding gives one frame
        // near the end twice (voices_put_in_once_a_frame())
        std::vector<double> track;
        {
            auto model = sv::ModelById::getAs<sv::SparseTimeValueModel>
                (a->getLayer(Analyser::PitchTrack)->getModel());
            QVERIFY(model);
            sv::sv_frame_t last = -1;
            for (const sv::Event &e : model->getEventsStartingWithin
                     (whole.getStartFrame(),
                      whole.getEndFrame() - whole.getStartFrame())) {
                if (!(e.getValue() > 0) || e.getFrame() == last) continue;
                last = e.getFrame();
                track.push_back(e.getValue());
            }
        }
        QVERIFY2(hzOf(VoiceTracks::Strongest) == track,
                 "the strongest voice's track is not the pitch track that "
                 "follows it");

        const sv::Selection sel = selectSeconds(0.5, 3.5);
        QVERIFY2(a->havePitchCandidatesFor(sel),
                 "the candidates were not there at once");
        QCOMPARE(int(candidateLayers(a).size()), 3);
    }

    // The voices of a selection are the whole song's analysis's: with
    // all the context its follower's gate needs (two seconds and a
    // second each way), where a harmony comes in, and its level floor
    // (ten seconds back), over an echo tail. A selection analysed over
    // itself and a quarter of a second had neither, and put the upper
    // voice in for the lower, and voiced the tail the analysis left out
    void voices_see_the_whole_song() {
        makeWindow(FakeAudioIO::Config());
        {
            std::vector<float> upper = tone(thirdHz, 5.0), lower = tone(lowHz, 5.0);
            std::vector<float> m(upper.size());
            for (size_t i = 0; i < m.size(); ++i) {
                const bool both = double(i) / rate >= 3.0;
                m[i] = 0.6f * upper[i] + (both ? 0.3f * lower[i] : 0.0f);
            }
            m_window->doChooseVoiceToFollow(true);
            openReference(writeWav(m));
            if (QTest::currentTestFailed()) return;
        }
        Analyser *a = m_window->analyser();
        QTRY_VERIFY_WITH_TIMEOUT(a->haveVoiceTracks(), 5000);
        sv::Layer *pitch = a->getLayer(Analyser::PitchTrack);
        const sv::Selection harmony(sv::sv_frame_t(3.1 * rate),
                                    sv::sv_frame_t(3.5 * rate));
        const double wholeFile = shareNear(pitchesIn(pitch, harmony), lowHz);
        QVERIFY(wholeFile >= 0.9);
        selectSeconds(2.5, 3.5);
        m_window->doPreferVoice(true);
        const double preferred = shareNear(pitchesIn(pitch, harmony), lowHz);
        QVERIFY2(preferred >= 0.9,
                 qPrintable(QString("Prefer Lower Voice where the harmony comes "
                                    "in: %1 on the lower, the analysis had %2")
                            .arg(preferred).arg(wholeFile)));

        m_window->doChooseVoiceToFollow(false);
        {
            std::vector<float> loud = tone(lowHz, 2.0), quiet = tone(lowHz, 1.5);
            for (float &x : quiet) x *= 0.1f;
            loud.insert(loud.end(), quiet.begin(), quiet.end());
            openReference(writeWav(loud));
            if (QTest::currentTestFailed()) return;
        }
        a = m_window->analyser();
        QTRY_VERIFY_WITH_TIMEOUT(a->haveVoiceTracks(), 5000);
        pitch = a->getLayer(Analyser::PitchTrack);
        const sv::Selection tail = selectSeconds(2.3, 3.4);
        const size_t before = pitchesIn(pitch, tail).size();
        m_window->doPreferVoice(true);
        const size_t after = pitchesIn(pitch, tail).size();
        QVERIFY2(after <= before + 5,
                 qPrintable(QString("Prefer Lower Voice voiced %1 frames of a "
                                    "tail the analysis left at %2")
                            .arg(after).arg(before)));
    }

    // With the voice tracks the whole song's, Prefer Lower Voice and
    // Prefer Higher Voice put the voice into every selection, each as the
    // song's analysis has it there
    void prefer_voice_in_every_selection() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(crossingThird()));
        if (QTest::currentTestFailed()) return;
        Analyser *a = m_window->analyser();
        QTRY_VERIFY_WITH_TIMEOUT(a->haveVoiceTracks(), 5000);
        sv::Layer *pitch = a->getLayer(Analyser::PitchTrack);
        m_window->clearSelections();
        const sv::Selection first(sv::sv_frame_t(0.5 * rate), sv::sv_frame_t(1.5 * rate));
        const sv::Selection second(sv::sv_frame_t(2.5 * rate), sv::sv_frame_t(3.5 * rate));
        m_window->selectRange(first.getStartFrame(), first.getEndFrame());
        m_window->selectRange(second.getStartFrame(), second.getEndFrame());
        QCOMPARE(int(m_window->selections().size()), 2);
        // The strongest is the upper in the first and the lower in the
        // second
        QVERIFY(shareNear(pitchesIn(pitch, first), thirdHz) >= 0.9);
        QVERIFY(shareNear(pitchesIn(pitch, second), lowHz) >= 0.9);

        m_window->doPreferVoice(false);
        QVERIFY(shareNear(pitchesIn(pitch, first), thirdHz) >= 0.9);
        QVERIFY2(shareNear(pitchesIn(pitch, second), thirdHz) >= 0.9,
                 "Prefer Higher Voice left the second selection alone");
        QCOMPARE(undoOnce(), QString("Prefer Higher Voice"));
        QVERIFY(shareNear(pitchesIn(pitch, second), lowHz) >= 0.9);

        m_window->doPreferVoice(true);
        QVERIFY(shareNear(pitchesIn(pitch, first), lowHz) >= 0.9);
        QVERIFY(shareNear(pitchesIn(pitch, second), lowHz) >= 0.9);
    }

    // Of a voice's track and the strongest's that are the same line in a
    // selection, the voice's is the candidate kept: the strongest's may
    // leave the voice for a moment where the other is louder. From the
    // upper voice, Choose Lower Pitch then goes to the lower voice all
    // through, not to the strongest's line with its jump in it
    void candidates_keep_a_voice_over_the_strongest() {
        makeWindow(FakeAudioIO::Config());
        std::vector<float> lower = tone(lowHz, 6.0), upper = tone(thirdHz, 6.0);
        std::vector<float> m(lower.size());
        for (size_t i = 0; i < m.size(); ++i) {
            const double t = double(i) / rate;
            const bool swapped = (t >= 2.9 && t < 3.15);
            m[i] = (swapped ? 0.25f : 0.6f) * lower[i] + (swapped ? 0.6f : 0.25f) * upper[i];
        }
        openReference(writeWav(m));
        if (QTest::currentTestFailed()) return;
        Analyser *a = m_window->analyser();
        QTRY_VERIFY_WITH_TIMEOUT(a->haveVoiceTracks(), 5000);
        sv::Layer *pitch = a->getLayer(Analyser::PitchTrack);
        const sv::Selection jump(sv::sv_frame_t(2.93 * rate), sv::sv_frame_t(3.12 * rate));

        // The strongest, the track, jumps to the upper voice
        QVERIFY(shareNear(pitchesIn(pitch, jump), thirdHz) >= 0.5);

        const sv::Selection sel = selectSeconds(1.5, 4.5);
        QVERIFY(a->havePitchCandidatesFor(sel));
        m_window->doTogglePitchCandidates();
        QVERIFY(a->arePitchCandidatesShown());
        m_window->doSwitchPitch(true);
        QVERIFY(shareNear(pitchesIn(pitch, sel), thirdHz) >= 0.9);
        m_window->doSwitchPitch(false);
        QVERIFY2(shareNear(pitchesIn(pitch, jump), lowHz) >= 0.9,
                 qPrintable(QString("Choose Lower Pitch from the upper voice: "
                                    "%1 on the lower where the strongest jumps")
                            .arg(shareNear(pitchesIn(pitch, jump), lowHz))));
        QVERIFY(shareNear(pitchesIn(pitch, sel), lowHz) >= 0.9);

        // and Prefer Lower Voice takes the jump out
        undoOnce();
        undoOnce();
        QVERIFY(shareNear(pitchesIn(pitch, jump), thirdHz) >= 0.5);
        m_window->doPreferVoice(true);
        QVERIFY(shareNear(pitchesIn(pitch, jump), lowHz) >= 0.9);
    }

    // Choose Higher Pitch with the candidates shown, but not there yet --
    // the analysis is still making the voice tracks -- does nothing: the
    // step would have been to a voice. It went up an octave
    void choose_pitch_waits_for_the_candidates() {
        makeWindow(FakeAudioIO::Config());
        m_window->discardModifications();
        QCOMPARE(m_window->openPath(writeWav(tone(lowHz, 60.0)),
                                    MainWindow::ReplaceSession),
                 MainWindow::FileOpenSucceeded);
        Analyser *a = m_window->analyser();
        QTRY_VERIFY_WITH_TIMEOUT(a->getLayer(Analyser::PitchTrack), 30000);
        sv::Layer *pitch = a->getLayer(Analyser::PitchTrack);
        const sv::Selection sel(sv::sv_frame_t(1.0 * rate), sv::sv_frame_t(2.0 * rate));
        QTRY_VERIFY_WITH_TIMEOUT(int(pitchesIn(pitch, sel).size()) >=
                                 int(1.0 * rate / hop) * 9 / 10, 30000);
        QVERIFY2(!a->haveVoiceTracks(),
                 "the race was not set up: the analysis had finished");
        QCOMPARE(selectSeconds(1.0, 2.0), sel);
        m_window->doTogglePitchCandidates();
        QVERIFY(a->arePitchCandidatesShown());
        QVERIFY(!a->havePitchCandidatesFor(sel));
        const std::vector<double> before = pitchesIn(pitch, sel);
        m_window->doSwitchPitch(true);
        QVERIFY2(pitchesIn(pitch, sel) == before,
                 "Choose Higher Pitch moved the pitches before the candidates "
                 "were there");
        QTRY_VERIFY_WITH_TIMEOUT(analysed(a) && a->haveVoiceTracks(), 120000);
    }

    // The candidates are of the first selection: with a second one made
    // with Ctrl, Choose Lower Pitch changes the first and leaves the
    // second as it is. It took the second's pitches out and put none in
    void choose_pitch_leaves_other_selections() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(crossingThird()));
        if (QTest::currentTestFailed()) return;
        Analyser *a = m_window->analyser();
        QTRY_VERIFY_WITH_TIMEOUT(a->haveVoiceTracks(), 5000);
        sv::Layer *pitch = a->getLayer(Analyser::PitchTrack);
        m_window->clearSelections();
        const sv::Selection first(sv::sv_frame_t(0.5 * rate), sv::sv_frame_t(1.5 * rate));
        const sv::Selection second(sv::sv_frame_t(2.5 * rate), sv::sv_frame_t(3.5 * rate));
        m_window->selectRange(first.getStartFrame(), first.getEndFrame());
        m_window->selectRange(second.getStartFrame(), second.getEndFrame());
        QCOMPARE(int(m_window->selections().size()), 2);
        QVERIFY(a->havePitchCandidatesFor(first));
        m_window->doTogglePitchCandidates();
        const std::vector<double> secondBefore = pitchesIn(pitch, second);
        QVERIFY(!secondBefore.empty());
        m_window->doSwitchPitch(false);
        QVERIFY(shareNear(pitchesIn(pitch, first), lowHz) >= 0.9);
        QVERIFY2(pitchesIn(pitch, second) == secondBefore,
                 qPrintable(QString("Choose Lower Pitch left %1 of the second "
                                    "selection's %2 pitches")
                            .arg(pitchesIn(pitch, second).size())
                            .arg(secondBefore.size())));
    }

    // One pitch to a frame, whatever a voice is put in from: fixed-lag
    // decoding gives one frame twice, a hundred hops before the end of a
    // run, which the voice tracks keep once
    void voices_put_in_once_a_frame() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(crossingThird()));
        if (QTest::currentTestFailed()) return;
        Analyser *a = m_window->analyser();
        QTRY_VERIFY_WITH_TIMEOUT(a->haveVoiceTracks(), 5000);
        sv::Layer *pitch = a->getLayer(Analyser::PitchTrack);
        auto onceAFrame = [&](sv::Layer *layer, sv::Selection s) {
            auto model = sv::ModelById::getAs<sv::SparseTimeValueModel>(layer->getModel());
            if (!model) return false;
            std::set<sv::sv_frame_t> frames;
            for (const sv::Event &e : model->getEventsStartingWithin
                     (s.getStartFrame(), s.getEndFrame() - s.getStartFrame())) {
                if (!frames.insert(e.getFrame()).second) return false;
            }
            return !frames.empty();
        };
        const sv::Selection sel = selectSeconds(2.0, 4.0);
        for (sv::Layer *layer : candidateLayers(a)) {
            QVERIFY(onceAFrame(layer, sel));
        }
        m_window->doTogglePitchCandidates();
        m_window->doSwitchPitch(true);
        QVERIFY(onceAFrame(pitch, sel));
        m_window->doPreferVoice(true);
        QVERIFY(onceAFrame(pitch, sel));
        m_window->doPreferVoice(false);
        QVERIFY(onceAFrame(pitch, sel));
    }

    // A song's session keeps the voice tracks, and opening it brings them
    // back at once, as they were. A session saved before they were kept
    // has them made again when it is opened, in a run of their own that
    // leaves the pitch track as the session had it, edits and all
    void session_keeps_the_voice_tracks() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(crossingThird()));
        if (QTest::currentTestFailed()) return;
        Analyser *a = m_window->analyser();
        QTRY_VERIFY_WITH_TIMEOUT(a->haveVoiceTracks(), 5000);
        const VoiceTracks made = a->getVoiceTracks();
        // The file has seven significant figures: the frames as they were,
        // the pitches within a hundredth of a cent
        auto asMade = [&](const VoiceTracks &read) {
            if (!read.isComplete()) return false;
            for (int v = 0; v < VoiceTracks::voiceCount; ++v) {
                const VoiceTracks::Track &x = read.get(VoiceTracks::Voice(v));
                const VoiceTracks::Track &y = made.get(VoiceTracks::Voice(v));
                if (x.size() != y.size()) return false;
                for (size_t i = 0; i < x.size(); ++i) {
                    if (x[i].frame != y[i].frame ||
                        std::abs(1200 * std::log2(x[i].hz / y[i].hz)) >= 0.01) {
                        return false;
                    }
                }
            }
            return true;
        };
        const sv::Selection edited = selectSeconds(1.0, 1.5);
        m_window->doClearPitches();
        QVERIFY(pitchesIn(a->getLayer(Analyser::PitchTrack), edited).empty());
        const QString session = m_dir.filePath
            (QString("session-%1.ton").arg(++m_fileCounter));
        QVERIFY(m_window->saveSessionFile(session));

        m_window->doCloseSession();
        QVERIFY(!m_window->analyser()->haveVoiceTracks());
        m_window->discardModifications();
        QCOMPARE(m_window->openPath(session, MainWindow::ReplaceSession),
                 MainWindow::FileOpenSucceeded);
        a = m_window->analyser();
        QVERIFY2(a->haveVoiceTracks() && !a->isMakingVoiceTracks(),
                 "the session's voice tracks were not there when it opened");
        QVERIFY(asMade(a->getVoiceTracks()));
        QTRY_VERIFY_WITH_TIMEOUT(analysed(a), 30000);
        QVERIFY(pitchesIn(a->getLayer(Analyser::PitchTrack), edited).empty());

        QString error = removeFromSession(session, "<voicetracks>", "</voicetracks>");
        QVERIFY2(error.isEmpty(), qPrintable(error));
        m_window->doCloseSession();
        m_window->discardModifications();
        QCOMPARE(m_window->openPath(session, MainWindow::ReplaceSession),
                 MainWindow::FileOpenSucceeded);
        a = m_window->analyser();
        QVERIFY2(!a->haveVoiceTracks() && a->isMakingVoiceTracks(),
                 "a session without voice tracks did not have them made");
        QTRY_VERIFY_WITH_TIMEOUT(analysed(a) && a->haveVoiceTracks(), 30000);
        QVERIFY2(a->getVoiceTracks() == made,
                 "the voice tracks made again are not those of the analysis");
        QVERIFY2(pitchesIn(a->getLayer(Analyser::PitchTrack), edited).empty(),
                 "making the voice tracks changed the session's pitch track");
    }

    // A layer creation still running when its document is deleted reports
    // to nobody: the layers it would have given its handler were the
    // document's, and went with it, and the handler may have gone too
    // (svapp's Document::createDerivedLayersAsync()). It called the
    // handler, which deleted the layers again through the deleted document
    void document_deleted_during_a_layer_creation() {
        struct Handler : public sv::Document::LayerCreationHandler {
            int calls = 0;
            void layersCreated(sv::Document::LayerCreationAsyncHandle,
                               std::vector<sv::Layer *>,
                               std::vector<sv::Layer *>) override {
                ++calls;
            }
        } handler;
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 30.0)));
        if (QTest::currentTestFailed()) return;
        sv::Transform t = sv::TransformFactory::getInstance()->getDefaultTransformFor
            ("vamp:pyin:pyin:smoothedpitchtrack", rate);
        t.setStepSize(hop);
        t.setBlockSize(2048);
        m_window->document()->createDerivedLayersAsync
            ({ t }, m_window->analyser()->getMainModelId(), &handler);
        QVERIFY2(sv::ModelTransformerFactory::getInstance()->haveRunningTransformers(),
                 "the race was not set up: the transform had finished");
        m_window->doCloseSession();
        QTRY_VERIFY_WITH_TIMEOUT(!sv::ModelTransformerFactory::getInstance()
                                 ->haveRunningTransformers(), 60000);
        QTest::qWait(200);
        QCOMPARE(handler.calls, 0);
    }

    // The re-analysis of a frequency range (a box drawn on the
    // spectrogram) still on its way when the song is closed: cancelled
    // and forgotten, as the document will tell it nothing more. A handle
    // kept was left pending for good, and the next re-analysis cancelled
    // a creation that had gone
    void closing_forgets_a_re_analysis_on_its_way() {
        if (!sv::TransformFactory::getInstance()->haveTransform
            ("vamp:chp:constrainedharmonicpeak:peak")) {
            QSKIP("the CHP plugin is not built beside the tests");
        }
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 30.0)));
        if (QTest::currentTestFailed()) return;
        Analyser *a = m_window->analyser();
        QString error = a->reAnalyseSelection
            (sv::Selection(sv::sv_frame_t(0.5 * rate), sv::sv_frame_t(29.5 * rate)),
             Analyser::FrequencyRange(150, 300));
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QVERIFY(a->isReAnalysing());
        m_window->doCloseSession();
        QVERIFY2(!a->isReAnalysing(), "the closed song's re-analysis is still "
                 "pending");
        QTRY_VERIFY_WITH_TIMEOUT(!sv::ModelTransformerFactory::getInstance()
                                 ->haveRunningTransformers(), 60000);

        openReference(writeWav(tone(lowHz, 2.0)));
        if (QTest::currentTestFailed()) return;
        a = m_window->analyser();
        error = a->reAnalyseSelection
            (sv::Selection(sv::sv_frame_t(0.5 * rate), sv::sv_frame_t(1.5 * rate)),
             Analyser::FrequencyRange(150, 300));
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QTRY_VERIFY_WITH_TIMEOUT(!a->isReAnalysing(), 30000);
    }

    // A song's session keeps the analysis options its reference was
    // analysed with, and opening it brings them back without writing a
    // setting: the menu shows them, and Analyse Now and a take's
    // analysis use them, while a new song starts from the user's.
    // Options chosen after the analysis, and not analysed with, are the
    // user's and the song's, but not what the session keeps
    void session_keeps_its_analysis_options() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(crossingThird()));
        if (QTest::currentTestFailed()) return;
        const sv::Selection whole(sv::sv_frame_t(0.5 * rate),
                                  sv::sv_frame_t(3.5 * rate));
        auto lowerShare = [&]() {
            return shareNear(pitchesIn(m_window->analyser()->getLayer
                                       (Analyser::PitchTrack), whole), lowHz);
        };

        // Analysed following the lower voice, keeping short notes
        m_window->doChooseVoiceToFollow(true);
        m_window->doChooseAnalysisOption("prune-analysis", false);
        m_window->discardModifications();
        m_window->doAnalyseNow();
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser()), 60000);
        const AnalysisSettings::Values analysedWith = m_window->songAnalysis();
        QCOMPARE(Analyser::voiceToFollow(analysedWith), int(Analyser::FollowLower));
        QCOMPARE(analysedWith.at("prune-analysis"), QVariant(false));
        const QString session = m_dir.filePath
            (QString("session-%1.ton").arg(++m_fileCounter));
        QVERIFY(m_window->saveSessionFile(session));

        // Chosen since, and saved, but not analysed with
        m_window->doChooseVoiceToFollow(false);
        m_window->doChooseAnalysisOption("prune-analysis", true);
        const AnalysisSettings::Values users = Analyser::getUserAnalysisSettings();
        QCOMPARE(Analyser::voiceToFollow(users), int(Analyser::FollowStrongest));
        QCOMPARE(users.at("prune-analysis"), QVariant(true));
        QVERIFY(m_window->songAnalysis() == users);
        const QString chosenSince = m_dir.filePath
            (QString("session-%1.ton").arg(++m_fileCounter));
        QVERIFY(m_window->saveSessionFile(chosenSince));
        AnalysisSettings::Stored stored = AnalysisSettings::read
            (chosenSince, Analyser::getAnalysisSettings());
        QVERIFY(stored.found);
        QVERIFY2(stored.values == analysedWith,
                 "the session keeps options its reference was not analysed with");

        // Opened: the session's options, which the settings do not hear of
        const auto before = allSettings();
        reopenSession(session);
        if (QTest::currentTestFailed()) return;
        QVERIFY(m_window->songAnalysis() == analysedWith);
        QVERIFY(m_window->followingLowerChecked());
        QVERIFY(!m_window->analysisOptionAction("prune-analysis")->isChecked());
        QVERIFY(lowerShare() >= 0.9);
        QCOMPARE(settingsChangedByOpening(before), QStringList());

        // Analyse Now gives the same line, though the user's settings
        // would follow the strongest voice
        m_window->discardModifications();
        m_window->doAnalyseNow();
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser()), 60000);
        QVERIFY2(lowerShare() >= 0.9,
                 qPrintable(QString("Analyse Now on the session: %1 on the lower")
                            .arg(lowerShare())));
        QCOMPARE(settingsChangedByOpening(before), QStringList());

        // A take of the song is analysed with the song's options
        m_window->seekTo(0);
        take(600);
        if (QTest::currentTestFailed()) return;
        QVERIFY(m_window->analyser2());
        QVERIFY2(m_window->analyser2()->getAnalysisOptions() == analysedWith,
                 "the take is analysed with options other than the song's");

        // The session saved with options chosen since opens with those of
        // its analysis
        reopenSession(chosenSince);
        if (QTest::currentTestFailed()) return;
        QVERIFY(m_window->songAnalysis() == analysedWith);
        QVERIFY(m_window->followingLowerChecked());

        // A new song starts from the user's, and so does a window with no
        // song in it
        openReference(writeWav(crossingThird()));
        if (QTest::currentTestFailed()) return;
        QVERIFY(m_window->songAnalysis() == users);
        QVERIFY(!m_window->followingLowerChecked());
        QVERIFY(m_window->analysisOptionAction("prune-analysis")->isChecked());
        QVERIFY(lowerShare() < 0.7);
        reopenSession(session);
        if (QTest::currentTestFailed()) return;
        m_window->doCloseSession();
        QVERIFY(m_window->songAnalysis() == users);
        QVERIFY(!m_window->followingLowerChecked());
    }

    // A session saved before the analysis options were kept: nothing is
    // known of how its reference was analysed, so it opens with the
    // user's options and is saved again without any, until it is
    // analysed again
    void session_without_analysis_options() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;
        const QString session = m_dir.filePath
            (QString("session-%1.ton").arg(++m_fileCounter));
        QVERIFY(m_window->saveSessionFile(session));
        QVERIFY(AnalysisSettings::read(session, Analyser::getAnalysisSettings()).found);
        QString stripped = removeAnalysisElement(session);
        QVERIFY2(stripped == "", qPrintable(stripped));
        QVERIFY(!AnalysisSettings::read(session, Analyser::getAnalysisSettings()).found);

        m_window->doChooseVoiceToFollow(true);
        m_window->doChooseAnalysisOption("onset-analysis", false);
        const AnalysisSettings::Values users = Analyser::getUserAnalysisSettings();
        reopenSession(session);
        if (QTest::currentTestFailed()) return;
        QVERIFY(m_window->songAnalysis() == users);
        QVERIFY(m_window->followingLowerChecked());
        QVERIFY(!m_window->analysisOptionAction("onset-analysis")->isChecked());

        const QString again = m_dir.filePath
            (QString("session-%1.ton").arg(++m_fileCounter));
        QVERIFY(m_window->saveSessionFile(again));
        QVERIFY2(!AnalysisSettings::read(again, Analyser::getAnalysisSettings()).found,
                 "options the reference was not analysed with were saved as its own");

        m_window->discardModifications();
        m_window->doAnalyseNow();
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser()), 30000);
        QVERIFY(m_window->saveSessionFile(again));
        AnalysisSettings::Stored stored =
            AnalysisSettings::read(again, Analyser::getAnalysisSettings());
        QVERIFY(stored.found);
        QVERIFY(stored.values == users);
    }

    void load_background_music() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;
        int panes = m_window->paneStack()->getPaneCount();
        int rulerPaneLayers = m_window->paneStack()->getPane(1)->getLayerCount();
        QSignalSpy refSetUp(m_window->analyser(), SIGNAL(layersChanged()));
        QVERIFY(refSetUp.isValid());

        m_window->doLoadBackgroundMusic(writeWav(tone(highHz, 1.0)));
        QCoreApplication::processEvents();
        QCOMPARE(int(refSetUp.count()), 0);
        QVERIFY(m_window->isDocumentModified());

        sv::ModelId music = m_window->backgroundMusicModelId();
        QVERIFY(!music.isNone());
        QVERIFY(sv::ModelById::get(music));
        QVERIFY(m_window->backgroundMusicLayer());
        QVERIFY(paneHasLayer(0, m_window->backgroundMusicLayer()));
        QCOMPARE(layersOnModel(music), 1);
        auto params = m_window->backgroundMusicLayer()->getPlayParameters();
        QVERIFY(params && params->isPlayAudible());

        QVERIFY2(!m_window->analyser2(),
                 "the background music was analysed as a singing track");
        QCOMPARE(m_window->paneStack()->getPaneCount(), panes);
        QCOMPARE(m_window->paneStack()->getPane(1)->getLayerCount(),
                 rulerPaneLayers);
    }

    // Only after a session load is the shared ruler put into the extra
    // pane, so only here does pruning that pane touch it. The take
    // afterwards is what used to read the freed ruler.
    void load_singing_track_after_session() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        reopenAsSession();
        if (QTest::currentTestFailed()) return;

        m_window->loadSingingTrack(writeWav(tone(highHz, 1.0)));
        verifyRulerIntact();
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser2()), 30000);

        take(600);
        if (QTest::currentTestFailed()) return;
        verifyRulerIntact();
    }

    void load_background_music_after_session() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        reopenAsSession();
        if (QTest::currentTestFailed()) return;

        m_window->doLoadBackgroundMusic(writeWav(tone(highHz, 1.0)));
        verifyRulerIntact();
        if (QTest::currentTestFailed()) return;
        QVERIFY(m_window->backgroundMusicLayer());

        take(600);
        if (QTest::currentTestFailed()) return;
        verifyRulerIntact();
    }

    // Saved with the session and found again when it is opened, beside
    // the session's take and not taken for its audio: hidden, heard at the
    // level and pan it was saved at, and muted if it was muted
    void background_music_session_round_trip() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 1.5)));
        if (QTest::currentTestFailed()) return;

        take(600);
        if (QTest::currentTestFailed()) return;

        QString music = writeWav(tone(highHz, 1.0));
        m_window->doLoadBackgroundMusic(music);
        QVERIFY(m_window->backgroundMusicLayer());

        // A notch of the level control, as a click leaves it, and the pan
        // half left
        sv::LevelPanToolButton *levelPan = m_window->backgroundMusicLevelPan();
        levelPan->setLevel(0.3f);
        emit levelPan->panChanged(-0.5f);
        auto params = m_window->backgroundMusicLayer()->getPlayParameters();
        QVERIFY(params);
        float gain = params->getPlayGain();
        QVERIFY2(gain > 0.f && gain < 0.9f, qPrintable(QString::number(gain)));
        QCOMPARE(params->getPlayPan(), -0.5f);
        QVERIFY(params->isPlayAudible());

        QString session = m_dir.filePath("background-music.ton");
        QVERIFY(m_window->saveSessionFile(session));
        QString takePath = m_window->takes()->getAudioPath();
        reopenSession(session);
        if (QTest::currentTestFailed()) return;

        // The same file, with the one layer that holds it, in pane 0 and
        // hidden, and in the play source
        sv::WaveformLayer *layer = m_window->backgroundMusicLayer();
        QVERIFY2(layer, "the background music of the session was not adopted");
        sv::ModelId model = m_window->backgroundMusicModelId();
        QCOMPARE(layer->getModel(), model);
        QVERIFY(model != m_window->mainModelId());
        auto wave = sv::ModelById::getAs<sv::WaveFileModel>(model);
        QVERIFY(wave);
        QCOMPARE(QFileInfo(wave->getLocation()).canonicalFilePath(),
                 QFileInfo(music).canonicalFilePath());
        QVERIFY(paneHasLayer(0, layer));
        QVERIFY(layer->isLayerDormant(m_window->paneStack()->getPane(0)));
        QCOMPARE(layersOnModel(model), 1);
        QCOMPARE(backgroundMusicLayersInDocument(), 1);
        QVERIFY(m_window->playSource()->getModels().count(model));
        verifyPlaySourceClean();

        params = layer->getPlayParameters();
        QVERIFY(params);
        QVERIFY(params->isPlayAudible());
        QVERIFY(std::fabs(params->getPlayGain() - gain) < 1e-5);
        QCOMPARE(params->getPlayPan(), -0.5f);
        QVERIFY(m_window->playBackgroundMusicAction()->isEnabled());
        QVERIFY(m_window->playBackgroundMusicAction()->isChecked());
        QVERIFY(levelPan->isEnabled());
        QVERIFY(std::fabs(levelPan->getLevel() - gain) < 1e-5);
        QCOMPARE(levelPan->getPan(), -0.5f);

        // The take is the take, on its own audio, and the music is not a
        // singing track of its own
        QCOMPARE(m_window->takes()->getTakeNames(), QStringList { "Take 1" });
        QCOMPARE(m_window->takes()->getAudioPath(), takePath);
        QVERIFY(m_window->analyser2());
        QVERIFY(takeAudio());
        QVERIFY(m_window->analyser2()->getMainModelId() != model);
        QCOMPARE(QFileInfo(takeAudio()->getLocation()).canonicalFilePath(),
                 QFileInfo(takePath).canonicalFilePath());

        // Opening a session is not a change to it
        QVERIFY(!m_window->isDocumentModified());

        // Muted, saved and opened again: muted, and the toggle says so
        m_window->playBackgroundMusicAction()->trigger();
        QVERIFY(!params->isPlayAudible());
        session = m_dir.filePath("background-music-muted.ton");
        QVERIFY(m_window->saveSessionFile(session));
        reopenSession(session);
        if (QTest::currentTestFailed()) return;

        layer = m_window->backgroundMusicLayer();
        QVERIFY(layer);
        params = layer->getPlayParameters();
        QVERIFY(params);
        QVERIFY2(!params->isPlayAudible(), "the background music was saved "
                 "muted and is heard");
        QVERIFY(std::fabs(params->getPlayGain() - gain) < 1e-5);
        QVERIFY(m_window->playBackgroundMusicAction()->isEnabled());
        QVERIFY(!m_window->playBackgroundMusicAction()->isChecked());
        QCOMPARE(backgroundMusicLayersInDocument(), 1);
    }

    // The music has gone since the session was saved: the session reader
    // asks where it is, and without an answer the session opens without
    // it, as it does without any audio it names.  Nothing of it is left,
    // and music loaded again is the session's
    void background_music_missing_from_session() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        QString music = writeWav(tone(highHz, 1.0));
        m_window->doLoadBackgroundMusic(music);
        QVERIFY(m_window->backgroundMusicLayer());
        QString session = m_dir.filePath("background-music-gone.ton");
        QVERIFY(m_window->saveSessionFile(session));
        m_window->doCloseSession();
        QVERIFY(QFile::remove(music));
        takeDialogs();

        reopenSession(session);
        if (QTest::currentTestFailed()) return;
        QStringList dialogs = takeDialogs();
        QStringList asked = dialogs.filter("Do you want to locate it?");
        QCOMPARE(asked.size(), 1);
        QVERIFY2(asked[0].contains(QFileInfo(music).fileName()),
                 qPrintable(asked[0]));
        QCOMPARE(dialogs.filter("referred to by the original session "
                                "file could not be loaded").size(), 1);
        QVERIFY(m_window->isSessionIncomplete());

        QVERIFY(!m_window->backgroundMusicLayer());
        QVERIFY(m_window->backgroundMusicModelId().isNone());
        QCOMPARE(backgroundMusicLayersInDocument(), 0);
        QVERIFY(!m_window->playBackgroundMusicAction()->isEnabled());
        QVERIFY(!m_window->analyser2());
        verifyPlaySourceClean();

        m_window->doLoadBackgroundMusic(writeWav(tone(highHz, 1.0)));
        QVERIFY(m_window->backgroundMusicLayer());
        QVERIFY(m_window->playBackgroundMusicAction()->isEnabled());
        QCOMPARE(backgroundMusicLayersInDocument(), 1);
    }

    void session_round_trip() {
        const int K = 8192;
        FakeAudioIO::Config config;
        config.playbackLatency = 4096;
        config.recordLatency = 4096;
        config.input = tone(highHz, 3.0);
        config.inputDelay = K;
        config.inputFollowsPlayback = true;
        makeWindow(config);
        m_window->setPlayReferenceWhileRecording(true);
        openReference(writeWav(tone(lowHz, 2.0)));
        if (QTest::currentTestFailed()) return;

        take(1200);
        if (QTest::currentTestFailed()) return;
        // the round trip plus the start gap, which varies
        sv::sv_frame_t shift = m_window->recordingLatencyFrames();
        QVERIFY(shift >= K);

        // The compensation is in the take's audio, so what has to survive
        // the round trip is the pitch track, not a start frame
        auto before = pitchEvents(m_window->analyser2());
        QVERIFY(!before.empty());
        sv::sv_frame_t firstEventBefore = before.front().getFrame();
        QCOMPARE(noteLayersInPane0(), 2);

        QString session = m_dir.filePath("round-trip.ton");
        QVERIFY(m_window->saveSessionFile(session));
        m_window->doCloseSession();
        QVERIFY(!m_window->analyser2());

        m_window->discardModifications();
        QCOMPARE(m_window->openPath(session, MainWindow::ReplaceSession),
                 MainWindow::FileOpenSucceeded);
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser()), 30000);
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser2()), 30000);

        Analyser *a2 = m_window->analyser2();
        QVERIFY(a2->getMainModelId() != m_window->mainModelId());
        QCOMPARE(colourOf(a2->getLayer(Analyser::PitchTrack)),
                 colourNamed("Orange"));
        QCOMPARE(colourOf(a2->getLayer(Analyser::Notes)),
                 colourNamed("Bright Purple"));
        QVERIFY(std::fabs(TestSignals::centsBetween
                          (medianHz(pitchEvents(a2)), highHz)) < 10.0);
        QVERIFY(std::fabs(TestSignals::centsBetween
                          (medianHz(pitchEvents(m_window->analyser())),
                           lowHz)) < 10.0);

        auto wave = sv::ModelById::getAs<sv::WaveFileModel>
            (a2->getMainModelId());
        QVERIFY(wave);
        QCOMPARE(wave->getStartFrame(), sv::sv_frame_t(0));

        // The take's layers were restored and claimed, not analysed
        // again: a re-analysis would have left the restored pair in the
        // pane and put a second one beside it
        QCOMPARE(noteLayersInPane0(), 2);

        auto after = pitchEvents(a2);
        QCOMPARE(after.size(), before.size());
        QVERIFY(!after.empty());
        QVERIFY2(std::llabs(after.front().getFrame() - firstEventBefore) <=
                 2 * hop,
                 qPrintable(QString("the reloaded take's pitch track starts "
                                    "at frame %1; before saving it started "
                                    "at %2")
                            .arg(after.front().getFrame())
                            .arg(firstEventBefore)));

        // The take is the audio file the session pointed at, and its
        // coverage comes from the coverage strip the session kept: one
        // recording from frame 0, so all of the file
        QVERIFY(m_window->takes()->haveTake());
        auto ranges = m_window->takes()->getCoverage().getRanges();
        QCOMPARE(int(ranges.size()), 1);
        QCOMPARE(ranges[0], Coverage::Range(0, wave->getFrameCount()));
    }

    void close_session_resets() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        take(600);
        if (QTest::currentTestFailed()) return;
        m_window->doCloseSession();

        QVERIFY(!m_window->analyser2());
        QVERIFY(!m_window->realtimeTracker());
        QVERIFY(!m_window->realtimeLayer());
        QVERIFY(m_window->realtimeModelId().isNone());
        QVERIFY(m_window->currentRecordingModelId().isNone());
        QVERIFY(!m_window->recordingLayer());
        QVERIFY(m_window->pendingSingingModelId().isNone());
        QVERIFY(!m_window->recordingAsSingingTrack());
        QVERIFY2(!m_window->takes()->haveTake(),
                 "the take outlived the session it was recorded in");
        QCOMPARE(m_window->pendingExtraPaneCount(), 0);
        QCOMPARE(m_window->paneStack()->getPaneCount(), 0);
        QCOMPARE(m_window->paneStack()->getHiddenPaneCount(), 0);

        // and the window still works
        openReference(writeWav(tone(highHz, 1.0)));
        if (QTest::currentTestFailed()) return;
        QVERIFY(std::fabs(TestSignals::centsBetween
                          (medianHz(pitchEvents(m_window->analyser())),
                           highHz)) < 10.0);
    }

    // The coverage strip: one region per range of the take that holds
    // recorded singing, drawn in pane 0 and stored in the session

    void coverage_strip_follows_takes() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 5.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        // Nothing recorded, nothing to show
        QVERIFY(!m_window->coverageStrip()->isShown());
        QCOMPARE(stripLayersInPane0(), 0);

        take(700);
        if (QTest::currentTestFailed()) return;
        QVERIFY(m_window->coverageStrip()->isShown());
        QCOMPARE(int(stripEvents().size()), 1);
        verifyStripMatchesTake();
        if (QTest::currentTestFailed()) return;

        // A second recording in a gap: a second bar, and the first
        // exactly where it was
        sv::sv_frame_t firstEnd =
            m_window->takes()->getCoverage().getEndFrame();
        const sv::sv_frame_t P = sv::sv_frame_t(2.0 * rate);
        m_window->seekTo(P);
        take(700);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(int(stripEvents().size()), 2);
        QCOMPARE(stripEvents()[0].getFrame(), sv::sv_frame_t(0));
        QCOMPARE(stripEvents()[0].getDuration(), firstEnd);
        QCOMPARE(stripEvents()[1].getFrame(), P);
        verifyStripMatchesTake();
        if (QTest::currentTestFailed()) return;

        // What it looks like: a filled band along the bottom of the pane
        // where there is singing, and nothing in the gap (the svgui
        // fork's PlotStrip style).  The layer is painted on its own: what
        // else is in the pane is not the point here
        {
            sv::Pane *pane = m_window->paneStack()->getPane(0);
            QVERIFY(pane);
            pane->resize(400, 200);
            pane->setZoomLevel(sv::ZoomLevel
                               (sv::ZoomLevel::FramesPerPixel, 512));
            pane->setCentreFrame(sv::sv_frame_t(2.0 * rate));

            QImage image(pane->width(), pane->height(), QImage::Format_RGB32);
            image.fill(Qt::black);
            {
                QPainter painter(&image);
                stripLayer()->paint(pane, painter, image.rect());
            }

            QRgb strip = sv::ColourDatabase::getInstance()->getColour
                (stripLayer()->getBaseColour()).rgb();
            QRgb black = QColor(Qt::black).rgb();
            int y = image.height() - 3;
            int inFirst = pane->getXForFrame(firstEnd / 2);
            int inGap = pane->getXForFrame((firstEnd + P) / 2);
            int inSecond = pane->getXForFrame(P + sv::sv_frame_t(0.3 * rate));
            QVERIFY(inFirst >= 0 && inSecond < image.width());
            QCOMPARE(image.pixel(inFirst, y), strip);
            QCOMPARE(image.pixel(inSecond, y), strip);
            QCOMPARE(image.pixel(inGap, y), black);
            // a band, not a block, and nothing else of a region
            for (int yy = 0; yy < image.height() - 12; ++yy) {
                QCOMPARE(image.pixel(inFirst, yy), black);
            }
        }

        // A third that runs from inside the first range into the second:
        // the two become one bar
        m_window->seekTo(sv::sv_frame_t(0.5 * rate));
        take(2000);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(int(stripEvents().size()), 1);
        QCOMPARE(stripEvents()[0].getFrame(), sv::sv_frame_t(0));
        QVERIFY2(stripEvents()[0].getDuration() > P,
                 "the recording that joined the two ranges did not reach "
                 "the second of them");
        verifyStripMatchesTake();
    }

    // Coverage has no file format of its own: the strip's regions are
    // where it is stored, and where it comes from when a session is
    // opened again.  Before this a restored take covered all of its file
    void coverage_strip_survives_a_session() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        take(700);
        if (QTest::currentTestFailed()) return;
        m_window->seekTo(sv::sv_frame_t(2.0 * rate));
        take(700);
        if (QTest::currentTestFailed()) return;

        Coverage::Ranges before = m_window->takes()->getCoverage().getRanges();
        QCOMPARE(int(before.size()), 2);
        QVERIFY(before[0].end < before[1].start);

        QString session = m_dir.filePath("coverage.ton");
        QVERIFY(m_window->saveSessionFile(session));
        m_window->doCloseSession();
        QVERIFY2(!m_window->coverageStrip()->isShown(),
                 "the coverage strip outlived the session it was made in");

        m_window->discardModifications();
        QCOMPARE(m_window->openPath(session, MainWindow::ReplaceSession),
                 MainWindow::FileOpenSucceeded);
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser()), 30000);
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser2()), 30000);

        // The gap survived: a take restored before this phase covered all
        // of its file, which would have been one range and no gap
        QVERIFY(m_window->takes()->haveTake());
        QCOMPARE(m_window->takes()->getCoverage().getRanges(), before);

        // ... and the layer showing it is the one the session restored,
        // not a second one made beside it
        QVERIFY(m_window->coverageStrip()->isShown());
        verifyStripMatchesTake();
    }

    // Nothing of a take's strip is left over for the next singing track
    void coverage_strip_replaced_by_load_singing_track() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        m_window->seekTo(sv::sv_frame_t(2.0 * rate));
        take(700);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(int(stripEvents().size()), 1);
        QVERIFY(stripEvents()[0].getFrame() > 0);

        // A track loaded whole is a take whose singing is all of it: one
        // bar, from frame 0, and no second strip beside the first
        m_window->loadSingingTrack(writeWav(tone(highHz, 1.0)));
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser2()), 30000);

        auto wave = takeAudio();
        QVERIFY(wave);
        QCOMPARE(int(stripEvents().size()), 1);
        QCOMPARE(stripEvents()[0].getFrame(), sv::sv_frame_t(0));
        QCOMPARE(stripEvents()[0].getDuration(), wave->getFrameCount());
        verifyStripMatchesTake();
        if (QTest::currentTestFailed()) return;

        // And the session closes without leaving the layer behind
        m_window->doCloseSession();
        QVERIFY(!m_window->coverageStrip()->isShown());
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;
        QCOMPARE(stripLayersInPane0(), 0);
    }

    // Erase Singing in Selection and Select Recording at Playhead
    // (spec 5.2).  An erase takes the singing out of the take's audio,
    // out of its coverage and strip, and out of the pitch and the notes
    // that were analysed there.  Nothing is analysed again: the layers
    // on screen are the very ones that were there before

    void erase_a_whole_recording() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        m_window->seekTo(sv::sv_frame_t(1.0 * rate));
        take(700);
        if (QTest::currentTestFailed()) return;

        auto ranges = m_window->takes()->getCoverage().getRanges();
        QCOMPARE(int(ranges.size()), 1);
        Coverage::Range recorded = ranges[0];
        QString audioBefore = m_window->takes()->getAudioPath();
        sv::Layer *pitch = m_window->analyser2()->getLayer(Analyser::PitchTrack);
        sv::Layer *notes = m_window->analyser2()->getLayer(Analyser::Notes);
        QVERIFY(pitch && notes);
        QVERIFY(!pitchEvents(pitch).empty());
        QVERIFY(!noteEvents(notes).empty());
        QVERIFY(takeAudioRms(recorded.start, recorded.end) > 0.01);
        QVERIFY(takeAudio());
        sv::sv_frame_t frames = takeAudio()->getFrameCount();

        // The range to erase is what the other new action selects
        m_window->seekTo(recorded.start + recorded.length() / 2);
        m_window->doSelectRecordingAtPlayhead();
        QCOMPARE(int(m_window->selections().size()), 1);
        QCOMPARE(m_window->selections().begin()->getStartFrame(),
                 recorded.start);
        QCOMPARE(m_window->selections().begin()->getEndFrame(), recorded.end);

        m_window->doEraseSingingInSelection();

        // Nothing is covered any more and the strip has gone with it.
        // The take stays, in a file of its own, as long as the one it
        // replaces and silent where the singing was
        QVERIFY(m_window->takes()->haveTake());
        QVERIFY(m_window->takes()->getCoverage().isEmpty());
        QVERIFY(m_window->takes()->getAudioPath() != audioBefore);
        QCOMPARE(m_window->takes()->getSupersededPaths().last(), audioBefore);
        QVERIFY(!m_window->coverageStrip()->isShown());
        QCOMPARE(stripLayersInPane0(), 0);
        QVERIFY(takeAudioRms(recorded.start + 1000, recorded.end - 1000)
                < 1e-6);

        // The same two layers, with nothing left in them where the
        // singing was
        QCOMPARE(m_window->analyser2()->getLayer(Analyser::PitchTrack), pitch);
        QCOMPARE(m_window->analyser2()->getLayer(Analyser::Notes), notes);
        QVERIFY(eventsBetween(pitchEvents(pitch),
                              recorded.start, recorded.end).empty());
        QVERIFY(eventsBetween(noteEvents(notes),
                              recorded.start, recorded.end).empty());

        // and the erase started no analysis of the take.  (A transformer
        // may well be running: making a selection sets Tony's own
        // re-analysis of the *reference* going, which has nothing to do
        // with the take.  Wait for it, and see that the take's pitch and
        // notes are still empty when everything has settled)
        QVERIFY(!m_window->analysingRange());
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser()), 30000);
        QCOMPARE(m_window->analyser2()->getLayer(Analyser::PitchTrack), pitch);
        QCOMPARE(m_window->analyser2()->getLayer(Analyser::Notes), notes);
        QVERIFY(eventsBetween(pitchEvents(pitch),
                              recorded.start, recorded.end).empty());
        QVERIFY(eventsBetween(noteEvents(notes),
                              recorded.start, recorded.end).empty());

        // The audio under them is the new file, as long as the one it
        // replaced (a model of a file just opened takes a moment to know
        // how long it is)
        QTRY_VERIFY(takeAudio() && takeAudio()->getFrameCount() == frames);
        verifyPlaySourceClean();
    }

    // One end of a recording erased: what is left is the rest of it, and
    // a note whose onset went with the audio begins where the audio does
    void erase_trims_one_end() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        m_window->seekTo(sv::sv_frame_t(1.0 * rate));
        take(1000);
        if (QTest::currentTestFailed()) return;

        auto ranges = m_window->takes()->getCoverage().getRanges();
        QCOMPARE(int(ranges.size()), 1);
        Coverage::Range recorded = ranges[0];
        sv::sv_frame_t cut = recorded.start + sv::sv_frame_t(0.4 * rate);
        QVERIFY(cut < recorded.end);
        sv::Layer *pitch = m_window->analyser2()->getLayer(Analyser::PitchTrack);
        sv::Layer *notes = m_window->analyser2()->getLayer(Analyser::Notes);
        QVERIFY(!eventsBetween(pitchEvents(pitch), recorded.start,
                               cut).empty());

        m_window->selectRange(recorded.start, cut);
        m_window->doEraseSingingInSelection();

        auto left = m_window->takes()->getCoverage().getRanges();
        QCOMPARE(int(left.size()), 1);
        QCOMPARE(left[0], Coverage::Range(cut, recorded.end));
        QCOMPARE(int(stripEvents().size()), 1);
        verifyStripMatchesTake();
        if (QTest::currentTestFailed()) return;

        // Silent where the erase went, and as it was after that
        QVERIFY(takeAudioRms(recorded.start + 1000, cut - 1000) < 1e-6);
        QVERIFY(takeAudioRms(cut + 1000, recorded.end - 1000) > 0.01);

        QCOMPARE(m_window->analyser2()->getLayer(Analyser::PitchTrack), pitch);
        QCOMPARE(m_window->analyser2()->getLayer(Analyser::Notes), notes);
        QVERIFY(eventsBetween(pitchEvents(pitch), recorded.start, cut).empty());
        QVERIFY(!eventsBetween(pitchEvents(pitch), cut, recorded.end).empty());

        auto notesLeft = noteEvents(notes);
        QVERIFY(!notesLeft.empty());
        for (const auto &e : notesLeft) {
            QVERIFY2(e.getFrame() >= cut,
                     "a note was left starting inside the erased range");
        }
        QVERIFY(!m_window->analysingRange());
    }

    // A range erased from the middle: the coverage, the strip and the
    // note that ran through it are each in two parts afterwards
    void erase_splits_a_recording() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        m_window->seekTo(sv::sv_frame_t(1.0 * rate));
        take(1200);
        if (QTest::currentTestFailed()) return;

        auto ranges = m_window->takes()->getCoverage().getRanges();
        QCOMPARE(int(ranges.size()), 1);
        Coverage::Range recorded = ranges[0];
        sv::sv_frame_t from = recorded.start + sv::sv_frame_t(0.4 * rate);
        sv::sv_frame_t to = recorded.start + sv::sv_frame_t(0.8 * rate);
        QVERIFY(to < recorded.end);
        sv::Layer *pitch = m_window->analyser2()->getLayer(Analyser::PitchTrack);
        sv::Layer *notes = m_window->analyser2()->getLayer(Analyser::Notes);

        m_window->selectRange(from, to);
        m_window->doEraseSingingInSelection();

        auto left = m_window->takes()->getCoverage().getRanges();
        QCOMPARE(int(left.size()), 2);
        QCOMPARE(left[0], Coverage::Range(recorded.start, from));
        QCOMPARE(left[1], Coverage::Range(to, recorded.end));
        QCOMPARE(int(stripEvents().size()), 2);
        verifyStripMatchesTake();
        if (QTest::currentTestFailed()) return;

        QVERIFY(takeAudioRms(recorded.start + 1000, from - 1000) > 0.01);
        QVERIFY(takeAudioRms(from + 1000, to - 1000) < 1e-6);
        QVERIFY(takeAudioRms(to + 1000, recorded.end - 1000) > 0.01);

        QCOMPARE(m_window->analyser2()->getLayer(Analyser::PitchTrack), pitch);
        QCOMPARE(m_window->analyser2()->getLayer(Analyser::Notes), notes);
        QVERIFY(!eventsBetween(pitchEvents(pitch), recorded.start,
                               from).empty());
        QVERIFY(eventsBetween(pitchEvents(pitch), from, to).empty());
        QVERIFY(!eventsBetween(pitchEvents(pitch), to, recorded.end).empty());

        // Nothing of a note is left over the erased audio
        auto notesLeft = noteEvents(notes);
        QVERIFY(!notesLeft.empty());
        for (const auto &e : notesLeft) {
            QVERIFY2(e.getFrame() + e.getDuration() <= from ||
                     e.getFrame() >= to,
                     "a note still runs through the erased range");
        }
        QVERIFY(!m_window->analysingRange());
    }

    // The coverage range the playhead is in becomes the selection; in a
    // gap there is nothing to select, and what is selected is left alone
    void select_recording_at_playhead() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        take(700);
        if (QTest::currentTestFailed()) return;
        m_window->seekTo(sv::sv_frame_t(2.0 * rate));
        take(700);
        if (QTest::currentTestFailed()) return;

        auto ranges = m_window->takes()->getCoverage().getRanges();
        QCOMPARE(int(ranges.size()), 2);
        m_window->clearSelections();

        m_window->seekTo(ranges[0].start + ranges[0].length() / 2);
        m_window->doSelectRecordingAtPlayhead();
        QCOMPARE(int(m_window->selections().size()), 1);
        QCOMPARE(m_window->selections().begin()->getStartFrame(),
                 ranges[0].start);
        QCOMPARE(m_window->selections().begin()->getEndFrame(), ranges[0].end);

        // In the gap between the two recordings
        m_window->seekTo((ranges[0].end + ranges[1].start) / 2);
        m_window->doSelectRecordingAtPlayhead();
        QCOMPARE(int(m_window->selections().size()), 1);
        QCOMPARE(m_window->selections().begin()->getStartFrame(),
                 ranges[0].start);

        m_window->seekTo(ranges[1].start + ranges[1].length() / 2);
        m_window->doSelectRecordingAtPlayhead();
        QCOMPARE(int(m_window->selections().size()), 1);
        QCOMPARE(m_window->selections().begin()->getStartFrame(),
                 ranges[1].start);
        QCOMPARE(m_window->selections().begin()->getEndFrame(), ranges[1].end);
    }

    // Neither action is to be had without a take with singing in it, nor
    // while one is being recorded, and erasing needs a selection as well
    void erase_actions_enabled_when_they_apply() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        m_window->selectRange(0, sv::sv_frame_t(0.5 * rate));
        QVERIFY(!m_window->eraseSingingAction()->isEnabled());
        QVERIFY(!m_window->selectRecordingAction()->isEnabled());

        m_window->clearSelections();
        take(700);
        if (QTest::currentTestFailed()) return;

        // A take, but nothing selected to erase from it
        m_window->clearSelections();
        QVERIFY(m_window->selectRecordingAction()->isEnabled());
        QVERIFY(!m_window->eraseSingingAction()->isEnabled());

        m_window->selectRange(0, sv::sv_frame_t(0.5 * rate));
        QVERIFY(m_window->selectRecordingAction()->isEnabled());
        QVERIFY(m_window->eraseSingingAction()->isEnabled());

        // and neither of them while the next take is being recorded
        startTake();
        if (QTest::currentTestFailed()) return;
        QVERIFY(!m_window->eraseSingingAction()->isEnabled());
        QVERIFY(!m_window->selectRecordingAction()->isEnabled());
        QTest::qWait(300);
        stopTake();
    }

    // Undo and redo of the singing of a take (spec 5.4)

    // A recording over material that is already there, undone and redone:
    // the audio file, the coverage, the strip and every pitch event and
    // note come back exactly as they were
    void undo_redo_a_take() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 8.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        // The material the second recording is undone back to
        take(1000);
        if (QTest::currentTestFailed()) return;
        TakeSnapshot before = snapshotTake();
        QVERIFY(!before.pitch.empty());
        QVERIFY(!before.notes.empty());
        QVERIFY(before.frames > 0);

        // A second recording, into the silence after the first
        m_window->seekTo(sv::sv_frame_t(2.0 * rate));
        take(700);
        if (QTest::currentTestFailed()) return;

        TakeSnapshot after = snapshotTake();
        QVERIFY(after.path != before.path);
        QCOMPARE(int(after.coverage.size()), 2);
        QVERIFY(after.frames > before.frames);
        Coverage::Range recorded = after.coverage[1];
        QVERIFY(takeAudioRms(recorded.start + 1000, recorded.end - 1000)
                > 0.01);

        QCOMPARE(undoOnce(), QString("Record Singing"));
        verifyTakeMatches(before);
        if (QTest::currentTestFailed()) return;

        // The file the take plays is the one from before, in which the
        // second recording's range was never anything but silence
        QVERIFY(takeAudioRms(recorded.start + 1000,
                             std::min(recorded.end, before.frames) - 1000)
                < 1e-6);
        QVERIFY(!m_window->analysingRange());
        verifyPlaySourceClean();

        QCOMPARE(redoOnce(), QString("Record Singing"));
        verifyTakeMatches(after);
        if (QTest::currentTestFailed()) return;
        QVERIFY(takeAudioRms(recorded.start + 1000, recorded.end - 1000)
                > 0.01);

        // The redo restored the analysis from the command; it did not run
        // pYIN again
        QVERIFY(!m_window->analysingRange());
        verifyPlaySourceClean();
    }

    // An erase undone and redone, the same way
    void undo_redo_an_erase() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 4.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        m_window->seekTo(sv::sv_frame_t(1.0 * rate));
        take(1200);
        if (QTest::currentTestFailed()) return;

        TakeSnapshot before = snapshotTake();
        QCOMPARE(int(before.coverage.size()), 1);
        QVERIFY(!before.pitch.empty());
        QVERIFY(!before.notes.empty());

        Coverage::Range recorded = before.coverage[0];
        sv::sv_frame_t from = recorded.start + sv::sv_frame_t(0.4 * rate);
        sv::sv_frame_t to = recorded.start + sv::sv_frame_t(0.8 * rate);
        m_window->selectRange(from, to);
        m_window->doEraseSingingInSelection();

        TakeSnapshot after = snapshotTake();
        QVERIFY(after.path != before.path);
        QCOMPARE(int(after.coverage.size()), 2);
        QVERIFY(eventsBetween(after.pitch, from, to).empty());
        QVERIFY(takeAudioRms(from + 1000, to - 1000) < 1e-6);

        QCOMPARE(undoOnce(), QString("Erase Singing"));
        verifyTakeMatches(before);
        if (QTest::currentTestFailed()) return;
        QVERIFY(takeAudioRms(from + 1000, to - 1000) > 0.01);

        QCOMPARE(redoOnce(), QString("Erase Singing"));
        verifyTakeMatches(after);
        if (QTest::currentTestFailed()) return;
        QVERIFY(takeAudioRms(from + 1000, to - 1000) < 1e-6);

        // The selection is still there and the reference's own
        // re-analysis of it may still be running: let it finish before
        // the window goes
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser()), 30000);
        verifyPlaySourceClean();
    }

    // Undo pressed while the analysis of the recorded range is still
    // running: the run is abandoned, so nothing of it lands on the take
    // that has been put back.  The redo has to run it again -- that
    // result never existed to be restored
    void undo_during_analysis_then_redo() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 8.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        take(1000);
        if (QTest::currentTestFailed()) return;
        TakeSnapshot before = snapshotTake();
        QVERIFY(!before.pitch.empty());

        // Stop splices the recording in and starts the analysis of it
        // there and then.  Held, so that it is still running when Undo is
        // pressed, and the redo's run when its range is read
        m_window->seekTo(sv::sv_frame_t(2.0 * rate));
        startTake();
        if (QTest::currentTestFailed()) return;
        QTest::qWait(700);
        m_window->holdRangedMerges(true);
        m_window->doRecord();
        QVERIFY(!m_window->recordTarget()->isRecording());
        QVERIFY2(m_window->analysingRange(),
                 "the race was not set up: no analysis was running after Stop");
        sv::sv_frame_t analysedStart = m_window->analysedRangeStart();
        sv::sv_frame_t analysedEnd = m_window->analysedRangeEnd();
        QVERIFY(analysedEnd > analysedStart);

        QCOMPARE(undoOnce(), QString("Record Singing"));
        QVERIFY2(!m_window->analysingRange(),
                 "the analysis was left running over the undone take");
        verifyTakeMatches(before);
        if (QTest::currentTestFailed()) return;

        // The live dots were waiting for that analysis; nothing is
        QVERIFY(!m_window->realtimeLayer());
        QVERIFY(m_window->eraseSingingAction()->isEnabled() ||
                m_window->selections().empty());

        // Redo: the range is analysed again, and this time the result
        // reaches the take's pitch track
        QCOMPARE(redoOnce(), QString("Record Singing"));
        QVERIFY(m_window->analysingRange());
        QCOMPARE(m_window->analysedRangeStart(), analysedStart);
        QCOMPARE(m_window->analysedRangeEnd(), analysedEnd);
        m_window->holdRangedMerges(false);
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser2()), 30000);

        auto ranges = m_window->takes()->getCoverage().getRanges();
        QCOMPARE(int(ranges.size()), 2);
        QVERIFY2(!eventsBetween(pitchEvents(m_window->analyser2()),
                                ranges[1].start, ranges[1].end).empty(),
                 "the redone recording was never analysed");
        verifyPlaySourceClean();
    }

    // The first recording of a take undone: there is no take and no
    // singing track at all, as before it, and Record still works
    void undo_a_first_take_then_record_again() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 8.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 3.0)));
        if (QTest::currentTestFailed()) return;

        int panes = m_window->paneStack()->getPaneCount();
        take(700);
        if (QTest::currentTestFailed()) return;
        QVERIFY(m_window->takes()->haveTake());

        QCOMPARE(undoOnce(), QString("Record Singing"));
        QVERIFY(!m_window->takes()->haveTake());
        QVERIFY(m_window->takes()->getCoverage().isEmpty());
        QVERIFY2(!m_window->analyser2(),
                 "the singing track was left behind with no audio");
        QVERIFY(!m_window->coverageStrip()->isShown());
        QCOMPARE(stripLayersInPane0(), 0);
        QCOMPARE(noteLayersInPane0(), 1); // the reference's
        QCOMPARE(m_window->paneStack()->getPaneCount(), panes);
        verifyPlaySourceClean();

        // and the reference is untouched
        QVERIFY(std::fabs(TestSignals::centsBetween
                          (medianHz(pitchEvents(m_window->analyser())),
                           lowHz)) < 10.0);

        // Recording again makes a take from nothing, as the first
        // recording did
        m_window->seekTo(sv::sv_frame_t(1.0 * rate));
        take(700);
        if (QTest::currentTestFailed()) return;

        QVERIFY(m_window->takes()->haveTake());
        auto ranges = m_window->takes()->getCoverage().getRanges();
        QCOMPARE(int(ranges.size()), 1);
        QCOMPARE(ranges[0].start, sv::sv_frame_t(1.0 * rate));
        QVERIFY(m_window->analyser2());
        QVERIFY(!pitchEvents(m_window->analyser2()).empty());
        QVERIFY(!noteEvents(m_window->analyser2()
                            ->getLayer(Analyser::Notes)).empty());
        verifyStripMatchesTake();
        verifyPlaySourceClean();
    }

    // What one take leaves on the undo stack: the take, and nothing of
    // the layers and panes Tony makes for itself along the way
    void undo_stack_top_after_a_take() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        // Nothing of loading and analysing the reference is undoable
        // either: those layers are Tony's, not the user's
        QCOMPARE(undoOnce(), QString());

        take(700);
        if (QTest::currentTestFailed()) return;
        QVERIFY(m_window->isDocumentModified());

        QCOMPARE(undoOnce(), QString("Record Singing"));
        QVERIFY(!m_window->takes()->haveTake());
        QCOMPARE(undoOnce(), QString());

        QCOMPARE(redoOnce(), QString("Record Singing"));
        QVERIFY(m_window->takes()->haveTake());
        QCOMPARE(redoOnce(), QString());
    }

    // A take does not cost the takes before it their undo: each is an
    // entry of its own, undone and redone in order
    void undo_two_takes_in_order() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 5.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        take(700);
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser2()), 30000);
        if (QTest::currentTestFailed()) return;
        QString firstPath = m_window->takes()->getAudioPath();
        Coverage firstCoverage = m_window->takes()->getCoverage();

        m_window->seekTo(sv::sv_frame_t(2.0 * rate));
        take(700);
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser2()), 30000);
        if (QTest::currentTestFailed()) return;
        QString secondPath = m_window->takes()->getAudioPath();
        QCOMPARE(int(m_window->takes()->getCoverage().getRanges().size()), 2);

        QCOMPARE(undoOnce(), QString("Record Singing"));
        QCOMPARE(m_window->takes()->getAudioPath(), firstPath);
        QVERIFY(m_window->takes()->getCoverage() == firstCoverage);

        QCOMPARE(undoOnce(), QString("Record Singing"));
        QVERIFY(!m_window->takes()->haveTake());
        QCOMPARE(undoOnce(), QString());

        QCOMPARE(redoOnce(), QString("Record Singing"));
        QCOMPARE(m_window->takes()->getAudioPath(), firstPath);
        QCOMPARE(redoOnce(), QString("Record Singing"));
        QCOMPARE(m_window->takes()->getAudioPath(), secondPath);
        QCOMPARE(int(m_window->takes()->getCoverage().getRanges().size()), 2);
    }

    // The audio files a take has been through are kept until the session
    // closes, and then only the ones nothing refers to any more go
    void take_files_deleted_on_close() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 6.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        take(700);
        if (QTest::currentTestFailed()) return;
        m_window->seekTo(sv::sv_frame_t(2.0 * rate));
        take(700);
        if (QTest::currentTestFailed()) return;

        QStringList written = m_window->takes()->getWrittenPaths();
        QCOMPARE(int(written.size()), 2);
        QCOMPARE(written.last(), m_window->takes()->getAudioPath());
        for (const QString &path : written) {
            QVERIFY2(QFileInfo::exists(path), qPrintable(path));
        }

        // Only the superseded one is unused: the take's own file is kept
        // even though this session was never saved
        QCOMPARE(m_window->takes()->unusedWrittenFiles(),
                 QStringList { written.first() });

        m_window->doCloseSession();

        QVERIFY2(!QFileInfo::exists(written.first()),
                 "a superseded take audio file was left behind");
        QVERIFY2(QFileInfo::exists(written.last()),
                 "the take's own audio file was deleted");

        // The commands that held those paths went with the session
        QCOMPARE(undoOnce(), QString());
    }

    // Several takes (spec 5.3).  Every take of the session has its three
    // layers in pane 0, named after it; only the active take has an audio
    // model and the singing analyser, and the rest are hidden and silent

    void first_recording_makes_take_1() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 2.0)));
        if (QTest::currentTestFailed()) return;

        // No take, nothing in the combo box, and nothing to act on
        QCOMPARE(m_window->takes()->getTakeCount(), 0);
        QCOMPARE(m_window->takeCombo()->count(), 0);
        m_window->doUpdateMenuStates();
        QVERIFY(m_window->newTakeAction()->isEnabled());
        QVERIFY(!m_window->duplicateTakeAction()->isEnabled());
        QVERIFY(!m_window->deleteTakeAction()->isEnabled());

        take(600);
        if (QTest::currentTestFailed()) return;

        QCOMPARE(m_window->takes()->getTakeNames(), QStringList { "Take 1" });
        QCOMPARE(m_window->takes()->getActiveIndex(), 0);

        // The layers of the take carry its name, and they are the ones the
        // analyser holds
        Analyser *a2 = m_window->analyser2();
        QVERIFY(a2);
        TakeLayers::Found found = takeLayers("Take 1");
        QCOMPARE(static_cast<sv::Layer *>(found.pitch),
                 a2->getLayer(Analyser::PitchTrack));
        QCOMPARE(static_cast<sv::Layer *>(found.notes),
                 a2->getLayer(Analyser::Notes));
        QCOMPARE(static_cast<sv::Layer *>(found.coverage),
                 static_cast<sv::Layer *>(stripLayer()));

        QCOMPARE(m_window->takeCombo()->count(), 1);
        QCOMPARE(m_window->takeCombo()->currentText(), QString("Take 1"));
        m_window->doUpdateMenuStates();
        QVERIFY(m_window->duplicateTakeAction()->isEnabled());
        QVERIFY(m_window->deleteTakeAction()->isEnabled());
    }

    // New Empty Take leaves the take that was on show as it is, and the
    // next recording goes into the new one
    void new_empty_take_then_record() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 6.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        take(700);
        if (QTest::currentTestFailed()) return;
        TakeSnapshot first = snapshotTake();
        QVERIFY(!first.pitch.empty());
        QVERIFY(!first.notes.empty());
        TakeLayers::Found one = takeLayers("Take 1");
        QVERIFY(one.pitch && one.notes && one.coverage);

        m_window->doNewEmptyTake();

        // Two takes, the new one active with nothing in it and nothing to
        // show it with
        QCOMPARE(m_window->takes()->getTakeNames(),
                 QStringList({ "Take 1", "Take 2" }));
        QCOMPARE(m_window->takes()->getActiveIndex(), 1);
        QVERIFY(!m_window->takes()->haveTake());
        QVERIFY2(!m_window->analyser2(),
                 "the empty take was given the singing analyser");
        QVERIFY(!m_window->coverageStrip()->isShown());
        QCOMPARE(m_window->takeCombo()->currentText(), QString("Take 2"));

        // The first take's layers are the same objects, with their events,
        // and they are put away
        QCOMPARE(takeLayers("Take 1").pitch, one.pitch);
        QCOMPARE(pitchEvents(one.pitch), first.pitch);
        QCOMPARE(noteEvents(one.notes), first.notes);
        verifyTakeIsPutAway("Take 1");
        if (QTest::currentTestFailed()) return;

        // Recording into the new take: its own audio file, its own layers
        m_window->seekTo(sv::sv_frame_t(2.0 * rate));
        take(700);
        if (QTest::currentTestFailed()) return;

        QCOMPARE(m_window->takes()->getActiveIndex(), 1);
        QVERIFY(m_window->takes()->getAudioPath() != first.path);
        auto ranges = m_window->takes()->getCoverage().getRanges();
        QCOMPARE(int(ranges.size()), 1);
        QVERIFY(ranges[0].start >= sv::sv_frame_t(2.0 * rate));

        TakeLayers::Found two = takeLayers("Take 2");
        QVERIFY(two.pitch && two.notes && two.coverage);
        QVERIFY(two.pitch != one.pitch && two.notes != one.notes);
        QCOMPARE(static_cast<sv::Layer *>(two.notes),
                 m_window->analyser2()->getLayer(Analyser::Notes));
        QVERIFY(!pitchEvents(two.pitch).empty());

        // The first take is untouched by all of it
        QCOMPARE(pitchEvents(one.pitch), first.pitch);
        QCOMPARE(noteEvents(one.notes), first.notes);
        QCOMPARE(m_window->takes()->getTake(0)->audioPath, first.path);
        verifyTakeIsPutAway("Take 1");
        if (QTest::currentTestFailed()) return;

        // Each take has its own strip, and one of them is on show
        QCOMPARE(allStripLayersInPane0(), 2);
        verifyStripMatchesTake();
        verifyPlaySourceClean();
    }

    // Switching back and forth: the take's audio, coverage, strip, pitch
    // and notes come back exactly, the layers are the very same objects
    // and nothing is analysed
    void switch_between_takes() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 6.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        take(700);
        if (QTest::currentTestFailed()) return;
        TakeSnapshot first = snapshotTake();
        TakeLayers::Found one = takeLayers("Take 1");

        m_window->doNewEmptyTake();
        m_window->seekTo(sv::sv_frame_t(2.0 * rate));
        take(700);
        if (QTest::currentTestFailed()) return;
        TakeSnapshot second = snapshotTake();
        TakeLayers::Found two = takeLayers("Take 2");
        QVERIFY(second.path != first.path);
        QVERIFY(second.frames > 0 && first.frames > 0);

        // Back to the first take, through the combo box as the user does
        m_window->doChooseTakeInCombo(0);
        QCOMPARE(m_window->takes()->getActiveIndex(), 0);

        verifyTakeMatches(first);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(takeLayers("Take 1").pitch, one.pitch);
        QCOMPARE(takeLayers("Take 1").notes, one.notes);
        QCOMPARE(static_cast<sv::Layer *>(one.pitch),
                 m_window->analyser2()->getLayer(Analyser::PitchTrack));
        verifyTakeIsPutAway("Take 2");
        if (QTest::currentTestFailed()) return;

        // Nothing was analysed, then or when the queued calls ran
        QVERIFY(!m_window->analysingRange());
        QVERIFY(!sv::ModelTransformerFactory::getInstance()
                ->haveRunningTransformers());
        QCoreApplication::processEvents();
        QVERIFY(!sv::ModelTransformerFactory::getInstance()
                ->haveRunningTransformers());

        // The note tool acts on the pane's topmost note layer: it has to
        // be the take that is on show, not the one put away
        QCOMPARE(topNoteLayerInPane0(), static_cast<sv::Layer *>(one.notes));
        verifyStripMatchesTake();
        if (QTest::currentTestFailed()) return;

        // The undo history goes with a switch (spec 5.4)
        QCOMPARE(undoOnce(), QString());

        // ... and back to the second
        m_window->doChooseTakeInCombo(1);
        QCOMPARE(m_window->takes()->getActiveIndex(), 1);
        verifyTakeMatches(second);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(takeLayers("Take 2").notes, two.notes);
        QCOMPARE(topNoteLayerInPane0(), static_cast<sv::Layer *>(two.notes));
        verifyTakeIsPutAway("Take 1");
        if (QTest::currentTestFailed()) return;
        QVERIFY(!m_window->analysingRange());
        verifyStripMatchesTake();
        verifyPlaySourceClean();
    }

    // A take that is not on show is silent and cannot hold playback open
    // past the end of the audio that is
    void inactive_take_does_not_play() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 4.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        // A take that reaches well past the end of the reference
        take(1500);
        if (QTest::currentTestFailed()) return;
        sv::sv_frame_t longest = m_window->takes()->getCoverage().getEndFrame();
        QVERIFY(longest > sv::sv_frame_t(1.2 * rate));
        QVERIFY(m_window->playSource()->getPlayEndFrame() >= longest);

        // ... and a short one beside it
        m_window->doNewEmptyTake();
        m_window->seekTo(0);
        take(400);
        if (QTest::currentTestFailed()) return;

        verifyTakeIsPutAway("Take 1");
        if (QTest::currentTestFailed()) return;

        // Playback ends with the longest of what can be heard: the
        // reference and the take on show, not the take put away
        sv::sv_frame_t end = m_window->playSource()->getPlayEndFrame();
        QVERIFY2(end < longest,
                 qPrintable(QString("playback still runs to frame %1, the end "
                                    "of the take that was put away (%2)")
                            .arg(end).arg(longest)));
        QVERIFY(end >= sv::sv_frame_t(1.0 * rate));
        verifyPlaySourceClean();
    }

    // Duplicate Take: a copy of the take, sharing its audio file, and
    // recording into the copy leaves the original alone
    void duplicate_take_then_record() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 6.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        take(700);
        if (QTest::currentTestFailed()) return;
        TakeSnapshot first = snapshotTake();
        QVERIFY(!first.pitch.empty());
        QVERIFY(!first.notes.empty());
        TakeLayers::Found one = takeLayers("Take 1");

        m_window->doDuplicateTake();

        QCOMPARE(m_window->takes()->getTakeNames(),
                 QStringList({ "Take 1", "Take 2" }));
        QCOMPARE(m_window->takes()->getActiveIndex(), 1);

        // The same audio file and coverage, and the same events in layers
        // of its own
        QCOMPARE(m_window->takes()->getAudioPath(), first.path);
        QCOMPARE(m_window->takes()->getCoverage().getRanges(), first.coverage);
        TakeLayers::Found two = takeLayers("Take 2");
        QVERIFY(two.pitch && two.notes && two.coverage);
        QVERIFY(two.pitch != one.pitch && two.notes != one.notes);
        QCOMPARE(pitchEvents(two.pitch), first.pitch);
        QCOMPARE(noteEvents(two.notes), first.notes);
        verifyStripMatchesTake();
        if (QTest::currentTestFailed()) return;
        verifyTakeIsPutAway("Take 1");
        if (QTest::currentTestFailed()) return;

        // No audio file was written, and the shared one is not up for
        // deletion however thoroughly either take supersedes it
        QCOMPARE(m_window->takes()->getWrittenPaths(),
                 QStringList { first.path });

        // Recording into the copy: its own file from now on, and the take
        // it was copied from is exactly as it was
        m_window->seekTo(sv::sv_frame_t(2.0 * rate));
        take(700);
        if (QTest::currentTestFailed()) return;

        QVERIFY(m_window->takes()->getAudioPath() != first.path);
        QCOMPARE(int(m_window->takes()->getCoverage().getRanges().size()), 2);
        QCOMPARE(m_window->takes()->getTake(0)->audioPath, first.path);
        QCOMPARE(m_window->takes()->getTake(0)->coverage.getRanges(),
                 first.coverage);
        QCOMPARE(pitchEvents(one.pitch), first.pitch);
        QCOMPARE(noteEvents(one.notes), first.notes);
        QVERIFY2(m_window->takes()->unusedWrittenFiles().isEmpty(),
                 "the file the first take still plays was up for deletion");
        QVERIFY(QFileInfo::exists(first.path));
        verifyPlaySourceClean();
    }

    // Delete Take asks first, and deletes the take's layers and nothing
    // else: never an audio file
    void delete_the_active_take() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 6.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        take(700);
        if (QTest::currentTestFailed()) return;
        TakeSnapshot first = snapshotTake();
        TakeLayers::Found one = takeLayers("Take 1");

        m_window->doNewEmptyTake();
        m_window->seekTo(sv::sv_frame_t(2.0 * rate));
        take(700);
        if (QTest::currentTestFailed()) return;
        QString secondPath = m_window->takes()->getAudioPath();
        TakeLayers::Found two = takeLayers("Take 2");

        // Asked, and answered no: nothing happens
        m_window->setDeleteTakeAnswer(false);
        m_window->doDeleteTake();
        QCOMPARE(m_window->deleteTakeQuestions(), 1);
        QCOMPARE(m_window->takes()->getTakeCount(), 2);

        m_window->setDeleteTakeAnswer(true);
        m_window->doDeleteTake();
        QCOMPARE(m_window->deleteTakeQuestions(), 2);

        // The take before it is the active one, as it was
        QCOMPARE(m_window->takes()->getTakeNames(), QStringList { "Take 1" });
        QCOMPARE(m_window->takes()->getActiveIndex(), 0);
        verifyTakeMatches(first);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(takeLayers("Take 1").pitch, one.pitch);
        QCOMPARE(static_cast<sv::Layer *>(one.notes),
                 m_window->analyser2()->getLayer(Analyser::Notes));

        // The deleted take's layers are gone from the pane and from the
        // document, and its audio file is still on disk
        QVERIFY(!takeLayers("Take 2").pitch);
        QVERIFY(!takeLayers("Take 2").notes);
        QVERIFY(!takeLayers("Take 2").coverage);
        QVERIFY(!documentHasLayer(two.pitch));
        QVERIFY(!documentHasLayer(two.notes));
        QVERIFY(!documentHasLayer(two.coverage));
        QCOMPARE(noteLayersInPane0(), 2); // the reference's and Take 1's
        QVERIFY2(QFileInfo::exists(secondPath),
                 "deleting a take deleted its audio file");
        verifyStripMatchesTake();
        verifyPlaySourceClean();
        if (QTest::currentTestFailed()) return;

        // And the last take can go too, leaving no take at all
        m_window->doDeleteTake();
        QCOMPARE(m_window->takes()->getTakeCount(), 0);
        QCOMPARE(m_window->takes()->getActiveIndex(), -1);
        QVERIFY(!m_window->analyser2());
        QCOMPARE(allStripLayersInPane0(), 0);
        QCOMPARE(noteLayersInPane0(), 1); // the reference's
        QCOMPARE(m_window->takeCombo()->count(), 0);
        QVERIFY(QFileInfo::exists(first.path));

        // Recording again makes a take, as the first recording did
        m_window->seekTo(0);
        take(600);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_window->takes()->getTakeNames(), QStringList { "Take 3" });
        QVERIFY(!pitchEvents(m_window->analyser2()).empty());
        verifyStripMatchesTake();
    }

    // Deleting a take that is not the active one: the one on show does not
    // move
    void delete_an_inactive_take() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 6.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        take(700);
        if (QTest::currentTestFailed()) return;
        TakeLayers::Found one = takeLayers("Take 1");

        m_window->doNewEmptyTake();
        m_window->seekTo(sv::sv_frame_t(2.0 * rate));
        take(700);
        if (QTest::currentTestFailed()) return;
        TakeSnapshot second = snapshotTake();

        QVERIFY(m_window->doDeleteTakeAt(0));

        QCOMPARE(m_window->takes()->getTakeNames(), QStringList { "Take 2" });
        QCOMPARE(m_window->takes()->getActiveIndex(), 0);
        verifyTakeMatches(second);
        if (QTest::currentTestFailed()) return;
        QVERIFY(!takeLayers("Take 1").pitch);
        QVERIFY(!documentHasLayer(one.pitch));
        QCOMPARE(noteLayersInPane0(), 2);
        verifyStripMatchesTake();
        verifyPlaySourceClean();
    }

    // Rename Take: the take and its layers, and not the undo history
    void rename_take() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 2.0)));
        if (QTest::currentTestFailed()) return;

        take(700);
        if (QTest::currentTestFailed()) return;
        TakeLayers::Found before = takeLayers("Take 1");
        QVERIFY(before.pitch && before.notes && before.coverage);

        m_window->setTakeNameAnswer("Chorus");
        m_window->doRenameTake();

        QCOMPARE(m_window->takes()->getTakeNames(), QStringList { "Chorus" });
        QCOMPARE(m_window->takeCombo()->currentText(), QString("Chorus"));

        // The same layers, named after the take again
        TakeLayers::Found after = takeLayers("Chorus");
        QCOMPARE(after.pitch, before.pitch);
        QCOMPARE(after.notes, before.notes);
        QCOMPARE(after.coverage, before.coverage);
        QVERIFY(!takeLayers("Take 1").pitch);
        QCOMPARE(m_window->coverageStrip()->getTakeName(), QString("Chorus"));
        verifyStripMatchesTake();
        if (QTest::currentTestFailed()) return;

        // A rename is not a change to the singing, so the recording can
        // still be undone (spec 5.4)
        QCOMPARE(undoOnce(), QString("Record Singing"));
        QCOMPARE(redoOnce(), QString("Record Singing"));

        // The take's audio is still under its layers after all that.  The
        // layers are looked up again: an undo of the first recording of a
        // take takes them away, and the redo makes them afresh
        QVERIFY(m_window->analyser2());
        QCOMPARE(static_cast<sv::Layer *>(takeLayers("Chorus").pitch),
                 m_window->analyser2()->getLayer(Analyser::PitchTrack));
        QCOMPARE(m_window->takes()->getTakeNames(), QStringList { "Chorus" });
    }

    // The take operations are not to be had while a take is being
    // recorded, and a new take then record is not the same as a switch
    void take_actions_disabled_while_recording() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 4.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 2.0)));
        if (QTest::currentTestFailed()) return;

        take(600);
        if (QTest::currentTestFailed()) return;

        m_window->doUpdateMenuStates();
        QVERIFY(m_window->takeCombo()->isEnabled());
        QVERIFY(m_window->newTakeAction()->isEnabled());

        startTake();
        if (QTest::currentTestFailed()) return;
        m_window->doUpdateMenuStates();
        QVERIFY2(!m_window->takeCombo()->isEnabled(),
                 "takes could be switched while one was being recorded");
        QVERIFY(!m_window->newTakeAction()->isEnabled());
        QVERIFY(!m_window->duplicateTakeAction()->isEnabled());
        QVERIFY(!m_window->deleteTakeAction()->isEnabled());

        // And the calls themselves refuse, in case a script reaches them
        QVERIFY(!m_window->doSwitchToTake(0));
        m_window->doNewEmptyTake();
        QCOMPARE(m_window->takes()->getTakeCount(), 1);

        waitForSomethingRecorded();
        stopTake();
        if (QTest::currentTestFailed()) return;
        m_window->doUpdateMenuStates();
        QVERIFY(m_window->takeCombo()->isEnabled());
    }

    // The takes of a session in the .ton (spec 6.4): the <takes> element
    // says which takes there are, where their audio is and which was on
    // show; their pitch, notes and coverage come back as the layers they
    // are stored in, and nothing is analysed

    // Two takes, the second of them active, saved and opened again
    void two_takes_survive_a_session_opening() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 6.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        // A take with a gap in its coverage, and a second take beside it
        take(700);
        if (QTest::currentTestFailed()) return;
        m_window->seekTo(sv::sv_frame_t(2.0 * rate));
        take(700);
        if (QTest::currentTestFailed()) return;
        TakeSnapshot first = snapshotTake();
        QCOMPARE(int(first.coverage.size()), 2);
        QVERIFY(!first.pitch.empty() && !first.notes.empty());

        m_window->doNewEmptyTake();
        m_window->seekTo(sv::sv_frame_t(1.0 * rate));
        take(700);
        if (QTest::currentTestFailed()) return;
        TakeSnapshot second = snapshotTake();
        QVERIFY(second.path != first.path);
        QVERIFY(!second.pitch.empty() && !second.notes.empty());

        QString session = m_dir.filePath("two-takes.ton");
        QVERIFY(m_window->saveSessionFile(session));

        // The save copied both takes' audio into the session's own folder
        // and the file names it there (spec 6.4), so that is where the
        // takes come back from
        first.path = m_window->takes()->getTake(0)->audioPath;
        second.path = m_window->takes()->getTake(1)->audioPath;
        QVERIFY2(TakesFile::isInFolder(TakesFile::takesFolder(session),
                                       first.path), qPrintable(first.path));

        reopenSession(session);
        if (QTest::currentTestFailed()) return;

        // Both takes, under their own names, with the one that was on show
        // active again
        QCOMPARE(m_window->takes()->getTakeNames(),
                 QStringList({ "Take 1", "Take 2" }));
        QCOMPARE(m_window->takes()->getActiveIndex(), 1);
        QCOMPARE(m_window->takes()->getAudioPath(), second.path);
        QCOMPARE(m_window->takes()->getCoverage().getRanges(), second.coverage);
        QCOMPARE(m_window->takes()->getTake(0)->audioPath, first.path);
        QCOMPARE(m_window->takes()->getTake(0)->coverage.getRanges(),
                 first.coverage);

        // The active take's own layers are the ones the analyser holds, and
        // its audio is under them
        Analyser *a2 = m_window->analyser2();
        QVERIFY(a2);
        QCOMPARE(static_cast<sv::Layer *>(takeLayers("Take 2").pitch),
                 a2->getLayer(Analyser::PitchTrack));
        QVERIFY(takeAudio());
        QCOMPARE(takeAudio()->getStartFrame(), sv::sv_frame_t(0));

        // The pitch and the notes of both takes came back as they were: a
        // session file keeps a value to six figures, nothing else changes
        verifyEventsSurvived(second.pitch, pitchEvents(a2), "the active take's pitch");
        verifyEventsSurvived(second.notes,
                             noteEvents(a2->getLayer(Analyser::Notes)),
                             "the active take's notes");
        verifyEventsSurvived(first.pitch, pitchEvents(takeLayers("Take 1").pitch),
                             "the stored take's pitch");
        verifyEventsSurvived(first.notes, noteEvents(takeLayers("Take 1").notes),
                             "the stored take's notes");
        if (QTest::currentTestFailed()) return;

        // Nothing was analysed on the way in, then or when the queued
        // calls of the load ran
        QVERIFY(!m_window->analysingRange());
        QCoreApplication::processEvents();
        QTest::qWait(100);
        QVERIFY2(!sv::ModelTransformerFactory::getInstance()
                 ->haveRunningTransformers(),
                 "the session load started an analysis of a take");
        QCOMPARE(noteLayersInPane0(), 3); // the reference's and the two takes'

        // The take that is not on show is hidden, silent and owned by
        // nobody; the one that is can be heard, and playback runs to the
        // end of it
        verifyTakeIsPutAway("Take 1");
        if (QTest::currentTestFailed()) return;
        QVERIFY(a2->isAudible(Analyser::Audio));
        QVERIFY(m_window->playSource()->getModels()
                .count(a2->getMainModelId()));
        QVERIFY(m_window->playSource()->getPlayEndFrame() >=
                m_window->takes()->getCoverage().getEndFrame());

        // Each take has its strip; the active one's is on show and is the
        // coverage the take came back with
        QCOMPARE(allStripLayersInPane0(), 2);
        verifyStripMatchesTake();
        if (QTest::currentTestFailed()) return;

        // One copy of the take's audio and no leftovers of the load: the
        // waveform layer and model that Document::toXml() wrote for the
        // active take were dropped (spec 6.4)
        QCOMPARE(m_window->paneStack()->getPaneCount(), 2);
        QCOMPARE(m_window->paneStack()->getHiddenPaneCount(), 0);
        QCOMPARE(audioModelsBesidesReference(), 1);
        QCOMPARE(waveformLayersInPane0(), 2); // the reference's and the take's
        verifyPlaySourceClean();
        QVERIFY2(!m_window->isDocumentModified(),
                 "opening a session left it looking modified");
        QCOMPARE(undoOnce(), QString()); // and nothing on the undo stack
        if (QTest::currentTestFailed()) return;

        // Switching takes works after a load like any other time
        QVERIFY(m_window->doSwitchToTake(0));
        QCOMPARE(m_window->takes()->getAudioPath(), first.path);
        verifyEventsSurvived(first.pitch, pitchEvents(m_window->analyser2()),
                             "the take switched to after a load");
        if (QTest::currentTestFailed()) return;
        verifyTakeIsPutAway("Take 2");
        if (QTest::currentTestFailed()) return;
        verifyStripMatchesTake();
        QVERIFY(!m_window->analysingRange());
        QVERIFY2(m_window->isDocumentModified(),
                 "switching take did not mark the session modified");

        // A take made now carries the numbering on from the session
        m_window->doNewEmptyTake();
        QCOMPARE(m_window->takes()->getActiveName(), QString("Take 3"));
    }

    // A saved session names the audio file of every take, so none of them
    // is deleted on close, however thoroughly it has been superseded since
    void saved_session_protects_every_take_audio() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 6.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        take(600);
        if (QTest::currentTestFailed()) return;
        QString firstRecorded = m_window->takes()->getAudioPath();

        m_window->doNewEmptyTake();
        m_window->seekTo(sv::sv_frame_t(2.0 * rate));
        take(600);
        if (QTest::currentTestFailed()) return;

        QString session = m_dir.filePath("protected.ton");
        QVERIFY(m_window->doSaveSessionAs(session));

        // What the saved session names is the copy of each take's audio in
        // its own folder (spec 6.4)
        QString firstSaved = m_window->takes()->getTake(0)->audioPath;
        QString secondSaved = m_window->takes()->getTake(1)->audioPath;
        QVERIFY(firstSaved != firstRecorded);

        // Recording into the first take again supersedes the file the saved
        // session names for it
        QVERIFY(m_window->doSwitchToTake(0));
        m_window->seekTo(sv::sv_frame_t(1.0 * rate));
        take(600);
        if (QTest::currentTestFailed()) return;
        QVERIFY(m_window->takes()->getAudioPath() != firstSaved);

        QStringList unused = m_window->takes()->unusedWrittenFiles();
        QVERIFY2(!unused.contains(firstSaved) && !unused.contains(secondSaved),
                 "an audio file the saved session names was up for deletion");
        QVERIFY2(unused.contains(firstRecorded),
                 "the recording the save copied into the folder is still "
                 "referred to by something");

        m_window->doCloseSession();

        QVERIFY2(QFileInfo::exists(firstSaved),
                 "the audio the saved session names for the first take was "
                 "deleted when the session closed");
        QVERIFY2(QFileInfo::exists(secondSaved),
                 "the audio the saved session names for the second take was "
                 "deleted when the session closed");

        // The recording the save copied into the folder is nobody's now:
        // that copy is the take's audio, and no undo is left to want this
        QVERIFY2(!QFileInfo::exists(firstRecorded),
                 "the recording that the save copied into the session's "
                 "folder was left behind in the record directory");
    }

    // A take name with characters that XML cares about
    void take_name_with_entities_survives_a_session() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 2.0)));
        if (QTest::currentTestFailed()) return;

        take(600);
        if (QTest::currentTestFailed()) return;

        const QString name = "Rock & \"Roll\" <2>";
        m_window->setTakeNameAnswer(name);
        m_window->doRenameTake();
        QCOMPARE(m_window->takes()->getActiveName(), name);
        TakeSnapshot before = snapshotTake();

        QString session = m_dir.filePath("entities.ton");
        QVERIFY(m_window->saveSessionFile(session));
        // The take's audio is in the session's folder now (spec 6.4)
        before.path = m_window->takes()->getAudioPath();
        reopenSession(session);
        if (QTest::currentTestFailed()) return;

        QCOMPARE(m_window->takes()->getTakeNames(), QStringList { name });
        QCOMPARE(m_window->takes()->getAudioPath(), before.path);
        QVERIFY(m_window->analyser2());
        QCOMPARE(static_cast<sv::Layer *>(takeLayers(name).pitch),
                 m_window->analyser2()->getLayer(Analyser::PitchTrack));
        verifyEventsSurvived(before.pitch, pitchEvents(m_window->analyser2()),
                             "the pitch of a take with an escaped name");
        if (QTest::currentTestFailed()) return;
        verifyStripMatchesTake();
    }

    // A session from before the takes were stored opens without its
    // singing track, and nothing of one is left in the pane (spec 3)
    void session_without_takes_opens_without_singing() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 2.0)));
        if (QTest::currentTestFailed()) return;

        take(600);
        if (QTest::currentTestFailed()) return;

        QString session = m_dir.filePath("old.ton");
        QVERIFY(m_window->saveSessionFile(session));
        // The save copied the take's audio into the session's folder; that
        // copy is what the file names, and what must be left alone below
        QString takePath = m_window->takes()->getAudioPath();

        // As a .ton written before this phase: the same document without
        // the element Tony's own pass reads
        QString stripped = removeTakesElement(session);
        QVERIFY2(stripped == "", qPrintable(stripped));

        reopenSession(session);
        if (QTest::currentTestFailed()) return;

        // No take, and no analyser or layers of one
        QCOMPARE(m_window->takes()->getTakeCount(), 0);
        QVERIFY(!m_window->takes()->haveTake());
        QVERIFY2(!m_window->analyser2(),
                 "the singing track of an old session was set up as a take");
        QVERIFY(!m_window->coverageStrip()->isShown());
        QCOMPARE(allStripLayersInPane0(), 0);
        QCOMPARE(noteLayersInPane0(), 1);       // the reference's
        QCOMPARE(waveformLayersInPane0(), 1);   // the reference's
        QCOMPARE(audioModelsBesidesReference(), 0);
        QCOMPARE(m_window->paneStack()->getPaneCount(), 2);
        verifyPlaySourceClean();
        QVERIFY(!m_window->isDocumentModified());

        // The audio file was not touched, and the reference is intact
        QVERIFY(QFileInfo::exists(takePath));
        QVERIFY(std::fabs(TestSignals::centsBetween
                          (medianHz(pitchEvents(m_window->analyser())),
                           lowHz)) < 10.0);

        // Recording makes the session's first take, as in a new session
        m_window->seekTo(0);
        take(600);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_window->takes()->getTakeNames(), QStringList { "Take 1" });
        verifyStripMatchesTake();
    }

    // The audio file of a take is gone when the session is opened: one
    // warning, and the take is shown without its sound (spec 6.4)
    void session_take_with_missing_audio() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 2.0)));
        if (QTest::currentTestFailed()) return;

        take(600);
        if (QTest::currentTestFailed()) return;
        TakeSnapshot before = snapshotTake();
        QVERIFY(!before.pitch.empty());

        QString session = m_dir.filePath("missing.ton");
        QVERIFY(m_window->saveSessionFile(session));
        // The save copied the take's audio into the session's folder, and
        // that copy is the file the session names (spec 6.4)
        before.path = m_window->takes()->getAudioPath();

        // The session names the take's audio once, in the takes element:
        // the document does not carry the audio model as well (the take's
        // waveform layer is not saved), which the session reader would
        // ask the user to locate when the file has gone
        {
            sv::BZipFileDevice file(session);
            QVERIFY(file.open(QIODevice::ReadOnly));
            QByteArray document = file.readAll();
            file.close();
            // (one wave file model: the reference)
            QCOMPARE(int(document.count("type=\"wavefile\"")), 1);
            QVERIFY(document.contains("<take name=\"Take 1\""));
        }
        m_window->doCloseSession();
        QVERIFY(QFile::remove(before.path));

        m_window->discardModifications();
        QCOMPARE(m_window->openPath(session, MainWindow::ReplaceSession),
                 MainWindow::FileOpenSucceeded);
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser()), 30000);

        // One warning of ours for the session, naming the folder the takes'
        // audio was expected in rather than one warning per take (spec 6.4)
        QStringList ours = dialogsMatching("without their audio");
        QCOMPARE(ours.size(), 1);
        QVERIFY2(ours[0].contains(QFileInfo(TakesFile::takesFolder(session))
                                  .fileName()),
                 qPrintable(ours[0]));

        // The take is there, with its pitch, its notes and its coverage,
        // and no audio
        QCOMPARE(m_window->takes()->getTakeNames(), QStringList { "Take 1" });
        QCOMPARE(m_window->takes()->getAudioPath(), before.path);
        QCOMPARE(m_window->takes()->getCoverage().getRanges(), before.coverage);
        QVERIFY(!m_window->analyser2());
        QVERIFY(!takeAudio());
        TakeLayers::Found found = takeLayers("Take 1");
        QVERIFY(found.pitch && found.notes && found.coverage);
        verifyEventsSurvived(before.pitch, pitchEvents(found.pitch),
                             "the pitch of a take whose audio is missing");
        if (QTest::currentTestFailed()) return;
        QVERIFY(m_window->coverageStrip()->isShown());
        QCOMPARE(stripEvents(), before.strip);
        verifyPlaySourceClean();

        // Recording into it is refused, with one warning, and the take is
        // left exactly as it was: splicing needs the file it adds to
        m_window->seekTo(0);
        startTake();
        if (QTest::currentTestFailed()) return;
        QTest::qWait(400);
        m_window->doRecord();
        QVERIFY(!m_window->recordTarget()->isRecording());

        QStringList refusals = dialogsMatching("could not be added");
        QCOMPARE(refusals.size(), 1);
        QVERIFY2(refusals[0].contains(QFileInfo(before.path).fileName()),
                 qPrintable(refusals[0]));
        QVERIFY(takeDialogs().isEmpty());
        QCOMPARE(m_window->takes()->getAudioPath(), before.path);
        QCOMPARE(m_window->takes()->getCoverage().getRanges(), before.coverage);
        QCOMPARE(stripEvents(), before.strip);
    }

    // The reference of a session cannot be read when it is opened (on the
    // phone: a format it has no decoder for), and svapp says the session
    // loaded incomplete. Saved over, its file would lose the reference: it
    // is saved only when the user asks and then says yes, and a save no
    // one asked for (Android's on suspend) passes it by
    void incomplete_session_not_saved_unasked() {
        FakeAudioIO::Config config;
        makeWindow(config);
        QString reference = writeWav(tone(lowHz, 1.0));
        openReference(reference);
        if (QTest::currentTestFailed()) return;

        QString session = m_dir.filePath("no-reference.ton");
        QVERIFY(m_window->doSaveSessionAs(session));
        QVERIFY(!m_window->isSessionIncomplete());
        m_window->markModified();
        QVERIFY2(m_window->doMaySaveUnasked(),
                 "a whole session, changed, with a file of its own, may not "
                 "be saved unasked");
        m_window->doCloseSession();
        QByteArray saved = fileContents(session);
        QVERIFY(!saved.isEmpty());

        QVERIFY(QFile::remove(reference));
        m_window->discardModifications();
        QCOMPARE(m_window->openPath(session, MainWindow::ReplaceSession),
                 MainWindow::FileOpenSucceeded);
        QCOMPARE(messagesMatching("Incomplete session loaded",
                                  "referred to by the original session "
                                  "file could not be loaded").size(), 1);
        QVERIFY2(m_window->isSessionIncomplete(),
                 "the session is not known to have loaded incomplete");

        // svapp gives such a session no file of its own; nor is it saved
        // unasked if it has one
        QCOMPARE(m_window->sessionFile(), QString());
        m_window->markModified();
        QVERIFY(!m_window->doMaySaveUnasked());
        m_window->setSessionFile(session);
        QVERIFY2(!m_window->doMaySaveUnasked(),
                 "an incomplete session may be saved over its file unasked");

        // Save, over that file: asked, and "no" saves nothing
        m_window->setSaveIncompleteAnswer(false);
        m_window->doSaveSession();
        QCOMPARE(m_window->saveIncompleteQuestions(), 1);
        QCOMPARE(fileContents(session), saved);
        QVERIFY(m_window->isDocumentModified());

        // Save with no file of its own is Save As, which asks before the
        // file is picked (on Android the picker makes the file)
        m_window->setSessionFile("");
        QString other = m_dir.filePath("no-reference-saved.ton");
        m_window->setSaveFileNameAnswer(other);
        m_window->doSaveSession();
        QCOMPARE(m_window->saveIncompleteQuestions(), 2);
        m_window->doSaveSessionAsAsked();
        QCOMPARE(m_window->saveIncompleteQuestions(), 3);
        QCOMPARE(m_window->saveFileNameQuestions(), 0);
        QVERIFY(!QFileInfo::exists(other));
        QVERIFY(m_window->isSessionIncomplete());
        QVERIFY(m_window->isDocumentModified());
        QVERIFY(takeDialogs().isEmpty());
    }

    // The same, with the reference there and other audio the session names
    // missing, so that it can be saved: once the user says yes, the session
    // is what its new file says, and is neither asked about nor passed by
    // again
    void incomplete_session_saved_when_the_user_says_so() {
        FakeAudioIO::Config config;
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        QString session = m_dir.filePath("missing-audio.ton");
        QVERIFY(m_window->doSaveSessionAs(session));
        m_window->doCloseSession();
        QString missing = m_dir.filePath("missing-audio.wav");
        QString error = insertIntoSession
            (session, "</data>",
             QString("<model id=\"999\" name=\"missing-audio.wav\" "
                     "sampleRate=\"44100\" start=\"0\" end=\"44100\" "
                     "type=\"wavefile\" file=\"%1\"/>\n").arg(missing)
             .toUtf8());
        QVERIFY2(error == "", qPrintable(error));
        QByteArray saved = fileContents(session);

        reopenSession(session);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(messagesMatching("Incomplete session loaded",
                                  "referred to by the original session "
                                  "file could not be loaded").size(), 1);
        QVERIFY(m_window->isSessionIncomplete());
        QCOMPARE(m_window->sessionFile(), QString());
        m_window->markModified();
        QVERIFY(!m_window->doMaySaveUnasked());

        // Saved over the file it came from, as the user may choose: which
        // then no longer names the audio that was missing
        m_window->setSaveIncompleteAnswer(true);
        m_window->setSaveFileNameAnswer(session);
        m_window->doSaveSession();
        QCOMPARE(m_window->saveIncompleteQuestions(), 1);
        QCOMPARE(m_window->saveFileNameQuestions(), 1);
        QVERIFY2(fileContents(session) != saved, "the session was not saved");
        QCOMPARE(m_window->sessionFile(), session);
        QVERIFY(!m_window->isDocumentModified());
        QVERIFY(!m_window->isSessionIncomplete());
        {
            sv::BZipFileDevice file(session);
            QVERIFY(file.open(QIODevice::ReadOnly));
            QByteArray document = file.readAll();
            file.close();
            QVERIFY(!document.contains("missing-audio.wav"));
            QCOMPARE(int(document.count("type=\"wavefile\"")), 1);
        }

        m_window->markModified();
        QVERIFY(m_window->doMaySaveUnasked());
        m_window->doSaveSession();
        QCOMPARE(m_window->saveIncompleteQuestions(), 1);
        QCOMPARE(m_window->saveFileNameQuestions(), 1);
        QVERIFY(!m_window->isDocumentModified());
        QVERIFY(takeDialogs().isEmpty());
    }

    // --- The takes folder of a session (spec 6.4) ---
    //
    // A take's combined audio belongs to the song: it lives in
    // "<session>.takes" beside the .ton, which names it relative to
    // itself, so that the two can be moved together.  Before the first
    // save there is no folder, so the files are written among the raw
    // recordings and the save copies them across.

    // The first save copies the take's audio into the session's folder and
    // names it there, relative to the .ton.  The recording it was copied
    // from belongs to nobody afterwards, and goes when the session closes
    void first_save_copies_the_take_audio() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 2.0)));
        if (QTest::currentTestFailed()) return;

        take(600);
        if (QTest::currentTestFailed()) return;
        QString recorded = m_window->takes()->getAudioPath();

        QString session = m_dir.filePath("copied.ton");
        QString folder = TakesFile::takesFolder(session);
        QVERIFY(!QFileInfo::exists(folder));

        QVERIFY(m_window->doSaveSessionAs(session));
        QCOMPARE(m_window->sessionFile(), session);

        // The take's audio is the copy in the folder, under the name it had
        QString copied = m_window->takes()->getAudioPath();
        QVERIFY2(TakesFile::isInFolder(folder, copied), qPrintable(copied));
        QCOMPARE(QFileInfo(copied).fileName(), QFileInfo(recorded).fileName());
        QVERIFY(QFileInfo::exists(copied));

        // Copied and not moved: the audio model has the old file open and
        // goes on reading it
        QVERIFY2(QFileInfo::exists(recorded),
                 "the recording was moved out from under the open model");
        QVERIFY(takeAudio());

        // And the file names it relative to itself
        {
            sv::BZipFileDevice file(session);
            QVERIFY(file.open(QIODevice::ReadOnly));
            QByteArray document = file.readAll();
            file.close();
            QByteArray wanted = "audio=\"copied.takes/" +
                QFileInfo(copied).fileName().toUtf8() + "\"";
            QVERIFY2(document.contains(wanted), qPrintable(document));
        }

        // Nothing refers to the recording now, and it is up for deletion
        // when the session closes
        QCOMPARE(m_window->takes()->unusedWrittenFiles(),
                 QStringList { recorded });

        // An undo and a redo after the save still find the files the
        // commands hold: the recordings are there until the session closes.
        // The redo leaves the take pointing outside the folder again, so the
        // next save copies it in again -- beside the copy that is there
        // already, never over it
        QCOMPARE(undoOnce(), QString("Record Singing"));
        QVERIFY(!m_window->takes()->haveTake());
        QCOMPARE(redoOnce(), QString("Record Singing"));
        QCOMPARE(m_window->takes()->getAudioPath(), recorded);

        QVERIFY(m_window->doSaveSessionAs(session));
        QString again = m_window->takes()->getAudioPath();
        QVERIFY2(TakesFile::isInFolder(folder, again), qPrintable(again));
        QVERIFY2(again != copied, "the second copy was written over the first");

        // The first copy is the session's no longer, but an undo may want it
        // until the session closes.  The session file lists it, for an
        // opening of it after a run that never closed the session
        QVERIFY(QFileInfo::exists(copied));
        QByteArray listed = "<obsolete audio=\"copied.takes/" +
            nameOf(copied).toUtf8() + "\"/>";
        QVERIFY2(sessionDocument(session).contains(listed),
                 sessionDocument(session).constData());

        m_window->doCloseSession();
        QVERIFY2(!QFileInfo::exists(recorded),
                 "the recording the save copied was left behind");
        QVERIFY2(!QFileInfo::exists(copied),
                 "the copy the saved session no longer names was left in "
                 "its folder");
        QVERIFY2(QFileInfo::exists(again),
                 "the audio the saved session names was deleted on close");
        QCOMPARE(wavsIn(folder), QStringList { nameOf(again) });
    }

    // Once the session has a file, the next recording is still written
    // where the raw recordings are: the session's folder holds what the
    // saved session names, and a save copies the take in
    void record_after_saving_writes_outside_the_folder() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 6.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        take(600);
        if (QTest::currentTestFailed()) return;

        QString session = m_dir.filePath("recorded-into.ton");
        QVERIFY(m_window->doSaveSessionAs(session));
        QString folder = TakesFile::takesFolder(session);
        QString saved = m_window->takes()->getAudioPath();
        QVERIFY2(TakesFile::isInFolder(folder, saved), qPrintable(saved));

        m_window->seekTo(sv::sv_frame_t(2.0 * rate));
        take(600);
        if (QTest::currentTestFailed()) return;

        QString path = m_window->takes()->getAudioPath();
        QVERIFY2(!TakesFile::isInFolder(folder, path), qPrintable(path));
        // Under the record directory, in the folder of whichever day it
        // was written on
        QVERIFY2(TakesFile::isInFolder
                 (QDir(sv::RecordDirectory::getRecordContainerDirectory())
                  .canonicalPath(),
                  QFileInfo(path).canonicalFilePath()),
                 qPrintable(path));
        verifyTakeHasSound();
        if (QTest::currentTestFailed()) return;
        QCOMPARE(wavsIn(folder), QStringList { nameOf(saved) });

        // The next save copies it in
        QVERIFY(m_window->saveSessionFile(session));
        QString again = m_window->takes()->getAudioPath();
        QVERIFY2(TakesFile::isInFolder(folder, again), qPrintable(again));
        QCOMPARE(nameOf(again), nameOf(path));
    }

    // A session opened, recorded into and saved twice holds one file per
    // take in its folder once it closes: the one it names.  The file it was
    // opened with and the one the first save named are there until then,
    // for undo
    void the_takes_folder_holds_what_the_session_names() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 8.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        take(600);
        if (QTest::currentTestFailed()) return;
        QString session = m_dir.filePath("kept-tidy.ton");
        QString folder = TakesFile::takesFolder(session);
        QVERIFY(m_window->doSaveSessionAs(session));

        // Another day
        reopenSession(session);
        if (QTest::currentTestFailed()) return;
        QString opened = m_window->takes()->getAudioPath();
        QVERIFY2(TakesFile::isInFolder(folder, opened), qPrintable(opened));

        m_window->seekTo(sv::sv_frame_t(1.0 * rate));
        take(600);
        if (QTest::currentTestFailed()) return;
        m_window->seekTo(sv::sv_frame_t(2.0 * rate));
        take(600);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(wavsIn(folder), QStringList { nameOf(opened) });

        QVERIFY(m_window->saveSessionFile(session));
        QString firstSaved = m_window->takes()->getAudioPath();

        m_window->seekTo(sv::sv_frame_t(3.0 * rate));
        take(600);
        if (QTest::currentTestFailed()) return;
        QVERIFY(m_window->saveSessionFile(session));
        QString secondSaved = m_window->takes()->getAudioPath();

        QStringList all { nameOf(opened), nameOf(firstSaved),
                          nameOf(secondSaved) };
        all.sort();
        QCOMPARE(wavsIn(folder), all);

        // An undo past the save finds the file the save before named
        QCOMPARE(undoOnce(), QString("Record Singing"));
        QCOMPARE(m_window->takes()->getAudioPath(), firstSaved);
        verifyTakeHasSound();
        if (QTest::currentTestFailed()) return;

        // Closed without saving that undo: the session file on disk is what
        // counts, and it names the second save's file
        m_window->doCloseSession();
        QCOMPARE(wavsIn(folder), QStringList { nameOf(secondSaved) });

        reopenSession(session);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_window->takes()->getAudioPath(), secondSaved);
        verifyTakeHasSound();
    }

    // A run that saved twice and never closed the session -- a phone ends an
    // app in the background so -- leaves the file the first save named in
    // the folder.  The session file lists it, and the next opening of it
    // deletes it, on any machine the folder is synced with; a file there
    // that the session never named is left alone.  Not while the file the
    // session names has not come yet: it may never come
    void obsolete_files_go_when_the_session_is_next_opened() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 6.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        take(600);
        if (QTest::currentTestFailed()) return;
        QString home = m_dir.filePath("never-closed");
        QVERIFY(QDir().mkpath(home));
        QString session = QDir(home).filePath("song.ton");
        QString folder = TakesFile::takesFolder(session);
        QVERIFY(m_window->doSaveSessionAs(session));
        QString first = m_window->takes()->getAudioPath();

        m_window->seekTo(sv::sv_frame_t(2.0 * rate));
        take(600);
        if (QTest::currentTestFailed()) return;
        QVERIFY(m_window->saveSessionFile(session));
        QString second = m_window->takes()->getAudioPath();

        // What another machine has of it while this run is still going:
        // the session file, and of the take files only the one it had
        QString other = m_dir.filePath("other-machine");
        QString otherFolder = QDir(other).filePath("song.takes");
        QVERIFY(QDir().mkpath(otherFolder));
        QString otherSession = QDir(other).filePath("song.ton");
        QVERIFY(QFile::copy(session, otherSession));
        QVERIFY(QFile::copy(first, QDir(otherFolder).filePath(nameOf(first))));

        reopenSession(otherSession);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(dialogsMatching("without their audio").size(), 1);
        QVERIFY2(wavsIn(otherFolder) == QStringList { nameOf(first) },
                 "the file the take had before was deleted while the one "
                 "the session names had not come yet");

        // And then the rest
        QVERIFY(QFile::copy(second,
                            QDir(otherFolder).filePath(nameOf(second))));
        QVERIFY(QFile::copy(second, QDir(otherFolder)
                            .filePath("take-from-elsewhere.wav")));
        QStringList there { nameOf(first), nameOf(second),
                            "take-from-elsewhere.wav" };
        there.sort();
        QCOMPARE(wavsIn(otherFolder), there);

        reopenSession(otherSession);
        if (QTest::currentTestFailed()) return;

        QStringList left { nameOf(second), "take-from-elsewhere.wav" };
        left.sort();
        QCOMPARE(wavsIn(otherFolder), left);
        QCOMPARE(nameOf(m_window->takes()->getAudioPath()), nameOf(second));
        verifyTakeHasSound();
        if (QTest::currentTestFailed()) return;
        QVERIFY2(!m_window->isDocumentModified(),
                 "deleting what the session no longer names made it a "
                 "change to the session");

        // And this run's own folder lost it when its session closed
        QCOMPARE(wavsIn(folder), QStringList { nameOf(second) });
    }

    // A copy of the session file beside it -- one the user made, or the
    // one a sync client makes of a session changed on two machines at
    // once -- names the same takes folder.  What it names stays when the
    // session closes, though the session no longer names it, and the copy
    // opens with its audio
    void a_copy_of_the_session_keeps_its_audio() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 6.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        take(600);
        if (QTest::currentTestFailed()) return;
        QString home = m_dir.filePath("copied");
        QVERIFY(QDir().mkpath(home));
        QString session = QDir(home).filePath("song.ton");
        QString folder = TakesFile::takesFolder(session);
        QVERIFY(m_window->doSaveSessionAs(session));
        QString first = m_window->takes()->getAudioPath();
        QString copy = QDir(home).filePath("song - Copy.ton");
        QVERIFY(QFile::copy(session, copy));

        m_window->seekTo(sv::sv_frame_t(2.0 * rate));
        take(600);
        if (QTest::currentTestFailed()) return;
        QVERIFY(m_window->saveSessionFile(session));
        QString second = m_window->takes()->getAudioPath();

        m_window->doCloseSession();
        QStringList both { nameOf(first), nameOf(second) };
        both.sort();
        QVERIFY2(wavsIn(folder) == both,
                 qPrintable("left in the folder: " +
                            wavsIn(folder).join(", ")));

        reopenSession(copy);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_window->takes()->getAudioPath(), first);
        verifyTakeHasSound();
    }

    // Save As to another place copies the takes into the new session's
    // folder and leaves the old one alone: the old .ton is still good
    void save_as_copies_into_the_new_folder() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 2.0)));
        if (QTest::currentTestFailed()) return;

        take(600);
        if (QTest::currentTestFailed()) return;

        QString first = m_dir.filePath("first.ton");
        QVERIFY(m_window->doSaveSessionAs(first));
        QString firstAudio = m_window->takes()->getAudioPath();

        QVERIFY(QDir().mkpath(m_dir.filePath("other")));
        QString second = QDir(m_dir.filePath("other")).filePath("second.ton");
        QVERIFY(m_window->doSaveSessionAs(second));
        QString secondAudio = m_window->takes()->getAudioPath();

        QVERIFY2(TakesFile::isInFolder(TakesFile::takesFolder(second),
                                       secondAudio), qPrintable(secondAudio));
        QVERIFY2(QFileInfo::exists(firstAudio),
                 "Save As took the audio of the session it was saved from");

        // Both sessions open, with their own copy of the singing
        for (QString session : { first, second }) {
            reopenSession(session);
            if (QTest::currentTestFailed()) return;
            verifyTakeHasSound();
            if (QTest::currentTestFailed()) return;
            QVERIFY2(TakesFile::isInFolder(TakesFile::takesFolder(session),
                                           m_window->takes()->getAudioPath()),
                     qPrintable(m_window->takes()->getAudioPath()));
        }
    }

    // Two takes sharing one audio file (a duplicate) share the copy of it
    void duplicated_take_copies_its_audio_once() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 2.0)));
        if (QTest::currentTestFailed()) return;

        take(600);
        if (QTest::currentTestFailed()) return;
        m_window->doDuplicateTake();
        QCOMPARE(m_window->takes()->getTakeCount(), 2);
        QCOMPARE(m_window->takes()->getTake(1)->audioPath,
                 m_window->takes()->getTake(0)->audioPath);

        QString session = m_dir.filePath("shared.ton");
        QVERIFY(m_window->doSaveSessionAs(session));

        QString folder = TakesFile::takesFolder(session);
        QString copied = m_window->takes()->getTake(0)->audioPath;
        QCOMPARE(m_window->takes()->getTake(1)->audioPath, copied);
        QVERIFY2(TakesFile::isInFolder(folder, copied), qPrintable(copied));
        QCOMPARE(QDir(folder).entryList(QStringList { "*.wav" },
                                        QDir::Files).size(), 1);
    }

    // The .ton and its folder moved together: the paths in the file are
    // relative, so the takes are found in the new place
    void session_folder_moved_as_a_whole() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 2.0)));
        if (QTest::currentTestFailed()) return;

        take(600);
        if (QTest::currentTestFailed()) return;

        QString home = m_dir.filePath("in-place");
        QVERIFY(QDir().mkpath(home));
        QString session = QDir(home).filePath("song.ton");
        QVERIFY(m_window->doSaveSessionAs(session));
        m_window->doCloseSession();

        // The .ton and its "song.takes" folder, moved as one
        QString moved = m_dir.filePath("moved-house");
        QVERIFY2(QDir().rename(home, moved), "could not move the session");
        QString movedSession = QDir(moved).filePath("song.ton");

        m_window->discardModifications();
        QCOMPARE(m_window->openPath(movedSession, MainWindow::ReplaceSession),
                 MainWindow::FileOpenSucceeded);
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser()), 30000);

        verifyTakeHasSound();
        if (QTest::currentTestFailed()) return;
        QVERIFY2(TakesFile::isInFolder(TakesFile::takesFolder(movedSession),
                                       m_window->takes()->getAudioPath()),
                 qPrintable(m_window->takes()->getAudioPath()));
        QVERIFY(!pitchEvents(m_window->analyser2()).empty());
    }

    // The .ton moved without its folder: one warning for the session,
    // naming the folder, and the take shows its pitch and notes with no
    // sound
    void session_moved_without_its_folder() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 2.0)));
        if (QTest::currentTestFailed()) return;

        take(600);
        if (QTest::currentTestFailed()) return;
        TakeSnapshot before = snapshotTake();

        QString session = m_dir.filePath("left-behind.ton");
        QVERIFY(m_window->doSaveSessionAs(session));
        m_window->doCloseSession();

        // The file on its own, in a directory with no takes folder
        QString elsewhere = m_dir.filePath("without-folder");
        QVERIFY(QDir().mkpath(elsewhere));
        QString moved = QDir(elsewhere).filePath("left-behind.ton");
        QVERIFY(QFile::copy(session, moved));

        m_window->discardModifications();
        QCOMPARE(m_window->openPath(moved, MainWindow::ReplaceSession),
                 MainWindow::FileOpenSucceeded);
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser()), 30000);

        // One warning, for the session and not for the take, naming the
        // folder the audio was expected in
        QStringList warnings = dialogsMatching("without their audio");
        QCOMPARE(warnings.size(), 1);
        QVERIFY2(warnings[0].contains("left-behind.takes"),
                 qPrintable(warnings[0]));
        QVERIFY(takeDialogs().isEmpty());

        // The take is there with everything but its sound
        QCOMPARE(m_window->takes()->getTakeNames(), QStringList { "Take 1" });
        QCOMPARE(m_window->takes()->getCoverage().getRanges(), before.coverage);
        QVERIFY(!m_window->analyser2());
        QVERIFY(!takeAudio());
        TakeLayers::Found found = takeLayers("Take 1");
        QVERIFY(found.pitch && found.notes && found.coverage);
        verifyEventsSurvived(before.pitch, pitchEvents(found.pitch),
                             "the pitch of a take whose folder was left "
                             "behind");
        if (QTest::currentTestFailed()) return;
        QVERIFY(m_window->coverageStrip()->isShown());
    }

    // A copy that cannot be made fails the save: the session is not written
    // at all, and nothing about the takes changes
    void a_failed_copy_fails_the_save() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 6.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 4.0)));
        if (QTest::currentTestFailed()) return;

        take(600);
        if (QTest::currentTestFailed()) return;
        QString firstAudio = m_window->takes()->getAudioPath();

        m_window->doNewEmptyTake();
        m_window->seekTo(sv::sv_frame_t(2.0 * rate));
        take(600);
        if (QTest::currentTestFailed()) return;
        QString secondAudio = m_window->takes()->getAudioPath();

        QString session = m_dir.filePath("blocked.ton");
        QString folder = TakesFile::takesFolder(session);

        // There is a file where the folder would go, so it cannot be made
        {
            QFile blocker(folder);
            QVERIFY(blocker.open(QIODevice::WriteOnly));
            blocker.write("not a folder");
            blocker.close();
        }

        QVERIFY2(!m_window->saveSessionFile(session),
                 "the session was saved although its takes' audio could not "
                 "be put beside it");
        QCOMPARE(dialogsMatching("was not saved").size(), 1);
        QVERIFY2(!QFileInfo::exists(session),
                 "a session file was written that names audio which is not "
                 "in its folder");
        QCOMPARE(m_window->takes()->getTake(0)->audioPath, firstAudio);
        QCOMPARE(m_window->takes()->getTake(1)->audioPath, secondAudio);

        // Now the folder can be made, but the audio of the take that is not
        // on show has gone from under us: the copy of the first take, which
        // was made before the failure, is taken back again and the folder
        // made for them is left empty
        QVERIFY(QFile::remove(folder));
        QVERIFY(m_window->doSwitchToTake(0));
        QVERIFY2(QFile::remove(secondAudio),
                 "the audio of the take that was put away is still open");

        QVERIFY2(!m_window->saveSessionFile(session),
                 "the session was saved although one take's audio was gone");
        QCOMPARE(dialogsMatching("was not saved").size(), 1);
        QVERIFY(!QFileInfo::exists(session));
        QCOMPARE(m_window->takes()->getTake(0)->audioPath, firstAudio);
        QCOMPARE(m_window->takes()->getTake(1)->audioPath, secondAudio);
        QVERIFY(QDir(folder).exists());
        QVERIFY2(QDir(folder).isEmpty(),
                 "the copy made before the failure was left in the folder");

        // An empty folder this run made goes with the session
        m_window->doCloseSession();
        QVERIFY2(!QFileInfo::exists(folder),
                 "the empty takes folder was left behind");
    }

    // Saving while the analysis of a recorded range runs: the save waits
    // for the merge, so the session holds the take's own pitch and notes
    // and neither the state before the merge nor the run's two temporary
    // models
    void save_during_ranged_analysis() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 2.0)));
        if (QTest::currentTestFailed()) return;

        // Held, however quickly pYIN analyses the range, until the save
        // runs the event loop
        m_window->holdRangedMerges(true);

        startTake();
        if (QTest::currentTestFailed()) return;
        QTest::qWait(700);

        // Stop splices the recording in and starts the analysis of it there
        // and then, so it is running when the session is saved
        m_window->doRecord();
        QVERIFY(!m_window->recordTarget()->isRecording());
        QVERIFY2(m_window->analysingRange(),
                 "the test shows nothing: no analysis was running when the "
                 "session was saved");

        // Let go from the event loop, which only a save that waits runs
        QTimer::singleShot(0, m_window, [this]() {
            m_window->holdRangedMerges(false);
        });
        QString session = m_dir.filePath("mid-analysis.ton");
        QVERIFY(m_window->saveSessionFile(session));

        QVERIFY2(!m_window->analysingRange(),
                 "the save did not wait for the analysis of the recording");
        TakeSnapshot before = snapshotTake();
        QVERIFY(!before.pitch.empty());

        reopenSession(session);
        if (QTest::currentTestFailed()) return;

        // The merged pitch and notes are what the session holds, in the
        // take's own layers and no others
        QVERIFY(m_window->analyser2());
        verifyEventsSurvived(before.pitch, pitchEvents(m_window->analyser2()),
                             "the pitch saved during an analysis");
        verifyEventsSurvived(before.notes,
                             noteEvents(m_window->analyser2()
                                        ->getLayer(Analyser::Notes)),
                             "the notes saved during an analysis");
        if (QTest::currentTestFailed()) return;
        QCOMPARE(noteLayersInPane0(), 2);
        QCOMPARE(audioModelsBesidesReference(), 1);
        verifyStripMatchesTake();
        verifyPlaySourceClean();
    }

    // The alternate pitch track: the reference pitch track moved by
    // whole octaves, as a layer of its own

    void alternate_pitch_layer_names() {
        int octaves = 99;
        QVERIFY(AlternatePitchTrack::octavesFromLayerName
                (AlternatePitchTrack::layerNameFor(-2), octaves));
        QCOMPARE(octaves, -2);
        QVERIFY(AlternatePitchTrack::octavesFromLayerName
                (AlternatePitchTrack::layerNameFor(3), octaves));
        QCOMPARE(octaves, 3);
        // zero is the reference itself, and the rest are not ours
        for (QString name : { AlternatePitchTrack::layerNameFor(0),
                              AlternatePitchTrack::layerNameFor(4),
                              QString("Alternate Pitch Track"),
                              QString("Alternate Pitch Track x"),
                              QString("Pitch Track -1") }) {
            QVERIFY2(!AlternatePitchTrack::octavesFromLayerName(name, octaves),
                     qPrintable(name));
        }
        QCOMPARE(octaves, 3);
        QCOMPARE(AlternatePitchTrack::shifted(220.0, -1), 110.0);
        QCOMPARE(AlternatePitchTrack::shifted(220.0, 2), 880.0);
    }

    void alternate_pitch_track() {
        makeWindow(FakeAudioIO::Config());
        QVERIFY(!m_window->alternatePitchAction()->isEnabled());
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        AlternatePitchTrack *alt = m_window->alternatePitch();
        QVERIFY(m_window->alternatePitchAction()->isEnabled());
        QVERIFY(!m_window->alternatePitchAction()->isChecked());
        QVERIFY(!m_window->alternatePitchUpAction()->isEnabled());
        QVERIFY(!alt->isShown());
        m_window->discardModifications();

        m_window->doToggleAlternatePitch();
        QVERIFY(alt->isShown());
        QVERIFY(m_window->alternatePitchAction()->isChecked());
        QVERIFY(m_window->alternatePitchUpAction()->isEnabled());
        QVERIFY(m_window->isDocumentModified());
        QCOMPARE(alt->getOctaves(), -1);
        QVERIFY(paneHasLayer(0, alt->getLayer()));
        QCOMPARE(colourOf(alt->getLayer()), colourNamed("Faded Brown"));
        QVERIFY(alternateMatchesReference());
        QVERIFY(std::fabs(TestSignals::centsBetween
                          (medianHz(pitchEvents(alt->getLayer())),
                           lowHz / 2)) < 10.0);

        // never heard, and never the layer that gets edited
        QVERIFY(!alt->getLayer()->getPlayParameters()->isPlayAudible());
        QVERIFY(m_window->paneStack()->getPane(0)->getSelectedLayer()
                != alt->getLayer());

        // up from one below is one above: none is the reference itself
        m_window->discardModifications();
        m_window->doStepAlternatePitch(true);
        QCOMPARE(alt->getOctaves(), 1);
        QVERIFY(m_window->isDocumentModified());
        QVERIFY(alternateMatchesReference());
        QVERIFY(std::fabs(TestSignals::centsBetween
                          (medianHz(pitchEvents(alt->getLayer())),
                           lowHz * 2)) < 10.0);

        m_window->doStepAlternatePitch(true);
        m_window->doStepAlternatePitch(true);
        m_window->doStepAlternatePitch(true);
        QCOMPARE(alt->getOctaves(), int(AlternatePitchTrack::maxOctaves));
        QVERIFY(!m_window->alternatePitchUpAction()->isEnabled());
        QVERIFY(m_window->alternatePitchDownAction()->isEnabled());

        // the reference was left alone
        QVERIFY(std::fabs(TestSignals::centsBetween
                          (medianHz(pitchEvents(m_window->analyser())),
                           lowHz)) < 10.0);

        sv::Layer *layer = alt->getLayer();
        m_window->doToggleAlternatePitch();
        QVERIFY(!alt->isShown());
        QVERIFY(!documentHasLayer(layer));
        QCOMPARE(alternateLayersInDocument(), 0);
        verifyPlaySourceClean();

        // and it comes back where it was
        m_window->doToggleAlternatePitch();
        QCOMPARE(alt->getOctaves(), int(AlternatePitchTrack::maxOctaves));
        QVERIFY(alternateMatchesReference());
    }

    // Analyse Now gives the reference a new pitch layer and model
    void alternate_pitch_follows_reanalysis() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        AlternatePitchTrack *alt = m_window->alternatePitch();
        m_window->doToggleAlternatePitch();
        sv::ModelId before = alt->getSource();
        QVERIFY(!before.isNone());

        m_window->doAnalyseNow();
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser()), 30000);

        QVERIFY(alt->getSource() != before);
        QCOMPARE(alt->getSource(),
                 m_window->analyser()->getLayer(Analyser::PitchTrack)
                 ->getModel());
        QTRY_VERIFY_WITH_TIMEOUT(alternateMatchesReference(), 5000);

        // and an edit to the reference reaches it
        auto ref = pitchEvents(m_window->analyser());
        m_window->analyser()->shiftOctave
            (sv::Selection(ref.front().getFrame(),
                           ref.back().getFrame() + 1), true);
        QTRY_VERIFY_WITH_TIMEOUT
            (std::fabs(TestSignals::centsBetween
                       (medianHz(pitchEvents(alt->getLayer())), lowHz)) < 10.0,
             5000);
        QVERIFY(alternateMatchesReference());
    }

    void alternate_pitch_followed_during_take() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        AlternatePitchTrack *alt = m_window->alternatePitch();
        m_window->doToggleAlternatePitch();
        sv::Pane *pane = m_window->paneStack()->getPane(0);
        sv::Layer *reference =
            m_window->analyser()->getLayer(Analyser::PitchTrack);
        QVERIFY(!reference->isLayerDormant(pane));

        startTake();
        if (QTest::currentTestFailed()) return;
        QCOMPARE(colourOf(alt->getLayer()), colourNamed("Dark Brown"));
        QVERIFY(!alt->getLayer()->isLayerDormant(pane));
        QVERIFY(reference->isLayerDormant(pane));
        QVERIFY(!m_window->alternatePitchAction()->isEnabled());
        QVERIFY(!m_window->alternatePitchDownAction()->isEnabled());
        QTest::qWait(600);
        QVERIFY(reference->isLayerDormant(pane));

        stopTake();
        if (QTest::currentTestFailed()) return;
        QCOMPARE(colourOf(alt->getLayer()), colourNamed("Faded Brown"));
        QVERIFY(!reference->isLayerDormant(pane));
        QVERIFY(m_window->alternatePitchAction()->isEnabled());
        QVERIFY(alternateMatchesReference());

        // The setting that Show Pitch Track keeps was not touched
        QVERIFY(m_window->analyser()->isVisible(Analyser::PitchTrack));
        QSettings settings;
        settings.beginGroup("Analyser");
        QVERIFY(settings.value
                (QString("visible-%1").arg(int(Analyser::PitchTrack)),
                 true).toBool());
        settings.endGroup();

        // A take with no alternate track hides nothing
        m_window->doToggleAlternatePitch();
        startTake();
        if (QTest::currentTestFailed()) return;
        QVERIFY(!reference->isLayerDormant(pane));
        waitForSomethingRecorded();
        stopTake();
    }

    // The reference and the background music are heard transposed, with
    // the pitch track and the notes that are played along with them, and
    // the singing as it was sung
    void transposition_is_heard() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(TestSignals::sine(lowHz, rate, int(5 * rate),
                                                 0.3)));
        if (QTest::currentTestFailed()) return;
        m_window->doLoadBackgroundMusic
            (writeWav(TestSignals::sine(swapHz, rate, int(5 * rate), 0.3)));
        QVERIFY(m_window->backgroundMusicLayer());
        m_window->loadSingingTrack
            (writeWav(TestSignals::sine(highHz, rate, int(5 * rate), 0.3)));
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser2()), 30000);

        auto playFor = [this](int ms, size_t &from) {
            from = m_window->fake()->getCapturedOutput().size();
            m_window->seekTo(0);
            m_window->doPlay();
            QTest::qWait(ms);
            QVERIFY(m_window->playSource()->isPlaying());
            m_window->doPlay();
            from += size_t(0.5 * rate);
            QVERIFY(m_window->fake()->getCapturedOutput().size() >
                    from + 26400);
        };

        size_t from = 0;
        playFor(1300, from);
        if (QTest::currentTestFailed()) return;
        double plainReference = heard(0, from, lowHz);
        double plainMusic = heard(0, from, swapHz);
        double plainSinging = heard(0, from, highHz);
        double plainNotes = heard(1, from, lowHz);
        QVERIFY(plainReference > 0.02);
        QVERIFY(plainMusic > 0.02);
        QVERIFY(plainSinging > 0.02);
        QVERIFY(plainNotes > 0.005);

        for (int i = 0; i < 3; ++i) m_window->transposeUpAction()->trigger();
        QCOMPARE(m_window->playSource()->getTransposition(), 3.0);
        playFor(1300, from);
        if (QTest::currentTestFailed()) return;

        auto alike = [](double a, double b) {
            return a > 0.8 * b && a < 1.25 * b;
        };
        double reference = heard(0, from, transposed(lowHz, 3));
        double music = heard(0, from, transposed(swapHz, 3));
        double singing = heard(0, from, highHz);
        double notes = heard(1, from, transposed(lowHz, 3));
        QString detail = QString("reference %1 (%2), music %3 (%4), singing "
                                 "%5 (%6), its pitch and notes %7 (%8)")
            .arg(reference).arg(plainReference).arg(music).arg(plainMusic)
            .arg(singing).arg(plainSinging).arg(notes).arg(plainNotes);
        QVERIFY2(alike(reference, plainReference) && alike(music, plainMusic) &&
                 alike(singing, plainSinging) && notes > 0.3 * plainNotes,
                 qPrintable(detail));

        // And nothing is left where it was, or of the singing moved
        for (int ear : { 0, 1 }) {
            for (double gone : { lowHz, swapHz, transposed(highHz, 3) }) {
                double left = heard(ear, from, gone);
                QVERIFY2(left < 0.1 * std::min(plainReference, plainMusic),
                         qPrintable(QString("%1 Hz is heard at %2 in ear %3; ")
                                    .arg(gone).arg(left).arg(ear) + detail));
            }
        }
    }

    // Changed while it plays, it is heard within a moment, and playback
    // does not break off to work it out
    void transposition_changes_during_playback() {
        makeWindow(FakeAudioIO::Config(), true, false);
        openReference(writeWav(TestSignals::sine(lowHz, rate, int(8 * rate),
                                                 0.3)));
        if (QTest::currentTestFailed()) return;

        size_t start = m_window->fake()->getCapturedOutput().size();
        m_window->doPlay();
        QTest::qWait(1000);
        QVERIFY(m_window->playSource()->isPlaying());

        m_window->transposeDownAction()->trigger();
        QTest::qWait(300);
        m_window->transposeDownAction()->trigger();
        size_t changed = m_window->fake()->getCapturedOutput().size();
        QTest::qWait(1500);
        sv::sv_frame_t at = m_window->playbackFrame();
        size_t now = m_window->fake()->getCapturedOutput().size();
        m_window->doPlay();

        double moved = heard(0, changed + size_t(0.7 * rate),
                             transposed(lowHz, -2));
        QVERIFY2(moved > 0.05, qPrintable(QString("%1").arg(moved)));

        // No silence once it had begun
        auto output = m_window->fake()->getCapturedOutput(0);
        size_t from = start;
        while (from < now && std::fabs(output[from]) < 0.01f) ++from;
        size_t quiet = 0, longest = 0;
        for (size_t i = from; i < now; ++i) {
            quiet = (std::fabs(output[i]) < 1e-3f ? quiet + 1 : 0);
            longest = std::max(longest, quiet);
        }
        QVERIFY2(longest < size_t(0.005 * rate),
                 qPrintable(QString("playback was silent for %1 frames")
                            .arg(longest)));

        // Nor did the song stand still or skip: the playhead is where the
        // time played puts it
        double played = double(now - from) / rate, reached = double(at) / rate;
        QVERIFY2(std::fabs(played - reached) < 0.15,
                 qPrintable(QString("%1 s were played, and the playhead is "
                                    "at %2 s").arg(played).arg(reached)));
    }

    // Round and round over a selection, transposed: each time round has
    // the end of the selection and then its start again, at the pitch
    // asked for and at their time, and nothing breaks off in between.
    //
    // The short one is read again from what the shifter made before. The
    // long one is longer than that, and than what is buffered ahead
    void transposed_loop_goes_round() {
        makeWindow(FakeAudioIO::Config(), true, false);
        const double step = 5.0; // from the low tone to the high one
        auto reference = TestSignals::sine(lowHz, rate, int(step * rate), 0.3);
        const auto high = TestSignals::sine(highHz, rate, int(2 * rate), 0.3);
        reference.insert(reference.end(), high.begin(), high.end());
        openReference(writeWav(reference));
        if (QTest::currentTestFailed()) return;
        for (int i = 0; i < 2; ++i) m_window->transposeUpAction()->trigger();

        const struct { double start, end, from, seconds; } loops[] = {
            { 4.5, 5.5, 4.5, 2.4 },
            { 1.0, 5.4, 4.8, 1.5 }
        };
        for (const auto &loop : loops) {
            m_window->loopOver(sv::sv_frame_t(loop.start * rate),
                               sv::sv_frame_t(loop.end * rate));
            size_t began = 0;
            playFrom(sv::sv_frame_t(loop.from * rate), began);
            if (QTest::currentTestFailed()) return;
            const size_t end = began + size_t(loop.seconds * rate);
            waitUntilPlayed(end);
            if (QTest::currentTestFailed()) return;
            QVERIFY(m_window->playSource()->isPlaying());
            m_window->doPlay();
            const auto output = m_window->fake()->getCapturedOutput(0);

            const size_t silent = longestSilence(output, began, end);
            QVERIFY2(silent < size_t(0.005 * rate),
                     qPrintable(QString("playback was silent for %1 frames")
                                .arg(silent)));

            // Whether the high tone is due so many seconds after the start
            auto highAt = [&](double t) {
                double at = loop.from + t;
                while (at >= loop.end) at -= loop.end - loop.start;
                return at >= step;
            };

            // 0.15 s at a time, wherever there is one tone in all of it
            // and for 30 ms around it
            int lows = 0, highs = 0;
            for (double t = 0.03; t + 0.18 < loop.seconds; t += 0.05) {
                const bool isHigh = highAt(t - 0.03);
                bool steady = true;
                for (double dt = 0.0; dt < 0.21; dt += 0.01) {
                    if (highAt(t - 0.03 + dt) != isHigh) steady = false;
                }
                if (!steady) continue;
                ++(isHigh ? highs : lows);
                const size_t from = began + size_t(t * rate);
                const size_t n = size_t(0.15 * rate);
                float peak = 0.f;
                for (size_t i = 0; i < n; ++i) {
                    peak = std::max(peak, std::fabs(output[from + i]));
                }
                const double lowLevel = amplitudeAt
                    (output, from, n, transposed(lowHz, 2)) / peak;
                const double highLevel = amplitudeAt
                    (output, from, n, transposed(highHz, 2)) / peak;
                const double right = isHigh ? highLevel : lowLevel;
                const double wrong = isHigh ? lowLevel : highLevel;
                QVERIFY2(right > 0.6 && wrong < 0.2,
                         qPrintable(QString("%1 s after the start the %2 tone "
                                            "is due, and is heard at %3 of "
                                            "the level, the other at %4")
                                    .arg(t).arg(isHigh ? "high" : "low")
                                    .arg(right).arg(wrong)));
            }
            QVERIFY(lows > 3 && highs > 2);
        }
    }

    // The transposition changed while playback goes round a selection:
    // the other pitch is heard within a second, and the song neither
    // stands still nor skips for it
    void transposition_changes_while_looping() {
        makeWindow(FakeAudioIO::Config(), true, false);
        // Past what is buffered ahead, so that no count of frames ends up
        // before the start of the song
        openReference(writeWav(notesHalfASecondApart("llllllllllhh")));
        if (QTest::currentTestFailed()) return;
        m_window->transposeUpAction()->trigger();

        m_window->loopOver(sv::sv_frame_t(4.5 * rate),
                           sv::sv_frame_t(5.5 * rate));
        size_t began = 0;
        playFrom(sv::sv_frame_t(4.5 * rate), began);
        if (QTest::currentTestFailed()) return;

        // To +3 in the pause before the 3rd note, and to -2 in the 6th
        const double changes[] = { 0.85, 2.6 };
        for (double at : changes) {
            waitUntilPlayed(began + size_t(at * rate));
            if (QTest::currentTestFailed()) return;
            const int by = (at < 1.0 ? 2 : -5);
            for (int i = 0; i < std::abs(by); ++i) {
                (by > 0 ? m_window->transposeUpAction()
                 : m_window->transposeDownAction())->trigger();
            }
        }
        waitUntilPlayed(began + size_t(3.5 * rate));
        if (QTest::currentTestFailed()) return;
        m_window->doPlay();

        const auto notes = notesHeard
            (m_window->fake()->getCapturedOutput(0), began, 7);
        const QString heard = describe(notes);
        for (int i = 0; i < 7; ++i) {
            // The new pitch from the first whole note after the change on
            const int semitones = (i < 2 ? 1 : i < 6 ? 3 : -2);
            const double due = transposed(i % 2 ? highHz : lowHz, semitones);
            if (i != 5) {
                QVERIFY2(std::fabs(TestSignals::centsBetween
                                   (notes[i].hz, due)) < 20.0,
                         qPrintable(QString("note %1 should have been %2 Hz: ")
                                    .arg(i).arg(due) + heard));
            }
            QVERIFY2(std::fabs(notes[i].lateMs) < 10.0,
                     qPrintable(QString("note %1 came too early or late: ")
                                .arg(i) + heard));
        }
    }

    // As above, just as playback goes back to the start of a selection
    // longer than what is buffered ahead: it still goes back there, and
    // goes on from there
    void transposition_changes_at_the_end_of_a_loop() {
        makeWindow(FakeAudioIO::Config(), true, false);
        openReference(writeWav(notesHalfASecondApart("lllhlhhllhh")));
        if (QTest::currentTestFailed()) return;
        m_window->transposeUpAction()->trigger();

        // "hlhhllh", and played from the last two of them on
        m_window->loopOver(sv::sv_frame_t(1.5 * rate),
                           sv::sv_frame_t(5.0 * rate));
        size_t began = 0;
        playFrom(sv::sv_frame_t(4.0 * rate), began);
        if (QTest::currentTestFailed()) return;

        // The first note is heard 0.1 s after the start. The jump is
        // played in the time that new buffers take to be got ready
        const size_t jump = began + size_t(0.9 * rate);
        waitUntilPlayed(jump - 1200);
        if (QTest::currentTestFailed()) return;
        m_window->transposeUpAction()->trigger();
        const size_t changed = playedFrames();
        waitUntilPlayed(began + size_t(2.4 * rate));
        if (QTest::currentTestFailed()) return;
        m_window->doPlay();

        const auto notes = notesHeard
            (m_window->fake()->getCapturedOutput(0), began, 5);
        const QString heard = QString("changed %1 frames before the jump; ")
            .arg(qint64(jump) - qint64(changed)) + describe(notes);
        for (int i = 0; i < 5; ++i) {
            const double due = transposed("lhhlh"[i] == 'l' ? lowHz : highHz,
                                          i < 2 ? 1 : 2);
            QVERIFY2(std::fabs(TestSignals::centsBetween
                               (notes[i].hz, due)) < 20.0,
                     qPrintable(QString("note %1 should have been %2 Hz: ")
                                .arg(i).arg(due) + heard));
            QVERIFY2(std::fabs(notes[i].lateMs) < 10.0,
                     qPrintable(QString("note %1 came too early or late: ")
                                .arg(i) + heard));
        }
    }

    // Looping turned off while playback goes round, with the jump back
    // to the start in what is buffered ahead: playback goes on from where
    // it is to the end of the selection, and no further
    void looping_is_turned_off_while_playing() {
        makeWindow(FakeAudioIO::Config(), true, false);
        openReference(writeWav(notesHalfASecondApart("llllllllllhh")));
        if (QTest::currentTestFailed()) return;
        for (int semitones : { 0, 2 }) {
            while (m_window->takes()->getTransposition() < semitones) {
                m_window->transposeUpAction()->trigger();
            }
            m_window->loopOver(sv::sv_frame_t(4.5 * rate),
                               sv::sv_frame_t(5.5 * rate));
            size_t began = 0;
            playFrom(sv::sv_frame_t(4.5 * rate), began);
            if (QTest::currentTestFailed()) return;

            // In the pause before the 4th note, the last of the selection
            waitUntilPlayed(began + size_t(1.3 * rate));
            if (QTest::currentTestFailed()) return;
            m_window->setLooping(false);
            waitUntilPlayed(began + size_t(2.4 * rate));
            if (QTest::currentTestFailed()) return;
            if (m_window->playSource()->isPlaying()) m_window->doPlay();

            const auto output = m_window->fake()->getCapturedOutput(0);
            const auto notes = notesHeard(output, began, 4);
            const QString heard = QString("at %1 semitones: ").arg(semitones) +
                describe(notes);
            for (int i = 0; i < 4; ++i) {
                const double due = transposed(i % 2 ? highHz : lowHz,
                                              semitones);
                QVERIFY2(std::fabs(TestSignals::centsBetween
                                   (notes[i].hz, due)) < 20.0 &&
                         std::fabs(notes[i].lateMs) < 10.0,
                         qPrintable(QString("note %1 should have been %2 Hz, "
                                            "and in time ").arg(i).arg(due) +
                                    heard));
            }
            const size_t over = began + size_t(1.8 * rate);
            float after = 0.f;
            for (size_t i = over; i < output.size(); ++i) {
                after = std::max(after, std::fabs(output[i]));
            }
            QVERIFY2(after < 0.01f,
                     qPrintable(QString("it went on after the selection, at "
                                        "a level of %1; ").arg(after) + heard));
        }
    }

    // Another part of the song selected while playback goes round one:
    // that is played next, and from its very start, however long it took
    // to get ready
    void another_selection_is_played_from_its_start() {
        openInSixteenChannels(notesHalfASecondApart("lhllllllll---"));
        if (QTest::currentTestFailed()) return;
        for (int semitones : { 0, 2 }) {
            while (m_window->takes()->getTransposition() < semitones) {
                m_window->transposeUpAction()->trigger();
            }
            m_window->loopOver(sv::sv_frame_t(4.5 * rate),
                               sv::sv_frame_t(6.5 * rate));
            size_t began = 0;
            playFrom(sv::sv_frame_t(4.5 * rate), began);
            if (QTest::currentTestFailed()) return;

            // In the long pause after its one note, to a selection that
            // begins with the high note. The note is over later than its
            // length says where playback runs dry in it
            QTRY_VERIFY_WITH_TIMEOUT
                (soundSince(began) > size_t(0.24 * rate), 5000);
            waitUntilPlayed(playedFrames() + size_t(0.05 * rate));
            if (QTest::currentTestFailed()) return;
            const size_t changed = playedFrames();
            m_window->selectOnly(sv::sv_frame_t(0.6 * rate),
                                 sv::sv_frame_t(1.5 * rate));

            // How long the high note is, up to the low one after it
            const double between = transposed(std::sqrt(lowHz * highHz),
                                              semitones);
            double ms = 0.0, hz = 0.0;
            QString heard;
            bool whole = false;
            QElapsedTimer waited;
            waited.start();
            while (!whole && waited.elapsed() < 8000) {
                QTest::qWait(100);
                const auto output = m_window->fake()->getCapturedOutput(0);
                double frames = 0.0, longest = 0.0;
                heard = QString("at %1 semitones, after the change:")
                    .arg(semitones);
                for (const auto &stretch : stretchesOfSound(output, changed)) {
                    const double length = double(stretch.to - stretch.from);
                    heard += QString(" %1 Hz for %2 ms;")
                        .arg(stretch.hz).arg(1000.0 * length / rate);
                    if (stretch.hz > between) {
                        frames += length;
                        if (length > longest) {
                            longest = length;
                            hz = loudestHz(output, double(stretch.from) / rate +
                                           0.02);
                        }
                    } else if (frames > 0.0) {
                        whole = true;
                        break;
                    }
                }
                ms = 1000.0 * frames / rate;
            }
            m_window->doPlay();
            QVERIFY2(whole, qPrintable(heard));
            QVERIFY2(std::fabs(TestSignals::centsBetween
                               (hz, transposed(highHz, semitones))) < 20.0,
                     qPrintable(heard));
            QVERIFY2(std::fabs(ms - 250.0) < 10.0, qPrintable(heard));
        }
    }

    // The fader of a track dragged while it plays transposed: its level
    // moves in the same small steps as at the song's own key, with no
    // break and no jump in the wave where the buffers are made anew
    void level_changes_while_transposed() {
        makeWindow(FakeAudioIO::Config(), true, false);
        openReference(writeWav(TestSignals::sine(lowHz, rate, int(5 * rate),
                                                 0.3)));
        if (QTest::currentTestFailed()) return;

        for (int semitones : { 0, 2 }) {
            while (m_window->takes()->getTransposition() < semitones) {
                m_window->transposeUpAction()->trigger();
            }
            moveReferenceLevel(1.f);
            size_t began = 0;
            playFrom(0, began);
            if (QTest::currentTestFailed()) return;

            // Each move after the last one has been heard, or two might be
            // heard as one of twice the size
            const float step = 0.05f;
            waitUntilPlayed(began + size_t(0.4 * rate));
            for (int i = 1; i <= 5; ++i) {
                if (QTest::currentTestFailed()) return;
                moveReferenceLevel(1.f - i * step);
                waitUntilPlayed(playedFrames() + size_t(0.2 * rate));
            }
            const size_t end = playedFrames() + size_t(0.2 * rate);
            waitUntilPlayed(end);
            if (QTest::currentTestFailed()) return;
            m_window->doPlay();

            const auto output = m_window->fake()->getCapturedOutput(0);
            const double hz = transposed(lowHz, semitones);
            const size_t second = size_t(0.2 * rate);
            const double before = amplitudeAt(output, began + second,
                                              second, hz);
            const double after = amplitudeAt(output, end - second,
                                             second, hz);
            const size_t silent = longestSilence(output, began, end);
            // From 50 ms on: the tone's own beginning is a jump
            const double jump = largestJump
                (output, began + size_t(0.05 * rate), end, hz);
            const QString detail =
                QString("at %1 semitones the level went from %2 to %3, the "
                        "longest silence was %4 frames, the largest jump %5")
                .arg(semitones).arg(before).arg(after).arg(silent).arg(jump);

            QVERIFY2(std::fabs(after / before - 0.75) < 0.05,
                     qPrintable(detail));
            QVERIFY2(silent < size_t(0.005 * rate), qPrintable(detail));
            QVERIFY2(jump < 1.5 * step * before, qPrintable(detail));
        }
    }

    // And while it goes round a selection: the song goes on in time
    void level_changes_while_looping_transposed() {
        makeWindow(FakeAudioIO::Config(), true, false);
        openReference(writeWav(notesHalfASecondApart("llllllllllhh")));
        if (QTest::currentTestFailed()) return;
        m_window->loopOver(sv::sv_frame_t(4.5 * rate),
                           sv::sv_frame_t(5.5 * rate));

        QStringList heard;
        bool inTime = true;
        for (int semitones : { 0, 2 }) {
            while (m_window->takes()->getTransposition() < semitones) {
                m_window->transposeUpAction()->trigger();
            }
            moveReferenceLevel(1.f);
            size_t began = 0;
            playFrom(sv::sv_frame_t(4.5 * rate), began);
            if (QTest::currentTestFailed()) return;
            for (int i = 1; i <= 3; ++i) {
                // In the pauses before the 2nd to the 4th note
                waitUntilPlayed(began + size_t((0.5 * i - 0.15) * rate));
                if (QTest::currentTestFailed()) return;
                moveReferenceLevel(1.f - i * 0.05f);
            }
            waitUntilPlayed(began + size_t(2.0 * rate));
            if (QTest::currentTestFailed()) return;
            m_window->doPlay();

            const auto notes = notesHeard
                (m_window->fake()->getCapturedOutput(0), began, 4);
            heard << QString("at %1 semitones: ").arg(semitones) +
                describe(notes);
            for (const auto &note : notes) {
                if (!(std::fabs(note.lateMs) < 10.0)) inTime = false;
            }
        }
        QVERIFY2(inTime, qPrintable(heard.join("; ")));
    }

    // Played from standstill, the song is heard within a moment, although
    // it has to be transposed first, however far
    void transposed_playback_starts_promptly() {
        openLowThenHigh();
        if (QTest::currentTestFailed()) return;
        for (int semitones : { 0, 1, SingingTakes::maxTransposition,
                               SingingTakes::minTransposition }) {
            m_window->doTransposeTo(semitones);
            QCOMPARE(m_window->playSource()->getTransposition(),
                     double(semitones));
            stopInTheHighTone();
            if (QTest::currentTestFailed()) return;
            playTheLowTone(semitones);
            if (QTest::currentTestFailed()) return;
        }
    }

    // Transposed after playback has stopped, and played again from the
    // start: that is what is heard, not first a moment of what the change
    // had buffered from where playback had stopped
    void transposed_after_stopping_plays_from_the_start() {
        openLowThenHigh();
        if (QTest::currentTestFailed()) return;
        stopInTheHighTone();
        if (QTest::currentTestFailed()) return;
        QTest::qWait(50);
        m_window->transposeUpAction()->trigger();
        // While nothing plays, the thread that fills the buffers looks
        // every 3 s, and gets only the beginning of the new ones ready at
        // its first look. stop() wakes it for that, instead of a wait
        m_window->playSource()->stop();
        QTest::qWait(150);
        playTheLowTone(1);
    }

    // The same, stopped in the moment between a change and when it is
    // heard, which is a long one on a machine that is slow at transposing
    void stopped_right_after_a_change_plays_from_the_start() {
        openInSixteenChannels(lowThenHigh());
        if (QTest::currentTestFailed()) return;
        size_t began = 0;
        playFrom(sv::sv_frame_t(3.0 * rate), began);
        if (QTest::currentTestFailed()) return;
        waitUntilPlayed(began + size_t(0.2 * rate));
        if (QTest::currentTestFailed()) return;
        m_window->transposeUpAction()->trigger();
        waitUntilPlayed(playedFrames() + size_t(0.2 * rate));
        if (QTest::currentTestFailed()) return;
        m_window->doPlay();
        QVERIFY(!m_window->playSource()->isPlaying());
        playTheLowTone(1, 3000);
    }

    // On a machine that is slow at transposing, playback goes on in the
    // old key until enough is ready in the new one
    void transposition_changes_without_a_break_when_slow() {
        openInSixteenChannels(TestSignals::sine(lowHz, rate, int(4 * rate),
                                                0.3));
        if (QTest::currentTestFailed()) return;

        size_t began = 0;
        playFrom(0, began);
        if (QTest::currentTestFailed()) return;
        waitUntilPlayed(began + size_t(0.3 * rate));
        if (QTest::currentTestFailed()) return;
        const size_t changed = playedFrames();
        m_window->transposeUpAction()->trigger();
        QCOMPARE(m_window->playSource()->getTransposition(), 1.0);
        const size_t end = changed + size_t(0.9 * rate);
        waitUntilPlayed(end);
        if (QTest::currentTestFailed()) return;
        m_window->doPlay();

        const auto output = m_window->fake()->getCapturedOutput(0);
        const size_t silent = longestSilence(output, began, end);
        const size_t n = size_t(0.15 * rate);
        size_t moved = changed;
        while (moved < end && amplitudeAt(output, moved, n, lowHz) >
               amplitudeAt(output, moved, n, transposed(lowHz, 1))) {
            moved += 512;
        }
        QVERIFY2(silent < size_t(0.005 * rate),
                 qPrintable(QString("playback was silent for %1 frames, and "
                                    "the new pitch was heard after %2 s")
                            .arg(silent)
                            .arg(double(moved - changed) / rate + 0.075)));
    }

    // The microphone hears the music and nothing else, so what a take
    // holds is what was played: at the transposed pitch, and at the time
    // the reference has it, which is where a singer in time would be.
    //
    // Asked of the take's audio, not of its pitch track: pYIN takes a
    // steady tone that repeats exactly, at a period that is no whole
    // number of samples, for one some octaves lower (247.5 Hz for 61.9),
    // and a transposed test tone is such a tone. So is one made at that
    // pitch with nothing above 20 kHz, which no shifter has touched
    void transposed_music_keeps_its_time_in_a_take() {
        FakeAudioIO::Config config;
        config.playbackLatency = 2 * 4096;
        config.recordLatency = 4096;
        config.inputDelay = 3 * 4096;
        config.loopback = true;
        makeWindow(config, true, false);
        m_window->setPlayReferenceWhileRecording(true);
        const auto reference = partedNotes(0.75, 0.75);
        openReference(writeWav(reference));
        if (QTest::currentTestFailed()) return;

        for (int i = 0; i < 2; ++i) m_window->transposeUpAction()->trigger();
        take(2200);
        if (QTest::currentTestFailed()) return;

        // The take was made at the transposition that was set before there
        // was one
        QCOMPARE(m_window->takes()->getTakeCount(), 1);
        QCOMPARE(m_window->takes()->getTransposition(), 2);

        QVERIFY(takeAudio());
        QTRY_VERIFY(takeAudio()->isReady());
        const auto sound = takeSound();
        for (double at : { 0.3, 1.0 }) {
            double was = loudestHz(reference, at);
            double heardAs = loudestHz(sound, at);
            double off = TestSignals::centsBetween(heardAs, transposed(was, 2));
            QVERIFY2(std::fabs(off) < 10.0,
                     qPrintable(QString("the music was %1 Hz %2 s in, %3 "
                                        "cents off (%4 in the reference)")
                                .arg(heardAs).arg(at).arg(off).arg(was)));
        }

        // Within a hop, as two are a block of the device's
        sv::sv_frame_t want = noteStart(reference, 0.75);
        sv::sv_frame_t began = noteStart(sound, 0.75);
        QVERIFY(std::llabs(want - sv::sv_frame_t(0.75 * rate)) <= hop);
        QVERIFY(began > 0);
        QVERIFY2(std::llabs(began - want) <= hop,
                 qPrintable(QString("the high note was heard at %1, and is "
                                    "at %2 in the reference")
                            .arg(began).arg(want)));
    }

    // The same after playback has been elsewhere in the song, as it has
    // when the singer listened first and went back to the start to sing:
    // the take begins with the start of the song, and is not late by what
    // had been buffered from where playback had stopped
    void transposed_take_after_playing_elsewhere_is_in_time() {
        FakeAudioIO::Config config;
        config.playbackLatency = 2 * 4096;
        config.recordLatency = 4096;
        config.inputDelay = 3 * 4096;
        config.loopback = true;
        makeWindow(config, true, false);
        m_window->setPlayReferenceWhileRecording(true);
        // Silence, a low note from 0.5 s on, silence, and a high one
        auto song = silence(0.5);
        const auto notes = partedNotes(1.0, 1.0);
        song.insert(song.end(), notes.begin(), notes.end());
        openReference(writeWav(song));
        if (QTest::currentTestFailed()) return;
        for (int i = 0; i < 2; ++i) m_window->transposeUpAction()->trigger();

        size_t began = 0;
        playFrom(sv::sv_frame_t(1.7 * rate), began);
        if (QTest::currentTestFailed()) return;
        waitUntilPlayed(began + size_t(0.2 * rate));
        if (QTest::currentTestFailed()) return;
        m_window->doPlay();
        m_window->seekTo(0);
        take(1300);
        if (QTest::currentTestFailed()) return;

        QVERIFY(takeAudio());
        QTRY_VERIFY(takeAudio()->isReady());
        const auto sound = takeSound();
        const sv::sv_frame_t want = noteStart(song, 0.5);
        sv::sv_frame_t heard = -1;
        for (double at = 0.5; heard < 0 && at < 1.0; at += 0.05) {
            heard = noteStart(sound, at);
        }
        const double other = amplitudeAt(sound, 0, size_t(0.15 * rate),
                                         transposed(highHz, 2));
        const QString detail =
            QString("the low note is at %1 in the take and at %2 in the "
                    "reference, and the high one at a level of %3 in what "
                    "should be silence").arg(heard).arg(want).arg(other);
        QVERIFY2(heard > 0 && std::llabs(heard - want) <= hop,
                 qPrintable(detail));
        QVERIFY2(other < 0.01, qPrintable(detail));
    }

    // A take into a selection, with a pre-roll, at the song's own key and
    // at another: both start and end where the selection does, and both
    // have the music where it is in the song. The music is picked up in
    // the middle here, where the test above has it from the start
    void transposed_take_into_a_selection_is_placed_as_any_other() {
        const double leadIn = 0.4, P = 0.8, E = 1.5, onset = 1.1;
        FakeAudioIO::Config config;
        config.playbackLatency = 2 * 4096;
        config.recordLatency = 4096;
        config.inputDelay = 3 * 4096;
        config.loopback = true;
        makeWindow(config, true, false);
        m_window->setPlayReferenceWhileRecording(true);
        m_window->setRecordIntoSelection(true);
        setPreRollSeconds(leadIn);
        m_window->setPreRoll(true);
        openReference(writeWav(partedNotes(onset, 1.2)));
        if (QTest::currentTestFailed()) return;
        const Coverage::Range selection(sv::sv_frame_t(P * rate),
                                        sv::sv_frame_t(E * rate));
        m_window->selectRange(selection.start, selection.end);

        struct Heard {
            sv::sv_frame_t first = -1, last = -1, noteAt = -1;
            double lowNote = 0.0, highNote = 0.0;
        };
        auto takeAt = [&](int semitones, Heard &heard) {
            startTake();
            if (QTest::currentTestFailed()) return;
            QCOMPARE(m_window->takePreRoll(), sv::sv_frame_t(leadIn * rate));
            QTRY_VERIFY_WITH_TIMEOUT
                (!m_window->recordTarget()->isRecording(), 5000);
            QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser2()), 30000);
            QCOMPARE(m_window->takes()->getTransposition(), semitones);

            auto ranges = m_window->takes()->getCoverage().getRanges();
            QCOMPARE(int(ranges.size()), 1);
            QCOMPARE(ranges[0], selection);
            auto wave = takeAudio();
            QVERIFY(wave);
            QTRY_VERIFY(wave->isReady());
            QCOMPARE(wave->getFrameCount(), selection.end);

            soundInTake(0, selection.end, heard.first, heard.last);
            const auto sound = takeSound();
            heard.noteAt = noteStart(sound, onset);
            heard.lowNote = loudestHz(sound, P + 0.01);
            heard.highNote = loudestHz(sound, onset + 0.1);
        };

        Heard plain, moved;
        takeAt(0, plain);
        if (QTest::currentTestFailed()) return;
        m_window->doNewEmptyTake();
        for (int i = 0; i < 3; ++i) m_window->transposeDownAction()->trigger();
        takeAt(-3, moved);
        if (QTest::currentTestFailed()) return;

        // What the take at 0 is compared with, for it to mean anything
        QVERIFY(std::llabs(plain.noteAt - sv::sv_frame_t(onset * rate)) <= hop);
        QVERIFY(plain.first >= selection.start);
        QVERIFY(plain.last >= selection.end - hop);

        QString detail = QString("sound over [%1,%2] and the high note at %3 "
                                 "at 0; over [%4,%5] and at %6 at -3")
            .arg(plain.first).arg(plain.last).arg(plain.noteAt)
            .arg(moved.first).arg(moved.last).arg(moved.noteAt);
        QVERIFY2(std::llabs(moved.first - plain.first) <= hop &&
                 std::llabs(moved.last - plain.last) <= hop &&
                 std::llabs(moved.noteAt - plain.noteAt) <= hop,
                 qPrintable(detail));

        double lowOff = TestSignals::centsBetween
            (moved.lowNote, transposed(plain.lowNote, -3));
        double highOff = TestSignals::centsBetween
            (moved.highNote, transposed(plain.highNote, -3));
        QVERIFY2(std::fabs(lowOff) < 10.0 && std::fabs(highOff) < 10.0,
                 qPrintable(QString("the notes were %1 and %2 Hz at 0, and "
                                    "%3 and %4 at -3: %5 and %6 cents off")
                            .arg(plain.lowNote).arg(plain.highNote)
                            .arg(moved.lowNote).arg(moved.highNote)
                            .arg(lowOff).arg(highOff)));
    }

    // The reference's pitch and notes, and the spectrogram under them, are
    // shown as high as they are heard, and there is no layer more for it.
    // What they hold stays in the song's key
    void transposition_moves_what_is_shown_of_the_music() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        QVERIFY(!m_window->transposeUpAction()->isEnabled());
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        Analyser *music = m_window->analyser();
        AlternatePitchTrack *alt = m_window->alternatePitch();
        QVERIFY(m_window->transposeUpAction()->isEnabled());
        QVERIFY(!m_window->transposeToOriginalAction()->isEnabled());
        QCOMPARE(m_window->transpositionShown(), QString("0"));
        QCOMPARE(notShownAt(0), QString());
        const auto pitch = pitchEvents(music);
        const auto notes = noteEvents(music->getLayer(Analyser::Notes));
        const int layers = layersInDocument();
        QVERIFY(!pitch.empty() && !notes.empty());
        m_window->discardModifications();

        m_window->transposeUpAction()->trigger();
        QVERIFY(m_window->isDocumentModified());
        QCOMPARE(m_window->transpositionShown(), QString("+1"));
        QCOMPARE(notShownAt(1), QString());
        QVERIFY(!alt->isShown());
        QCOMPARE(layersInDocument(), layers);

        // The octaves come on top, in a track of their own
        m_window->doToggleAlternatePitch();
        QVERIFY(alt->isShown());
        QVERIFY(alternateMatchesReference());
        QCOMPARE(notShownAt(1), QString());
        m_window->transposeDownAction()->trigger();
        m_window->transposeDownAction()->trigger();
        QCOMPARE(notShownAt(-1), QString());
        m_window->doStepAlternatePitch(true);
        QVERIFY(alternateMatchesReference());
        QCOMPARE(notShownAt(-1), QString());
        m_window->doToggleAlternatePitch();
        QVERIFY(!alt->isShown());

        // The reference is what is sung to, and stays on show
        sv::Pane *pane = m_window->paneStack()->getPane(0);
        sv::Layer *reference = music->getLayer(Analyser::PitchTrack);
        startTake();
        if (QTest::currentTestFailed()) return;
        QVERIFY(!reference->isLayerDormant(pane));
        QCOMPARE(notShownAt(-1), QString());
        // Not to be moved under the singer
        for (QAction *action : { m_window->transposeUpAction(),
                                 m_window->transposeDownAction(),
                                 m_window->transposeUpOctaveAction(),
                                 m_window->transposeToOriginalAction() }) {
            QVERIFY(!action->isEnabled());
        }
        waitForSomethingRecorded();
        stopTake();
        if (QTest::currentTestFailed()) return;
        QCOMPARE(notShownAt(-1), QString());

        // The key is free to change with singing in the take, which stays
        // as it is
        TakeSnapshot before = snapshotTake();
        QVERIFY(m_window->transposeToOriginalAction()->isEnabled());
        m_window->transposeToOriginalAction()->trigger();
        QCOMPARE(m_window->playSource()->getTransposition(), 0.0);
        QCOMPARE(notShownAt(0), QString());
        verifyTakeMatches(before);
        if (QTest::currentTestFailed()) return;

        // Undo is for the recording: the key is none of its business
        m_window->transposeUpAction()->trigger();
        QVERIFY(undoOnce() != "");
        QCOMPARE(m_window->takes()->getTransposition(), 1);
        QCOMPARE(notShownAt(1), QString());

        QCOMPARE(pitchEvents(music), pitch);
        QCOMPARE(noteEvents(music->getLayer(Analyser::Notes)), notes);
        verifyPlaySourceClean();
    }

    // Layers that come while the music is transposed: the reference
    // analysed again, and the candidates of a region outlined in it. That
    // region is of the song as it is, whatever it is shown as
    void an_analysis_while_transposed_is_shown_with_it() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 2.0)));
        if (QTest::currentTestFailed()) return;
        Analyser *music = m_window->analyser();
        for (int i = 0; i < 4; ++i) m_window->transposeUpAction()->trigger();

        sv::Layer *replaced = music->getLayer(Analyser::PitchTrack);
        m_window->doAnalyseNow();
        QTRY_VERIFY_WITH_TIMEOUT(analysed(music), 30000);
        QVERIFY(music->getLayer(Analyser::PitchTrack) != replaced);
        QCOMPARE(notShownAt(4), QString());
        auto pitch = pitchEvents(music);
        const double hz = medianHz(eventsBetween(pitch, sv::sv_frame_t(0.5 * rate),
                                                 sv::sv_frame_t(1.5 * rate)));
        QVERIFY2(std::fabs(TestSignals::centsBetween(hz, lowHz)) < 20.0,
                 qPrintable(QString("%1 Hz").arg(hz)));

        // Outlined around the pitch where it is seen, up and down by two
        // semitones: it is found there, at the pitch the song has it
        sv::Pane *pane = m_window->paneStack()->getPane(0);
        pane->resize(1000, 500); // the window is not on the screen
        const sv::CoordinateScale scale = pane->getEffectiveVerticalExtents("Hz");
        const int top = int(scale.getCoordForValue(pane, transposed(lowHz, 6)));
        const int bottom = int(scale.getCoordForValue(pane,
                                                      transposed(lowHz, 2)));
        const int left = pane->getXForFrame(sv::sv_frame_t(0.5 * rate));
        const int right = pane->getXForFrame(sv::sv_frame_t(1.5 * rate));
        QVERIFY2(top > 0 && bottom > top + 4 && right > left,
                 qPrintable(QString("%1 to %2, %3 to %4").arg(left).arg(right)
                            .arg(top).arg(bottom)));
        QSignalSpy ready(music, &Analyser::pitchCandidatesReady);
        emit pane->regionOutlined(QRect(left, top, right - left, bottom - top));
        QTRY_VERIFY_WITH_TIMEOUT(ready.count() > 0, 30000);

        int candidates = 0;
        for (int i = 0; i < pane->getLayerCount(); ++i) {
            sv::Layer *layer = pane->getLayer(i);
            if (layer->getLayerPresentationName() != "candidate") continue;
            ++candidates;
            QCOMPARE(layer->getDisplayRatio(), transposed(1.0, 4));
            auto model = sv::ModelById::getAs<sv::SparseTimeValueModel>
                (layer->getModel());
            QVERIFY(model);
            const double found = medianHz(model->getAllEvents());
            QVERIFY2(std::fabs(TestSignals::centsBetween(found, lowHz)) < 20.0,
                     qPrintable(QString("%1 Hz").arg(found)));
        }
        QVERIFY2(candidates > 0, "nothing was found in the region");
    }

    void transposition_stops_at_two_octaves() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        // Up as far as it goes and down again, by octaves
        QAction *up = m_window->transposeUpOctaveAction();
        QAction *down = m_window->transposeDownOctaveAction();
        for (int semitones : { 12, 24 }) {
            QVERIFY(up->isEnabled());
            up->trigger();
            QCOMPARE(m_window->takes()->getTransposition(), semitones);
            QCOMPARE(m_window->playSource()->getTransposition(),
                     double(semitones));
            QCOMPARE(notShownAt(semitones), QString());
        }
        QVERIFY(!up->isEnabled());
        QVERIFY(!m_window->transposeUpAction()->isEnabled());
        for (int semitones : { 12, 0, -12, -24 }) {
            QVERIFY(down->isEnabled());
            down->trigger();
            QCOMPARE(m_window->takes()->getTransposition(), semitones);
            QCOMPARE(notShownAt(semitones), QString());
        }
        QVERIFY(!down->isEnabled());
        QVERIFY(!m_window->transposeDownAction()->isEnabled());
        QVERIFY(m_window->transposeUpAction()->isEnabled());

        // Less than an octave from the end, an octave would go past it
        m_window->transposeUpAction()->trigger();
        QVERIFY(m_window->transposeDownAction()->isEnabled());
        QVERIFY(!down->isEnabled());
    }

    // One take in the song's own key and another in the singer's: each is
    // switched to with its music, and both come back with the session
    void transposition_belongs_to_the_take() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 4.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 1.5)));
        if (QTest::currentTestFailed()) return;

        take(600);
        if (QTest::currentTestFailed()) return;
        m_window->doNewEmptyTake();
        m_window->transposeUpAction()->trigger();
        m_window->transposeUpAction()->trigger();
        take(600);
        if (QTest::currentTestFailed()) return;
        sv::ModelId singing = m_window->analyser2()->getMainModelId();
        QVERIFY(!singing.isNone());

        auto verifyAt = [&](int semitones) {
            QCOMPARE(m_window->playSource()->getTransposition(),
                     double(semitones));
            QCOMPARE(m_window->transpositionShown(),
                     SingingTakes::transpositionText(semitones));
            QCOMPARE(notShownAt(semitones), QString());
        };

        verifyAt(2);
        if (QTest::currentTestFailed()) return;
        QVERIFY(m_window->doSwitchToTake(0));
        verifyAt(0);
        if (QTest::currentTestFailed()) return;
        QVERIFY(m_window->doSwitchToTake(1));
        verifyAt(2);
        if (QTest::currentTestFailed()) return;

        // Another go is in the same key, and so is a copy
        m_window->doNewEmptyTake();
        verifyAt(2);
        if (QTest::currentTestFailed()) return;
        QVERIFY(m_window->doDeleteTakeAt(2));
        verifyAt(2);
        if (QTest::currentTestFailed()) return;

        // The files the session names are the songs' own and the takes':
        // transposing writes none
        QString session = m_dir.filePath("transposed.ton");
        QVERIFY(m_window->saveSessionFile(session));
        QCOMPARE(int(wavsIn(TakesFile::takesFolder(session)).size()), 2);
        QByteArray document = sessionDocument(session);
        QCOMPARE(int(document.count("transpose=\"2\"")), 1);

        // Nothing of it stays for the next song
        m_window->doCloseSession();
        openReference(writeWav(tone(highHz, 1.0)));
        if (QTest::currentTestFailed()) return;
        verifyAt(0);
        if (QTest::currentTestFailed()) return;

        reopenSession(session);
        if (QTest::currentTestFailed()) return;
        verifyAt(2);
        if (QTest::currentTestFailed()) return;
        QVERIFY(!m_window->alternatePitchAction()->isChecked());
        QVERIFY(!m_window->isDocumentModified());
        QVERIFY(m_window->doSwitchToTake(0));
        verifyAt(0);
        if (QTest::currentTestFailed()) return;

        // Deleting it goes to the neighbour's
        QVERIFY(m_window->doDeleteTakeAt(0));
        verifyAt(2);
        verifyPlaySourceClean();
    }

    // With the octaves on, their layer is saved as it always was, in the
    // song's key, and is shown in the take's again; and a session with no
    // take yet keeps the transposition as well
    void transposition_with_octaves_session_round_trip() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        m_window->doToggleAlternatePitch();
        m_window->transposeUpAction()->trigger();
        QVERIFY(alternateMatchesReference());
        QCOMPARE(notShownAt(1), QString());
        QCOMPARE(m_window->takes()->getTakeCount(), 0);

        QString session = m_dir.filePath("transposed-octaves.ton");
        QVERIFY(m_window->saveSessionFile(session));
        reopenSession(session);
        if (QTest::currentTestFailed()) return;

        QCOMPARE(m_window->takes()->getTakeCount(), 0);
        QCOMPARE(m_window->takes()->getTransposition(), 1);
        QCOMPARE(m_window->playSource()->getTransposition(), 1.0);
        QVERIFY(m_window->alternatePitchAction()->isChecked());
        QCOMPARE(m_window->alternatePitch()->getOctaves(), -1);
        QCOMPARE(alternateLayersInDocument(), 1);
        QTRY_VERIFY_WITH_TIMEOUT(alternateMatchesReference(), 5000);
        QCOMPARE(notShownAt(1), QString());
    }

    // Undone back to where it was saved, a session has nothing to save --
    // but for a new key, which no undo takes back and which would be lost
    // without a word
    void a_new_key_is_still_to_be_saved_after_an_undo() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 2.0)));
        if (QTest::currentTestFailed()) return;
        QVERIFY(m_window->doSaveSessionAs(m_dir.filePath("new-key.ton")));
        take(500);
        if (QTest::currentTestFailed()) return;
        QVERIFY(m_window->isDocumentModified());

        QCOMPARE(undoOnce(), QString("Record Singing"));
        QVERIFY(!m_window->isDocumentModified());

        QCOMPARE(redoOnce(), QString("Record Singing"));
        m_window->transposeUpAction()->trigger();
        QCOMPARE(undoOnce(), QString("Record Singing"));
        QCOMPARE(m_window->takes()->getTransposition(), 1);
        QVERIFY2(m_window->isDocumentModified(),
                 "the session is taken for saved, and its key is not");

        // Once it is saved, an undo is again all there is to it
        m_window->doSaveSession();
        QVERIFY(!m_window->isDocumentModified());
        QCOMPARE(redoOnce(), QString("Record Singing"));
        QVERIFY(m_window->isDocumentModified());
        QCOMPARE(undoOnce(), QString("Record Singing"));
        QVERIFY(!m_window->isDocumentModified());
    }

    void alternate_pitch_session_round_trip() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        AlternatePitchTrack *alt = m_window->alternatePitch();
        m_window->doToggleAlternatePitch();
        m_window->doStepAlternatePitch(false);
        QCOMPARE(alt->getOctaves(), -2);

        QString session = m_dir.filePath("alternate.ton");
        QVERIFY(m_window->saveSessionFile(session));
        m_window->doCloseSession();
        QVERIFY(!alt->isShown());

        // A session without one must not be given the last one's
        openReference(writeWav(tone(highHz, 1.0)));
        if (QTest::currentTestFailed()) return;
        QVERIFY(!alt->isShown());
        QCOMPARE(alternateLayersInDocument(), 0);

        openReference(session);
        if (QTest::currentTestFailed()) return;
        QVERIFY(alt->isShown());
        QCOMPARE(alt->getOctaves(), -2);
        QVERIFY(m_window->alternatePitchAction()->isChecked());
        QCOMPARE(alternateLayersInDocument(), 1);
        QVERIFY(paneHasLayer(0, alt->getLayer()));
        QCOMPARE(colourOf(alt->getLayer()), colourNamed("Faded Brown"));
        QVERIFY(!alt->getLayer()->getPlayParameters()->isPlayAudible());
        QTRY_VERIFY_WITH_TIMEOUT(alternateMatchesReference(), 5000);
        QVERIFY(std::fabs(TestSignals::centsBetween
                          (medianHz(pitchEvents(alt->getLayer())),
                           lowHz / 4)) < 10.0);

        // The reference is still the black one, and still the one edited
        QCOMPARE(colourOf(m_window->analyser()->getLayer(Analyser::PitchTrack)),
                 colourNamed("Black"));
        QVERIFY(std::fabs(TestSignals::centsBetween
                          (medianHz(pitchEvents(m_window->analyser())),
                           lowHz)) < 10.0);
        QVERIFY(m_window->paneStack()->getPane(0)->getSelectedLayer()
                != alt->getLayer());
    }

    // Timed lyrics: an LRC file imported onto the reference's timeline,
    // drawn along the bottom of pane 0 by LyricsTrack's layer

    void lyrics_import_shows_words() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        QString path = lyricsFixture("moises-exporter-words.lrc");
        QVERIFY(m_window->doImportLyricsFrom(path));

        LyricsTrack *lyrics = m_window->lyrics();
        QVERIFY(lyrics->isShown());
        QVERIFY(lyrics->isVisible());
        QCOMPARE(lyricsLayersInDocument(), 1);
        QCOMPARE(lyricsLayersInPane0(), 1);
        sv::RegionLayer *layer = lyrics->getLayer();
        QVERIFY(paneHasLayer(0, layer));
        QCOMPARE(int(layer->getPlotStyle()), int(sv::RegionLayer::PlotLyrics));
        QCOMPARE(int(layer->getVerticalScale()),
                 int(sv::RegionLayer::EqualSpaced));
        QCOMPARE(colourOf(layer), colourNamed("Grey"));
        QVERIFY(!layer->isLayerEditable());
        QCOMPARE(layer->getLayerPresentationName(),
                 QString("Kesäyön testilaulu"));

        // Every word, at its frame, with its label
        sv::EventVector expected = expectedLyricsEvents(path);
        QCOMPARE(int(expected.size()), 13);
        QCOMPARE(lyricsEvents(), expected);

        Lyrics parsed = lyricsIn(path);
        QString counts = QString("Imported %1 words in %2 lines.")
            .arg(parsed.words.size()).arg(parsed.lineCount());
        QVERIFY2(m_window->statusText().startsWith(counts),
                 qPrintable(m_window->statusText()));

        QVERIFY(m_window->removeLyricsAction()->isEnabled());
        QVERIFY(m_window->showLyricsAction()->isEnabled());
        QVERIFY(m_window->showLyricsAction()->isChecked());
    }

    // Like loading background music: not undoable, and nothing goes onto
    // the undo stack or comes off it, but the session has changed
    void lyrics_import_leaves_history_alone() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        auto *history = sv::CommandHistory::getInstance();
        history->addCommand(new sv::GenericCommand
                            ("Earlier Edit", []() {}, []() {}), false);
        m_window->discardModifications();
        QSignalSpy commands(history, qOverload<>
                            (&sv::CommandHistory::commandExecuted));

        QVERIFY(m_window->doImportLyricsFrom
                (lyricsFixture("moises-exporter-words.lrc")));
        QCOMPARE(int(commands.count()), 0);
        QVERIFY(m_window->isDocumentModified());

        sv::Layer *layer = m_window->lyrics()->getLayer();
        QCOMPARE(undoOnce(), QString("Earlier Edit"));
        QCOMPARE(undoOnce(), QString());
        QVERIFY(m_window->lyrics()->isShown());
        QVERIFY(m_window->lyrics()->getLayer() == layer);
        QVERIFY(paneHasLayer(0, layer));
    }

    // The play source takes in the model of every layer in a view, and
    // the last end of them is where playback ends
    void lyrics_do_not_extend_playback() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        sv::AudioCallbackPlaySource *playSource = m_window->playSource();
        sv::sv_frame_t playEnd = playSource->getPlayEndFrame();
        QVERIFY(playEnd > 0);

        // Two words within the second of reference, and one well after it
        QVERIFY(m_window->doImportLyricsFrom
                (writeLrc("[00:00.20]<00:00.20>Yksi <00:00.60>kaksi\n"
                          "[00:03.00]<00:03.00>Kolme\n")));
        sv::ModelId model = m_window->lyrics()->getModelId();
        QVERIFY(!model.isNone());
        QVERIFY2(sv::ModelById::get(model)->getEndFrame() > playEnd,
                 "the lyrics end within the reference: this shows nothing");

        QVERIFY2(playSource->getModels().count(model) == 0,
                 "the play source holds the lyrics");
        // Not equal: taking a model out works the end out again from the
        // models' ends as they are now, and one of pYIN's may be shorter
        // than it was when it came in
        QVERIFY2(playSource->getPlayEndFrame() <= playEnd,
                 qPrintable(QString("playback ends at frame %1, later than "
                                    "%2 before the import")
                            .arg(playSource->getPlayEndFrame()).arg(playEnd)));
        verifyPlaySourceClean();

        QVERIFY2(m_window->statusText().contains
                 ("1 word starts after the end of the reference."),
                 qPrintable(m_window->statusText()));

        // The same once the session is opened again: the load puts the
        // model of every layer it adds to a view into the play source
        QString session = m_dir.filePath("lyrics-past-the-end.ton");
        QVERIFY(m_window->saveSessionFile(session));
        reopenSession(session);
        if (QTest::currentTestFailed()) return;

        QVERIFY(m_window->lyrics()->isShown());
        model = m_window->lyrics()->getModelId();
        QVERIFY(!model.isNone());
        sv::sv_frame_t lyricsEnd = sv::ModelById::get(model)->getEndFrame();
        playSource = m_window->playSource();
        QVERIFY2(playSource->getModels().count(model) == 0,
                 "the play source holds the lyrics of the session");
        QVERIFY2(playSource->getPlayEndFrame() < lyricsEnd,
                 qPrintable(QString("playback ends at frame %1, with the "
                                    "lyrics, which end at %2")
                            .arg(playSource->getPlayEndFrame())
                            .arg(lyricsEnd)));
        verifyPlaySourceClean();
    }

    void lyrics_reimport_replaces() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        LyricsTrack *lyrics = m_window->lyrics();
        QVERIFY(m_window->doImportLyricsFrom
                (lyricsFixture("moises-exporter-words.lrc")));
        sv::ModelId first = lyrics->getModelId();

        QString path = lyricsFixture("lrc-with-ends.lrc");
        QVERIFY(m_window->doImportLyricsFrom(path));
        QCOMPARE(lyricsLayersInDocument(), 1);
        QCOMPARE(lyricsLayersInPane0(), 1);
        QVERIFY(lyrics->getModelId() != first);
        QCOMPARE(lyricsEvents(), expectedLyricsEvents(path));
        QCOMPARE(lyrics->getLayer()->getLayerPresentationName(),
                 QString("Päivä [Live]"));

        // A model id is never used twice, unlike the address of a layer
        QVERIFY2(!sv::ModelById::get(first),
                 "the first lyrics' model was not released");
        QVERIFY(m_window->document()->getModels().count(first) == 0);
        verifyPlaySourceClean();
    }

    void lyrics_remove() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        LyricsTrack *lyrics = m_window->lyrics();
        QVERIFY(m_window->doImportLyricsFrom
                (lyricsFixture("moises-exporter-words.lrc")));
        sv::ModelId model = lyrics->getModelId();
        m_window->discardModifications();

        m_window->removeLyricsAction()->trigger();
        QVERIFY(!lyrics->isShown());
        QCOMPARE(lyricsLayersInDocument(), 0);
        QVERIFY2(!sv::ModelById::get(model), "the lyrics model was not released");
        QVERIFY(m_window->document()->getModels().count(model) == 0);
        QVERIFY(m_window->isDocumentModified());
        QCOMPARE(undoOnce(), QString());
        verifyPlaySourceClean();

        QVERIFY(!m_window->removeLyricsAction()->isEnabled());
        QVERIFY(!m_window->showLyricsAction()->isEnabled());
        QVERIFY(!m_window->showLyricsAction()->isChecked());
        QVERIFY(m_window->importLyricsAction()->isEnabled());
    }

    // Hidden, not removed; not in the settings, and no command
    void lyrics_show_toggle() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        LyricsTrack *lyrics = m_window->lyrics();
        QVERIFY(m_window->doImportLyricsFrom
                (lyricsFixture("moises-exporter-words.lrc")));
        sv::Layer *layer = lyrics->getLayer();
        sv::Pane *pane = m_window->paneStack()->getPane(0);
        m_window->discardModifications();
        auto *history = sv::CommandHistory::getInstance();
        QSignalSpy commands(history, qOverload<>
                            (&sv::CommandHistory::commandExecuted));

        QAction *show = m_window->showLyricsAction();
        show->trigger();
        QVERIFY(layer->isLayerDormant(pane));
        QVERIFY(!lyrics->isVisible());
        QVERIFY(!show->isChecked());
        QVERIFY(show->isEnabled());
        QVERIFY(lyrics->getLayer() == layer);
        QVERIFY(paneHasLayer(0, layer));
        QVERIFY(m_window->isDocumentModified());

        show->trigger();
        QVERIFY(!layer->isLayerDormant(pane));
        QVERIFY(lyrics->isVisible());
        QVERIFY(show->isChecked());

        QCOMPARE(int(commands.count()), 0);
        QCOMPARE(undoOnce(), QString());
        for (const QString &key : QSettings().allKeys()) {
            QVERIFY2(!key.contains("lyrics", Qt::CaseInsensitive),
                     qPrintable("in the settings: " + key));
        }
    }

    // The pane takes its hover readout and its vertical scale from its
    // top layer, and the lyrics have neither
    void lyrics_keep_top_layer() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        sv::Pane *pane = m_window->paneStack()->getPane(0);
        sv::Layer *top = pane->getTopLayer();
        QVERIFY(top);
        sv::Layer *reference =
            m_window->analyser()->getLayer(Analyser::PitchTrack);
        double r0 = 0, r1 = 0;
        bool referenceScale = reference->getDisplayExtents(r0, r1);

        QVERIFY(m_window->doImportLyricsFrom
                (lyricsFixture("moises-exporter-words.lrc")));
        sv::Layer *layer = m_window->lyrics()->getLayer();
        QVERIFY2(pane->getTopLayer() == top,
                 "the lyrics are the pane's top layer");
        QVERIFY(pane->getLayer(pane->getLayerCount() - 2) == layer);

        double s0 = 0, s1 = 0;
        QCOMPARE(reference->getDisplayExtents(s0, s1), referenceScale);
        QCOMPARE(s0, r0);
        QCOMPARE(s1, r1);
    }

    // The layer over the lyrics can go while they stay: the alternate
    // pitch track when it is turned off, a take's layers when the take
    // is deleted.  The lyrics must not be left on top then either
    void lyrics_stay_under_top_when_the_layer_above_goes() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        m_window->doToggleAlternatePitch();
        QVERIFY(m_window->alternatePitch()->isShown());
        sv::Pane *pane = m_window->paneStack()->getPane(0);
        QVERIFY(pane->getTopLayer() == m_window->alternatePitch()->getLayer());
        sv::Layer *under = pane->getLayer(pane->getLayerCount() - 2);

        QVERIFY(m_window->doImportLyricsFrom
                (lyricsFixture("moises-exporter-words.lrc")));
        sv::Layer *layer = m_window->lyrics()->getLayer();
        QVERIFY(pane->getLayer(pane->getLayerCount() - 2) == layer);

        // The alternate track's layer is deleted, and the lyrics were
        // just under it
        m_window->doToggleAlternatePitch();
        QVERIFY(!m_window->alternatePitch()->isShown());
        QTRY_VERIFY2(pane->getTopLayer() != layer,
                     "the lyrics were left the pane's top layer");
        QVERIFY2(pane->getTopLayer() == under,
                 "the layer that was under the lyrics is not on top");
        QVERIFY(pane->getLayer(pane->getLayerCount() - 2) == layer);
        QVERIFY(m_window->lyrics()->isShown());
        QVERIFY(m_window->lyrics()->isVisible());
    }

    // One dialog each, and nothing changes: not even lyrics that are there
    void lyrics_import_failure() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;
        m_window->discardModifications();

        LyricsTrack *lyrics = m_window->lyrics();
        QString untimed = writeLrc("Just some words\nwith no times at all\n");
        QVector<QPair<QString, QString>> failures {
            { untimed, "No timed lyrics were found" },
            { m_dir.filePath("no-such-lyrics.lrc"), "could not be found" },
            { writeLrc(QByteArray(int(Lyrics::maxFileBytes) + 1, 'a')),
              "over 1 MB, too big to be a lyrics file" },
            { writeLrc("<tt>\n<body><p begin=\"0:01.000\">Sana</body>\n</tt>\n",
                       "ttml"),
              "not well-formed XML" },
        };
        for (const auto &f : failures) {
            QVERIFY2(!m_window->doImportLyricsFrom(f.first),
                     qPrintable(f.first));
            QStringList dialogs =
                messagesMatching("Could not import lyrics", f.second);
            QCOMPARE(dialogs.size(), 1);
            QVERIFY2(dialogs[0].contains(f.second), qPrintable(dialogs[0]));
            QVERIFY(!lyrics->isShown());
            QCOMPARE(lyricsLayersInDocument(), 0);
            QVERIFY(!m_window->isDocumentModified());
        }

        QVERIFY(m_window->doImportLyricsFrom
                (lyricsFixture("moises-exporter-words.lrc")));
        sv::ModelId model = lyrics->getModelId();
        sv::EventVector events = lyricsEvents();
        m_window->discardModifications();

        QVERIFY(!m_window->doImportLyricsFrom(untimed));
        QCOMPARE(messagesMatching("Could not import lyrics",
                                  "No timed lyrics were found").size(), 1);
        QVERIFY(lyrics->getModelId() == model);
        QCOMPARE(lyricsEvents(), events);
        QCOMPARE(lyricsLayersInDocument(), 1);
        QVERIFY(!m_window->isDocumentModified());
    }

    // File > Import Lyrics..., with the file dialog answered from here
    void lyrics_import_through_the_menu() {
        makeWindow(FakeAudioIO::Config());
        QAction *import = m_window->importLyricsAction();
        QVERIFY2(!import->isEnabled(), "there is no reference yet");
        QVERIFY(!m_window->removeLyricsAction()->isEnabled());
        QVERIFY(!m_window->showLyricsAction()->isEnabled());

        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;
        QVERIFY(import->isEnabled());

        // Line timing, as the exporter writes it
        QString path = lyricsFixture("moises-exporter-lines.lrc");
        m_window->setLyricsFileAnswer(path);
        import->trigger();
        QCOMPARE(m_window->lyricsFileQuestions(), 1);
        QVERIFY(m_window->lyrics()->isShown());
        QCOMPARE(lyricsEvents(), expectedLyricsEvents(path));
        QVERIFY(m_window->isDocumentModified());
    }

    void lyrics_import_cancelled() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        LyricsTrack *lyrics = m_window->lyrics();
        QVERIFY(m_window->doImportLyricsFrom
                (lyricsFixture("moises-exporter-words.lrc")));
        sv::ModelId model = lyrics->getModelId();
        sv::EventVector events = lyricsEvents();
        m_window->discardModifications();

        m_window->setLyricsFileAnswer("");
        m_window->importLyricsAction()->trigger();
        QCOMPARE(m_window->lyricsFileQuestions(), 1);
        QVERIFY(lyrics->getModelId() == model);
        QCOMPARE(lyricsEvents(), events);
        QCOMPARE(lyricsLayersInDocument(), 1);
        QVERIFY(!m_window->isDocumentModified());
    }

    // The singer is reading the lyrics there are
    void lyrics_import_disabled_while_recording() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 2.0)));
        if (QTest::currentTestFailed()) return;

        QAction *import = m_window->importLyricsAction();
        QVERIFY(import->isEnabled());
        QString path = lyricsFixture("moises-exporter-words.lrc");
        m_window->setLyricsFileAnswer(path);

        startTake();
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY_WITH_TIMEOUT(!import->isEnabled(), 2000);
        import->trigger();
        QCOMPARE(m_window->lyricsFileQuestions(), 0);
        QVERIFY(!m_window->doImportLyricsFrom(path));
        QVERIFY(!m_window->lyrics()->isShown());

        waitForSomethingRecorded();
        stopTake();
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY_WITH_TIMEOUT(import->isEnabled(), 2000);
    }

    // TTML as the exporter writes it word by word: every word ends where
    // the file says, not where the next one starts
    void lyrics_import_ttml() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;
        m_window->discardModifications();

        QString path = lyricsFixture("moises-exporter-words.ttml");
        QVERIFY(m_window->doImportLyricsFrom(path));
        QVERIFY(m_window->lyrics()->isShown());
        QVERIFY(m_window->isDocumentModified());
        QCOMPARE(m_window->lyrics()->getLayer()->getLayerPresentationName(),
                 QString("Lyrics"));

        sv::EventVector expected = expectedLyricsEvents(path);
        QCOMPARE(int(expected.size()), 12);
        sv::EventVector events = lyricsEvents();
        QCOMPARE(events, expected);

        // "Tämä" is sung from 0.52 s to 0.80 s and "on" starts at 0.84 s,
        // where an inferred end would be.  The syllables of "keksitty" are
        // one word, and the second <p> is the second line
        auto frameAt = [](double seconds) {
            return sv::sv_frame_t(std::llround(seconds * rate));
        };
        QCOMPARE(events[0].getLabel(), QString("Tämä"));
        QCOMPARE(events[0].getFrame(), frameAt(0.52));
        QCOMPARE(events[0].getFrame() + events[0].getDuration(), frameAt(0.80));
        QCOMPARE(events[1].getFrame(), frameAt(0.84));
        QCOMPARE(events[2].getLabel(), QString("keksitty"));
        QCOMPARE(events[2].getFrame(), frameAt(1.10));
        QCOMPARE(events[2].getFrame() + events[2].getDuration(), frameAt(1.90));
        QCOMPARE(events[3].getValue(), 0.f);
        QCOMPARE(events[4].getLabel(), QString("Yö"));
        QCOMPARE(events[4].getValue(), 1.f);

        QString status = m_window->statusText();
        QVERIFY2(status.startsWith("Imported 12 words in 3 lines."),
                 qPrintable(status));
    }

    // File > Export Lyrics... writes the words as the model holds them
    // now, not as the file they came from had them, as TTML that reads
    // back to the same words.  Not a change to the session
    void lyrics_export() {
        makeWindow(FakeAudioIO::Config());
        QString reference = writeWav(tone(lowHz, 1.0));
        openReference(reference);
        if (QTest::currentTestFailed()) return;

        QVERIFY(m_window->doImportLyricsFrom
                (lyricsFixture("moises-exporter-words.lrc")));
        auto model = sv::ModelById::getAs<sv::RegionModel>
            (m_window->lyrics()->getModelId());
        QVERIFY(model);

        // One word changed in the model since: its text, and its end
        sv::EventVector imported = lyricsEvents();
        auto word = std::find_if(imported.begin(), imported.end(),
                                 [](const sv::Event &e) {
                                     return e.getLabel() == "hämärä";
                                 });
        QVERIFY(word != imported.end());
        model->remove(*word);
        model->add(word->withLabel("hämärämpi")
                   .withDuration(word->getDuration() / 2));
        sv::EventVector events = lyricsEvents();
        QVERIFY(events != imported);

        m_window->discardModifications();
        QSignalSpy commands(sv::CommandHistory::getInstance(), qOverload<>
                            (&sv::CommandHistory::commandExecuted));

        QString path = m_dir.filePath("exported-lyrics.ttml");
        m_window->setLyricsExportAnswer(path);
        QVERIFY(m_window->exportLyricsAction()->isEnabled());
        m_window->exportLyricsAction()->trigger();
        QCOMPARE(m_window->lyricsExportQuestions(), 1);

        // The name offered is the reference's, beside it
        QFileInfo info(reference);
        QCOMPARE(m_window->lyricsExportSuggestion(),
                 QDir(info.absolutePath())
                 .filePath(info.completeBaseName() + ".ttml"));

        QFile file(path);
        QVERIFY2(file.open(QIODevice::ReadOnly), "nothing was written");
        LyricsParseResult parsed = parseTtml(file.readAll());
        QVERIFY2(parsed.error == "", qPrintable(parsed.error));

        // The same words, texts and lines, at the same times to the
        // nearest millisecond, and the title the layer was named after
        Lyrics now = lyricsFromEvents(events, rate);
        const QVector<LyricWord> &back = parsed.lyrics.words;
        QCOMPARE(back.size(), now.words.size());
        for (int i = 0; i < back.size(); ++i) {
            QString what = QString("word %1, \"%2\"").arg(i)
                .arg(now.words[i].text);
            QVERIFY2(back[i].text == now.words[i].text,
                     qPrintable(what + " came back as " + back[i].text));
            QVERIFY2(back[i].line == now.words[i].line,
                     qPrintable(what + ": another line"));
            QVERIFY2(std::fabs(back[i].start - now.words[i].start) < 0.0005001,
                     qPrintable(what + ": another start"));
            QVERIFY2(std::fabs(back[i].end - now.words[i].end) < 0.0005001,
                     qPrintable(what + ": another end"));
        }
        QStringList texts;
        for (const LyricWord &w : back) texts << w.text;
        QVERIFY2(texts.contains("hämärämpi") && !texts.contains("hämärä"),
                 qPrintable(texts.join(" ")));
        QCOMPARE(parsed.lyrics.title, QString("Kesäyön testilaulu"));

        QCOMPARE(m_window->statusText(),
                 QString("Exported 13 words in %1 lines.")
                 .arg(now.lineCount()));
        QCOMPARE(int(commands.count()), 0);
        QVERIFY(!m_window->isDocumentModified());
        QCOMPARE(lyricsEvents(), events);
    }

    // Only when there are lyrics, shown or hidden
    void lyrics_export_needs_lyrics() {
        makeWindow(FakeAudioIO::Config());
        QAction *exportAction = m_window->exportLyricsAction();
        QVERIFY2(!exportAction->isEnabled(), "there is no reference yet");

        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;
        QVERIFY2(!exportAction->isEnabled(), "there are no lyrics yet");

        QString lrc = lyricsFixture("moises-exporter-words.lrc");
        QVERIFY(m_window->doImportLyricsFrom(lrc));
        QVERIFY(exportAction->isEnabled());
        m_window->showLyricsAction()->trigger();
        QVERIFY(!m_window->lyrics()->isVisible());
        QVERIFY2(exportAction->isEnabled(), "hidden lyrics are lyrics too");
        m_window->showLyricsAction()->trigger();

        m_window->removeLyricsAction()->trigger();
        QVERIFY(!m_window->lyrics()->isShown());
        QVERIFY(!exportAction->isEnabled());
        QString path = m_dir.filePath("removed-lyrics.ttml");
        m_window->setLyricsExportAnswer(path);
        exportAction->trigger();
        QCOMPARE(m_window->lyricsExportQuestions(), 0);
        QVERIFY(!m_window->doExportLyricsTo(path));
        QVERIFY(!QFileInfo::exists(path));

        QVERIFY(m_window->doImportLyricsFrom(lrc));
        QVERIFY(exportAction->isEnabled());
        m_window->doCloseSession();
        QVERIFY2(!exportAction->isEnabled(), "the session has gone");
    }

    void lyrics_export_cancelled() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;
        QVERIFY(m_window->doImportLyricsFrom
                (lyricsFixture("moises-exporter-words.lrc")));
        QString status = m_window->statusText();

        const QStringList ttml { "*.ttml" };
        QStringList before = QDir(m_dir.path()).entryList(ttml, QDir::Files);
        m_window->setLyricsExportAnswer("");
        m_window->exportLyricsAction()->trigger();
        QCOMPARE(m_window->lyricsExportQuestions(), 1);
        QVERIFY(m_window->lyricsExportSuggestion() != "");
        QVERIFY2(!QFileInfo::exists(m_window->lyricsExportSuggestion()),
                 "written where the dialog would have suggested");
        QCOMPARE(QDir(m_dir.path()).entryList(ttml, QDir::Files), before);
        QCOMPARE(m_window->statusText(), status);
    }

    // One dialog each, and nothing written or changed
    void lyrics_export_failure() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;
        QVERIFY(m_window->doImportLyricsFrom
                (lyricsFixture("moises-exporter-words.lrc")));
        sv::EventVector events = lyricsEvents();
        QString status = m_window->statusText();
        m_window->discardModifications();

        // Not a file made read-only: root can write to that.  A folder
        // that is not there, and the name of a folder
        QString noFolder = m_dir.filePath("no-such-folder/lyrics.ttml");
        QString folder = m_dir.filePath("a-folder.ttml");
        QVERIFY(QDir().mkpath(folder));

        for (QString path : { noFolder, folder }) {
            m_window->setLyricsExportAnswer(path);
            m_window->exportLyricsAction()->trigger();
            QStringList dialogs =
                messagesMatching("Could not export lyrics", path);
            QCOMPARE(dialogs.size(), 1);
            QVERIFY2(dialogs[0].contains(path), qPrintable(dialogs[0]));
            QCOMPARE(m_window->statusText(), status);
            QVERIFY(!m_window->isDocumentModified());
            QCOMPARE(lyricsEvents(), events);
        }
        QCOMPARE(m_window->lyricsExportQuestions(), 2);
        QVERIFY(!QFileInfo::exists(m_dir.filePath("no-such-folder")));
        QVERIFY(QFileInfo(folder).isDir());
        QVERIFY(QDir(folder).isEmpty());
    }

    // Saved with the session and found again by name when it is opened,
    // as it was: hidden if it was hidden
    void lyrics_session_round_trip() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        LyricsTrack *lyrics = m_window->lyrics();
        QVERIFY(m_window->doImportLyricsFrom
                (lyricsFixture("moises-exporter-words.lrc")));
        sv::EventVector before = lyricsEvents();
        QCOMPARE(int(before.size()), 13);
        m_window->showLyricsAction()->trigger();
        QVERIFY(!lyrics->isVisible());

        QString session = m_dir.filePath("lyrics-hidden.ton");
        QVERIFY(m_window->saveSessionFile(session));
        reopenSession(session);
        if (QTest::currentTestFailed()) return;

        // One layer, and LyricsTrack has it
        QVERIFY2(lyrics->isShown(), "the lyrics of the session were not adopted");
        QCOMPARE(lyricsLayersInDocument(), 1);
        QCOMPARE(lyricsLayersInPane0(), 1);
        sv::RegionLayer *layer = lyrics->getLayer();
        QCOMPARE(static_cast<sv::Layer *>(layer), lyricsLayerInPane0());

        // Every word at its frame and for as long, and its label letter for
        // letter: the file is UTF-8, and a label is escaped in it
        sv::EventVector after = lyricsEvents();
        verifyEventsSurvived(before, after, "the lyrics");
        if (QTest::currentTestFailed()) return;
        QStringList labels;
        for (size_t i = 0; i < after.size(); ++i) {
            QCOMPARE(after[i].getLabel(), before[i].getLabel());
            labels << after[i].getLabel();
        }
        QVERIFY2(labels.contains(QString("Tämä")) &&
                 labels.contains(QString("hämärä")) &&
                 labels.contains(QString("Yö")), qPrintable(labels.join(" ")));

        // Still hidden, and the menu says so
        sv::Pane *pane = m_window->paneStack()->getPane(0);
        QVERIFY(layer->isLayerDormant(pane));
        QVERIFY(!lyrics->isVisible());
        QVERIFY(m_window->showLyricsAction()->isEnabled());
        QVERIFY(!m_window->showLyricsAction()->isChecked());
        QVERIFY(m_window->removeLyricsAction()->isEnabled());

        // Called what the file's [ti:] tag says, and drawn as before
        QCOMPARE(layer->getLayerPresentationName(),
                 QString("Kesäyön testilaulu"));
        QCOMPARE(int(layer->getPlotStyle()), int(sv::RegionLayer::PlotLyrics));
        QCOMPARE(colourOf(layer), colourNamed("Grey"));
        QVERIFY2(pane->getTopLayer() != layer,
                 "the lyrics are the pane's top layer");

        // Opening a session is not a change to it
        QVERIFY(!m_window->isDocumentModified());

        // Shown again, saved and opened again: shown
        m_window->showLyricsAction()->trigger();
        QVERIFY(lyrics->isVisible());
        session = m_dir.filePath("lyrics-shown.ton");
        QVERIFY(m_window->saveSessionFile(session));
        reopenSession(session);
        if (QTest::currentTestFailed()) return;

        QVERIFY(lyrics->isShown());
        QCOMPARE(lyricsLayersInDocument(), 1);
        pane = m_window->paneStack()->getPane(0);
        QVERIFY(!lyrics->getLayer()->isLayerDormant(pane));
        QVERIFY(lyrics->isVisible());
        QVERIFY(m_window->showLyricsAction()->isChecked());
        verifyEventsSurvived(before, lyricsEvents(), "the lyrics, saved twice");
    }

    // A session can have the lyrics on top of pane 0, if the layer that
    // was above them went before it was saved.  They do not stay on top
    // once it is opened
    void lyrics_not_top_after_reopen() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        QVERIFY(m_window->doImportLyricsFrom
                (lyricsFixture("moises-exporter-words.lrc")));
        sv::Pane *pane = m_window->paneStack()->getPane(0);
        sv::Layer *layer = m_window->lyrics()->getLayer();
        TakeLayers::raise(pane, layer);
        QVERIFY(pane->getTopLayer() == layer);
        int count = pane->getLayerCount();
        QString below = pane->getLayer(count - 2)->objectName();
        QVERIFY(below != "");

        QString session = m_dir.filePath("lyrics-on-top.ton");
        QVERIFY(m_window->saveSessionFile(session));
        reopenSession(session);
        if (QTest::currentTestFailed()) return;

        // The layer that was just under them is over them, and nothing
        // else has moved
        pane = m_window->paneStack()->getPane(0);
        layer = m_window->lyrics()->getLayer();
        QVERIFY(layer);
        QCOMPARE(pane->getLayerCount(), count);
        QVERIFY2(pane->getTopLayer() != layer,
                 "the lyrics are the pane's top layer");
        QCOMPARE(pane->getTopLayer()->objectName(), below);
        QVERIFY(pane->getLayer(count - 2) == layer);
    }

    // The lyrics belong to the song, not to a take: nothing a take does
    // touches them, and the singer reads them while recording
    void lyrics_survive_takes() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 4.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 2.0)));
        if (QTest::currentTestFailed()) return;

        QVERIFY(m_window->doImportLyricsFrom
                (lyricsFixture("moises-exporter-words.lrc")));
        sv::Layer *layer = lyricsLayerInPane0();
        QVERIFY(layer);
        sv::ModelId model = m_window->lyrics()->getModelId();
        sv::EventVector events = lyricsEvents();
        QVERIFY(!events.empty());

        startTake();
        if (QTest::currentTestFailed()) return;
        verifyLyricsUntouched(layer, model, events, "at the start of the take");
        if (QTest::currentTestFailed()) return;
        QTest::qWait(600);
        verifyLyricsUntouched(layer, model, events, "while recording");
        if (QTest::currentTestFailed()) return;
        stopTake();
        if (QTest::currentTestFailed()) return;
        QVERIFY(m_window->takes()->haveTake());
        verifyLyricsUntouched(layer, model, events, "after the take");
        if (QTest::currentTestFailed()) return;

        QCOMPARE(undoOnce(), QString("Record Singing"));
        verifyLyricsUntouched(layer, model, events, "after the undo");
        if (QTest::currentTestFailed()) return;
        QCOMPARE(redoOnce(), QString("Record Singing"));
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser2()), 30000);
        verifyLyricsUntouched(layer, model, events, "after the redo");
        if (QTest::currentTestFailed()) return;

        // The first take's layers are put away for the new one, and it has
        // its audio swapped in under them on the way back
        m_window->doNewEmptyTake();
        QCOMPARE(m_window->takes()->getActiveIndex(), 1);
        verifyLyricsUntouched(layer, model, events, "in a new take");
        if (QTest::currentTestFailed()) return;
        m_window->doChooseTakeInCombo(0);
        QCOMPARE(m_window->takes()->getActiveIndex(), 0);
        verifyLyricsUntouched(layer, model, events, "back in the first take");
        if (QTest::currentTestFailed()) return;
        verifyPlaySourceClean();

        // A session with takes is restored after its lyrics are found,
        // and that leaves them alone as well
        QString session = m_dir.filePath("lyrics-takes.ton");
        QVERIFY(m_window->saveSessionFile(session));
        reopenSession(session);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_window->takes()->getTakeCount(), 2);
        QCOMPARE(m_window->takes()->getActiveIndex(), 0);
        sv::EventVector reopened = lyricsEvents();
        verifyEventsSurvived(events, reopened, "the lyrics");
        if (QTest::currentTestFailed()) return;
        verifyLyricsUntouched(lyricsLayerInPane0(),
                              m_window->lyrics()->getModelId(), reopened,
                              "after the session was opened");
        if (QTest::currentTestFailed()) return;
        verifyPlaySourceClean();
    }

    // Load Singing Track opens its file with openPath(), prunes the pane
    // that makes and clears the history: none of it is the lyrics' business
    void lyrics_survive_load_singing_track() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        QVERIFY(m_window->doImportLyricsFrom
                (lyricsFixture("moises-exporter-words.lrc")));
        sv::Layer *layer = lyricsLayerInPane0();
        sv::ModelId model = m_window->lyrics()->getModelId();
        sv::EventVector events = lyricsEvents();

        m_window->loadSingingTrack(writeWav(tone(highHz, 1.0)));
        QTRY_VERIFY_WITH_TIMEOUT(analysed(m_window->analyser2()), 30000);
        verifyLyricsUntouched(layer, model, events, "after Load Singing Track");
        if (QTest::currentTestFailed()) return;
        verifyPlaySourceClean();
    }

    // The lyrics go with their session, and no other session is given them
    void lyrics_gone_with_session() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;
        QString plain = m_dir.filePath("no-lyrics.ton");
        QVERIFY(m_window->saveSessionFile(plain));

        LyricsTrack *lyrics = m_window->lyrics();
        QVERIFY(m_window->doImportLyricsFrom
                (lyricsFixture("moises-exporter-words.lrc")));
        sv::ModelId model = lyrics->getModelId();
        QString withLyrics = m_dir.filePath("with-lyrics.ton");
        QVERIFY(m_window->saveSessionFile(withLyrics));

        m_window->doCloseSession();
        QVERIFY(!lyrics->isShown());
        QVERIFY(!lyrics->getLayer());
        QVERIFY2(!sv::ModelById::get(model),
                 "the lyrics model outlived its session");

        auto noLyrics = [&](const char *what) {
            QVERIFY2(!lyrics->isShown(), what);
            QVERIFY2(lyricsLayersInDocument() == 0, what);
            QVERIFY2(!m_window->removeLyricsAction()->isEnabled(), what);
            QVERIFY2(!m_window->showLyricsAction()->isEnabled(), what);
            QVERIFY2(!m_window->showLyricsAction()->isChecked(), what);
            QVERIFY2(m_window->importLyricsAction()->isEnabled(), what);
        };

        openReference(writeWav(tone(highHz, 1.0)));
        if (QTest::currentTestFailed()) return;
        noLyrics("a new reference was given the lyrics");
        if (QTest::currentTestFailed()) return;

        // A session without lyrics, opened after one with them
        openReference(withLyrics);
        if (QTest::currentTestFailed()) return;
        QVERIFY(lyrics->isShown());
        openReference(plain);
        if (QTest::currentTestFailed()) return;
        noLyrics("a session without lyrics was given the last one's");
    }

    // The word at the playback position is highlighted with playback
    // stopped as well: at once when the lyrics are imported with the
    // cursor in a word, and wherever a seek puts the cursor
    void lyrics_highlight_follows_seek() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 2.0)));
        if (QTest::currentTestFailed()) return;

        m_window->seekTo(sv::sv_frame_t(0.7 * rate));
        QVERIFY(m_window->doImportLyricsFrom(writeLrc(gappedLyrics())));
        QCOMPARE(highlightedWord(), QString("kaksi"));

        // Before the first word, in each word, and in the gaps after them
        const struct { double seconds; const char *word; } seeks[] = {
            { 0.30, "Yksi" }, { 1.10, "" }, { 1.50, "kolme" },
            { 0.10, "" }, { 0.80, "kaksi" }, { 1.90, "" },
        };
        for (const auto &s : seeks) {
            m_window->seekTo(sv::sv_frame_t(s.seconds * rate));
            QTRY_COMPARE_WITH_TIMEOUT(highlightedWord(), QString(s.word), 1000);
        }

        // A highlight is not a change to the session
        m_window->discardModifications();
        m_window->seekTo(sv::sv_frame_t(0.3 * rate));
        QTRY_COMPARE_WITH_TIMEOUT(highlightedWord(), QString("Yksi"), 1000);
        QVERIFY(!m_window->isDocumentModified());
    }

    // While the reference plays, the highlight moves on from word to word
    void lyrics_highlight_follows_playback() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 2.0)));
        if (QTest::currentTestFailed()) return;

        QVERIFY(m_window->doImportLyricsFrom
                (writeLrc("[00:00.00]<00:00.00>Yksi <00:00.25>kaksi "
                          "<00:00.50>kolme <00:00.75>neljä <00:01.00>viisi "
                          "<00:01.25>kuusi <00:01.50>\n")));
        QCOMPARE(m_window->playbackFrame(), sv::sv_frame_t(0));
        QCOMPARE(highlightedWord(), QString("Yksi"));

        m_window->doPlay();
        QTRY_VERIFY_WITH_TIMEOUT(highlightedWord() == "neljä", 2000);
        m_window->doPlay();
        QVERIFY2(m_window->fake()->getPlayStartFrame() >= 0,
                 "nothing was played");
    }

    // During a take the highlight follows the cursor, which runs with the
    // reference: through the lead-in of a pre-roll, while the status bar
    // counts down, and from the take's position on the reference's
    // timeline, not the recording's own.  The take's waveform is faded
    // under the lyrics like the reference's
    void lyrics_highlight_and_fade_in_a_take() {
        const double leadIn = 0.6;
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        setPreRollSeconds(leadIn);
        m_window->setPreRoll(true);
        openReference(writeWav(tone(lowHz, 3.0)));
        if (QTest::currentTestFailed()) return;

        // A word in the lead-in, a gap at the take's position, and two
        // words after it
        QVERIFY(m_window->doImportLyricsFrom
                (writeLrc("[00:01.50]<00:01.50>Alku <00:01.90>\n"
                          "[00:02.10]<00:02.10>kaksi <00:02.40>kolme "
                          "<00:03.00>\n")));
        const sv::sv_frame_t P = sv::sv_frame_t(2.0 * rate);
        m_window->seekTo(P);
        QTRY_COMPARE_WITH_TIMEOUT(highlightedWord(), QString(), 1000);

        startTake();
        if (QTest::currentTestFailed()) return;
        QCOMPARE(m_window->takePreRoll(), sv::sv_frame_t(leadIn * rate));
        QTRY_VERIFY_WITH_TIMEOUT(highlightedWord() == "Alku", 1000);
        QVERIFY2(m_window->statusText().startsWith("Recording in "),
                 qPrintable(QString("the word in the lead-in is lit, but the "
                                    "status bar says \"%1\" rather than "
                                    "counting down")
                            .arg(m_window->statusText())));
        QTRY_VERIFY_WITH_TIMEOUT(highlightedWord() == "kolme", 1500);
        stopTake();
        if (QTest::currentTestFailed()) return;

        // Back at the take's position, in the gap
        QCOMPARE(m_window->playbackFrame(), P);
        QTRY_COMPARE_WITH_TIMEOUT(highlightedWord(), QString(), 1000);

        // The take's analyser was made when the take stopped, with a
        // waveform of its own, and that is faded too
        Analyser *a2 = m_window->analyser2();
        QVERIFY(a2 && a2->getLayer(Analyser::Audio));
        QCOMPARE(waveformColour(a2), QString("Pale Grey"));
        QCOMPARE(waveformColour(m_window->analyser()), QString("Pale Grey"));
    }

    // The waveform is faded while the lyrics are on show over it, and
    // only then.  It is no setting of the user's: nothing goes into the
    // settings, as Analyser::setVisible() and setAudible() would put it,
    // no command is made, and the fade marks nothing modified
    void lyrics_fade_the_waveform() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;
        Analyser *a = m_window->analyser();
        QCOMPARE(waveformColour(a), QString("Grey"));

        // Values the waveform does not have, which a write of its state to
        // the settings would put right
        QSettings settings;
        settings.beginGroup("Analyser");
        settings.setValue(QString("visible-%1").arg(int(Analyser::Audio)),
                          !a->isVisible(Analyser::Audio));
        settings.setValue(QString("audible-%1").arg(int(Analyser::Audio)),
                          !a->isAudible(Analyser::Audio));
        settings.endGroup();
        settings.sync();
        auto before = allSettings();
        auto *history = sv::CommandHistory::getInstance();
        QSignalSpy commands(history, qOverload<>
                            (&sv::CommandHistory::commandExecuted));

        QVERIFY(m_window->doImportLyricsFrom
                (lyricsFixture("moises-exporter-words.lrc")));
        QCOMPARE(waveformColour(a), QString("Pale Grey"));

        QAction *show = m_window->showLyricsAction();
        show->trigger();
        QVERIFY(!m_window->lyrics()->isVisible());
        QCOMPARE(waveformColour(a), QString("Grey"));
        show->trigger();
        QVERIFY(m_window->lyrics()->isVisible());
        QCOMPARE(waveformColour(a), QString("Pale Grey"));

        m_window->removeLyricsAction()->trigger();
        QVERIFY(!m_window->lyrics()->isShown());
        QCOMPARE(waveformColour(a), QString("Grey"));

        QCOMPARE(int(commands.count()), 0);
        QStringList changed = settingsChanged(before, allSettings());
        QVERIFY2(changed.isEmpty(),
                 qPrintable("changed in the settings: " + changed.join(", ")));

        // The import, Show Lyrics and Remove Lyrics change the session;
        // the fade on its own does not
        m_window->discardModifications();
        a->setWaveformFaded(true);
        QCOMPARE(waveformColour(a), QString("Pale Grey"));
        a->setWaveformFaded(false);
        QCOMPARE(waveformColour(a), QString("Grey"));
        QVERIFY(!m_window->isDocumentModified());
        QCOMPARE(int(commands.count()), 0);
    }

    // The session saves the waveform's colour with its layer, faded or
    // not.  Opened, it is faded under lyrics on show and grey otherwise,
    // whatever it was saved as, and the word at the cursor is lit at once
    void lyrics_fade_survives_a_session() {
        makeWindow(FakeAudioIO::Config());
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        // Saved faded with no lyrics, as a session whose lyrics have gone
        // since would be
        m_window->analyser()->setWaveformFaded(true);
        QString fadedWithout = m_dir.filePath("faded-without-lyrics.ton");
        QVERIFY(m_window->saveSessionFile(fadedWithout));
        m_window->analyser()->setWaveformFaded(false);

        QVERIFY(m_window->doImportLyricsFrom
                (lyricsFixture("moises-exporter-words.lrc")));
        m_window->seekTo(sv::sv_frame_t(0.5 * rate));
        QTRY_COMPARE_WITH_TIMEOUT(highlightedWord(), QString("nollaa"), 1000);
        QString shown = m_dir.filePath("lyrics-shown-faded.ton");
        QVERIFY(m_window->saveSessionFile(shown));
        m_window->showLyricsAction()->trigger();
        QCOMPARE(waveformColour(m_window->analyser()), QString("Grey"));
        QString hidden = m_dir.filePath("lyrics-hidden-grey.ton");
        QVERIFY(m_window->saveSessionFile(hidden));

        reopenSession(shown);
        if (QTest::currentTestFailed()) return;
        QVERIFY(m_window->lyrics()->isVisible());
        QCOMPARE(waveformColour(m_window->analyser()), QString("Pale Grey"));
        sv::RegionLayer *layer = m_window->lyrics()->getLayer();
        QCOMPARE(layer->getHighlightFrame(), m_window->playbackFrame());

        reopenSession(hidden);
        if (QTest::currentTestFailed()) return;
        QVERIFY(m_window->lyrics()->isShown());
        QVERIFY(!m_window->lyrics()->isVisible());
        QCOMPARE(waveformColour(m_window->analyser()), QString("Grey"));

        // Opened after one with lyrics on show, and saved faded itself.
        // The close in between takes the fade away: the analyser of the
        // reference stays for the next file
        reopenSession(shown);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(waveformColour(m_window->analyser()), QString("Pale Grey"));
        QVERIFY(m_window->analyser()->isWaveformFaded());
        m_window->doCloseSession();
        QVERIFY2(!m_window->analyser()->isWaveformFaded(),
                 "the fade outlived the session");
        openReference(fadedWithout);
        if (QTest::currentTestFailed()) return;
        QVERIFY(!m_window->lyrics()->isShown());
        QCOMPARE(waveformColour(m_window->analyser()), QString("Grey"));
    }

    // Without Edit Lyrics the mouse is the pane's everywhere: drags from
    // either side of the shared edge move no word
    void lyrics_edit_off_leaves_words_alone() {
        makeWindow(FakeAudioIO::Config());
        showEditableLyrics();
        if (QTest::currentTestFailed()) return;
        sv::EventVector before = lyricsEvents();

        QAction *edit = m_window->editLyricsAction();
        QVERIFY(edit->isEnabled());
        QVERIFY(!edit->isChecked());
        QVERIFY(!m_window->lyricsEditor()->isEnabled());

        // The pane's navigate drags, which move the view
        int edge = columnOf(lyricsWord("kaksi").getFrame());
        dragFromTo(inRow(edge - 1), inRow(edge - 30));
        QVERIFY2(columnOf(lyricsWord("kaksi").getFrame()) != edge,
                 "the pane did not get the drag");
        edge = columnOf(lyricsWord("kaksi").getFrame());
        dragFromTo(inRow(edge), inRow(edge + 30));
        QCOMPARE(lyricsEvents(), before);
        QVERIFY(!m_window->isDocumentModified());
        QCOMPARE(undoOnce(), QString());

        // and a double-click on a word asks nothing.  The pane's own may
        // open the edit dialog of the pitch point there, which the
        // watchdog closes
        doubleClickAt(inRow(columnOf(lyricsWord("kaksi").getFrame()) + 40));
        takeDialogs();
        QCOMPARE(m_window->wordTextQuestions(), 0);
        QCOMPARE(lyricsEvents(), before);
    }

    // Yksi's end and kaksi's start are one edge on screen.  The column
    // left of it is Yksi's, the one right of it kaksi's, and the side the
    // pointer is on picks the one word that moves (decision 3)
    void lyrics_edit_shared_edge_each_side() {
        lyricsEditFixture();
        if (QTest::currentTestFailed()) return;
        sv::Event yksi = lyricsWord("Yksi");
        sv::Event kaksi = lyricsWord("kaksi");
        QCOMPARE(endOf(yksi), kaksi.getFrame());
        int edge = columnOf(kaksi.getFrame());

        dragFromTo(inRow(edge - 1), inRow(edge - 21));
        sv::Event moved = lyricsWord("Yksi");
        QCOMPARE(endOf(moved), endOf(yksi) + framesBetween(edge - 1, edge - 21));
        QCOMPARE(moved.getFrame(), yksi.getFrame());
        QCOMPARE(moved.getValue(), yksi.getValue());
        QCOMPARE(moved.getLabel(), yksi.getLabel());
        QCOMPARE(lyricsWord("kaksi"), kaksi);
        QCOMPARE(int(lyricsEvents().size()), 3);
        QCOMPARE(undoOnce(), QString("Move Word End"));
        QCOMPARE(lyricsWord("Yksi"), yksi);

        dragFromTo(inRow(edge), inRow(edge + 20));
        moved = lyricsWord("kaksi");
        QCOMPARE(moved.getFrame(), kaksi.getFrame() + framesBetween(edge, edge + 20));
        QCOMPARE(endOf(moved), endOf(kaksi));
        QCOMPARE(moved.getValue(), kaksi.getValue());
        QCOMPARE(lyricsWord("Yksi"), yksi);
        QCOMPARE(int(lyricsEvents().size()), 3);
        QCOMPARE(undoOnce(), QString("Move Word Start"));
        QCOMPARE(lyricsWord("kaksi"), kaksi);
    }

    // An edge stops at the neighbouring word and 20 ms from the word's
    // other edge, however far the pointer goes (decision 6)
    void lyrics_edit_clamps() {
        lyricsEditFixture();
        if (QTest::currentTestFailed()) return;
        sv::Event yksi = lyricsWord("Yksi");
        sv::Event kaksi = lyricsWord("kaksi");
        sv::Event kolme = lyricsWord("kolme");
        sv::EventVector before = lyricsEvents();

        // kaksi's end, over the gap and past the whole of kolme
        int kaksiEnd = columnOf(endOf(kaksi)) - 1;
        dragFromTo(inRow(kaksiEnd), inRow(columnOf(endOf(kolme)) + 30));
        QCOMPARE(endOf(lyricsWord("kaksi")), kolme.getFrame());
        QCOMPARE(lyricsWord("kolme"), kolme);
        QCOMPARE(undoOnce(), QString("Move Word End"));

        // kolme's start, back over the gap and past Yksi
        int kolmeStart = columnOf(kolme.getFrame());
        dragFromTo(inRow(kolmeStart), inRow(columnOf(yksi.getFrame()) - 30));
        QCOMPARE(lyricsWord("kolme").getFrame(), endOf(kaksi));
        QCOMPARE(endOf(lyricsWord("kolme")), endOf(kolme));
        QCOMPARE(lyricsWord("kaksi"), kaksi);
        QCOMPARE(undoOnce(), QString("Move Word Start"));

        // Yksi's end, back past its own start: 20 ms after it
        int yksiEnd = columnOf(endOf(yksi)) - 1;
        dragFromTo(inRow(yksiEnd), inRow(columnOf(yksi.getFrame()) - 30));
        QCOMPARE(endOf(lyricsWord("Yksi")),
                 yksi.getFrame() + LyricsEdit::minWordFrames(rate));
        QCOMPARE(lyricsWord("Yksi").getFrame(), yksi.getFrame());
        QCOMPARE(undoOnce(), QString("Move Word End"));

        // kaksi's start, on past its own end
        int kaksiStart = columnOf(kaksi.getFrame());
        dragFromTo(inRow(kaksiStart), inRow(columnOf(endOf(kaksi)) + 30));
        QCOMPARE(lyricsWord("kaksi").getFrame(),
                 endOf(kaksi) - LyricsEdit::minWordFrames(rate));
        QCOMPARE(undoOnce(), QString("Move Word Start"));

        // Nothing after the last word: kolme's end goes where it is taken
        int kolmeEnd = columnOf(endOf(kolme)) - 1;
        dragFromTo(inRow(kolmeEnd), inRow(kolmeEnd + 40));
        QCOMPARE(endOf(lyricsWord("kolme")),
                 endOf(kolme) + framesBetween(kolmeEnd, kolmeEnd + 40));
        QCOMPARE(undoOnce(), QString("Move Word End"));

        // and a drag past the neighbour and back leaves the edge where the
        // pointer is: the limit is not where the drag got to
        pressAt(inRow(kaksiEnd));
        moveHeldTo(inRow(columnOf(endOf(kolme)) + 30));
        QCOMPARE(endOf(lyricsWord("kaksi")), kolme.getFrame());
        moveHeldTo(inRow(kaksiEnd + 20));
        releaseAt(inRow(kaksiEnd + 20));
        QCOMPARE(endOf(lyricsWord("kaksi")),
                 endOf(kaksi) + framesBetween(kaksiEnd, kaksiEnd + 20));
        QCOMPARE(undoOnce(), QString("Move Word End"));
        QCOMPARE(lyricsEvents(), before);
        QCOMPARE(undoOnce(), QString());
    }

    // A drag edits the words as it goes and is one step on the history
    // when let go (decision 12); a click, or a drag back to where it
    // began, is none
    void lyrics_edit_one_step_per_drag() {
        lyricsEditFixture();
        if (QTest::currentTestFailed()) return;
        LyricsEditor *editor = m_window->lyricsEditor();
        auto *history = sv::CommandHistory::getInstance();
        QSignalSpy commands(history, qOverload<>
                            (&sv::CommandHistory::commandExecuted));
        sv::EventVector before = lyricsEvents();
        sv::Event kaksi = lyricsWord("kaksi");
        int end = columnOf(endOf(kaksi)) - 1;

        pressAt(inRow(end));
        QVERIFY(editor->isDragging());
        releaseAt(inRow(end));
        QVERIFY(!editor->isDragging());

        pressAt(inRow(end));
        for (int x = end; x <= end + 40; x += 4) moveHeldTo(inRow(x));
        QVERIFY(endOf(lyricsWord("kaksi")) > endOf(kaksi));
        for (int x = end + 40; x >= end; x -= 4) moveHeldTo(inRow(x));
        releaseAt(inRow(end));
        QCOMPARE(lyricsEvents(), before);
        QCOMPARE(int(commands.count()), 0);
        QVERIFY(!m_window->isDocumentModified());
        QCOMPARE(undoOnce(), QString());

        // Many moves, each one seen in the model at once, and nothing on
        // the history until the button is let go
        pressAt(inRow(end));
        for (int x = end + 2; x <= end + 60; x += 2) {
            moveHeldTo(inRow(x));
            QCOMPARE(endOf(lyricsWord("kaksi")),
                     endOf(kaksi) + framesBetween(end, x));
        }
        QCOMPARE(int(commands.count()), 0);
        releaseAt(inRow(end + 60));
        QCOMPARE(int(commands.count()), 1);
        QVERIFY(m_window->isDocumentModified());
        sv::EventVector afterFirst = lyricsEvents();

        int yksiStart = columnOf(lyricsWord("Yksi").getFrame());
        dragFromTo(inRow(yksiStart), inRow(yksiStart + 30));
        QCOMPARE(int(commands.count()), 2);
        sv::EventVector afterSecond = lyricsEvents();
        QVERIFY(afterSecond != afterFirst);

        QCOMPARE(undoOnce(), QString("Move Word Start"));
        QCOMPARE(lyricsEvents(), afterFirst);
        QCOMPARE(undoOnce(), QString("Move Word End"));
        QCOMPARE(lyricsEvents(), before);
        QCOMPARE(undoOnce(), QString());
        QCOMPARE(redoOnce(), QString("Move Word End"));
        QCOMPARE(lyricsEvents(), afterFirst);
        QCOMPARE(redoOnce(), QString("Move Word Start"));
        QCOMPARE(lyricsEvents(), afterSecond);
        QCOMPARE(redoOnce(), QString());

        // Still the lyrics' own model, out of the play source
        QVERIFY(m_window->playSource()->getModels().count
                (m_window->lyrics()->getModelId()) == 0);
        verifyPlaySourceClean();
    }

    // An edit is a change to the session, and the session keeps it
    void lyrics_edit_saved_with_the_session() {
        lyricsEditFixture();
        if (QTest::currentTestFailed()) return;
        sv::EventVector before = lyricsEvents();

        int end = columnOf(endOf(lyricsWord("kaksi"))) - 1;
        dragFromTo(inRow(end), inRow(end + 50));
        int start = columnOf(lyricsWord("kolme").getFrame());
        dragFromTo(inRow(start), inRow(start + 25));
        QVERIFY(m_window->isDocumentModified());
        sv::EventVector edited = lyricsEvents();
        QVERIFY(edited != before);

        QString session = m_dir.filePath("lyrics-edited.ton");
        QVERIFY(m_window->saveSessionFile(session));
        reopenSession(session);
        if (QTest::currentTestFailed()) return;

        QVERIFY(m_window->lyrics()->isShown());
        verifyEventsSurvived(edited, lyricsEvents(), "the edited lyrics");
        if (QTest::currentTestFailed()) return;
        QCOMPARE(lyricsWord("kaksi").getLabel(), QString("kaksi"));

        // Edit mode is not part of the session
        QVERIFY(!m_window->lyricsEditor()->isEnabled());
        QVERIFY(m_window->editLyricsAction()->isEnabled());
        QVERIFY(!m_window->editLyricsAction()->isChecked());
        QVERIFY(m_window->playSource()->getModels().count
                (m_window->lyrics()->getModelId()) == 0);
        verifyPlaySourceClean();
    }

    // The word at the cursor is found again as its edge moves, while the
    // button is held as well
    void lyrics_edit_highlight_follows() {
        lyricsEditFixture();
        if (QTest::currentTestFailed()) return;
        sv::Event kaksi = lyricsWord("kaksi");
        sv::Event kolme = lyricsWord("kolme");
        sv::sv_frame_t gap = (endOf(kaksi) + kolme.getFrame()) / 2;
        m_window->seekTo(gap);
        QTRY_COMPARE_WITH_TIMEOUT(highlightedWord(), QString(), 1000);

        int end = columnOf(endOf(kaksi)) - 1;
        int past = columnOf(gap) + 10;
        pressAt(inRow(end));
        moveHeldTo(inRow(past));
        QTRY_COMPARE_WITH_TIMEOUT(highlightedWord(), QString("kaksi"), 1000);
        releaseAt(inRow(past));
        QCOMPARE(highlightedWord(), QString("kaksi"));

        QCOMPARE(undoOnce(), QString("Move Word End"));
        QTRY_COMPARE_WITH_TIMEOUT(highlightedWord(), QString(), 1000);

        int start = columnOf(kolme.getFrame());
        dragFromTo(inRow(start), inRow(columnOf(gap) - 10));
        QTRY_COMPARE_WITH_TIMEOUT(highlightedWord(), QString("kolme"), 1000);
    }

    // Nothing to edit: the action is there, disabled, and its trigger
    // does nothing
    void lyrics_edit_needs_lyrics() {
        makeWindow(FakeAudioIO::Config());
        QAction *edit = m_window->editLyricsAction();
        QVERIFY(!edit->isEnabled());
        openReference(writeWav(tone(lowHz, 2.0)));
        if (QTest::currentTestFailed()) return;
        QVERIFY(!edit->isEnabled());
        QVERIFY(!edit->isChecked());
        edit->trigger();
        QVERIFY(!edit->isChecked());
        QVERIFY(!m_window->lyricsEditor()->isEnabled());

        QVERIFY(m_window->doImportLyricsFrom(writeLrc(gappedLyrics())));
        QVERIFY(edit->isEnabled());
        QVERIFY(!edit->isChecked());
        QVERIFY(!m_window->lyricsEditor()->isEnabled());
    }

    // Turned off, and not to be had, with the lyrics hidden; shown again,
    // it is to be had but stays off, and the mouse is the pane's
    void lyrics_edit_off_when_hidden() {
        lyricsEditFixture();
        if (QTest::currentTestFailed()) return;
        QAction *edit = m_window->editLyricsAction();
        QAction *show = m_window->showLyricsAction();
        sv::EventVector before = lyricsEvents();

        show->trigger();
        QVERIFY(!m_window->lyrics()->isVisible());
        QVERIFY(!m_window->lyricsEditor()->isEnabled());
        QVERIFY(!edit->isEnabled());
        QVERIFY(!edit->isChecked());

        show->trigger();
        QVERIFY(m_window->lyrics()->isVisible());
        QVERIFY(edit->isEnabled());
        QVERIFY(!edit->isChecked());
        QVERIFY(!m_window->lyricsEditor()->isEnabled());
        dragIsThePanes(before);
    }

    void lyrics_edit_off_on_remove() {
        lyricsEditFixture();
        if (QTest::currentTestFailed()) return;
        QAction *edit = m_window->editLyricsAction();

        m_window->removeLyricsAction()->trigger();
        QVERIFY(!m_window->lyrics()->isShown());
        QVERIFY(!m_window->lyricsEditor()->isEnabled());
        QVERIFY(!edit->isEnabled());
        QVERIFY(!edit->isChecked());
    }

    // New lyrics are not what edit mode was switched on for
    void lyrics_edit_off_on_import() {
        lyricsEditFixture();
        if (QTest::currentTestFailed()) return;
        QAction *edit = m_window->editLyricsAction();

        QVERIFY(m_window->doImportLyricsFrom(writeLrc(gappedLyrics())));
        QVERIFY(!m_window->lyricsEditor()->isEnabled());
        QVERIFY(edit->isEnabled());
        QVERIFY(!edit->isChecked());
        m_row = lyricsBoxRow();
        dragIsThePanes(lyricsEvents());
    }

    // Off with the session, and off in the next one until switched on,
    // which then edits in the new pane 0
    void lyrics_edit_off_on_close() {
        lyricsEditFixture();
        if (QTest::currentTestFailed()) return;
        QAction *edit = m_window->editLyricsAction();

        m_window->doCloseSession();
        QVERIFY(!m_window->lyricsEditor()->isEnabled());
        QVERIFY(!edit->isEnabled());
        QVERIFY(!edit->isChecked());

        showEditableLyrics();
        if (QTest::currentTestFailed()) return;
        QVERIFY(!m_window->lyricsEditor()->isEnabled());
        QVERIFY(!edit->isChecked());
        sv::EventVector before = lyricsEvents();
        dragIsThePanes(before);
        if (QTest::currentTestFailed()) return;

        switchLyricsEditingOn();
        int edge = columnOf(lyricsWord("kaksi").getFrame());
        dragFromTo(inRow(edge), inRow(edge + 30));
        QCOMPARE(lyricsWord("kaksi").getFrame(),
                 before[1].getFrame() + framesBetween(edge, edge + 30));
    }

    // Off while a take is recorded, when the singer is reading the words.
    // A drag going on when the take starts is finished first, and so is
    // on the history before the take
    void lyrics_edit_off_while_recording() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        lyricsEditFixture(config);
        if (QTest::currentTestFailed()) return;
        QAction *edit = m_window->editLyricsAction();
        LyricsEditor *editor = m_window->lyricsEditor();
        sv::EventVector before = lyricsEvents();

        int end = columnOf(endOf(lyricsWord("kaksi"))) - 1;
        pressAt(inRow(end));
        moveHeldTo(inRow(end + 30));
        sv::EventVector dragged = lyricsEvents();
        QVERIFY(dragged != before);

        startTake();
        if (QTest::currentTestFailed()) return;
        QVERIFY(!editor->isEnabled());
        QVERIFY(!editor->isDragging());
        QVERIFY(!edit->isEnabled());
        QVERIFY(!edit->isChecked());

        // The rest of that drag moves nothing
        moveHeldTo(inRow(end + 60));
        releaseAt(inRow(end + 60));
        QCOMPARE(lyricsEvents(), dragged);

        QTest::qWait(300);
        stopTake();
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY_WITH_TIMEOUT(edit->isEnabled(), 2000);
        QVERIFY(!edit->isChecked());
        QVERIFY(!editor->isEnabled());

        QCOMPARE(undoOnce(), QString("Record Singing"));
        QCOMPARE(undoOnce(), QString("Move Word End"));
        QCOMPARE(lyricsEvents(), before);
    }

    // Edit mode switched off in the middle of a drag: the drag ends as a
    // release would end it, and the rest of it is not an edit
    void lyrics_edit_off_in_the_middle_of_a_drag() {
        lyricsEditFixture();
        if (QTest::currentTestFailed()) return;
        LyricsEditor *editor = m_window->lyricsEditor();
        sv::EventVector before = lyricsEvents();

        int end = columnOf(endOf(lyricsWord("kaksi"))) - 1;
        pressAt(inRow(end));
        moveHeldTo(inRow(end + 30));
        sv::EventVector dragged = lyricsEvents();
        QVERIFY(dragged != before);

        m_window->editLyricsAction()->trigger();
        QVERIFY(!editor->isEnabled());
        QVERIFY(!editor->isDragging());
        QVERIFY(!m_window->editLyricsAction()->isChecked());
        QVERIFY(m_window->isDocumentModified());

        moveHeldTo(inRow(end + 60));
        releaseAt(inRow(end + 60));
        QCOMPARE(lyricsEvents(), dragged);

        QCOMPARE(undoOnce(), QString("Move Word End"));
        QCOMPARE(lyricsEvents(), before);
        QCOMPARE(undoOnce(), QString());
    }

    // The words change under a drag: removed, or an undo (Ctrl+Z with the
    // button held) takes away the word being dragged.  The drag ends, the
    // model is left as that made it, and nothing goes on the history
    void lyrics_edit_words_change_under_a_drag() {
        lyricsEditFixture();
        if (QTest::currentTestFailed()) return;
        LyricsEditor *editor = m_window->lyricsEditor();
        sv::EventVector before = lyricsEvents();
        sv::Event yksi = lyricsWord("Yksi");

        // An earlier drag of Yksi's end, undone after a press on that end
        int end = columnOf(endOf(yksi)) - 1;
        dragFromTo(inRow(end), inRow(end - 20));
        sv::EventVector moved = lyricsEvents();
        end = columnOf(endOf(lyricsWord("Yksi"))) - 1;
        pressAt(inRow(end));
        QVERIFY(editor->isDragging());
        QCOMPARE(undoOnce(), QString("Move Word End"));
        QCOMPARE(lyricsEvents(), before);
        moveHeldTo(inRow(end - 10));
        releaseAt(inRow(end - 10));
        QVERIFY(!editor->isDragging());
        QCOMPARE(lyricsEvents(), before);

        // Nothing was pushed over the undone drag, which can be redone
        QCOMPARE(redoOnce(), QString("Move Word End"));
        QCOMPARE(lyricsEvents(), moved);
        QCOMPARE(redoOnce(), QString());

        // Removed in the middle of a drag
        int start = columnOf(lyricsWord("kolme").getFrame());
        pressAt(inRow(start));
        moveHeldTo(inRow(start + 20));
        m_window->removeLyricsAction()->trigger();
        QVERIFY(!editor->isDragging());
        QVERIFY(!editor->isEnabled());
        moveHeldTo(inRow(start + 40));
        releaseAt(inRow(start + 40));

        // On top of the history is still the redone drag of Yksi, whose
        // model has gone with the lyrics (and which does nothing now), not
        // a Move Word Start
        QCOMPARE(undoOnce(), QString("Move Word End"));
        QVERIFY(!m_window->lyrics()->isShown());
        verifyPlaySourceClean();
    }

    // The resize cursor over an edge, from either side of a shared one,
    // and the pane's own back wherever else the pointer goes; the status
    // bar says what the mouse does in the row
    void lyrics_edit_cursor_and_help() {
        lyricsEditFixture();
        if (QTest::currentTestFailed()) return;
        sv::Pane *pane = pane0();
        Qt::CursorShape own = pane->cursor().shape();
        QVERIFY(own != Qt::SizeHorCursor);
        int edge = columnOf(lyricsWord("kaksi").getFrame());
        QPoint above(edge + 40, m_row.top() - 8);

        hoverAt(inRow(edge - 1));
        QCOMPARE(pane->cursor().shape(), Qt::SizeHorCursor);
        QCOMPARE(m_window->statusText(),
                 QString("Drag to move the end of \"Yksi\", "
                         "Shift-drag to move all the words"));
        hoverAt(inRow(edge + 2));
        QCOMPARE(pane->cursor().shape(), Qt::SizeHorCursor);
        QCOMPARE(m_window->statusText(),
                 QString("Drag to move the start of \"kaksi\", "
                         "Shift-drag to move all the words"));

        hoverAt(inRow(edge + 40));
        QCOMPARE(pane->cursor().shape(), own);
        QCOMPARE(m_window->statusText(),
                 QString("Double-click to change the text of \"kaksi\", "
                         "right-click to delete it, "
                         "Shift-drag to move all the words"));
        int gap = columnOf(endOf(lyricsWord("kaksi"))) + 20;
        hoverAt(inRow(gap));
        QCOMPARE(pane->cursor().shape(), own);
        QCOMPARE(m_window->statusText(),
                 QString("Right-click to add a word, "
                         "drag a word's start or end to move it, "
                         "Shift-drag to move all the words"));

        // A closed hand through a drag of all the words (decision 19),
        // from a word or from an edge, and the pane's own or the edge's
        // back after
        shiftPressAt(inRow(edge + 40));
        QCOMPARE(pane->cursor().shape(), Qt::ClosedHandCursor);
        shiftMoveHeldTo(inRow(edge + 50));
        QCOMPARE(pane->cursor().shape(), Qt::ClosedHandCursor);
        shiftReleaseAt(inRow(edge + 50));
        QCOMPARE(pane->cursor().shape(), own);
        QCOMPARE(undoOnce(), QString("Shift Lyrics"));
        edge = columnOf(lyricsWord("kaksi").getFrame());
        shiftPressAt(inRow(edge));
        QCOMPARE(pane->cursor().shape(), Qt::ClosedHandCursor);
        shiftReleaseAt(inRow(edge));
        QCOMPARE(pane->cursor().shape(), Qt::SizeHorCursor);
        hoverAt(inRow(gap));
        QCOMPARE(pane->cursor().shape(), own);

        hoverAt(inRow(edge));
        QCOMPARE(pane->cursor().shape(), Qt::SizeHorCursor);
        hoverAt(above);
        QCOMPARE(pane->cursor().shape(), own);
        QVERIFY2(!m_window->statusText().startsWith("Drag"),
                 qPrintable(m_window->statusText()));

        // Kept through a drag that leaves the row, and given back after
        pressAt(inRow(edge));
        moveHeldTo(above);
        QCOMPARE(pane->cursor().shape(), Qt::SizeHorCursor);
        releaseAt(above);
        QCOMPARE(pane->cursor().shape(), own);
        QCOMPARE(undoOnce(), QString("Move Word Start"));

        // Given back when edit mode goes off over an edge, with the help
        hoverAt(inRow(edge));
        QCOMPARE(pane->cursor().shape(), Qt::SizeHorCursor);
        m_window->editLyricsAction()->trigger();
        QCOMPARE(pane->cursor().shape(), own);
        QVERIFY2(!m_window->statusText().startsWith("Drag"),
                 qPrintable(m_window->statusText()));
        hoverAt(inRow(edge - 1));
        QCOMPARE(pane->cursor().shape(), own);
    }

    // Everything the editor does not act on is the pane's: a click in a
    // word moves the playback cursor as before, a click on an edge does
    // not.  A double-click on an edge is a press there
    void lyrics_edit_clicks_elsewhere_are_the_panes() {
        lyricsEditFixture();
        if (QTest::currentTestFailed()) return;
        sv::Event kolme = lyricsWord("kolme");
        int edge = columnOf(kolme.getFrame());
        int inside = edge + 50;
        sv::sv_frame_t insideFrame = pane0()->getFrameForX(inside);
        sv::sv_frame_t start = m_window->playbackFrame();
        QVERIFY(std::abs(start - insideFrame) > 10000);

        // The pane moves the cursor a double-click interval after a
        // click, unless a second press comes first and takes its place:
        // so the edge's click has its time to show it did nothing
        pressAt(inRow(edge));
        releaseAt(inRow(edge));
        QTest::qWait(QApplication::doubleClickInterval() + 200);
        QCOMPARE(m_window->playbackFrame(), start);

        pressAt(inRow(inside));
        releaseAt(inRow(inside));
        QTRY_VERIFY_WITH_TIMEOUT
            (std::abs(m_window->playbackFrame() - insideFrame) < 1000, 3000);
        QCOMPARE(lyricsWord("kolme"), kolme);
        QCOMPARE(undoOnce(), QString());

        pressAt(inRow(edge));
        releaseAt(inRow(edge));
        sendMouse(QEvent::MouseButtonDblClick, inRow(edge),
                  Qt::LeftButton, Qt::LeftButton);
        moveHeldTo(inRow(edge + 20));
        releaseAt(inRow(edge + 20));
        QCOMPARE(lyricsWord("kolme").getFrame(),
                 kolme.getFrame() + framesBetween(edge, edge + 20));
        QCOMPARE(m_window->wordTextQuestions(), 0);
        QCOMPARE(undoOnce(), QString("Move Word Start"));
        QCOMPARE(undoOnce(), QString());
    }

    // A double-click on a word, away from its edges, asks for its text
    // and changes it, and nothing else of the word: one step on the
    // history (decisions 8, 12).  A double-click between words is the
    // pane's, and asks nothing
    void lyrics_edit_text_by_double_click() {
        lyricsEditFixture();
        if (QTest::currentTestFailed()) return;
        QSignalSpy commands(sv::CommandHistory::getInstance(), qOverload<>
                            (&sv::CommandHistory::commandExecuted));
        sv::EventVector before = lyricsEvents();
        sv::Event kaksi = lyricsWord("kaksi");
        int inside = columnOf(kaksi.getFrame()) + 40;

        m_window->answerWordText("kaksikko");
        doubleClickAt(inRow(inside));
        QCOMPARE(m_window->wordTextQuestions(), 1);
        QCOMPARE(m_window->wordTextOffered(), QString("kaksi"));
        QVERIFY(!m_window->wordTextWasNew());
        QCOMPARE(lyricsWord("kaksikko"), kaksi.withLabel("kaksikko"));
        QCOMPARE(lyricsWord("kaksi").getFrame(), sv::sv_frame_t(-1));
        QCOMPARE(int(lyricsEvents().size()), 3);
        QCOMPARE(int(commands.count()), 1);
        QVERIFY(m_window->isDocumentModified());
        sv::EventVector changed = lyricsEvents();

        QCOMPARE(undoOnce(), QString("Change Word Text"));
        QCOMPARE(lyricsEvents(), before);
        QCOMPARE(undoOnce(), QString());
        QCOMPARE(redoOnce(), QString("Change Word Text"));
        QCOMPARE(lyricsEvents(), changed);

        // The menu's Edit Word Text... is the same edit
        m_window->discardModifications();
        m_window->answerWordText("kaksi");
        QVERIFY(chooseAt(inRow(inside), "Edit Word Text..."));
        QCOMPARE(m_window->wordTextQuestions(), 2);
        QCOMPARE(m_window->wordTextOffered(), QString("kaksikko"));
        QCOMPARE(lyricsEvents(), before);
        QVERIFY(m_window->isDocumentModified());
        QCOMPARE(undoOnce(), QString("Change Word Text"));
        QCOMPARE(lyricsEvents(), changed);

        // Last, as the pane's double-click moves the view.  It may open
        // the edit dialog of the pitch point there, which the watchdog
        // closes
        int gap = columnOf(endOf(kaksi)) + 20;
        doubleClickAt(inRow(gap));
        takeDialogs();
        QCOMPARE(m_window->wordTextQuestions(), 2);
        QCOMPARE(lyricsEvents(), changed);
    }

    // Cancelled, nothing left of the text once cleaned, or the same text:
    // the word stays as it was, and nothing goes on the history
    // (decision 11).  A new word likewise is not added
    void lyrics_edit_text_refused() {
        lyricsEditFixture();
        if (QTest::currentTestFailed()) return;
        QSignalSpy commands(sv::CommandHistory::getInstance(), qOverload<>
                            (&sv::CommandHistory::commandExecuted));
        sv::EventVector before = lyricsEvents();
        int inside = columnOf(lyricsWord("kaksi").getFrame()) + 40;

        m_window->cancelWordText();
        m_window->answerWordText("");
        m_window->answerWordText("   ");
        m_window->answerWordText(QString("\t") + QChar(0x07) + " \r\n");
        m_window->answerWordText(" kaksi\t");
        for (int i = 1; i <= 5; ++i) {
            doubleClickAt(inRow(inside));
            QCOMPARE(m_window->wordTextQuestions(), i);
            QCOMPARE(lyricsEvents(), before);
        }

        m_window->cancelWordText();
        QVERIFY(chooseAt(inRow(inside), "Edit Word Text..."));
        QCOMPARE(m_window->wordTextQuestions(), 6);

        int gap = columnOf(endOf(lyricsWord("kaksi"))) + 20;
        m_window->cancelWordText();
        m_window->answerWordText(QString(" ") + QChar(0x7F) + "\t");
        QVERIFY(chooseAt(inRow(gap), "Add Word..."));
        QVERIFY(chooseAt(inRow(gap), "Add Word..."));
        QCOMPARE(m_window->wordTextQuestions(), 8);
        QVERIFY(m_window->wordTextWasNew());
        QCOMPARE(m_window->wordTextOffered(), QString());

        QCOMPARE(lyricsEvents(), before);
        QCOMPARE(int(commands.count()), 0);
        QVERIFY(!m_window->isDocumentModified());
        QCOMPARE(undoOnce(), QString());
    }

    // The text is cleaned as the parsers clean a label: control
    // characters out, a tab a space, blanks at the ends trimmed, at most
    // 200 characters (decision 11)
    void lyrics_edit_text_cleaned() {
        lyricsEditFixture();
        if (QTest::currentTestFailed()) return;
        sv::Event kaksi = lyricsWord("kaksi");
        int inside = columnOf(kaksi.getFrame()) + 40;

        m_window->answerWordText(QString("  kak") + QChar(0x07) +
                                 "si\tvaan \r\n");
        doubleClickAt(inRow(inside));
        QCOMPARE(lyricsWord("kaksi vaan"), kaksi.withLabel("kaksi vaan"));

        m_window->answerWordText(QString(250, QChar('a')));
        doubleClickAt(inRow(inside));
        QCOMPARE(lyricsWord(QString(200, QChar('a'))),
                 kaksi.withLabel(QString(200, QChar('a'))));

        int gap = columnOf(endOf(kaksi)) + 20;
        m_window->answerWordText(QString(" ja") + QChar(0x7F) + "\t");
        QVERIFY(chooseAt(inRow(gap), "Add Word..."));
        QVERIFY(lyricsWord("ja").getFrame() >= 0);
        QCOMPARE(int(lyricsEvents().size()), 4);

        QCOMPARE(undoOnce(), QString("Add Word"));
        QCOMPARE(undoOnce(), QString("Change Word Text"));
        QCOMPARE(undoOnce(), QString("Change Word Text"));
        QCOMPARE(lyricsWord("kaksi"), kaksi);
    }

    // The menu at a point: on a word, anywhere in its box, its edges as
    // well, the word's two entries; between words Add Word..., disabled
    // left of frame 0; outside the box row, or with edit mode off, none
    // (decision 8)
    void lyrics_edit_menu_entries() {
        lyricsEditFixture();
        if (QTest::currentTestFailed()) return;
        LyricsEditor *editor = m_window->lyricsEditor();
        sv::Event yksi = lyricsWord("Yksi");
        sv::Event kaksi = lyricsWord("kaksi");
        sv::Event kolme = lyricsWord("kolme");
        const QStringList onWord = { "Edit Word Text...", "Delete Word" };
        const QStringList add = { "Add Word..." };

        int start = columnOf(kaksi.getFrame());
        int last = columnOf(endOf(kaksi)) - 1;
        for (int x : { start, start + 2, start + 40, last - 2, last }) {
            QCOMPARE(menuAt(inRow(x)), onWord);
            auto entries = editor->menuEntriesAt(inRow(x));
            QCOMPARE(entries[0].word, kaksi);
            QCOMPARE(entries[1].word, kaksi);
        }
        QCOMPARE(menuAt(inRow(start - 1)), onWord);
        QCOMPARE(editor->menuEntriesAt(inRow(start - 1))[0].word, yksi);

        // Between words.  The first column after kaksi's box shows the
        // end of kaksi too, and where it starts is inside kaksi: a new word
        // goes after it all the same
        int after = columnOf(endOf(kaksi));
        int before = columnOf(kolme.getFrame()) - 1;
        QVERIFY2(pane0()->getFrameForX(after) < endOf(kaksi),
                 "the column after kaksi starts after kaksi's end: "
                 "the case of this test is not set up");
        for (int x : { after, after + 2, (after + before) / 2, before }) {
            QCOMPARE(menuAt(inRow(x)), add);
        }
        QCOMPARE(menuAt(inRow(columnOf(endOf(kolme)) + 50)), add);
        QCOMPARE(menuAt(inRow(columnOf(0) - 5)), QStringList{ "-Add Word..." });

        QVERIFY(menuAt(QPoint(start + 40, m_row.top() - 3)).isEmpty());
        QVERIFY(menuAt(QPoint(start + 40, m_row.bottom() + 3)).isEmpty());
        m_window->editLyricsAction()->trigger();
        QVERIFY(!editor->isEnabled());
        QVERIFY(menuAt(inRow(start + 40)).isEmpty());
        QVERIFY(menuAt(inRow(after)).isEmpty());
    }

    // A right press in the box row pops the words' menu up, and the pane
    // never sees it, so Tony's own menu stays shut; the entries of the
    // menu shown do what they say.  Outside the row, or with edit mode
    // off, the press is the pane's, and opens Tony's menu
    void lyrics_edit_right_press() {
        lyricsEditFixture();
        if (QTest::currentTestFailed()) return;
        QSignalSpy panes(pane0(), &sv::Pane::rightButtonMenuRequested);
        sv::Event kolme = lyricsWord("kolme");
        int inside = columnOf(kolme.getFrame()) + 40;

        rightPressAt(inRow(inside));
        QCOMPARE(int(panes.count()), 0);
        QMenu *menu = wordsMenu();
        QVERIFY2(menu, "the words' menu is not on show");
        QCOMPARE(actionTexts(menu),
                 (QStringList{ "Edit Word Text...", "Delete Word" }));
        menu->actions()[1]->trigger();
        QCOMPARE(lyricsWord("kolme").getFrame(), sv::sv_frame_t(-1));
        QCOMPARE(int(lyricsEvents().size()), 2);
        QCOMPARE(closeMenus(), 1);
        QCOMPARE(undoOnce(), QString("Delete Word"));
        QCOMPARE(lyricsWord("kolme"), kolme);

        int gap = columnOf(kolme.getFrame()) - 20;
        rightPressAt(inRow(gap));
        QCOMPARE(int(panes.count()), 0);
        menu = wordsMenu();
        QVERIFY2(menu, "the words' menu is not on show");
        QCOMPARE(actionTexts(menu), QStringList{ "Add Word..." });
        QVERIFY(menu->actions()[0]->isEnabled());
        m_window->answerWordText("ja");
        menu->actions()[0]->trigger();
        QCOMPARE(m_window->wordTextQuestions(), 1);
        QVERIFY(lyricsWord("ja").getFrame() >= 0);
        QCOMPARE(closeMenus(), 1);
        QCOMPARE(undoOnce(), QString("Add Word"));

        // Above the row, where the pane's menu is
        rightPressAt(QPoint(inside, m_row.top() - 8));
        QCOMPARE(int(panes.count()), 1);
        QVERIFY(!wordsMenu());
        QCOMPARE(closeMenus(), 1);

        m_window->editLyricsAction()->trigger();
        QVERIFY(!m_window->lyricsEditor()->isEnabled());
        rightPressAt(inRow(inside));
        QCOMPARE(int(panes.count()), 2);
        QVERIFY(!wordsMenu());
        QCOMPARE(closeMenus(), 1);
        QCOMPARE(lyricsWord("kolme"), kolme);
    }

    // Add Word... puts the word at the click: 0.5 s long, or up to the
    // next word, back into the gap as far as that makes it longer
    // (decision 9), and on the line of the nearer neighbour (decision 10)
    void lyrics_edit_add_word() {
        lyricsEditFixture();
        if (QTest::currentTestFailed()) return;
        QSignalSpy commands(sv::CommandHistory::getInstance(), qOverload<>
                            (&sv::CommandHistory::commandExecuted));
        sv::EventVector before = lyricsEvents();
        sv::Event kaksi = lyricsWord("kaksi");
        sv::Event kolme = lyricsWord("kolme");
        QVERIFY(kaksi.getValue() != kolme.getValue());
        QCOMPARE(kolme.getFrame() - endOf(kaksi), LyricsEdit::newWordFrames(rate));

        // The gap is 0.5 s, and the word fills it wherever the click is.
        // Its neighbours are as near as each other, and the word before
        // gives it its line
        m_window->answerWordText("ja");
        QVERIFY(chooseAt(inRow(columnOf(kolme.getFrame()) - 20), "Add Word..."));
        QCOMPARE(m_window->wordTextQuestions(), 1);
        QVERIFY(m_window->wordTextWasNew());
        QCOMPARE(m_window->wordTextOffered(), QString());
        QCOMPARE(lyricsWord("ja"),
                 sv::Event(endOf(kaksi), kaksi.getValue(),
                           kolme.getFrame() - endOf(kaksi), "ja"));
        QCOMPARE(int(lyricsEvents().size()), 4);
        QCOMPARE(int(commands.count()), 1);
        QVERIFY(m_window->isDocumentModified());
        sv::EventVector added = lyricsEvents();

        QCOMPARE(undoOnce(), QString("Add Word"));
        QCOMPARE(lyricsEvents(), before);
        QCOMPARE(redoOnce(), QString("Add Word"));
        QCOMPARE(lyricsEvents(), added);
        QCOMPARE(undoOnce(), QString("Add Word"));

        // kaksi 0.2 s shorter, for a wider gap.  Near kolme, the word is
        // moved back from it to be 0.5 s long, takes its line and is the
        // line's first word now, which the layer draws bold
        sv::Event shorter = kaksi.withDuration
            (kaksi.getDuration() - sv::sv_frame_t(0.2 * rate));
        replaceWord(kaksi, shorter);
        if (QTest::currentTestFailed()) return;
        m_window->answerWordText("ja");
        QVERIFY(chooseAt(inRow(columnOf(kolme.getFrame()) - 5), "Add Word..."));
        sv::Event ja = lyricsWord("ja");
        QCOMPARE(endOf(ja), kolme.getFrame());
        QCOMPARE(ja.getDuration(), LyricsEdit::newWordFrames(rate));
        QCOMPARE(ja.getValue(), kolme.getValue());
        Lyrics now = lyricsFromEvents(lyricsEvents(), rate);
        QCOMPARE(now.words.size(), 4);
        QCOMPARE(now.words[1].text, QString("kaksi"));
        QCOMPARE(now.words[2].text, QString("ja"));
        QVERIFY(now.words[2].line != now.words[1].line);
        QCOMPARE(now.words[3].line, now.words[2].line);
        QCOMPARE(undoOnce(), QString("Add Word"));

        // Near kaksi: at the click, 0.5 s long, on kaksi's line
        int x = columnOf(endOf(shorter)) + 10;
        m_window->answerWordText("ja");
        QVERIFY(chooseAt(inRow(x), "Add Word..."));
        ja = lyricsWord("ja");
        QCOMPARE(columnOf(ja.getFrame()), x);
        QCOMPARE(ja.getDuration(), LyricsEdit::newWordFrames(rate));
        QCOMPARE(ja.getValue(), kaksi.getValue());
        QCOMPARE(undoOnce(), QString("Add Word"));
        QCOMPARE(m_window->wordTextQuestions(), 3);
    }

    // Before the first word the gap runs from frame 0, and a word that
    // would be too long for it is cut to fit; after the last word there
    // is no limit.  Each takes the line of its one neighbour
    void lyrics_edit_add_word_at_either_end() {
        lyricsEditFixture();
        if (QTest::currentTestFailed()) return;
        sv::EventVector before = lyricsEvents();
        sv::Event yksi = lyricsWord("Yksi");
        sv::Event kolme = lyricsWord("kolme");
        QVERIFY(yksi.getFrame() < LyricsEdit::newWordFrames(rate));

        m_window->answerWordText("Nyt");
        QVERIFY(chooseAt(inRow(columnOf(yksi.getFrame() / 2)), "Add Word..."));
        QCOMPARE(lyricsWord("Nyt"),
                 sv::Event(0, yksi.getValue(), yksi.getFrame(), "Nyt"));
        QCOMPARE(lyricsFromEvents(lyricsEvents(), rate).words[0].text,
                 QString("Nyt"));

        int after = columnOf(endOf(kolme)) + 20;
        m_window->answerWordText("loppu");
        QVERIFY(chooseAt(inRow(after), "Add Word..."));
        sv::Event loppu = lyricsWord("loppu");
        QCOMPARE(columnOf(loppu.getFrame()), after);
        QCOMPARE(loppu.getDuration(), LyricsEdit::newWordFrames(rate));
        QCOMPARE(loppu.getValue(), kolme.getValue());
        QCOMPARE(int(lyricsEvents().size()), 5);

        QCOMPARE(undoOnce(), QString("Add Word"));
        QCOMPARE(undoOnce(), QString("Add Word"));
        QCOMPARE(lyricsEvents(), before);
        verifyPlaySourceClean();
    }

    // No room: a gap under 20 ms.  The entry is there, disabled, and
    // chosen asks nothing; a gap of 20 ms is room.  Room taken after the
    // menu was made, or while the text is asked for: nothing is added
    void lyrics_edit_add_word_needs_room() {
        lyricsEditFixture();
        if (QTest::currentTestFailed()) return;
        LyricsEditor *editor = m_window->lyricsEditor();
        sv::Event kaksi = lyricsWord("kaksi");
        sv::Event kolme = lyricsWord("kolme");
        sv::sv_frame_t minimum = LyricsEdit::minWordFrames(rate);

        sv::Event narrow = kaksi.withDuration
            (kolme.getFrame() - (minimum - 1) - kaksi.getFrame());
        replaceWord(kaksi, narrow);
        if (QTest::currentTestFailed()) return;
        int x = columnOf(endOf(narrow)) + 1;
        QVERIFY(x < columnOf(kolme.getFrame()));
        sv::EventVector before = lyricsEvents();
        QCOMPARE(menuAt(inRow(x)), QStringList{ "-Add Word..." });
        m_window->answerWordText("ei");
        QVERIFY(chooseAt(inRow(x), "Add Word..."));
        QCOMPARE(m_window->wordTextQuestions(), 0);
        QCOMPARE(lyricsEvents(), before);

        sv::Event fits = narrow.withDuration(narrow.getDuration() - 1);
        replaceWord(narrow, fits);
        if (QTest::currentTestFailed()) return;
        QCOMPARE(menuAt(inRow(x)), QStringList{ "Add Word..." });
        QVERIFY(chooseAt(inRow(x), "Add Word..."));
        QCOMPARE(m_window->wordTextQuestions(), 1);
        QCOMPARE(lyricsWord("ei"),
                 sv::Event(endOf(fits), kaksi.getValue(), minimum, "ei"));
        QCOMPARE(undoOnce(), QString("Add Word"));

        // The menu made, and the gap closed before its entry is chosen
        auto entries = editor->menuEntriesAt(inRow(x));
        QCOMPARE(int(entries.size()), 1);
        QVERIFY(entries[0].enabled);
        sv::Event closed = fits.withDuration(kolme.getFrame() - fits.getFrame());
        replaceWord(fits, closed);
        if (QTest::currentTestFailed()) return;
        before = lyricsEvents();
        m_window->answerWordText("ei");
        editor->choose(entries[0]);
        QCOMPARE(m_window->wordTextQuestions(), 1);
        QCOMPARE(lyricsEvents(), before);

        // and closed while the text is asked for
        replaceWord(closed, fits);
        if (QTest::currentTestFailed()) return;
        m_window->whileAskingWordText([this, fits, closed]() {
            replaceWord(fits, closed);
        });
        editor->choose(entries[0]);
        QCOMPARE(m_window->wordTextQuestions(), 2);
        QCOMPARE(m_window->wordTextAnswersLeft(), 0);
        QCOMPARE(lyricsEvents(), before);
        QCOMPARE(undoOnce(), QString());
    }

    // Delete Word takes the word away: the only word of its line, and so
    // the line; then every word, after which Add Word still adds one.
    // Undone, each comes back as it was
    void lyrics_edit_delete_word() {
        lyricsEditFixture();
        if (QTest::currentTestFailed()) return;
        QSignalSpy commands(sv::CommandHistory::getInstance(), qOverload<>
                            (&sv::CommandHistory::commandExecuted));
        sv::EventVector before = lyricsEvents();
        sv::Event kolme = lyricsWord("kolme");
        QCOMPARE(lyricsFromEvents(before, rate).lineCount(), 2);
        int inside = columnOf(kolme.getFrame()) + 40;

        QVERIFY(chooseAt(inRow(inside), "Delete Word"));
        QCOMPARE(m_window->wordTextQuestions(), 0);
        QCOMPARE(lyricsWord("kolme").getFrame(), sv::sv_frame_t(-1));
        QCOMPARE(int(lyricsEvents().size()), 2);
        QCOMPARE(lyricsFromEvents(lyricsEvents(), rate).lineCount(), 1);
        QCOMPARE(int(commands.count()), 1);
        QVERIFY(m_window->isDocumentModified());
        sv::EventVector deleted = lyricsEvents();

        QCOMPARE(undoOnce(), QString("Delete Word"));
        QCOMPARE(lyricsEvents(), before);
        QCOMPARE(redoOnce(), QString("Delete Word"));
        QCOMPARE(lyricsEvents(), deleted);

        QVERIFY(chooseAt(inRow(columnOf(lyricsWord("Yksi").getFrame()) + 30),
                         "Delete Word"));
        QVERIFY(chooseAt(inRow(columnOf(lyricsWord("kaksi").getFrame()) + 30),
                         "Delete Word"));
        QVERIFY(lyricsEvents().empty());
        QVERIFY(m_window->lyrics()->isShown());
        QVERIFY(m_window->lyricsEditor()->isEnabled());
        m_row = lyricsBoxRow();
        QCOMPARE(menuAt(inRow(inside)), QStringList{ "Add Word..." });
        m_window->answerWordText("uusi");
        QVERIFY(chooseAt(inRow(inside), "Add Word..."));
        QCOMPARE(lyricsWord("uusi").getValue(), 0.f);
        QCOMPARE(lyricsWord("uusi").getDuration(), LyricsEdit::newWordFrames(rate));

        QCOMPARE(undoOnce(), QString("Add Word"));
        QCOMPARE(undoOnce(), QString("Delete Word"));
        QCOMPARE(undoOnce(), QString("Delete Word"));
        QCOMPARE(undoOnce(), QString("Delete Word"));
        QCOMPARE(lyricsEvents(), before);
    }

    // The question runs an event loop of its own, and anything can
    // happen while it is open: the word changed by an undo, edit mode
    // switched off, the lyrics removed.  The answer then changes nothing,
    // and nothing is pushed over what is on the history
    void lyrics_edit_words_change_during_question() {
        lyricsEditFixture();
        if (QTest::currentTestFailed()) return;
        LyricsEditor *editor = m_window->lyricsEditor();
        sv::EventVector before = lyricsEvents();
        int inside = columnOf(lyricsWord("kaksi").getFrame()) + 40;

        m_window->answerWordText("kaksikko");
        doubleClickAt(inRow(inside));
        sv::EventVector changed = lyricsEvents();
        QVERIFY(changed != before);

        m_window->whileAskingWordText([this]() { undoOnce(); });
        m_window->answerWordText("kaksikkoko");
        doubleClickAt(inRow(inside));
        QCOMPARE(m_window->wordTextQuestions(), 2);
        QCOMPARE(lyricsEvents(), before);
        QCOMPARE(redoOnce(), QString("Change Word Text"));
        QCOMPARE(lyricsEvents(), changed);
        QCOMPARE(redoOnce(), QString());

        // Deleted while its menu entry asks
        m_window->whileAskingWordText([this, inside]() {
            chooseAt(inRow(inside), "Delete Word");
        });
        m_window->answerWordText("kaksi");
        QVERIFY(chooseAt(inRow(inside), "Edit Word Text..."));
        QCOMPARE(m_window->wordTextQuestions(), 3);
        QCOMPARE(lyricsWord("kaksikko").getFrame(), sv::sv_frame_t(-1));
        QCOMPARE(int(lyricsEvents().size()), 2);
        QCOMPARE(undoOnce(), QString("Delete Word"));
        QCOMPARE(lyricsEvents(), changed);

        m_window->whileAskingWordText([this]() {
            m_window->editLyricsAction()->trigger();
        });
        m_window->answerWordText("kaksi");
        doubleClickAt(inRow(inside));
        QCOMPARE(m_window->wordTextQuestions(), 4);
        QVERIFY(!editor->isEnabled());
        QCOMPARE(lyricsEvents(), changed);
        switchLyricsEditingOn();
        if (QTest::currentTestFailed()) return;

        int gap = columnOf(endOf(lyricsWord("kaksikko"))) + 20;
        m_window->whileAskingWordText([this]() {
            m_window->removeLyricsAction()->trigger();
        });
        m_window->answerWordText("ja");
        QVERIFY(chooseAt(inRow(gap), "Add Word..."));
        QCOMPARE(m_window->wordTextQuestions(), 5);
        QVERIFY(!m_window->lyrics()->isShown());
        QVERIFY(!editor->isEnabled());

        // On top of the history, the first change, whose model has gone
        QCOMPARE(undoOnce(), QString("Change Word Text"));
        verifyPlaySourceClean();
    }

    // Export Lyrics after edits writes the words as edited: a text
    // changed, an end moved, a word added on the line of the word after
    // it, and a word deleted
    void lyrics_edit_export_writes_edits() {
        lyricsEditFixture();
        if (QTest::currentTestFailed()) return;
        sv::Event yksi = lyricsWord("Yksi");
        sv::Event kolme = lyricsWord("kolme");

        m_window->answerWordText("Yksin");
        doubleClickAt(inRow(columnOf(yksi.getFrame()) + 30));
        int end = columnOf(endOf(lyricsWord("kaksi"))) - 1;
        dragFromTo(inRow(end), inRow(end - 30));
        m_window->answerWordText("ja");
        QVERIFY(chooseAt(inRow(columnOf(kolme.getFrame()) - 5), "Add Word..."));
        QVERIFY(chooseAt(inRow(columnOf(kolme.getFrame()) + 40), "Delete Word"));
        QCOMPARE(undoOnce(), QString("Delete Word"));
        QCOMPARE(redoOnce(), QString("Delete Word"));

        sv::EventVector events = lyricsEvents();
        Lyrics now = lyricsFromEvents(events, rate);
        QStringList texts;
        for (const LyricWord &w : now.words) texts << w.text;
        QCOMPARE(texts, (QStringList{ "Yksin", "kaksi", "ja" }));
        QCOMPARE(now.words[2].line, 1);

        m_window->discardModifications();
        QString path = m_dir.filePath("edited-lyrics.ttml");
        m_window->setLyricsExportAnswer(path);
        m_window->exportLyricsAction()->trigger();
        QFile file(path);
        QVERIFY2(file.open(QIODevice::ReadOnly), "nothing was written");
        LyricsParseResult parsed = parseTtml(file.readAll());
        QVERIFY2(parsed.error == "", qPrintable(parsed.error));

        const QVector<LyricWord> &back = parsed.lyrics.words;
        QCOMPARE(back.size(), now.words.size());
        for (int i = 0; i < back.size(); ++i) {
            QString what = QString("word %1, \"%2\"").arg(i)
                .arg(now.words[i].text);
            QVERIFY2(back[i].text == now.words[i].text,
                     qPrintable(what + " came back as " + back[i].text));
            QVERIFY2(back[i].line == now.words[i].line,
                     qPrintable(what + ": another line"));
            QVERIFY2(std::fabs(back[i].start - now.words[i].start) < 0.0005001,
                     qPrintable(what + ": another start"));
            QVERIFY2(std::fabs(back[i].end - now.words[i].end) < 0.0005001,
                     qPrintable(what + ": another end"));
        }
        QVERIFY(std::fabs(back[1].end - 0.9) > 0.05);
        QVERIFY(!m_window->isDocumentModified());
        QCOMPARE(lyricsEvents(), events);
    }

    // Shift held at the press, anywhere in the box row (in a word, in a
    // gap, on an edge), a drag moves all the words together as it goes,
    // starts and ends alike, and is one "Shift Lyrics" step when let go
    // (decisions 17, 18a)
    void lyrics_edit_shift_drag() {
        lyricsEditFixture();
        if (QTest::currentTestFailed()) return;
        LyricsEditor *editor = m_window->lyricsEditor();
        QSignalSpy commands(sv::CommandHistory::getInstance(), qOverload<>
                            (&sv::CommandHistory::commandExecuted));
        sv::EventVector before = lyricsEvents();
        QCOMPARE(int(before.size()), 3);

        // Later, from inside a word, each move seen in the model at once
        int inside = columnOf(lyricsWord("kaksi").getFrame()) + 40;
        shiftPressAt(inRow(inside));
        QVERIFY(editor->isShifting());
        for (int x = inside + 3; x <= inside + 30; x += 3) {
            shiftMoveHeldTo(inRow(x));
            QCOMPARE(lyricsEvents(), shiftedBy(before, framesBetween(inside, x)));
        }
        QCOMPARE(int(commands.count()), 0);
        shiftReleaseAt(inRow(inside + 30));
        QVERIFY(!editor->isDragging());
        sv::EventVector later =
            shiftedBy(before, framesBetween(inside, inside + 30));
        QCOMPARE(lyricsEvents(), later);
        QCOMPARE(int(commands.count()), 1);
        QVERIFY(m_window->isDocumentModified());

        // Earlier, from the gap between kaksi and kolme
        int gap = columnOf(endOf(lyricsWord("kaksi"))) + 20;
        shiftDragFromTo(inRow(gap), inRow(gap - 20));
        sv::EventVector earlier = shiftedBy(later, framesBetween(gap, gap - 20));
        QCOMPARE(lyricsEvents(), earlier);

        // From the shared edge: all the words, not the one edge
        int edge = columnOf(lyricsWord("kaksi").getFrame());
        shiftDragFromTo(inRow(edge), inRow(edge + 25));
        sv::EventVector fromEdge =
            shiftedBy(earlier, framesBetween(edge, edge + 25));
        QCOMPARE(lyricsEvents(), fromEdge);
        QCOMPARE(int(commands.count()), 3);

        QCOMPARE(undoOnce(), QString("Shift Lyrics"));
        QCOMPARE(lyricsEvents(), earlier);
        QCOMPARE(undoOnce(), QString("Shift Lyrics"));
        QCOMPARE(lyricsEvents(), later);
        QCOMPARE(undoOnce(), QString("Shift Lyrics"));
        QCOMPARE(lyricsEvents(), before);
        QCOMPARE(undoOnce(), QString());
        QCOMPARE(redoOnce(), QString("Shift Lyrics"));
        QCOMPARE(lyricsEvents(), later);
        QCOMPARE(redoOnce(), QString("Shift Lyrics"));
        QCOMPARE(redoOnce(), QString("Shift Lyrics"));
        QCOMPARE(lyricsEvents(), fromEdge);
        QCOMPARE(redoOnce(), QString());

        QVERIFY(m_window->playSource()->getModels().count
                (m_window->lyrics()->getModelId()) == 0);
        verifyPlaySourceClean();
    }

    // The first word stops at 0, however far the pointer goes, and the
    // rest keep their places behind it; a drag past and back puts the
    // words where the pointer is.  Already at 0, a drag earlier is no
    // edit at all (decision 17)
    void lyrics_edit_shift_drag_stops_at_zero() {
        lyricsEditFixture();
        if (QTest::currentTestFailed()) return;
        QSignalSpy commands(sv::CommandHistory::getInstance(), qOverload<>
                            (&sv::CommandHistory::commandExecuted));
        sv::EventVector before = lyricsEvents();
        sv::sv_frame_t first = lyricsWord("Yksi").getFrame();
        QVERIFY(first > 0);
        int inside = columnOf(first) + 40;
        QVERIFY2(framesBetween(inside, 20) < -first - 1000,
                 "the pointer cannot go far enough left");

        shiftPressAt(inRow(inside));
        shiftMoveHeldTo(inRow(20));
        QCOMPARE(lyricsEvents(), shiftedBy(before, -first));
        shiftMoveHeldTo(inRow(inside - 10));
        shiftReleaseAt(inRow(inside - 10));
        QCOMPARE(lyricsEvents(),
                 shiftedBy(before, framesBetween(inside, inside - 10)));
        QCOMPARE(undoOnce(), QString("Shift Lyrics"));
        QCOMPARE(lyricsEvents(), before);

        shiftDragFromTo(inRow(inside), inRow(20));
        sv::EventVector atZero = shiftedBy(before, -first);
        QCOMPARE(lyricsEvents(), atZero);
        QCOMPARE(lyricsWord("Yksi").getFrame(), sv::sv_frame_t(0));

        // (An undo and a redo are commands executed as well)
        m_window->discardModifications();
        int pushed = int(commands.count());
        int again = columnOf(0) + 40;
        shiftDragFromTo(inRow(again), inRow(again - 30));
        QCOMPARE(lyricsEvents(), atZero);
        QCOMPARE(int(commands.count()), pushed);
        QVERIFY(!m_window->isDocumentModified());

        QCOMPARE(undoOnce(), QString("Shift Lyrics"));
        QCOMPARE(lyricsEvents(), before);
        QCOMPARE(undoOnce(), QString());
    }

    // The one command of a long drag holds the words as they were at the
    // press and as they are at the release, and nothing of the moves
    // between.  CommandHistory does not show what a command holds, but
    // the model says what is done to it: a word taken out is one signal,
    // a word put in two, so the undo and the redo of a command of N words
    // out and N in each give 3N at most, where a command that kept every
    // move would replay all of them
    void lyrics_edit_shift_drag_one_command() {
        lyricsEditFixture();
        if (QTest::currentTestFailed()) return;
        auto model = lyricsModel();
        QVERIFY(model);
        sv::EventVector before = lyricsEvents();
        int words = int(before.size());

        int inside = columnOf(lyricsWord("kaksi").getFrame()) + 40;
        shiftPressAt(inRow(inside));
        for (int i = 0; i < 40; ++i) {
            shiftMoveHeldTo(inRow(inside + (i % 2 ? 30 : -30) + i / 4));
        }
        shiftMoveHeldTo(inRow(inside + 17));
        shiftReleaseAt(inRow(inside + 17));
        sv::EventVector after =
            shiftedBy(before, framesBetween(inside, inside + 17));
        QCOMPARE(lyricsEvents(), after);

        int changes = 0;
        auto counted = [&changes]() { ++changes; };
        auto within = connect(model.get(), &sv::Model::modelChangedWithin,
                              this, counted);
        auto whole = connect(model.get(), &sv::Model::modelChanged,
                             this, counted);

        QCOMPARE(undoOnce(), QString("Shift Lyrics"));
        QCOMPARE(lyricsEvents(), before);
        QVERIFY2(changes >= words && changes <= 3 * words,
                 qPrintable(QString("the undo changed the model %1 times "
                                    "for %2 words").arg(changes).arg(words)));
        changes = 0;
        QCOMPARE(redoOnce(), QString("Shift Lyrics"));
        QCOMPARE(lyricsEvents(), after);
        QVERIFY2(changes >= words && changes <= 3 * words,
                 qPrintable(QString("the redo changed the model %1 times "
                                    "for %2 words").arg(changes).arg(words)));
        disconnect(within);
        disconnect(whole);
    }

    // What a press is, an edge's or all the words', is decided at the
    // press: a plain press on an edge moves that edge alone, Shift held
    // or not after, and a Shift press moves all the words, Shift let go
    // or not.  Pressed and let go, or dragged away and back: no edit
    void lyrics_edit_shift_decided_at_the_press() {
        lyricsEditFixture();
        if (QTest::currentTestFailed()) return;
        LyricsEditor *editor = m_window->lyricsEditor();
        QSignalSpy commands(sv::CommandHistory::getInstance(), qOverload<>
                            (&sv::CommandHistory::commandExecuted));
        sv::EventVector before = lyricsEvents();
        sv::Event yksi = lyricsWord("Yksi");
        sv::Event kaksi = lyricsWord("kaksi");
        sv::Event kolme = lyricsWord("kolme");
        int edge = columnOf(kaksi.getFrame());

        pressAt(inRow(edge));
        QVERIFY(editor->isDragging());
        QVERIFY(!editor->isShifting());
        shiftMoveHeldTo(inRow(edge + 20));
        shiftReleaseAt(inRow(edge + 20));
        QCOMPARE(lyricsWord("kaksi").getFrame(),
                 kaksi.getFrame() + framesBetween(edge, edge + 20));
        QCOMPARE(endOf(lyricsWord("kaksi")), endOf(kaksi));
        QCOMPARE(lyricsWord("Yksi"), yksi);
        QCOMPARE(lyricsWord("kolme"), kolme);
        QCOMPARE(undoOnce(), QString("Move Word Start"));
        QCOMPARE(lyricsEvents(), before);

        shiftPressAt(inRow(edge));
        QVERIFY(editor->isShifting());
        moveHeldTo(inRow(edge + 20));
        releaseAt(inRow(edge + 20));
        QCOMPARE(lyricsEvents(),
                 shiftedBy(before, framesBetween(edge, edge + 20)));
        QCOMPARE(undoOnce(), QString("Shift Lyrics"));
        QCOMPARE(lyricsEvents(), before);

        // (An undo is a command executed as well)
        m_window->discardModifications();
        int pushed = int(commands.count());
        int inside = edge + 40;
        shiftPressAt(inRow(inside));
        shiftReleaseAt(inRow(inside));
        shiftPressAt(inRow(inside));
        for (int x = inside; x <= inside + 30; x += 5) shiftMoveHeldTo(inRow(x));
        QVERIFY(lyricsEvents() != before);
        for (int x = inside + 30; x >= inside; x -= 5) shiftMoveHeldTo(inRow(x));
        shiftReleaseAt(inRow(inside));
        QVERIFY(!editor->isDragging());
        QCOMPARE(lyricsEvents(), before);
        QCOMPARE(int(commands.count()), pushed);
        QVERIFY(!m_window->isDocumentModified());
        QCOMPARE(undoOnce(), QString());
    }

    // Edit mode off, a Shift press is the pane's as any press is
    // (decision 19); edit mode on, so is one outside the box row
    void lyrics_edit_shift_press_elsewhere_is_the_panes() {
        makeWindow(FakeAudioIO::Config());
        showEditableLyrics();
        if (QTest::currentTestFailed()) return;
        LyricsEditor *editor = m_window->lyricsEditor();
        sv::EventVector before = lyricsEvents();
        int inside = columnOf(lyricsWord("kaksi").getFrame()) + 40;

        shiftPressAt(inRow(inside));
        QVERIFY(!editor->isDragging());
        shiftMoveHeldTo(inRow(inside + 30));
        shiftReleaseAt(inRow(inside + 30));
        QCOMPARE(lyricsEvents(), before);

        switchLyricsEditingOn();
        if (QTest::currentTestFailed()) return;
        QPoint above(inside, m_row.top() - 8);
        shiftPressAt(above);
        QVERIFY(!editor->isDragging());
        shiftMoveHeldTo(QPoint(inside + 30, above.y()));
        shiftReleaseAt(QPoint(inside + 30, above.y()));
        QCOMPARE(lyricsEvents(), before);

        // The pane's Shift-drag outlines a region to analyse again
        QTRY_VERIFY_WITH_TIMEOUT(!sv::ModelTransformerFactory::getInstance()
                                 ->haveRunningTransformers(), 30000);
        QVERIFY(undoOnce() != QString("Shift Lyrics"));
    }

    // Edit mode switched off in the middle of a drag of all the words:
    // the drag ends as a release would, one step, and the rest of it is
    // not an edit
    void lyrics_edit_shift_off_in_the_middle_of_a_drag() {
        lyricsEditFixture();
        if (QTest::currentTestFailed()) return;
        LyricsEditor *editor = m_window->lyricsEditor();
        sv::EventVector before = lyricsEvents();

        int inside = columnOf(lyricsWord("kaksi").getFrame()) + 40;
        shiftPressAt(inRow(inside));
        shiftMoveHeldTo(inRow(inside + 30));
        sv::EventVector dragged = lyricsEvents();
        QCOMPARE(dragged, shiftedBy(before, framesBetween(inside, inside + 30)));

        m_window->editLyricsAction()->trigger();
        QVERIFY(!editor->isEnabled());
        QVERIFY(!editor->isDragging());
        QVERIFY(m_window->isDocumentModified());

        shiftMoveHeldTo(inRow(inside + 60));
        shiftReleaseAt(inRow(inside + 60));
        QCOMPARE(lyricsEvents(), dragged);

        QCOMPARE(undoOnce(), QString("Shift Lyrics"));
        QCOMPARE(lyricsEvents(), before);
        QCOMPARE(undoOnce(), QString());
        QCOMPARE(redoOnce(), QString("Shift Lyrics"));
        QCOMPARE(lyricsEvents(), dragged);
    }

    // The words changed under a drag of them all, by something other
    // than the drag: the drag ends, the model is left as that made it,
    // and nothing goes on the history.  Removed in the middle likewise
    void lyrics_edit_shift_words_change_under_a_drag() {
        lyricsEditFixture();
        if (QTest::currentTestFailed()) return;
        LyricsEditor *editor = m_window->lyricsEditor();
        sv::EventVector before = lyricsEvents();

        int inside = columnOf(lyricsWord("kaksi").getFrame()) + 40;
        shiftPressAt(inRow(inside));
        shiftMoveHeldTo(inRow(inside + 20));
        sv::Event kolme = lyricsWord("kolme");
        replaceWord(kolme, kolme.withLabel("kolmas"));
        sv::EventVector changed = lyricsEvents();
        shiftMoveHeldTo(inRow(inside + 40));
        QCOMPARE(lyricsEvents(), changed);
        shiftReleaseAt(inRow(inside + 40));
        QVERIFY(!editor->isDragging());
        QCOMPARE(lyricsEvents(), changed);
        QCOMPARE(undoOnce(), QString());

        shiftPressAt(inRow(inside));
        shiftMoveHeldTo(inRow(inside + 20));
        m_window->removeLyricsAction()->trigger();
        QVERIFY(!editor->isDragging());
        QVERIFY(!editor->isEnabled());
        shiftMoveHeldTo(inRow(inside + 40));
        shiftReleaseAt(inRow(inside + 40));
        QVERIFY(!m_window->lyrics()->isShown());
        QCOMPARE(undoOnce(), QString());
        verifyPlaySourceClean();
    }

    // Edit > Shift Lyrics...: all the words by the seconds typed, later or
    // earlier, one step each, the status bar saying how far they went;
    // the first word stops at 0, and a shift of 0, or one clamped to 0,
    // or a cancel, is no edit at all (decisions 18b, 20).  Edit mode need
    // not be on
    void lyrics_edit_shift_by_number() {
        makeWindow(FakeAudioIO::Config());
        showEditableLyrics();
        if (QTest::currentTestFailed()) return;
        QAction *shift = m_window->shiftLyricsAction();
        QSignalSpy commands(sv::CommandHistory::getInstance(), qOverload<>
                            (&sv::CommandHistory::commandExecuted));
        sv::EventVector before = lyricsEvents();
        QVERIFY(!m_window->lyricsEditor()->isEnabled());
        QVERIFY(shift->isEnabled());

        m_window->answerLyricsShift(0.2);
        shift->trigger();
        QCOMPARE(m_window->lyricsShiftQuestions(), 1);
        sv::EventVector later = shiftedBy(before, 8820);
        QCOMPARE(lyricsEvents(), later);
        QCOMPARE(m_window->statusText(),
                 QString("Shifted the lyrics 0.200 s later."));
        QVERIFY(m_window->isDocumentModified());

        m_window->answerLyricsShift(-0.05);
        shift->trigger();
        sv::EventVector earlier = shiftedBy(later, -2205);
        QCOMPARE(lyricsEvents(), earlier);
        QCOMPARE(m_window->statusText(),
                 QString("Shifted the lyrics 0.050 s earlier."));
        QCOMPARE(int(commands.count()), 2);

        QCOMPARE(undoOnce(), QString("Shift Lyrics"));
        QCOMPARE(lyricsEvents(), later);
        QCOMPARE(undoOnce(), QString("Shift Lyrics"));
        QCOMPARE(lyricsEvents(), before);
        QCOMPARE(redoOnce(), QString("Shift Lyrics"));
        QCOMPARE(redoOnce(), QString("Shift Lyrics"));
        QCOMPARE(lyricsEvents(), earlier);

        // Yksi starts at 0.35 s now: that far and no further
        QCOMPARE(lyricsWord("Yksi").getFrame(), sv::sv_frame_t(15435));
        m_window->answerLyricsShift(-5.0);
        shift->trigger();
        sv::EventVector atZero = shiftedBy(earlier, -15435);
        QCOMPARE(lyricsEvents(), atZero);
        QCOMPARE(m_window->statusText(),
                 QString("Shifted the lyrics 0.350 s earlier."));

        // Nothing to do: no step, and nothing said.  (An undo and a redo
        // are commands executed as well)
        int pushed = int(commands.count());
        m_window->discardModifications();
        m_window->setStatusText("before");
        m_window->answerLyricsShift(-1.0);
        m_window->answerLyricsShift(0.0);
        m_window->answerLyricsShift(0.00001);
        m_window->cancelLyricsShift();
        for (int i = 0; i < 4; ++i) shift->trigger();
        QCOMPARE(m_window->lyricsShiftQuestions(), 7);
        QCOMPARE(lyricsEvents(), atZero);
        QCOMPARE(int(commands.count()), pushed);
        QVERIFY(!m_window->isDocumentModified());
        QCOMPARE(m_window->statusText(), QString("before"));

        // With edit mode on as well, which stays on
        switchLyricsEditingOn();
        if (QTest::currentTestFailed()) return;
        m_window->answerLyricsShift(1.5);
        shift->trigger();
        QCOMPARE(lyricsEvents(), shiftedBy(atZero, 66150));
        QVERIFY(m_window->lyricsEditor()->isEnabled());
        QCOMPARE(undoOnce(), QString("Shift Lyrics"));
        QCOMPARE(lyricsEvents(), atZero);
    }

    // To be had when editing is (lyricsEditAllowed()), edit mode on or
    // not: not without lyrics, hidden ones, or once they are removed; and
    // a trigger then asks nothing
    void lyrics_edit_shift_needs_lyrics() {
        makeWindow(FakeAudioIO::Config());
        QAction *shift = m_window->shiftLyricsAction();
        QVERIFY(shift);
        QVERIFY(!shift->isEnabled());
        openReference(writeWav(tone(lowHz, 2.0)));
        if (QTest::currentTestFailed()) return;
        QVERIFY(!shift->isEnabled());
        m_window->answerLyricsShift(0.5);
        shift->trigger();
        QCOMPARE(m_window->lyricsShiftQuestions(), 0);

        QVERIFY(m_window->doImportLyricsFrom(writeLrc(gappedLyrics())));
        QVERIFY(shift->isEnabled());
        m_window->showLyricsAction()->trigger();
        QVERIFY(!shift->isEnabled());
        sv::EventVector before = lyricsEvents();
        shift->trigger();
        QCOMPARE(m_window->lyricsShiftQuestions(), 0);
        QCOMPARE(lyricsEvents(), before);
        m_window->showLyricsAction()->trigger();
        QVERIFY(shift->isEnabled());

        m_window->removeLyricsAction()->trigger();
        QVERIFY(!shift->isEnabled());
        shift->trigger();
        QCOMPARE(m_window->lyricsShiftQuestions(), 0);
    }

    // Not while a take is recorded.  A drag of all the words going on when
    // the take starts is finished first, and so is on the history before
    // the take
    void lyrics_edit_shift_off_while_recording() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        lyricsEditFixture(config);
        if (QTest::currentTestFailed()) return;
        QAction *shift = m_window->shiftLyricsAction();
        LyricsEditor *editor = m_window->lyricsEditor();
        sv::EventVector before = lyricsEvents();

        int inside = columnOf(lyricsWord("kaksi").getFrame()) + 40;
        shiftPressAt(inRow(inside));
        shiftMoveHeldTo(inRow(inside + 30));
        sv::EventVector dragged = lyricsEvents();
        QVERIFY(dragged != before);

        startTake();
        if (QTest::currentTestFailed()) return;
        QVERIFY(!editor->isDragging());
        QVERIFY(!shift->isEnabled());
        m_window->answerLyricsShift(0.5);
        shift->trigger();
        QCOMPARE(m_window->lyricsShiftQuestions(), 0);

        shiftMoveHeldTo(inRow(inside + 60));
        shiftReleaseAt(inRow(inside + 60));
        QCOMPARE(lyricsEvents(), dragged);

        QTest::qWait(300);
        stopTake();
        if (QTest::currentTestFailed()) return;
        QTRY_VERIFY_WITH_TIMEOUT(shift->isEnabled(), 2000);

        QCOMPARE(undoOnce(), QString("Record Singing"));
        QCOMPARE(undoOnce(), QString("Shift Lyrics"));
        QCOMPARE(lyricsEvents(), before);
    }

    // The question has an event loop of its own: lyrics removed, hidden or
    // imported again while it is open are not what the seconds were typed
    // for, and nothing is shifted
    void lyrics_edit_shift_lyrics_change_during_question() {
        makeWindow(FakeAudioIO::Config());
        showEditableLyrics();
        if (QTest::currentTestFailed()) return;
        QAction *shift = m_window->shiftLyricsAction();
        QSignalSpy commands(sv::CommandHistory::getInstance(), qOverload<>
                            (&sv::CommandHistory::commandExecuted));
        QString file = writeLrc(gappedLyrics());
        sv::EventVector before = lyricsEvents();

        m_window->whileAskingLyricsShift([this, file]() {
            QVERIFY(m_window->doImportLyricsFrom(file));
        });
        m_window->answerLyricsShift(0.3);
        shift->trigger();
        QCOMPARE(m_window->lyricsShiftQuestions(), 1);
        QCOMPARE(lyricsEvents(), before);

        m_window->whileAskingLyricsShift([this]() {
            m_window->showLyricsAction()->trigger();
        });
        m_window->answerLyricsShift(0.3);
        shift->trigger();
        QCOMPARE(lyricsEvents(), before);
        m_window->showLyricsAction()->trigger();

        m_window->whileAskingLyricsShift([this]() {
            m_window->removeLyricsAction()->trigger();
        });
        m_window->answerLyricsShift(0.3);
        shift->trigger();
        QCOMPARE(m_window->lyricsShiftQuestions(), 3);
        QVERIFY(!m_window->lyrics()->isShown());
        QCOMPARE(int(commands.count()), 0);
        QCOMPARE(undoOnce(), QString());
    }

    // The word at the cursor is found again as all the words move, by a
    // drag and by a number
    void lyrics_edit_shift_highlight_follows() {
        lyricsEditFixture();
        if (QTest::currentTestFailed()) return;
        sv::Event kaksi = lyricsWord("kaksi");
        sv::Event kolme = lyricsWord("kolme");
        sv::sv_frame_t gap = (endOf(kaksi) + kolme.getFrame()) / 2;
        m_window->seekTo(gap);
        QTRY_COMPARE_WITH_TIMEOUT(highlightedWord(), QString(), 1000);

        // About 0.29 s later: kaksi, 0.6 to 0.9 s, then covers 1.15 s
        int inside = columnOf(kaksi.getFrame()) + 40;
        shiftPressAt(inRow(inside));
        shiftMoveHeldTo(inRow(inside + 100));
        QTRY_COMPARE_WITH_TIMEOUT(highlightedWord(), QString("kaksi"), 1000);
        shiftReleaseAt(inRow(inside + 100));
        QCOMPARE(highlightedWord(), QString("kaksi"));

        QCOMPARE(undoOnce(), QString("Shift Lyrics"));
        QTRY_COMPARE_WITH_TIMEOUT(highlightedWord(), QString(), 1000);

        m_window->answerLyricsShift(0.3);
        m_window->shiftLyricsAction()->trigger();
        QTRY_COMPARE_WITH_TIMEOUT(highlightedWord(), QString("kaksi"), 1000);
    }

    // Export Lyrics after a shift writes the shifted times
    void lyrics_edit_shift_then_export() {
        makeWindow(FakeAudioIO::Config());
        showEditableLyrics();
        if (QTest::currentTestFailed()) return;
        Lyrics was = lyricsFromEvents(lyricsEvents(), rate);

        m_window->answerLyricsShift(0.25);
        m_window->shiftLyricsAction()->trigger();
        QCOMPARE(undoOnce(), QString("Shift Lyrics"));
        QCOMPARE(redoOnce(), QString("Shift Lyrics"));

        QString path = m_dir.filePath("shifted-lyrics.ttml");
        m_window->setLyricsExportAnswer(path);
        m_window->exportLyricsAction()->trigger();
        QFile file(path);
        QVERIFY2(file.open(QIODevice::ReadOnly), "nothing was written");
        LyricsParseResult parsed = parseTtml(file.readAll());
        QVERIFY2(parsed.error == "", qPrintable(parsed.error));

        const QVector<LyricWord> &back = parsed.lyrics.words;
        QCOMPARE(back.size(), was.words.size());
        for (int i = 0; i < back.size(); ++i) {
            QString what = QString("word %1, \"%2\"").arg(i)
                .arg(was.words[i].text);
            QVERIFY2(back[i].text == was.words[i].text,
                     qPrintable(what + " came back as " + back[i].text));
            QVERIFY2(back[i].line == was.words[i].line,
                     qPrintable(what + ": another line"));
            QVERIFY2(std::fabs(back[i].start - (was.words[i].start + 0.25))
                     < 0.0005001, qPrintable(what + ": another start"));
            QVERIFY2(std::fabs(back[i].end - (was.words[i].end + 0.25))
                     < 0.0005001, qPrintable(what + ": another end"));
        }
    }

    // Closing while pYIN is still running on the take (review finding
    // 15). Unless the analysis is cancelled first, about one run in
    // three under CPU load destroys the take's model on the transform
    // thread ("Timers cannot be stopped from another thread") and the
    // process dies with an access violation soon after. A regression
    // shows up as a crash of the whole test program, and not reliably:
    // run it under load to check.  The analysis is held, so that its run
    // is there, unmerged, at the close however quick the machine; whether
    // its thread is still going then as well depends on the machine and
    // its load.
    void close_session_during_analysis() {
        FakeAudioIO::Config config;
        config.input = tone(highHz, 3.0);
        makeWindow(config);
        openReference(writeWav(tone(lowHz, 1.0)));
        if (QTest::currentTestFailed()) return;

        startTake();
        if (QTest::currentTestFailed()) return;
        QTest::qWait(600);

        // Stop splices the recording into the take and starts the analysis
        // of the result there and then, so it is running when the session
        // is closed. Otherwise this test shows nothing
        m_window->holdRangedMerges(true);
        m_window->doRecord();
        QVERIFY(!m_window->recordTarget()->isRecording());
        QVERIFY2(sv::ModelTransformerFactory::getInstance()
                 ->haveRunningTransformers(),
                 "the race was not set up: no analysis was running when "
                 "the session was about to be closed");
        QVERIFY(m_window->analysingRange());
        m_window->doCloseSession();
        m_window->holdRangedMerges(false);

        QVERIFY(!m_window->analyser2());
        QCOMPARE(m_window->paneStack()->getPaneCount(), 0);

        openReference(writeWav(tone(highHz, 1.0)));
        if (QTest::currentTestFailed()) return;
        QVERIFY(std::fabs(TestSignals::centsBetween
                          (medianHz(pitchEvents(m_window->analyser())),
                           highHz)) < 10.0);
    }
};

#endif
