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

#include <QDialog>

class QLabel;
class QPushButton;
class ScrollingText;

/**
 * What this Tony is, said once: the first time it is started, until it
 * has been closed.
 *
 * In place of Tony's own, which described the program this one is a fork
 * of and asked for leave to look for new versions of that on its makers'
 * server.
 */
class WelcomeDialog : public QDialog
{
    Q_OBJECT

public:
    WelcomeDialog(QWidget *window);

    /**
     * Open it over window, unless it has been seen and closed before.
     * It does not wait for the user, and deletes itself when closed.
     * Returns it, or null if it is not wanted.
     */
    static WelcomeDialog *openIfNew(QWidget *window);

protected:
    bool eventFilter(QObject *object, QEvent *event) override;
    void showEvent(QShowEvent *event) override;

private slots:
    /// As large as its text needs, or as its window has room for, and
    /// there. A phone tells of its size and its bars after the start
    void fitToWindow();

private:
    static QString html();

    QWidget *m_window;
    QLabel *m_text;
    ScrollingText *m_textArea;
    QPushButton *m_okButton;
};

#endif
