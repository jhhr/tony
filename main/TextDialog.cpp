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

#include "TextDialog.h"

#include "DialogParts.h"
#include "PopupArea.h"

#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>
#include <QWindow>

#include <algorithm>
#include <iostream>

namespace {

// The dialog's width in average characters, and the most lines of its
// text that are on show at once, which a long one has to be scrolled for
const int preferredWidth = 64;
const int mostLines = 30;

}

TextDialog::TextDialog(QWidget *window, QString title, QString html,
                       QPixmap icon) :
    QDialog(window),
    m_window(window),
    m_icon(nullptr)
{
    setWindowTitle(title);
    setAttribute(Qt::WA_DeleteOnClose);

    QVBoxLayout *layout = new QVBoxLayout;
    setLayout(layout);

    QHBoxLayout *content = new QHBoxLayout;
    layout->addLayout(content, 1);

    if (!icon.isNull()) {
        m_icon = new QLabel;
        m_icon->setPixmap(icon);
        content->addWidget(m_icon, 0, Qt::AlignTop);
    }

    QLabel *text = new QLabel(html);
    text->setObjectName("text");
    text->setWordWrap(true);
    text->setTextFormat(Qt::RichText);
    text->setAlignment(Qt::AlignLeft | Qt::AlignTop);
#ifndef Q_OS_ANDROID
    // Not on a phone, where a finger dragged over it scrolls it
    text->setTextInteractionFlags(Qt::TextSelectableByMouse);
#endif
    m_textArea = new ScrollingText(text);
    content->addWidget(m_textArea, 1);

    // Not in what scrolls: it is there to be seen from the start
    m_okButton = new QPushButton(tr("OK"));
    m_okButton->setDefault(true);
    DialogParts::makeTouchable(m_okButton);
    QHBoxLayout *buttons = new QHBoxLayout;
    buttons->addStretch(1);
    buttons->addWidget(m_okButton);
    layout->addLayout(buttons);
    m_okButton->setFocus();

    connect(m_okButton, &QPushButton::clicked, this, &QDialog::accept);

    m_window->installEventFilter(this);
}

bool
TextDialog::eventFilter(QObject *object, QEvent *event)
{
    if (object == m_window && isVisible() &&
        (event->type() == QEvent::Resize || event->type() == QEvent::Move)) {
        fitToWindow();
    }
    return QDialog::eventFilter(object, event);
}

void
TextDialog::showEvent(QShowEvent *event)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    if (QWindow *handle = m_window->windowHandle()) {
        connect(handle, &QWindow::safeAreaMarginsChanged,
                this, &TextDialog::fitToWindow, Qt::UniqueConnection);
    }
#endif
    fitToWindow();
    QDialog::showEvent(event);
}

void
TextDialog::fitToWindow()
{
    ensurePolished();

    const QRect room = DialogParts::roomIn(m_window);
    if (!room.isValid()) return;

    const QMargins margins = layout()->contentsMargins();
    const int spacing = std::max(0, layout()->spacing());
    const int wanted = fontMetrics().averageCharWidth() * preferredWidth;
    const int width = std::min(wanted, room.width());

    int textWidth = width - margins.left() - margins.right();
    if (m_icon) textWidth -= m_icon->sizeHint().width() + spacing;
    const int all = m_textArea->heightForWidth(textWidth);
    const int shown = std::min(all, fontMetrics().lineSpacing() * mostLines);

    const int height = margins.top() + shown + spacing +
        m_okButton->sizeHint().expandedTo(m_okButton->minimumSize()).height() +
        margins.bottom();

    // (which makes it as short as the room is, where it has to be)
    const QRect placed =
        PopupArea::place(QSize(width, height), room, QPoint(), true);
    if (placed == geometry()) return;
    setGeometry(placed);

    // For a report from a phone
    std::cerr << "TextDialog: \"" << windowTitle().toStdString() << "\" "
              << placed.width() << "x" << placed.height() << " at "
              << placed.x() << "," << placed.y() << " within "
              << room.x() << "," << room.y() << " "
              << room.width() << "x" << room.height() << ", its text is "
              << all << " high" << std::endl;
}
