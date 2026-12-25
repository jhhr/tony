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

#ifndef TONY_SHARED_FFTW_H
#define TONY_SHARED_FFTW_H

/**
 * Make it safe for bqfft (the live pitch tracker, the latency check, the
 * spectrogram) and Rubber Band (transposed playback, the speed dial) to
 * use FFTW in one process, which without this crashes sooner or later.
 *
 * Rubber Band is a library of its own, with a copy of bqfft's code in
 * it: each of the two has a lock around its calls of FFTW, and a count
 * of its FFTs, and knows nothing of the other's. Two things go wrong,
 * and mending one of them is not enough:
 *
 * - FFTW may make or destroy only one plan at a time, and the two locks
 *   do not keep the libraries from doing it both at once. FFTW is told
 *   to take a lock itself, where it can (HAVE_FFTW_PLANNER_LOCK, see
 *   meson.build).
 *
 * - Each of them has FFTW clean up when its own count is at 0, which
 *   takes away what the plans of the other still need. So each is given
 *   an FFT that is never destroyed, and its count never comes to 0.
 *
 * To be called before anything in the process uses either library, as
 * MainWindow's constructor does. It does its work the first time only,
 * in some 10 ms, and may be called again at any time, from any thread.
 */
void shareFftw();

#endif
