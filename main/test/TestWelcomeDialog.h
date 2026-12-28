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

#ifndef TEST_WELCOME_DIALOG_H
#define TEST_WELCOME_DIALOG_H

// Tier 3: what Tony says the first time it is started (WelcomeDialog),
// and the dialog it is (TextDialog), over a window of a phone's size and a
// desktop's. No MainWindow: that main() opens the welcome is not tested,
// and Help > About and What's New are TestUiChecks'. A phone's bars and
// its Back key cannot be had here; Escape closes a dialog the way Back
// does.

#include "../WelcomeDialog.h"

#include <QObject>
#include <QtTest>
#include <QApplication>
#include <QCheckBox>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>

#include <memory>

class TestWelcomeDialog : public QObject
{
    Q_OBJECT

    QFont m_font;
    std::unique_ptr<QWidget> m_window;

    void openWindow(QSize size) {
        m_window.reset(new QWidget);
        m_window->resize(size);
        m_window->show();
        QVERIFY(QTest::qWaitForWindowExposed(m_window.get()));
    }

    static QRect onScreen(const QWidget *widget) {
        return QRect(widget->mapToGlobal(QPoint(0, 0)), widget->size());
    }

    static QString describe(QRect r) {
        return QString("%1x%2 at %3,%4").arg(r.width()).arg(r.height())
            .arg(r.x()).arg(r.y());
    }

    // The dialog is inside the window, and all of its button in the dialog
    static QString notWithin(const QWidget *window, QDialog *dialog) {
        const QRect outer = onScreen(window), all = onScreen(dialog);
        const QRect ok = onScreen(dialog->findChild<QPushButton *>());
        if (!outer.contains(all)) {
            return describe(all) + " is not in " + describe(outer);
        }
        if (!all.contains(ok)) {
            return "OK, " + describe(ok) + ", is not in " + describe(all);
        }
        return "";
    }

private slots:
    void initTestCase() {
        m_font = QApplication::font();
    }

    void init() {
        QSettings().clear();
    }

    void cleanup() {
        m_window.reset();
        QApplication::setFont(m_font);
        QSettings().clear();
    }

    // This Tony, not the one it is a fork of, which is given its due; and
    // nothing is asked
    void it_says_what_this_tony_is() {
        openWindow(QSize(1000, 700));
        WelcomeDialog *dialog = WelcomeDialog::openIfNew(m_window.get());
        QVERIFY(dialog);
        const auto labels = dialog->findChildren<QLabel *>();
        QCOMPARE(int(labels.size()), 1);
        const QString text = labels[0]->text();
        for (QString said : { "singing practice", "karaoke", "a fork of Tony",
                              "Queen Mary, University of London",
                              "GNU General Public License" }) {
            QVERIFY2(text.contains(said), qPrintable(said));
        }
        for (QString gone : { "unaccompanied", "network", "update" }) {
            QVERIFY2(!text.contains(gone, Qt::CaseInsensitive),
                     qPrintable(gone));
        }
        QVERIFY(!dialog->findChild<QCheckBox *>());
    }

    void once_closed_it_does_not_come_again_data() {
        QTest::addColumn<bool>("byButton");
        QTest::newRow("OK") << true;
        QTest::newRow("Escape") << false;
    }

    void once_closed_it_does_not_come_again() {
        QFETCH(bool, byButton);
        openWindow(QSize(1000, 700));

        // Tony ended with it on show: it has not been seen to the end
        QPointer<WelcomeDialog> dialog
            (WelcomeDialog::openIfNew(m_window.get()));
        QVERIFY(dialog && dialog->isVisible());
        delete dialog.data();

        dialog = WelcomeDialog::openIfNew(m_window.get());
        QVERIFY(dialog && dialog->isVisible());
        if (byButton) {
            QTest::mouseClick(dialog->findChild<QPushButton *>(),
                              Qt::LeftButton);
        } else {
            QTest::keyClick(dialog.data(), Qt::Key_Escape);
        }
        QTRY_VERIFY(!dialog);
        QVERIFY(!WelcomeDialog::openIfNew(m_window.get()));
    }

    // In a phone's window, with a phone's font and one twice the size as
    // Android's accessibility settings can make it: OK is there, and what
    // the text has no room for can be scrolled to
    void it_fits_a_phone_data() {
        QTest::addColumn<int>("pixels");
        QTest::newRow("a phone's font") << 17;
        QTest::newRow("a large one") << 34;
    }

    void it_fits_a_phone() {
        QFETCH(int, pixels);
        QFont font(m_font);
        font.setPixelSize(pixels);
        QApplication::setFont(font);
        openWindow(QSize(817, 387));
        WelcomeDialog *dialog = WelcomeDialog::openIfNew(m_window.get());
        QVERIFY(dialog);
        QVERIFY(QTest::qWaitForWindowExposed(dialog));
        QCOMPARE(notWithin(m_window.get(), dialog), QString());

        auto area = dialog->findChild<QScrollArea *>();
        QLabel *text = dialog->findChild<QLabel *>();
        QVERIFY(area && text);
        QScrollBar *bar = area->verticalScrollBar();
        if (pixels > 30) {
            QVERIFY2(bar->maximum() > 0, "all of the large text fits?");
        }
        QVERIFY(text->height() >= text->heightForWidth(text->width()));
        bar->setValue(bar->maximum());
        const QRect seen = onScreen(area->viewport());
        QVERIFY2(seen.bottom() >= onScreen(text).bottom(),
                 qPrintable(describe(onScreen(text)) + " ends below " +
                            describe(seen)));
        QCOMPARE(area->horizontalScrollBar()->maximum(), 0);
        QCOMPARE(notWithin(m_window.get(), dialog), QString());
    }

    // A text of many pages, as What's New is, is no reason to fill a
    // desktop's screen
    void a_long_text_is_scrolled() {
        openWindow(QSize(1200, 1000));
        auto dialog = new TextDialog
            (m_window.get(), "Long", QString("<p>One line.</p>").repeated(200));
        dialog->open();
        QVERIFY(QTest::qWaitForWindowExposed(dialog));
        QCOMPARE(notWithin(m_window.get(), dialog), QString());
        QVERIFY2(dialog->height() < 700,
                 qPrintable(describe(onScreen(dialog))));
        QVERIFY(dialog->findChild<QScrollArea *>()->verticalScrollBar()
                ->maximum() > 1000);
    }

    // No taller than its text on a desktop, where all of it is on show
    void it_is_no_larger_than_its_text() {
        openWindow(QSize(1200, 900));
        WelcomeDialog *dialog = WelcomeDialog::openIfNew(m_window.get());
        QVERIFY(dialog);
        QVERIFY(QTest::qWaitForWindowExposed(dialog));
        QCOMPARE(notWithin(m_window.get(), dialog), QString());
        auto area = dialog->findChild<QScrollArea *>();
        QCOMPARE(area->verticalScrollBar()->maximum(), 0);
        QVERIFY2(dialog->height() < 450 && dialog->width() < 800,
                 qPrintable(describe(onScreen(dialog))));

        // Nor shorter, with the button as tall as a phone's is
        dialog->findChild<QPushButton *>()->setMinimumHeight(80);
        m_window->resize(1190, 890);
        QTRY_COMPARE(m_window->height(), 890);
        QTRY_VERIFY(dialog->findChild<QPushButton *>()->height() >= 80);
        QTRY_COMPARE(area->verticalScrollBar()->maximum(), 0);
        QCOMPARE(notWithin(m_window.get(), dialog), QString());
    }

    // A phone turns to landscape when Tony starts, with the dialog up
    void it_follows_its_window() {
        openWindow(QSize(387, 817));
        WelcomeDialog *dialog = WelcomeDialog::openIfNew(m_window.get());
        QVERIFY(dialog);
        QVERIFY(QTest::qWaitForWindowExposed(dialog));
        QCOMPARE(notWithin(m_window.get(), dialog), QString());
        m_window->resize(817, 300);
        QTRY_COMPARE(m_window->height(), 300);
        QTRY_COMPARE(notWithin(m_window.get(), dialog), QString());
    }
};

#endif
