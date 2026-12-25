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

#include "TakesFile.h"

#include "SessionXml.h"
#include "SingingTakes.h"

#include "base/XmlExportable.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QXmlStreamReader>

#include <map>

using namespace sv;

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("TakesFile", text);
}

// Windows tells no two file names apart by their case, and a path
// written with back slashes names the same file as one with forward
// slashes.  The session file stores forward slashes throughout
#ifdef Q_OS_WIN
const Qt::CaseSensitivity nameCase = Qt::CaseInsensitive;
#else
const Qt::CaseSensitivity nameCase = Qt::CaseSensitive;
#endif

QString cleaned(QString path)
{
    if (path == "") return path;
    return QDir::cleanPath(QDir::fromNativeSeparators(path));
}

// The directory part of a cleaned path, without its trailing slash
// ("C:/songs/a.ton" gives "C:", "/songs/a.ton" gives "/songs")
QString directoryOf(QString cleanedPath)
{
    int slash = cleanedPath.lastIndexOf('/');
    if (slash < 0) return "";
    if (slash == 0) return "/";
    return cleanedPath.left(slash);
}

// A name Tony gives a take's file: SingingTakes::nextAudioPath()'s, and a
// copy of one, which freeCopyPath() may give a "-2" of its own
bool isTakeFileName(QString path)
{
    QString name = QFileInfo(path).fileName();
    return name.startsWith("take-", nameCase) &&
        name.endsWith(".wav", nameCase);
}

const QString takesSuffix = ".takes";

// Left out for none, so that a session that uses no transposition is
// written as it was before there was one
QString transposeAttribute(int semitones)
{
    if (semitones == 0) return "";
    return QString(" transpose=\"%1\"").arg(semitones);
}

// The takes folder a cleaned path is in, at any depth: the nearest folder
// above it with a name as takesFolder() gives one.  "" for none
QString takesFolderHolding(QString cleanedPath)
{
    QString folder = directoryOf(cleanedPath);
    while (folder != "" && folder != "/") {
        QString name = folder.mid(folder.lastIndexOf('/') + 1);
        if (name.length() > takesSuffix.length() &&
            name.endsWith(takesSuffix, nameCase)) {
            return folder;
        }
        QString up = directoryOf(folder);
        if (up == folder) break;
        folder = up;
    }
    return "";
}

}

QString
TakesFile::fileKey(QString path)
{
    QString key = cleaned(path);
    return nameCase == Qt::CaseInsensitive ? key.toLower() : key;
}

QString
TakesFile::toXml(const SingingTakes &takes, QString sessionPath,
                 const QStringList &obsolete, QString indent)
{
    QString xml;

    xml += QString("%1<takes active=\"%2\"%3>\n")
        .arg(indent,
             XmlExportable::encodeEntities(takes.getActiveName()),
             takes.getTakeCount() == 0 ?
             transposeAttribute(takes.getTransposition()) : QString());

    for (const SingingTakes::Take &take : takes.getTakes()) {
        // One arg() for all four: with one each, a "%1" or "%3" in the
        // take's name would be filled in by the next
        xml += QString("%1  <take name=\"%2\" audio=\"%3\"%4/>\n")
            .arg(indent,
                 XmlExportable::encodeEntities(take.name),
                 XmlExportable::encodeEntities
                 (relativeAudioPath(sessionPath, take.audioPath)),
                 transposeAttribute(take.transposition));
    }

    for (const QString &path : obsolete) {
        xml += QString("%1  <obsolete audio=\"%2\"/>\n")
            .arg(indent,
                 XmlExportable::encodeEntities
                 (relativeAudioPath(sessionPath, path)));
    }

    xml += QString("%1</takes>\n").arg(indent);

    return xml;
}

TakesFile::Takes
TakesFile::read(QString sessionPath)
{
    Takes takes;
    SessionXml::read(sessionPath, [&](QXmlStreamReader &reader) {
        takes = readFrom(reader);
    });
    return takes;
}

TakesFile::Takes
TakesFile::readFrom(QXmlStreamReader &reader)
{
    Takes takes;
    bool inTakes = false;

    // Everything of the document but our own element is passed over: it
    // has been read once already, by the session reader
    while (!reader.atEnd()) {

        switch (reader.readNext()) {

        case QXmlStreamReader::StartElement:
        {
            QString name = reader.name().toString().toLower();

            if (name == "takes") {
                inTakes = true;
                takes.found = true;
                takes.active = reader.attributes().value("active").toString();
                // 0 where there is none
                takes.transposition =
                    reader.attributes().value("transpose").toInt();
            } else if (inTakes && name == "take") {
                Take take;
                take.name = reader.attributes().value("name").toString();
                take.audioPath = reader.attributes().value("audio").toString();
                take.transposition =
                    reader.attributes().value("transpose").toInt();
                // A take is its name: one without a name is no take
                if (take.name != "") takes.takes.push_back(take);
            } else if (inTakes && name == "obsolete") {
                QString path = reader.attributes().value("audio").toString();
                if (path != "") takes.obsolete.push_back(path);
            }
            break;
        }

        case QXmlStreamReader::EndElement:
            if (reader.name().toString().toLower() == "takes") inTakes = false;
            break;

        default:
            break;
        }
    }

    return takes;
}

QString
TakesFile::takesFolder(QString sessionPath)
{
    if (sessionPath == "") return "";

    QString path = cleaned(sessionPath);
    QString directory = directoryOf(path);
    QString name = path.mid(path.lastIndexOf('/') + 1);

    // The base name of the session file: everything but the extension,
    // so that "My Song.ton" gives "My Song.takes" and a name with dots
    // of its own keeps them
    int dot = name.lastIndexOf('.');
    if (dot > 0) name = name.left(dot);
    if (name == "") return "";

    name += takesSuffix;

    if (directory == "") return name;
    if (directory == "/") return "/" + name;
    return directory + "/" + name;
}

QString
TakesFile::relativeAudioPath(QString sessionPath, QString audioPath)
{
    if (audioPath == "") return "";

    QString audio = cleaned(audioPath);
    if (sessionPath == "") return audio;

    QString directory = directoryOf(cleaned(sessionPath));
    if (directory == "") return audio;

    // Anything outside the session's own directory is named where it is:
    // a relative path there would be a trail of "../.." that says nothing
    if (!isInFolder(directory, audio)) return audio;

    int from = (directory == "/" ? 1 : directory.length() + 1);
    return audio.mid(from);
}

QString
TakesFile::resolveAudioPath(QString sessionPath, QString storedPath)
{
    if (storedPath == "") return "";

    QString stored = cleaned(storedPath);

    // A session saved before the takes folder names its audio absolutely
    // (phase 7b), and that is where the file is
    if (QFileInfo(stored).isAbsolute()) return stored;

    QString directory = directoryOf(cleaned(sessionPath));
    if (directory == "") return stored;
    if (directory == "/") return cleaned("/" + stored);
    return cleaned(directory + "/" + stored);
}

bool
TakesFile::isInFolder(QString folder, QString path)
{
    if (folder == "" || path == "") return false;

    QString within = cleaned(folder);
    if (!within.endsWith('/')) within += '/';

    QString file = cleaned(path);
    return file.length() > within.length() &&
        file.startsWith(within, nameCase);
}

QString
TakesFile::freeCopyPath(QString folder, QString fileName)
{
    if (folder == "" || fileName == "") return "";

    QDir dir(folder);
    if (!dir.exists(fileName)) return cleaned(dir.filePath(fileName));

    // A file of that name is there already.  Whatever it is, it is not
    // ours to write over: the copy gets a name of its own
    QString base = fileName, suffix;
    int dot = fileName.lastIndexOf('.');
    if (dot > 0) {
        base = fileName.left(dot);
        suffix = fileName.mid(dot);
    }

    for (int i = 2; i < 1000; ++i) {
        QString name = QString("%1-%2%3")
            .arg(base, QString::number(i), suffix);
        if (!dir.exists(name)) return cleaned(dir.filePath(name));
    }

    return "";
}

QString
TakesFile::copyTakeAudioInto(SingingTakes &takes, QString folder)
{
    if (folder == "") return tr("No folder to copy the takes' audio into");

    QString error;

    // The copies made here, to be undone if one of them fails, and which
    // source file each of them came from: two takes sharing a file share
    // the copy as well
    QStringList made;
    std::map<QString, QString> copyOf;
    std::vector<std::pair<int, QString>> relocations;

    for (int i = 0; i < takes.getTakeCount(); ++i) {

        const SingingTakes::Take *take = takes.getTake(i);
        if (!take || take->audioPath == "") continue;
        if (isInFolder(folder, take->audioPath)) continue;

        QString key = fileKey(take->audioPath);
        auto known = copyOf.find(key);
        if (known != copyOf.end()) {
            relocations.push_back({ i, known->second });
            continue;
        }

        QString target =
            freeCopyPath(folder, QFileInfo(take->audioPath).fileName());
        if (target == "") {
            error = tr("Could not find a name to copy the audio of the take "
                       "\"%1\" under, in \"%2\"").arg(take->name, folder);
            break;
        }

        if (!QFile::copy(take->audioPath, target)) {
            error = tr("Could not copy the audio of the take \"%1\" to "
                       "\"%2\"").arg(take->name, target);
            break;
        }

        made.push_back(target);
        copyOf[key] = target;
        relocations.push_back({ i, target });
    }

    if (error != "") {
        // Nothing has been changed and nothing is left behind: a session
        // that cannot have all of its audio beside it is not saved at all
        for (const QString &path : made) QFile::remove(path);
        return error;
    }

    for (const auto &relocation : relocations) {
        takes.relocateTake(relocation.first, relocation.second);
    }

    return "";
}

QStringList
TakesFile::obsoleteAfterSave(const SingingTakes &takes, QString sessionPath)
{
    QString folder = takesFolder(sessionPath);
    if (folder == "") return {};

    // What this run knows the session file to have named: what it held
    // when it was opened or this run last saved it.  Not what it names on
    // disk now, which may be another machine's newer recording, or the
    // takes of a session a Save As writes over.  What it lists as obsolete
    // already goes on the list again: it was judged ours when it was
    // listed, and an opening that could not delete it yet must not lose it
    QStringList before = takes.getSessionNames(sessionPath);
    QStringList listed;
    Takes stored = read(sessionPath);
    for (const QString &path : stored.obsolete) {
        listed.push_back(fileKey(resolveAudioPath(sessionPath, path)));
        before.push_back(resolveAudioPath(sessionPath, path));
    }

    QStringList named, written;
    for (const SingingTakes::Take &take : takes.getTakes()) {
        if (take.audioPath != "") named.push_back(fileKey(take.audioPath));
    }
    for (const QString &path : takes.getWrittenPaths()) {
        written.push_back(fileKey(path));
    }

    QStringList obsolete, seen;
    for (const QString &path : before) {
        QString key = fileKey(path);
        if (seen.contains(key)) continue;
        seen.push_back(key);

        if (named.contains(key)) continue;
        if (!isInFolder(folder, path)) continue;
        if (!QFileInfo(path).isFile()) continue;
        if (!listed.contains(key) && !written.contains(key) &&
            !isTakeFileName(path)) {
            continue;
        }

        obsolete.push_back(cleaned(path));
    }

    return obsolete;
}

QStringList
TakesFile::removeObsoleteFiles(QString sessionPath, const Takes &stored)
{
    QString folder = takesFolder(sessionPath);
    if (folder == "") return {};

    QStringList named;
    for (const Take &take : stored.takes) {
        if (take.audioPath != "") {
            named.push_back
                (fileKey(resolveAudioPath(sessionPath, take.audioPath)));
        }
    }

    QStringList candidates;
    for (const QString &listed : stored.obsolete) {
        QString path = resolveAudioPath(sessionPath, listed);
        if (named.contains(fileKey(path))) continue;
        if (!isInFolder(folder, path)) continue;
        if (!QFileInfo(path).isFile()) continue;
        candidates.push_back(path);
    }

    QStringList beside = namedBesideTheirFolders(candidates);

    QStringList gone;
    for (const QString &path : candidates) {
        if (beside.contains(fileKey(path))) continue;
        if (QFile::remove(path)) gone.push_back(path);
    }

    return gone;
}

QStringList
TakesFile::namedBesideTheirFolders(const QStringList &paths)
{
    // What the session files beside each folder name, read once a folder
    std::map<QString, QStringList> namedFor;

    QStringList named;
    for (const QString &path : paths) {

        QString folder = takesFolderHolding(cleaned(path));
        if (folder == "") continue;

        QString folderKey = fileKey(folder);
        auto known = namedFor.find(folderKey);
        if (known == namedFor.end()) {

            QString directory = directoryOf(folder);
            QString name = folder.mid(folder.lastIndexOf('/') + 1);
            QString stem = name.left(name.length() - takesSuffix.length());

            QStringList keys;
            QDir dir(directory == "" ? "." : directory);
            for (const QString &file :
                     dir.entryList({ "*.ton" }, QDir::Files, QDir::Name)) {
                if (!file.startsWith(stem, nameCase)) continue;
                QString session = cleaned(dir.filePath(file));
                for (const Take &take : read(session).takes) {
                    if (take.audioPath == "") continue;
                    keys.push_back
                        (fileKey(resolveAudioPath(session, take.audioPath)));
                }
            }

            known = namedFor.emplace(folderKey, keys).first;
        }

        QString key = fileKey(path);
        if (known->second.contains(key) && !named.contains(key)) {
            named.push_back(key);
        }
    }

    return named;
}
