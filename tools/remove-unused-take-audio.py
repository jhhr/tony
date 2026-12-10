#   Tony
#   An intonation analysis and annotation tool
#   Centre for Digital Music, Queen Mary, University of London.
#
#   This program is free software; you can redistribute it and/or
#   modify it under the terms of the GNU General Public License as
#   published by the Free Software Foundation; either version 2 of the
#   License, or (at your option) any later version.  See the file
#   COPYING included with this distribution for more information.

"""Removes the take audio files that no session names any more.

Usage: python remove-unused-take-audio.py FOLDER

Before Tony kept a session's takes folder to what the session names
(docs/takes.md, "Files on disk"), every sitting that recorded into a take
left the file the take had before in "<song>.takes", and so did every save
but the last. This finds, for every session (.ton) under FOLDER, the files
in its takes folder that are Tony's ("take-....wav", or listed by the
session as obsolete) and that no session under FOLDER names, lists them,
and deletes them if you say so. Run it once; Tony keeps the folders tidy
from then on.

Run it with every machine the folder is synced with up to date, and with
no session open in Tony anywhere: a take file that has arrived before the
session file that names it would look unused. A takes folder whose
session file is not beside it, or cannot be read, or was saved before
takes were stored, is left alone.

Standard library only, Python 3.
"""

import bz2
import os
import re
import sys
import xml.etree.ElementTree as ET

# The names Tony gives: a take's file, and a session's takes folder.  Tony
# tells names apart by their case everywhere but on Windows, as the system
# there does not (TakesFile.cpp, nameCase)
NAME_CASE = re.IGNORECASE if os.name == 'nt' else 0
TAKE_FILE = re.compile(r'^take-.*\.wav$', NAME_CASE)
TAKES_FOLDER = re.compile(r'^.+\.takes$', NAME_CASE)


def key(path):
    # One string per file: Windows compares names without case and takes
    # either slash
    return os.path.normcase(os.path.normpath(os.path.abspath(path)))


def resolve(session, stored):
    # As TakesFile::resolveAudioPath(): relative to the session file's own
    # directory, or where an absolute path says
    stored = stored.replace('/', os.sep)
    if os.path.isabs(stored) or re.match(r'^[A-Za-z]:[\\/]', stored):
        return stored
    return os.path.join(os.path.dirname(session), stored)


def read_takes(session):
    """The take audio a session names and the files it lists as obsolete,
    resolved; None when it has no <takes> element or cannot be read."""
    try:
        with open(session, 'rb') as f:
            raw = f.read()
        if raw[:3] == b'BZh':
            raw = bz2.decompress(raw)
        root = ET.fromstring(raw)
    except (OSError, ValueError, EOFError, ET.ParseError) as e:
        print(f'  could not read {session}: {e}')
        return None
    takes = root.find('takes')
    if takes is None:
        takes = next(root.iter('takes'), None)
    if takes is None:
        return None
    named = [resolve(session, t.get('audio'))
             for t in takes.findall('take') if t.get('audio')]
    obsolete = [resolve(session, o.get('audio'))
                for o in takes.findall('obsolete') if o.get('audio')]
    return named, obsolete


def megabytes(n):
    return f'{n / (1024 * 1024):.1f} MB'


def main(folder):
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(errors='replace')

    sessions = {}
    folders = []
    for directory, subdirectories, files in os.walk(folder):
        for name in files:
            if name.lower().endswith('.ton'):
                path = os.path.join(directory, name)
                sessions[key(path)] = path
        for name in subdirectories:
            if TAKES_FOLDER.match(name):
                folders.append(os.path.join(directory, name))
        # Nothing of ours is inside a takes folder but its files
        subdirectories[:] = [d for d in subdirectories
                             if not TAKES_FOLDER.match(d)]

    # Whatever any session here names is kept, wherever it is: a session
    # may name the audio of another's folder
    read = {}
    named = set()
    for k, session in sorted(sessions.items()):
        takes = read_takes(session)
        read[k] = takes
        if takes:
            named.update(key(p) for p in takes[0])

    unused = []
    for takes_folder in sorted(folders):
        stem = os.path.basename(takes_folder)[:-len('.takes')]
        session = os.path.join(os.path.dirname(takes_folder), stem + '.ton')
        if key(session) not in sessions:
            print(f'{takes_folder}: no session "{stem}.ton" beside it; left alone')
            continue
        takes = read[key(session)]
        if takes is None:
            print(f'{takes_folder}: its session holds no takes, or could not '
                  f'be read; left alone')
            continue

        listed = {key(p) for p in takes[1]}
        here = []
        kept = 0
        for name in sorted(os.listdir(takes_folder)):
            path = os.path.join(takes_folder, name)
            if not os.path.isfile(path):
                continue
            if key(path) in named:
                kept += 1
                continue
            if TAKE_FILE.match(name) or key(path) in listed:
                here.append(path)

        if not here:
            continue
        size = sum(os.path.getsize(p) for p in here)
        print(f'{takes_folder}: {len(here)} unused, {megabytes(size)}; '
              f'{kept} in use')
        for path in here:
            print(f'  {os.path.basename(path)}')
        unused += here

    if not unused:
        print('Nothing to remove.')
        return 0

    total = sum(os.path.getsize(p) for p in unused)
    print()
    print(f'{len(unused)} unused take audio file(s), {megabytes(total)}.')
    print('Every synced machine must be up to date, and no session open in '
          'Tony.')
    try:
        answer = input('Delete them? [y/N] ').strip().lower()
    except EOFError:
        answer = ''
    if answer not in ('y', 'yes'):
        print('Nothing deleted.')
        return 0

    failed = 0
    for path in unused:
        try:
            os.remove(path)
        except OSError as e:
            print(f'could not delete {path}: {e}')
            failed += 1
    print(f'Deleted {len(unused) - failed} file(s).')
    return 1 if failed else 0


if __name__ == '__main__':
    if len(sys.argv) != 2 or not os.path.isdir(sys.argv[1]):
        print(__doc__.strip().splitlines()[2])
        sys.exit(2)
    sys.exit(main(sys.argv[1]))
