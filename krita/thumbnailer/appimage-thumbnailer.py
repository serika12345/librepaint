# Copies the preview stored in a document: <input file> <output PNG>.
#
# An AppImage has no files in /usr, and the sandbox of the GNOME thumbnailer
# shows nothing else of the system. KisAppimageThumbnails therefore writes this
# text into the Exec line of a thumbnailer entry, without the comment lines.
#
# GNOME and KDE split that line by different rules. Both keep the text as it is
# while it has no double quote, backslash, dollar sign, backtick or percent sign.
import sys
source, target = sys.argv[1:3]
png = b''
file = open(source, 'rb')
if file.read(8) == b'CSFCHUNK':
  import sqlite3, tempfile
  file.seek(24)
  while True:
    header = file.read(16)
    if len(header) < 16: sys.exit(1)
    size = int.from_bytes(header[8:], 'big')
    if header[:8] == b'CHNKSQLi': break
    file.seek(size, 1)
  database = tempfile.NamedTemporaryFile()
  database.write(file.read(size))
  database.flush()
  row = sqlite3.connect(database.name).execute('SELECT ImageData FROM CanvasPreview LIMIT 1').fetchone()
  png = row[0] if row else b''
else:
  import zipfile
  archive = zipfile.ZipFile(source)
  for name in ('preview.png', 'Thumbnails/thumbnail.png', 'QuickLook/Thumbnail.png'):
    if name in archive.namelist():
      png = archive.read(name)
      break
if png[1:4] != b'PNG': sys.exit(1)
open(target, 'wb').write(png)
