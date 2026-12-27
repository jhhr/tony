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

#ifndef TONY_WELCOME_DIALOG_H
#define TONY_WELCOME_DIALOG_H

#include "TextDialog.h"

/**
 * What this Tony is, said once: the first time it is started, until it
 * has been closed.
 *
 * In place of Tony's own, which described the program this one is a fork
 * of and asked for leave to look for new versions of that on its makers'
 * server.
 */
class WelcomeDialog : public TextDialog
{
    Q_OBJECT

public:
    WelcomeDialog(QWidget *window);

    /**
     * Open it over window, unless it has been seen and closed before.
     * Returns it, or null if it is not wanted.
     */
    static WelcomeDialog *openIfNew(QWidget *window);

    /// What this Tony is, and what it is a fork of, each in a paragraph:
    /// for Help > About as well
    static QString purpose();
    static QString origin();
};

#endif
