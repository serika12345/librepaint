"""
SPDX-FileCopyrightText: 2026 LibrePaint contributors

This file is part of the Comics Project Management Tools(CPMT).

SPDX-License-Identifier: GPL-3.0-or-later
"""

"""
File dialogs that give paths the file functions of Python can open.
"""

import re
import sys
from urllib.parse import unquote
try:
    from PyQt6.QtCore import QStandardPaths
    from PyQt6.QtWidgets import QMessageBox
except:
    from PyQt5.QtCore import QStandardPaths
    from PyQt5.QtWidgets import QMessageBox
from krita import FileDialog as KritaFileDialog
from builtins import i18n

# TODO(perf): The plugin reads and writes projects through the file functions
# of Python, which cannot open the content URIs that the file dialogs of
# Android return. Until those functions handle content URIs (issue #143), the
# plugin keeps projects in the LibrePaint documents folder, whose URIs map to
# paths below getExternalFilesDir.


def _documents_folder():
    """
    Return getExternalFilesDir and the authority of the provider that exposes
    it, or None for both when the documents location lies elsewhere.
    """
    documents = QStandardPaths.writableLocation(QStandardPaths.StandardLocation.DocumentsLocation)
    match = re.match(r"(.*/Android/data/([^/]+)/files)(/|$)", documents)
    if not match:
        return None, None
    return match.group(1), match.group(2) + ".documents"


def _document_id(uri):
    """
    Return the authority and the document id of a document or tree URI.
    """
    authority, _, uriPath = uri[len("content://"):].partition("/")
    segments = uriPath.split("/")
    # A document picked below a tree carries both ids; the document id names it.
    for kind in ("document", "tree"):
        if kind in segments:
            index = len(segments) - 1 - segments[::-1].index(kind)
            return authority, unquote("/".join(segments[index + 1:]))
    return authority, None


def local_path(path):
    """
    Return the path of a picked file or folder. On Android a content URI of
    the LibrePaint documents folder becomes its path, and any other content
    URI becomes an empty path after the user is told where projects belong.
    """
    if sys.platform != "android" or not path.startswith("content://"):
        return path
    folder, providerAuthority = _documents_folder()
    authority, documentId = _document_id(path)
    # The provider names the folder "root" and everything below it
    # "root/<path below the folder>".
    if folder and authority == providerAuthority and documentId is not None:
        if documentId == "root":
            return folder
        relative = documentId[len("root/"):] if documentId.startswith("root/") else None
        if relative and ".." not in relative.split("/"):
            return folder + "/" + relative
    QMessageBox.information(None, i18n("Comics Project Management Tools"),
                            i18n("On Android, the comics project management tools use only files and folders "
                                 "in the LibrePaint documents folder. Choose a location in that folder."))
    return ""


class FileDialog:
    """
    The file dialogs of the krita module, returning paths through local_path.
    """

    @staticmethod
    def getOpenFileName(*args, **kwargs):
        return local_path(KritaFileDialog.getOpenFileName(*args, **kwargs))

    @staticmethod
    def getOpenFileNames(*args, **kwargs):
        paths = [local_path(path) for path in KritaFileDialog.getOpenFileNames(*args, **kwargs)]
        return [path for path in paths if path]

    @staticmethod
    def getExistingDirectory(*args, **kwargs):
        return local_path(KritaFileDialog.getExistingDirectory(*args, **kwargs))
