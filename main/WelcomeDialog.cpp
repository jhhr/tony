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

#include "WelcomeDialog.h"

#include <QSettings>

namespace {

const char *const settingsGroup = "Welcome";
const char *const seenKey = "seen";

}

WelcomeDialog::WelcomeDialog(QWidget *window) :
    // (with its title in the text, as a phone shows none)
    TextDialog(window, tr("Welcome"),
               tr("<h2>Welcome to Tony for singing practice</h2>") +
               purpose() + origin() +
               tr("<p>It is open source software under the GNU General "
                  "Public License.</p>"))
{
    // However it is closed: a phone's Back is as good as OK
    connect(this, &QDialog::finished, this, []() {
        QSettings settings;
        settings.beginGroup(settingsGroup);
        settings.setValue(seenKey, true);
        settings.endGroup();
    });
}

WelcomeDialog *
WelcomeDialog::openIfNew(QWidget *window)
{
    QSettings settings;
    settings.beginGroup(settingsGroup);
    const bool seen = settings.value(seenKey, false).toBool();
    settings.endGroup();
    if (seen) return nullptr;

    WelcomeDialog *dialog = new WelcomeDialog(window);
    dialog->open();
    return dialog;
}

QString
WelcomeDialog::purpose()
{
    return tr("<p>Sing along with a song and see your pitch next to the "
              "singer's. Record yourself phrase by phrase, in a key that "
              "suits you, with the lyrics to follow as in karaoke.</p>");
}

QString
WelcomeDialog::origin()
{
    return tr("<p>This is a fork of Tony, the melody annotation program "
              "developed in the Centre for Digital Music at Queen Mary, "
              "University of London. It is developed separately, and is not "
              "a release of theirs.</p>");
}
