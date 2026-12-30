"""
SPDX-FileCopyrightText: 2017 Eliakin Costa <eliakim170@gmail.com>

SPDX-License-Identifier: GPL-2.0-or-later
"""
try:
    from PyQt6.QtCore import QFile, QIODevice
except:
    from PyQt5.QtCore import QFile, QIODevice


# The file dialog of Android returns content URIs, which QFile opens and the
# file functions of Python do not.
def read_text(path):
    pythonFile = QFile(path)
    if not pythonFile.open(QIODevice.OpenModeFlag.ReadOnly | QIODevice.OpenModeFlag.Text):
        raise OSError(pythonFile.errorString())
    text = bytes(pythonFile.readAll()).decode('utf-8')
    pythonFile.close()
    return text


class Document(object):

    def __init__(self, filePath):
        self._document = []
        self._filePath = filePath

    def open(self, filePath=''):
        if filePath:
            self._filePath = filePath

        self._document = read_text(self._filePath)

    def save(self):
        pythonFile = QFile(self._filePath)
        if not pythonFile.open(QIODevice.OpenModeFlag.WriteOnly | QIODevice.OpenModeFlag.Truncate | QIODevice.OpenModeFlag.Text):
            raise OSError(pythonFile.errorString())
        pythonFile.write(self._document.encode('utf-8'))
        pythonFile.close()

    def compare(self, new_doc):
        if len(self._document) != len(new_doc):
            return False

        if new_doc != self._document:
            return False

        return True

    @property
    def data(self):
        return self._document

    @data.setter
    def data(self, data):
        self._document = data

    @property
    def filePath(self):
        return self._filePath
