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

#include "DialogParts.h"

#include "PopupArea.h"

#include <QFontMetrics>
#include <QGuiApplication>
#include <QLabel>
#include <QMargins>
#include <QPushButton>
#include <QScreen>
#include <QWindow>

#ifdef Q_OS_ANDROID
#include <QScroller>
#endif

ScrollingText::ScrollingText(QLabel *text)
{
    setWidget(text);
    setWidgetResizable(true);
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
#ifdef Q_OS_ANDROID
    // A finger dragged over the text scrolls it, as on a phone; Qt's
    // own gesture on the viewport wants two
    QScroller::grabGesture(viewport(), QScroller::LeftMouseButtonGesture);
#endif
}

int
ScrollingText::heightForWidth(int width) const
{
    const int frame = 2 * frameWidth();
    return widget()->heightForWidth(width - frame) + frame;
}

QSize
ScrollingText::minimumSizeHint() const
{
    const QFontMetrics metrics(widget()->font());
    return QSize(metrics.averageCharWidth() * 20,
                 metrics.lineSpacing() * 3 + 2 * frameWidth());
}

QRect
DialogParts::roomIn(const QWidget *window)
{
    QScreen *screen = window->screen();
    if (!screen) screen = QGuiApplication::primaryScreen();
    if (!screen) return QRect();

    // As TouchMenuStyle keeps menus inside it: on a phone the available
    // geometry is the whole screen, bars and all, and the window's safe
    // area margins are the bars
    QRect area;
    QMargins safeArea;
    if (window->isVisible()) {
        area = QRect(window->mapToGlobal(QPoint(0, 0)), window->size());
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
        if (QWindow *handle = window->windowHandle()) {
            safeArea = handle->safeAreaMargins();
        }
#endif
    }
    return PopupArea::usable(screen->availableGeometry(), area, safeArea, 0);
}

void
DialogParts::makeTouchable(QPushButton *button)
{
#ifdef Q_OS_ANDROID
    if (QScreen *screen = QGuiApplication::primaryScreen()) {
        button->setMinimumHeight
            (PopupArea::fingerWidth(screen->physicalDotsPerInchY()) * 3 / 4);
    }
#else
    (void)button;
#endif
}
