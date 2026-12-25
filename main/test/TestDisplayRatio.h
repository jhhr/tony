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

#ifndef TEST_DISPLAY_RATIO_H
#define TEST_DISPLAY_RATIO_H

// Tier 3: pitch and notes shown as so many times the pitch they have, as
// the reference is when the music is played transposed (the svgui fork's
// Layer::setDisplayRatio()): where they are drawn, what the pointer finds
// and does there, and what they say of themselves. The models hold what
// they held throughout. No MainWindow; that it is set for the layers it is
// meant for is TestRecordWorkflow's, and how they and the spectrogram look
// together TestUiChecks'.

#include "TestSignals.h"

#include "view/Pane.h"
#include "view/ViewManager.h"
#include "view/ViewProxy.h"
#include "layer/TimeValueLayer.h"
#include "layer/FlexiNoteLayer.h"
#include "layer/CoordinateScale.h"
#include "data/model/SparseTimeValueModel.h"
#include "data/model/NoteModel.h"

#include <QObject>
#include <QtTest>
#include <QImage>
#include <QMouseEvent>
#include <QPainter>
#include <QSignalSpy>

#include <cmath>
#include <memory>

class TestDisplayRatio : public QObject
{
    Q_OBJECT

    static constexpr double kRate = 44100.0;
    static constexpr int kHop = 256;
    static constexpr int kWidth = 400;
    static constexpr int kHeight = 400;

    // A column through the first note's pitch, well inside the note
    static constexpr int kX = 100;

    sv::ViewManager *m_viewManager = nullptr;
    sv::Pane *m_pane = nullptr;
    sv::TimeValueLayer *m_pitch = nullptr;
    sv::FlexiNoteLayer *m_notes = nullptr;
    sv::ModelId m_pitchModel;
    sv::ModelId m_noteModel;

    static sv::sv_frame_t frames(double seconds) {
        return sv::sv_frame_t(seconds * kRate);
    }

    static double semitones(int n) { return std::pow(2.0, n / 12.0); }

    // Where the pane's scale has a frequency, which no layer's ratio moves
    double rowOf(double hz) {
        return m_pane->getEffectiveVerticalExtents("Hz")
            .getCoordForValue(m_pane, hz);
    }

    QImage render(sv::Layer *layer) {
        QImage image(kWidth, kHeight, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::white);
        QPainter painter(&image);
        sv::ViewProxy::Parameters params;
        params.view = m_pane;
        params.centreFrame = m_pane->getCentreFrame();
        params.zoomLevel = m_pane->getRawZoomLevel();
        params.scaleFactor = 1;
        params.alignmentModelId = {};
        sv::ViewProxy proxy(params);
        layer->paint(&proxy, painter, image.rect());
        painter.end();
        return image;
    }

    // The middle of what is drawn in a column, or -1
    static double drawnRow(const QImage &image, int x) {
        int first = -1, last = -1;
        for (int y = 0; y < image.height(); ++y) {
            if (image.pixel(x, y) != qRgb(255, 255, 255)) {
                if (first < 0) first = y;
                last = y;
            }
        }
        return first < 0 ? -1.0 : (first + last) / 2.0;
    }

    static QMouseEvent mouse(QEvent::Type type, int x, int y) {
        return QMouseEvent(type, QPointF(x, y), QPointF(x, y), Qt::LeftButton,
                           Qt::LeftButton, Qt::NoModifier);
    }

    double noteValue() {
        auto model = sv::ModelById::getAs<sv::NoteModel>(m_noteModel);
        return model->getAllEvents().at(0).getValue();
    }

private slots:
    void init() {
        m_viewManager = new sv::ViewManager();
        m_pane = new sv::Pane();
        m_pane->setViewManager(m_viewManager);
        m_pane->resize(kWidth, kHeight);
        m_pane->setZoomLevel(sv::ZoomLevel(sv::ZoomLevel::FramesPerPixel,
                                           kHop));
        m_pane->setStartFrame(0);

        // A second at 220 Hz and one at 330 Hz, on a scale of its own
        // from 100 Hz to 800, which the notes take
        auto pitch = std::make_shared<sv::SparseTimeValueModel>
            (kRate, kHop, 100.f, 800.f, false);
        pitch->setScaleUnits("Hz");
        for (sv::sv_frame_t f = 0; f < frames(2.0); f += kHop) {
            pitch->add(sv::Event(f, f < frames(1.0) ? 220.f : 330.f, ""));
        }
        auto notes = std::make_shared<sv::NoteModel>
            (kRate, kHop, 100.f, 800.f, false, sv::NoteModel::FLEXI_NOTE);
        notes->setScaleUnits("Hz");
        notes->add(sv::Event(0, 220.f, frames(1.0), 1.f, ""));
        notes->add(sv::Event(frames(1.0), 330.f, frames(1.0), 1.f, ""));
        m_pitchModel = sv::ModelById::add(pitch);
        m_noteModel = sv::ModelById::add(notes);

        m_pitch = new sv::TimeValueLayer();
        m_pitch->setModel(m_pitchModel);
        m_pitch->setPlotStyle(sv::TimeValueLayer::PlotPoints);
        m_pitch->setVerticalScale(sv::TimeValueLayer::LogScale);
        m_notes = new sv::FlexiNoteLayer();
        m_notes->setModel(m_noteModel);
        m_pane->addLayer(m_pitch);
        m_pane->addLayer(m_notes);
    }

    void cleanup() {
        delete m_pane;
        m_pane = nullptr;
        delete m_pitch;
        delete m_notes;
        m_pitch = nullptr;
        m_notes = nullptr;
        sv::ModelById::release(m_pitchModel);
        sv::ModelById::release(m_noteModel);
        delete m_viewManager;
        m_viewManager = nullptr;
    }

    // Drawn where the scale has the pitch that is heard, with the scale
    // itself where it was
    void pitch_and_notes_are_drawn_where_they_are_heard() {
        const double at330 = rowOf(330.0);
        for (int n : { 0, 1, -7, 12 }) {
            QSignalSpy changed(m_pitch, &sv::Layer::layerParametersChanged);
            m_pitch->setDisplayRatio(semitones(n));
            m_notes->setDisplayRatio(semitones(n));
            QCOMPARE(int(changed.count()), n == 0 ? 0 : 1);
            QCOMPARE(rowOf(330.0), at330);
            const double want = rowOf(220.0 * semitones(n));
            for (sv::Layer *layer : { static_cast<sv::Layer *>(m_pitch),
                                      static_cast<sv::Layer *>(m_notes) }) {
                const double row = drawnRow(render(layer), kX);
                QVERIFY2(std::fabs(row - want) <= 1.5,
                         qPrintable(QString("%1 at %2 semitones: drawn at row "
                                            "%3, and heard at %4")
                                    .arg(layer->metaObject()->className())
                                    .arg(n).arg(row).arg(want)));
            }
        }
    }

    // The pointer finds a note where it is drawn, and what is dragged
    // there is taken back into the key of the model. A drag up by two
    // semitones is two semitones, wherever the note is shown
    void a_note_is_dragged_where_it_is_drawn() {
        m_pitch->setDisplayRatio(semitones(5));
        m_notes->setDisplayRatio(semitones(5));
        // By its upper edge, as the middle of a note splits it
        const int edge = 6;
        const int y = int(std::lround(rowOf(220.0 * semitones(5)))) - edge;
        const int to = int(std::lround(rowOf(220.0 * semitones(7)))) - edge;
        const int unshifted = int(std::lround(rowOf(220.0))) - edge;
        QVERIFY(unshifted - y > 20);

        // Nothing to take hold of where it would be drawn otherwise: the
        // pointer stays an arrow there
        for (int at : { unshifted, y }) {
            m_pane->setCursor(Qt::WaitCursor);
            QMouseEvent move = mouse(QEvent::MouseMove, kX, at);
            m_notes->mouseMoveEvent(m_pane, &move);
            QCOMPARE(m_pane->cursor().shape(),
                     at == y ? Qt::CrossCursor : Qt::ArrowCursor);
        }

        QMouseEvent press = mouse(QEvent::MouseButtonPress, kX, y);
        m_notes->editStart(m_pane, &press);
        QSignalSpy region(m_notes, &sv::FlexiNoteLayer::reAnalyseRegion);
        QMouseEvent drag = mouse(QEvent::MouseMove, kX, to);
        m_notes->editDrag(m_pane, &drag);
        const double want = 220.0 * semitones(2);
        QVERIFY2(std::fabs(TestSignals::centsBetween(noteValue(), want))
                 < 15.0, qPrintable(QString("%1 Hz").arg(noteValue())));

        // The region around the pitch that is asked of the audio is in the
        // audio's key too
        QCOMPARE(int(region.count()), 1);
        const double asked = std::sqrt(region[0][2].toDouble() *
                                       region[0][3].toDouble());
        QVERIFY2(std::fabs(TestSignals::centsBetween(asked, want)) < 15.0,
                 qPrintable(QString("%1 Hz").arg(asked)));

        // Let go, a note has the pitch of the track it covers, which has
        // not moved
        QMouseEvent release = mouse(QEvent::MouseButtonRelease, kX, to);
        m_notes->editEnd(m_pane, &release);
        QCOMPARE(noteValue(), 220.0);
    }

    // What they say under the pointer is what is heard: 220 Hz is an A3,
    // and a semitone up a B flat
    void descriptions_say_what_is_heard() {
        m_pitch->setDisplayRatio(semitones(1));
        m_notes->setDisplayRatio(semitones(1));
        const int y = int(std::lround(rowOf(220.0 * semitones(1))));
        for (sv::Layer *layer : { static_cast<sv::Layer *>(m_pitch),
                                  static_cast<sv::Layer *>(m_notes) }) {
            QPoint at(kX, y);
            const QString text = layer->getFeatureDescription(m_pane, at);
            QVERIFY2(text.contains("233.08") && !text.contains("220"),
                     qPrintable(text));
            QVERIFY2(std::abs(at.y() - y) <= 1,
                     qPrintable(QString("said of row %1").arg(at.y())));
        }
    }
};

#endif
