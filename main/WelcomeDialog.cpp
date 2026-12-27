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

#include "DialogParts.h"
#include "PopupArea.h"

#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>
#include <QWindow>

#include <algorithm>
#include <iostream>

namespace {

const char *const settingsGroup = "Welcome";
const char *const seenKey = "seen";

// The text's width, in average characters
const int preferredWidth = 64;

}

WelcomeDialog::WelcomeDialog(QWidget *window) :
    QDialog(window),
    m_window(window)
{
    setWindowTitle(tr("Welcome"));

    QVBoxLayout *layout = new QVBoxLayout;
    setLayout(layout);

    m_text = new QLabel(html());
    m_text->setWordWrap(true);
    m_text->setTextFormat(Qt::RichText);
    m_text->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    m_textArea = new ScrollingText(m_text);
    layout->addWidget(m_textArea, 1);

    // Not in what scrolls: it is there to be seen from the start
    m_okButton = new QPushButton(tr("OK"));
    m_okButton->setDefault(true);
    DialogParts::makeTouchable(m_okButton);
    QHBoxLayout *buttons = new QHBoxLayout;
    buttons->addStretch(1);
    buttons->addWidget(m_okButton);
    layout->addLayout(buttons);

    connect(m_okButton, &QPushButton::clicked, this, &QDialog::accept);

    // However it is closed: a phone's Back is as good as OK
    connect(this, &QDialog::finished, this, []() {
        QSettings settings;
        settings.beginGroup(settingsGroup);
        settings.setValue(seenKey, true);
        settings.endGroup();
    });

    m_window->installEventFilter(this);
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
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->open();
    return dialog;
}

QString
WelcomeDialog::html()
{
    // (a phone shows no window title)
    return tr("<h2>Welcome to Tony for singing practice</h2>"
              "<p>Sing along with a song and see your pitch next to the "
              "singer's. Record yourself phrase by phrase, in a key that "
              "suits you, with the lyrics to follow as in karaoke.</p>"
              "<p>This is a fork of Tony, the melody annotation program "
              "developed in the Centre for Digital Music at Queen Mary, "
              "University of London. It is developed separately, and is not "
              "a release of theirs.</p>"
              "<p>It is open source software under the GNU General Public "
              "License.</p>");
}

bool
WelcomeDialog::eventFilter(QObject *object, QEvent *event)
{
    if (object == m_window && isVisible() &&
        (event->type() == QEvent::Resize || event->type() == QEvent::Move)) {
        fitToWindow();
    }
    return QDialog::eventFilter(object, event);
}

void
WelcomeDialog::showEvent(QShowEvent *event)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    if (QWindow *handle = m_window->windowHandle()) {
        connect(handle, &QWindow::safeAreaMarginsChanged,
                this, &WelcomeDialog::fitToWindow, Qt::UniqueConnection);
    }
#endif
    fitToWindow();
    QDialog::showEvent(event);
}

void
WelcomeDialog::fitToWindow()
{
    ensurePolished();

    const QRect room = DialogParts::roomIn(m_window);
    if (!room.isValid()) return;

    const QMargins margins = layout()->contentsMargins();
    const int wanted = fontMetrics().averageCharWidth() * preferredWidth;
    const int width = std::min(wanted, room.width());
    const int height =
        margins.top() +
        m_textArea->heightForWidth(width - margins.left() - margins.right()) +
        std::max(0, layout()->spacing()) +
        m_okButton->sizeHint().expandedTo(m_okButton->minimumSize()).height() +
        margins.bottom();

    // (which makes it as short as the room is, where it has to be)
    const QRect placed =
        PopupArea::place(QSize(width, height), room, QPoint(), true);
    if (placed == geometry()) return;
    setGeometry(placed);

    // For a report from a phone
    std::cerr << "WelcomeDialog: " << placed.width() << "x"
              << placed.height() << " at " << placed.x() << "," << placed.y()
              << " within " << room.x() << "," << room.y() << " "
              << room.width() << "x" << room.height() << ", its text wants "
              << height << std::endl;
}
