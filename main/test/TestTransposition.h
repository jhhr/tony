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

#ifndef TEST_TRANSPOSITION_H
#define TEST_TRANSPOSITION_H

// The svapp fork's TransposingReader, which shifts a model's audio in
// pitch as it is mixed for playback: how true the pitch is, that nothing
// moves in time, and that what was read once is the same when read again.
// And SharedFftw, without which it brings down whatever else uses FFTW.
// What the application does with it is TestRecordWorkflow's.

#include "TestSignals.h"

#include "SharedFftw.h"

#include "audio/TransposingReader.h"

#include <bqfft/FFT.h>
#include <fftw3.h>

#include <QElapsedTimer>
#include <QObject>
#include <QtTest>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <thread>
#include <vector>

class TestTransposition : public QObject
{
    Q_OBJECT

    static constexpr double rate = 44100.0;

    typedef std::vector<float> Audio;

    // A reader of these channels, counting the frames it asks for
    static sv::TransposingReader *readerOf(const std::vector<Audio> &channels,
                                           double semitones,
                                           sv::sv_frame_t *asked = nullptr) {
        return new sv::TransposingReader
            (rate, int(channels.size()), std::pow(2.0, semitones / 12.0),
             [channels, asked](sv::sv_frame_t start, sv::sv_frame_t count) {
                 if (start < 0) qFatal("read from before the source begins");
                 if (asked) *asked += count;
                 std::vector<sv::floatvec_t> out;
                 for (const Audio &c : channels) {
                     auto from = std::min(size_t(start), c.size());
                     auto to = std::min(size_t(start + count), c.size());
                     out.push_back(sv::floatvec_t(c.begin() + from,
                                                  c.begin() + to));
                 }
                 return out;
             });
    }

    // A steady tone's frequency, from where it rises through zero
    static double hzOf(const sv::floatvec_t &x, size_t from, size_t to) {
        double first = -1.0, last = -1.0;
        int periods = 0;
        for (size_t i = from; i + 1 < to; ++i) {
            if (x[i] >= 0.f || x[i + 1] < 0.f) continue;
            double t = double(i) + x[i] / (x[i] - x[i + 1]);
            if (first < 0.0) first = t; else ++periods;
            last = t;
        }
        return periods > 0 ? periods * rate / (last - first) : 0.0;
    }

    static double rms(const sv::floatvec_t &x, size_t from, size_t to) {
        double sum = 0.0;
        for (size_t i = from; i < to; ++i) sum += double(x[i]) * x[i];
        return std::sqrt(sum / double(to - from));
    }

    // Notes of 0.3 s, each struck and dying away, one every 0.73 s from
    // 1 s in
    static Audio notes(double hz, double seconds,
                       std::vector<int> &onsets) {
        Audio x(size_t(seconds * rate), 0.f);
        for (int t = int(rate); t + int(0.5 * rate) < int(x.size());
             t += int(0.73 * rate)) {
            onsets.push_back(t);
            for (int i = 0; i < int(0.3 * rate); ++i) {
                double envelope = std::min(1.0, i / 88.0) *
                    std::exp(-i / (0.08 * rate));
                double v = 0.0;
                for (int h = 1; h < 9; ++h) {
                    v += std::sin(2 * TestSignals::kPi * h * hz * i / rate) / h;
                }
                x[size_t(t + i)] = float(0.3 * envelope * v);
            }
        }
        return x;
    }

    // The level around each frame of 350 ms from "from" on
    template <typename V>
    static std::vector<double> levels(const V &x, int from) {
        const int n = int(0.35 * rate), half = 44;
        std::vector<double> sums(1, 0.0);
        for (int i = from - half; i < from + n + half; ++i) {
            double v = (i >= 0 && i < int(x.size())) ? x[size_t(i)] : 0.0;
            sums.push_back(sums.back() + v * v);
        }
        std::vector<double> out;
        for (int i = 0; i < n; i += 8) {
            out.push_back(std::sqrt((sums[size_t(i + 2 * half)] -
                                     sums[size_t(i)]) / (2 * half)));
        }
        return out;
    }

    // How much later than in a the note at "onset" is in b, in ms: where
    // the rise and fall of its level match best
    static double lateness(const Audio &a, const sv::floatvec_t &b,
                           int onset) {
        const int reach = int(0.03 * rate);
        auto want = levels(a, onset - reach);
        double best = -1.0;
        int at = 0;
        for (int shift = -reach; shift <= reach; shift += 4) {
            auto have = levels(b, onset - reach + shift);
            double ab = 0.0, aa = 0.0, bb = 0.0;
            for (size_t i = 0; i < want.size(); ++i) {
                ab += want[i] * have[i];
                aa += want[i] * want[i];
                bb += have[i] * have[i];
            }
            double alike = ab / std::sqrt(aa * bb + 1e-12);
            if (alike > best) { best = alike; at = shift; }
        }
        return 1000.0 * at / rate;
    }

    // Whether FFTW has a plan of this size, which nothing else here asks
    // for, from before. It has none if it was cleaned up since
    static bool fftwKnows(int size, unsigned flags = FFTW_WISDOM_ONLY) {
        std::vector<double> in(size), out(size + 2);
        fftw_plan plan = fftw_plan_dft_r2c_1d
            (size, in.data(), reinterpret_cast<fftw_complex *>(out.data()),
             FFTW_ESTIMATE | flags);
        if (!plan) return false;
        fftw_destroy_plan(plan);
        return true;
    }

private slots:
    void initTestCase() {
        shareFftw();
    }

    // Each of the two libraries has FFTW clean up when it has no FFT left,
    // at the end of one that was never used too, and so takes the plans of
    // the other library away. Both have to be kept from it
    void fftw_is_never_cleaned_up() {
        const int size = 48;
        QVERIFY(!fftwKnows(size));
        QVERIFY(fftwKnows(size, 0)); // makes the plan
        QVERIFY(fftwKnows(size));

        delete new breakfastquay::FFT(1024);
        QVERIFY2(fftwKnows(size), "bqfft has cleaned up");

        delete readerOf({ Audio(1024, 0.f) }, 1);
        QVERIFY2(fftwKnows(size), "Rubber Band has cleaned up");

        // And again at the end of ones that were used
        {
            std::vector<double> x(1024), y(1024);
            breakfastquay::FFT fft(1024);
            fft.forwardMagnitude(x.data(), y.data());
            std::unique_ptr<sv::TransposingReader> reader
                (readerOf({ Audio(1024, 0.f) }, 1));
            reader->read(0, 1024);
        }
        QVERIFY(fftwKnows(size));
    }

    // What the application does all the time: readers come and go while
    // the live pitch tracker has FFTs, on a thread of its own, and what
    // was there before works on. It is a race, which without shareFftw()
    // ends in a crash of the process
    void shares_fftw_with_bqfft_data() {
        // Not both at once: one that stays keeps its own library's count
        // of FFTs up, which is what shareFftw() is there for
        QTest::addColumn<bool>("readerStays");
        QTest::newRow("a reader stays") << true;
        QTest::newRow("an FFT stays") << false;
    }

    void shares_fftw_with_bqfft() {
        QFETCH(bool, readerStays);
        const double hz = 311.1;
        const int size = 2048;
        Audio in = TestSignals::sine(hz, rate, int(3 * rate), 0.3);

        std::unique_ptr<sv::TransposingReader> reader;
        std::unique_ptr<breakfastquay::FFT> fft;
        std::vector<double> frame(in.begin(), in.begin() + size);
        std::vector<double> before(size / 2 + 1), after(size / 2 + 1);
        if (readerStays) {
            reader.reset(readerOf({ in }, 1));
            reader->read(0, int(rate));
        } else {
            fft.reset(new breakfastquay::FFT(size));
            fft->forwardMagnitude(frame.data(), before.data());
        }

        std::atomic<bool> done(false);
        std::thread other([&done]() {
            std::vector<double> x(4096), re(4096), im(4096);
            for (int i = 0; !done; ++i) {
                breakfastquay::FFT another(256 << (i % 5));
                another.forward(x.data(), re.data(), im.data());
                another.inverse(re.data(), im.data(), x.data());
            }
        });
        Audio note(in.begin(), in.begin() + 8192);
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < 1500) {
            std::unique_ptr<sv::TransposingReader> another
                (readerOf({ note }, 2));
            another->read(0, 1024);
        }
        done = true;
        other.join();

        if (readerStays) {
            auto out = reader->read(int(rate), int(rate));
            double got = hzOf(out[0], 0, out[0].size());
            double off = TestSignals::centsBetween
                (got, hz * std::pow(2.0, 1 / 12.0));
            QVERIFY2(std::fabs(off) < 1.0,
                     qPrintable(QString("%1 Hz, %2 cents off")
                                .arg(got).arg(off)));
        } else {
            fft->forwardMagnitude(frame.data(), after.data());
            QCOMPARE(after, before);
        }
    }

    // To the cent: it is there to be sung to. The preference for a faster
    // time-stretcher would give up to 20 cents off
    void pitch_is_true_data() {
        QTest::addColumn<int>("semitones");
        for (int s : { -24, -12, -5, -1, 1, 3, 12, 24 }) {
            QTest::newRow(qPrintable(QString::number(s))) << s;
        }
    }

    void pitch_is_true() {
        QFETCH(int, semitones);
        for (double hz : { 155.6, 311.1, 880.0 }) {
            Audio in = TestSignals::sine(hz, rate, int(2 * rate), 0.3);
            std::unique_ptr<sv::TransposingReader> reader
                (readerOf({ in }, semitones));
            auto out = reader->read(0, int(1.8 * rate));
            QCOMPARE(int(out.size()), 1);
            double got = hzOf(out[0], size_t(0.5 * rate), size_t(1.5 * rate));
            double want = hz * std::pow(2.0, semitones / 12.0);
            double off = TestSignals::centsBetween(got, want);
            QVERIFY2(std::fabs(off) < 1.0,
                     qPrintable(QString("%1 Hz by %2 semitones gave %3 Hz, "
                                        "%4 cents off")
                                .arg(hz).arg(semitones).arg(got).arg(off)));
            double level = rms(out[0], size_t(0.5 * rate), size_t(1.5 * rate));
            QVERIFY2(level > 0.17 && level < 0.25, // 0.3 / sqrt(2) is 0.21
                     qPrintable(QString("level %1").arg(level)));
        }
    }

    // A take is placed against the music as it is heard, so the music has
    // to stay where it was. The limits are what was measured of Rubber
    // Band 3.1, 3.3 and 4.0, which are alike, rounded up: it is less exact
    // the further it shifts, down more than up. Upwards they hold only
    // with the pitch option that the reader asks for
    void nothing_moves_in_time_data() {
        QTest::addColumn<int>("semitones");
        QTest::addColumn<double>("allowed");
        QTest::newRow("-24") << -24 << 12.0;
        QTest::newRow("-12") << -12 << 9.0;
        QTest::newRow("-3") << -3 << 4.0;
        QTest::newRow("-1") << -1 << 3.0;
        QTest::newRow("1") << 1 << 3.0;
        QTest::newRow("3") << 3 << 4.0;
        QTest::newRow("12") << 12 << 5.0;
        QTest::newRow("24") << 24 << 8.0;
    }

    void nothing_moves_in_time() {
        QFETCH(int, semitones);
        QFETCH(double, allowed);
        for (double hz : { 110.0, 440.0 }) {
            std::vector<int> onsets;
            Audio in = notes(hz, 5.0, onsets);
            QVERIFY(onsets.size() >= 4);
            std::unique_ptr<sv::TransposingReader> reader
                (readerOf({ in }, semitones));
            auto out = reader->read(0, sv::sv_frame_t(in.size()));
            double sum = 0.0;
            for (int onset : onsets) sum += lateness(in, out[0], onset);
            double mean = sum / double(onsets.size());
            QVERIFY2(std::fabs(mean) < allowed,
                     qPrintable(QString("notes of %1 Hz are %2 ms late when "
                                        "transposed by %3")
                                .arg(hz).arg(mean).arg(semitones)));
        }
    }

    // Read on from anywhere, in whatever pieces, it is the same audio: the
    // play source reads what it has buffered again when a level is moved,
    // and a different waveform there would be heard as a click. And it
    // costs nothing: no more of the source is asked for
    void what_was_read_is_kept() {
        Audio in = TestSignals::sine(311.1, rate, int(5 * rate), 0.3);
        sv::sv_frame_t asked = 0;
        std::unique_ptr<sv::TransposingReader> reader
            (readerOf({ in }, 2, &asked));

        sv::floatvec_t once;
        for (int i = 0; i < 16; ++i) {
            auto out = reader->read(i * 8192, 8192);
            once.insert(once.end(), out[0].begin(), out[0].end());
        }
        sv::sv_frame_t before = asked;

        for (auto range : { std::pair<int, int>(0, 131072),
                            std::pair<int, int>(5000, 1000),
                            std::pair<int, int>(70001, 30000) }) {
            auto again = reader->read(range.first, range.second);
            QVERIFY(std::equal(again[0].begin(), again[0].end(),
                               once.begin() + range.first));
        }
        QCOMPARE(asked, before);

        // On from the end of what is kept, too, without a seam
        auto on = reader->read(16 * 8192, 8192);
        float step = 0.f;
        for (size_t i = 0; i < 100; ++i) {
            float last = (i == 0 ? once.back() : on[0][i - 1]);
            step = std::max(step, std::fabs(on[0][i] - last));
        }
        // The most a tone of 350 Hz at 0.3 moves in a frame is 0.015
        QVERIFY2(step < 0.02f, qPrintable(QString("a step of %1").arg(step)));

        // Until it is told to forget
        reader->clear();
        reader->read(5000, 1000);
        QVERIFY(asked > before);
    }

    // Longer than is kept: the end of it can still be read again
    void a_long_read() {
        Audio in = TestSignals::sine(311.1, rate, int(10 * rate), 0.3);
        std::unique_ptr<sv::TransposingReader> reader(readerOf({ in }, -2));
        const int n = int(9 * rate);
        auto all = reader->read(0, n);
        QCOMPARE(int(all[0].size()), n);
        auto again = reader->read(n - 131071, 131071);
        QVERIFY(std::equal(again[0].begin(), again[0].end(),
                           all[0].end() - 131071));
        double hz = hzOf(all[0], size_t(8 * rate), size_t(9 * rate));
        QVERIFY(std::fabs(TestSignals::centsBetween
                          (hz, 311.1 * std::pow(2.0, -2 / 12.0))) < 1.0);
    }

    // Picked up in the middle of a song it is at its level at once, and at
    // its pitch: what the source has before that point is used
    void starts_in_mid_song() {
        Audio in = TestSignals::sine(311.1, rate, int(4 * rate), 0.3);
        std::unique_ptr<sv::TransposingReader> reader(readerOf({ in }, 1));
        reader->read(0, 10000);
        auto out = reader->read(int(2 * rate), int(0.5 * rate));
        double level = rms(out[0], 0, size_t(0.02 * rate));
        QVERIFY2(level > 0.15,
                 qPrintable(QString("the first 20 ms are at %1").arg(level)));
    }

    // Two channels stay two, and what is past the end of the source is
    // silence rather than less than was asked for
    void channels_and_the_end() {
        std::unique_ptr<sv::TransposingReader> reader
            (readerOf({ TestSignals::sine(311.1, rate, int(rate), 0.3),
                        TestSignals::sine(155.6, rate, int(rate), 0.3) }, 12));
        auto out = reader->read(0, int(2 * rate));
        QCOMPARE(int(out.size()), 2);
        double left = hzOf(out[0], size_t(0.3 * rate), size_t(0.8 * rate));
        double right = hzOf(out[1], size_t(0.3 * rate), size_t(0.8 * rate));
        QVERIFY(std::fabs(TestSignals::centsBetween(left, 622.2)) < 2.0);
        QVERIFY(std::fabs(TestSignals::centsBetween(right, 311.2)) < 2.0);
        for (const auto &channel : out) {
            QCOMPARE(int(channel.size()), int(2 * rate));
            QVERIFY(rms(channel, size_t(1.2 * rate), size_t(2 * rate)) < 1e-4);
        }
    }
};

#endif
