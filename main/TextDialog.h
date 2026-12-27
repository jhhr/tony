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

#ifndef TONY_TEXT_DIALOG_H
#define TONY_TEXT_DIALOG_H

#include <QDialog>
#include <QPixmap>

class QLabel;
class QPushButton;
class ScrollingText;

/**
 * Something to read and close, over a window: Help > About and What's
 * New, and the welcome (WelcomeDialog). It fits a phone as well as a
 * desktop: as large as its text needs up to some thirty lines, never
 * larger than the window has room for, and with OK always on the screen,
 * the text scrolling above it.
 *
 * It is made to be opened with open(), which does not wait for the user,
 * and deletes itself when closed.
 */
class TextDialog : public QDialog
{
    Q_OBJECT

public:
    /// The icon, if there is one, stands beside the text
    TextDialog(QWidget *window, QString title, QString html,
               QPixmap icon = QPixmap());

protected:
    bool eventFilter(QObject *object, QEvent *event) override;
    void showEvent(QShowEvent *event) override;

private slots:
    /// Sized and placed anew. A phone tells of its size and its bars
    /// after the start, and is turned
    void fitToWindow();

private:
    QWidget *m_window;
    ScrollingText *m_textArea;
    QLabel *m_icon;
    QPushButton *m_okButton;
};

#endif
