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

#ifndef TONY_DIALOG_PARTS_H
#define TONY_DIALOG_PARTS_H

#include <QRect>
#include <QScrollArea>

class QLabel;
class QPushButton;
class QWidget;

// What a dialog is made of that has to be read and closed in a phone's
// window, 400 px high, as well as on a desktop: its text scrolls, so that
// its buttons never go off the screen, and it is kept clear of the phone's
// bars. For CalibrateAudioDialog and WelcomeDialog

/**
 * A text that scrolls where it is longer than the dialog can be tall. It
 * asks for the text's height at the width it is given, so that the dialog
 * is no taller than its text needs, and for a few lines at the least, so
 * that the dialog can be as short as a phone's window.
 */
class ScrollingText : public QScrollArea
{
public:
    /// Takes the label, whose text is to be wrapped
    ScrollingText(QLabel *text);

    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override;
    QSize minimumSizeHint() const override;
};

namespace DialogParts
{
    /**
     * Where a dialog over window may go, in the screen's coordinates:
     * inside the window, if it is on show, and clear of a phone's bars.
     * Not valid if there is no screen.
     */
    QRect roomIn(const QWidget *window);

    /// On a phone, tall enough for a finger, whatever the font
    void makeTouchable(QPushButton *button);
}

#endif
