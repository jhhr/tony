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

#ifndef TONY_TAKES_FILE_H
#define TONY_TAKES_FILE_H

#include <QString>
#include <QStringList>

#include <vector>

class SingingTakes;
class QXmlStreamReader;

/**
 * The takes of a session in the session file: an element of Tony's own
 * that a `.ton` carries (spec 6.4), as it does the options its reference
 * was analysed with (AnalysisSettings).
 *
 *     <takes active="Take 2">
 *       <take name="Take 1" audio="My Song.takes/take-1.wav"/>
 *       <take name="Take 2" audio="" transpose="1"/>
 *       <obsolete audio="My Song.takes/take-0.wav"/>
 *     </takes>
 *
 * Everything else about a take -- its pitch, its notes and the coverage
 * strip that holds its coverage -- is in the document as ordinary layers,
 * named after the take (TakeLayers), and comes back with it.  This element
 * says which takes there are, which of them was on show, and where each
 * one's audio is; a take with no recording in it yet has an empty audio
 * path.  "transpose" is the take's transposition in semitones, left out
 * when it is none; on the <takes> itself, that of a session with no take
 * yet.  An <obsolete> names a file in the session's takes folder that the
 * session named before and does not now: the next opening of the session
 * deletes it, if it is still there (removeObsoleteFiles()).
 *
 * `SVFileReader` does not know the element and only warns about it, so it
 * is written inside the `<sv>` document and read by a pass of Tony's own
 * over the same file afterwards.  The element being absent is what tells a
 * session saved before this feature from one saved with no takes in it.
 */
class TakesFile
{
public:
    struct Take {
        QString name;
        QString audioPath; // "" for a take with no recording in it yet
        int transposition = 0;
    };

    struct Takes {
        std::vector<Take> takes;

        /// The name of the take that was on show
        QString active;

        /// The transposition for the first take, where there is none yet
        int transposition = 0;

        /// The file had a `<takes>` element at all
        bool found = false;

        /// The files it names as obsolete, as written
        QStringList obsolete;
    };

    /**
     * The element for the takes of this session, indented with indent and
     * ending in a newline.  Names and paths are escaped.
     *
     * sessionPath is the file being written: a take's audio inside that
     * session's own directory is named relative to it (spec 6.4), which
     * is what lets a song and its takes folder be moved together.  With
     * no session path the paths are written as they are.  obsolete is
     * what obsoleteAfterSave() gave for the save.
     */
    static QString toXml(const SingingTakes &takes,
                         QString sessionPath = "",
                         const QStringList &obsolete = QStringList(),
                         QString indent = "  ");

    // --- Where a session's take audio lives (spec 6.4) ---

    /**
     * The folder the combined audio files of a session's takes belong
     * in: the session file's name without its extension, plus
     * ".takes", beside the session file.  "C:/songs/My Song.ton" gives
     * "C:/songs/My Song.takes".  Forward slashes, no trailing one; ""
     * for an empty path.
     */
    static QString takesFolder(QString sessionPath);

    /**
     * The path to store in the session file for this audio file: the
     * path relative to the session file's own directory when the audio
     * is inside it, and the absolute path otherwise -- an audio file
     * somewhere else is named where it is.  Forward slashes.
     */
    static QString relativeAudioPath(QString sessionPath, QString audioPath);

    /**
     * The audio file a stored path means, for a session read from
     * sessionPath: a relative path is taken against the session file's
     * own directory, so that the song and its folder may be moved
     * together; an absolute one -- as a session saved before the folder
     * has -- is where it says it is.
     */
    static QString resolveAudioPath(QString sessionPath, QString storedPath);

    /// path is inside folder, at any depth
    static bool isInFolder(QString folder, QString path);

    /**
     * A path in folder for a copy of a file of this name, under a name
     * no file there has: the name itself if it is free, and otherwise
     * the name with "-2", "-3" and so on before the extension.  ""
     * if folder or fileName is empty, or every name tried was taken.
     */
    static QString freeCopyPath(QString folder, QString fileName);

    /**
     * Copy the audio of every take that is not in folder already into
     * it, and point the take at the copy: what a session save does
     * before it writes the file, so that the paths it writes are inside
     * the session's own folder (spec 6.4).
     *
     * Copied and not moved: the active take's audio model has its file
     * open, which Windows will not let us move, and it can go on
     * reading the old, identical copy until the next swap.  A file two
     * takes share -- a duplicated take -- is copied once and both take
     * the copy.  No file in folder is ever written over.
     *
     * "" on success.  Otherwise the return is a message for the user,
     * every take still points where it did, and the copies this call
     * made have been removed again: a session must not be saved naming
     * files that are not there.
     */
    static QString copyTakeAudioInto(SingingTakes &takes, QString folder);

    // --- What a session's takes folder holds (spec 6.4) ---

    /**
     * The audio files in the takes folder of sessionPath that a save of
     * takes there leaves unnamed: those that takes knows the session file
     * there named (SingingTakes::getSessionNames()) and those the file
     * lists as obsolete already, that no take refers to now and that are
     * there.  Only files that are ours to delete: listed as obsolete
     * already, written by this run, or named as Tony names a take's file
     * ("take-....wav"), so never one of the user's own that they put in
     * the folder.  Nothing outside the folder, ever.
     *
     * Not what the session file on disk names and this run never knew it
     * to: that is another machine's recording, saved there while this run
     * went on, or the takes of another session a Save As writes over.
     * Left unnamed, they stay in the folder, where the user can find them.
     *
     * For a save, after copyTakeAudioInto() and before the session file
     * is written over.  Cleaned absolute paths.
     */
    static QStringList obsoleteAfterSave(const SingingTakes &takes,
                                         QString sessionPath);

    /**
     * Delete what a session file read from sessionPath lists as obsolete,
     * where that is in its takes folder and no take of it names it, and
     * return what went.  For a session being opened: these are files a
     * save of it left behind and the run that saved it did not get to
     * delete -- it was ended without closing the session, as a phone
     * ends an app it has sent to the background, or a file could not be
     * deleted then -- on this machine or another one the folder is
     * synced with.  No undo of the session being opened can want them.
     * Not a file that a copy of the session names
     * (namedBesideTheirFolders()).
     *
     * Only for a session whose takes' files are all there: until then the
     * sync client may still be bringing them, and one that never comes
     * would leave its take with no audio at all.
     */
    static QStringList removeObsoleteFiles(QString sessionPath,
                                           const Takes &stored);

    /**
     * Those of paths that a session file beside their takes folder names
     * for a take, by fileKey(): every `.ton` there whose name begins with
     * the folder's own name before ".takes".  That is the session itself,
     * as it is on disk now, and its copies, which name the same folder:
     * one the user made ("My Song - Copy.ton") and the one a sync client
     * makes of a session changed on two machines at once ("My
     * Song-LAPTOP.ton").  Such a file is never ours to delete.
     *
     * Not every session file in the directory: each is read whole,
     * unpacked, and a folder of songs may hold many, which a sync client
     * may not even have brought down yet.  A path in no takes folder is
     * never in the list.
     */
    static QStringList namedBesideTheirFolders(const QStringList &paths);

    /**
     * One string for one file, for telling whether two paths name the
     * same one: cleaned, with forward slashes, and on Windows in lower
     * case.
     */
    static QString fileKey(QString path);

    /**
     * Read the element from a session file: bzip2, as a `.ton` is, or
     * plain XML, which the session reader also accepts.  A file that
     * cannot be read, or that has no element, gives found == false.
     */
    static Takes read(QString sessionPath);

    /// The pass itself, over a document that is open already
    static Takes readFrom(QXmlStreamReader &reader);
};

#endif
