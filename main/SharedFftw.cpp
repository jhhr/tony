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

#include "SharedFftw.h"

#include <bqfft/FFT.h>

#include <rubberband/RubberBandStretcher.h>

#ifdef HAVE_FFTW_PLANNER_LOCK
#include <fftw3.h>
#endif

#include <vector>

using RubberBand::RubberBandStretcher;

// What these two make is never destroyed, on purpose: destroying it is
// what would let the library's count of FFTs come to 0. Not at exit
// either, when other threads and static objects may still have plans.
//
// Both libraries count an FFT from when it makes its plans, not from
// when it is created, so each of the two has to be brought to that.

static void
holdBqfft()
{
    // Not a power of two, so that it is one of FFTW's also where bqfft
    // has another library for the powers of two (vDSP, on macOS)
    auto fft = new breakfastquay::FFT(6);
    fft->initDouble();
}

static void
holdRubberBand()
{
    // As sv::TransposingReader makes them
    auto stretcher = new RubberBandStretcher
        (44100, 1,
         RubberBandStretcher::OptionProcessRealTime |
         RubberBandStretcher::OptionEngineFiner |
         RubberBandStretcher::OptionPitchHighConsistency);

    // It makes its plans when it first has enough audio for a frame, and
    // that same frame gives its first output: once there is output there
    // are plans. That takes four of these blocks. The limit is for a
    // Rubber Band that never gives any, so as not to wait for it forever
    const int blockSize = 1024, maxBlocks = 100;
    stretcher->setMaxProcessSize(blockSize);
    std::vector<float> block(blockSize, 0.1f);
    const float *input = block.data();
    for (int i = 0; i < maxBlocks && stretcher->available() <= 0; ++i) {
        stretcher->process(&input, blockSize, false);
    }
}

static bool
makeShared()
{
    // First, as it does not cover a plan that is being made already
#ifdef HAVE_FFTW_PLANNER_LOCK
    fftw_make_planner_thread_safe();
#endif

    holdBqfft();
    holdRubberBand();
    return true;
}

void
shareFftw()
{
    // Done once, and any other thread that comes meanwhile waits for it
    static const bool shared = makeShared();
    (void)shared;
}
