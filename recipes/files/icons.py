#!/usr/bin/env python3
"""Icons of the command bar: the same drawings as in the win interface (ui/kit/qml/win/Glyphs.qml), as GTK symbolic icons. Writes icons/ and files.gresource.xml."""
import pathlib, re
here = pathlib.Path(__file__).resolve().parent
src = (here.parent / "kit/qml/win/Glyphs.qml").read_text()
names = "plus cut copy paste rename trash sort view props more search update up down newFolder fileText open window apps terminal folderOpen archive run link undo tiles arrange pin unpin settings keyboard leaving close".split()
out = here / "icons/scalable/actions"; out.mkdir(parents=True, exist_ok=True)
for n in names:
    d = re.search(rf'^\s*"?{n}"?:\s*\{{\s*s: "([^"]+)"', src, re.M).group(1)
    if n == "up": d = "M12 20V4M5 11l7-7 7 7"          # in the address bar this is an "up one level" arrow, not a list chevron
    (out / f"apogee-{n.lower()}-symbolic.svg").write_text(
        f'<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16" viewBox="0 0 24 24"><path class="foreground-stroke transparent-fill" d="{d}" fill="none" stroke="#000" stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round"/></svg>\n')
(here / "files.gresource.xml").write_text('<gresources><gresource prefix="/org/apogee/files">\n' + "".join(f'  <file>icons/scalable/actions/apogee-{n.lower()}-symbolic.svg</file>\n' for n in names) + "</gresource></gresources>\n")
