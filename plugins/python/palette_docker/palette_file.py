# SPDX-License-Identifier: GPL-3.0-or-later

try:
    from PyQt6.QtCore import QFile, QIODevice
except:
    from PyQt5.QtCore import QFile, QIODevice


def write_text(path, text):
    """Write text to path through QFile.

    The folder dialog of Android returns a content URI, under which QFile
    creates files and the file functions of Python do not.
    """
    exportFile = QFile(path)
    if not exportFile.open(QIODevice.OpenModeFlag.WriteOnly | QIODevice.OpenModeFlag.Truncate | QIODevice.OpenModeFlag.Text):
        raise OSError(exportFile.errorString())
    exportFile.write(text.encode('utf-8'))
    exportFile.close()
