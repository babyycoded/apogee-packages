# foot with Apogee changes

[foot](https://codeberg.org/dnkl/foot) 1.29.0 by Daniel Eklöf, MIT, with two fixes.

## What was wrong
**A long command.** Type a command longer than one row and let the window change width: open or close a window next to it. foot wraps the command anew, but bash knows nothing about that and redraws it from where it used to start.

- The window gets narrower: the beginning of the command stays above as a second copy.
- The window gets wider: rows of output above the command are erased.

Checked on 28.12.2026 with nine width changes in a row: stock foot lost five rows of output out of eight and doubled the command, this one lost none.

**Shortcuts with Super.** foot ignored a held Super and typed the key as usual. A shortcut that the desktop does not use left its trace in the command: Super+R typed `r`, Super+Shift+Enter typed `;10;13~`, Super+Backspace erased a letter.

## What the patch changes
- `osc.c`: remembers that the shell waits at a prompt and will redraw it. The shell says so with `OSC 133;A;redraw=last` in the prompt, the same value Ghostty uses. Ours is in `ui/shell/root/etc/skel/.bashrc`. `OSC 133;C` ends it.
- `grid.c`, `grid_prepare_prompt_redraw`: after a change of width foot erases the command being typed and puts the cursor on the row where bash expects it. Bash then draws the command once, in the right place. Kitty does the same.
- `grid.c`, `grid_resize_and_reflow`: only the row where the prompt starts keeps its mark. The mark used to be copied to every row of a wrapped command and to get lost when the rows were joined again.
- `input.c`, `legacy_kbd_protocol`: with Super held nothing is typed. foot's own bindings and programs that ask for all keys (the kitty keyboard protocol) still get Super.

Without the mark in the prompt foot wraps commands as before.

## Known limits
- A prompt of several rows: bash redraws only the last one, so the mark has to stand on the last row. The continuation prompt (`>`) carries a mark of its own for the same reason, so jumping between prompts stops there too.
- Only bash with our `.bashrc` sends the mark. A user with their own `.bashrc` can copy its last line.

## Updating
Raise `pkgver`, take the new checksum from the Arch recipe, run `APOGEE_BUILD_PREPARE=1 tools/build pkgs/foot-apogee` to see whether the patch still applies, then build. If upstream fixes this, drop the package and return `foot` to `image/desktop/packages`: foot 1.29.0 and its changelog up to 28.12.2026 have no such fix.
