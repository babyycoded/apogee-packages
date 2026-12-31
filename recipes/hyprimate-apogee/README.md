# Hyprimate with Apogee changes

A Hyprland plugin with eight window effects (Liquid, Cloth, Paper, Bubble, Smoke, Fire, Swarm, Construction) and four workspace transitions (Rotation, Cube, Planets, Lava). Written by Justin Bacher, Apache 2.0, source at <https://github.com/JustinBacher/hyprimate>, taken at commit `0845353d`.

The plugin has no settings of its own here: `APOGEE_MOVES` in `ui/shell/hypr/hyprland.lua` tells it what to play and how fast.

## What the patch changes
Our own behaviour is marked with the word `Apogee` in the code; plain fixes are not marked.

**It follows the system**
- "No animation" (`animations:enabled = 0`) and a disabled `workspaces` leaf switch it off too. So does the `no_anim` window rule: games, fullscreen windows and old X11 menus are left alone.
- The special workspace slides in its own way and does not rotate the whole screen.
- When Hyprland is newer than the plugin, the plugin stays silent instead of showing a red banner. Meanwhile `ui/motion` moves the windows.
- `duration = 0` means "use your own time": `hl.config` can replace a value but not remove it.
- At most 16 windows play at once, which is the author's limit. The seventeenth opens or closes without an effect.
- Choosing a style does not freeze the desktop. An effect is a WebAssembly program that used to be compiled on Hyprland's main thread, and Paper held the whole desktop for half a second. Compilation now uses all cores and the result is kept in `~/.cache/wasmtime` (about 2 MB): 127 ms the first time, 12 ms after that.

**Hyprland stays in charge of window placement**
- An effect changes the window's own box as it plays; Liquid shrinks it to a drop. That box used to be written as the goal as well, and Hyprland uses the goal to move a window to another workspace or monitor, to centre it, to place and size it exactly, to check its minimum size and to report the size to the program. A window sent to another monitor or to the special workspace at that moment ended up anywhere, often below the bottom edge, and a window with a minimum size got stuck as a drop.
- An effect now changes only what is drawn, and the goal is always the real one. It is a single change in `HyprWindowPort::drive_body`; the separate workarounds are gone.
- A window that was moved and put back while an effect held it stays there. It used to jump away a second later: the plugin recognised its own position by the numbers and confused it with the requested one. `layout_goal` now tells them apart.

**Windows with our title bar**
- The title bar (`ui/motion`) is drawn separately from the window, so effects tore them apart. All effects now treat the window and its title bar as one body, and the shadow is measured before the first frame.
- A window with a shadow or a title bar closes with the effect instead of fading. So does a window that hangs over the screen edge or is tiled.
- Blur behind the window lasts until the end of closing, under the title bar too and from the very first frame.

**Closed while still opening**
- The effect carries on from the position, size and picture on screen. The whole window used to flash for 1-4 frames, Smoke swapped solid and smoky areas within one frame, and Fire jumped to the edge of the shadow.
- Fire smoulders only where the window has already appeared, and its edge turns into flame smoothly. Construction drops only the pieces already placed. Smoke disperses in the order it gathered, and a fully gathered window closes as usual even if the last wisp is still fading nearby. Bubble keeps its blur.
- Known issue: Cloth, closed in the last tenth of opening, ripples along the bottom edge for two frames.

**Tiling moved the window while it was opening**
- The effect finishes in the new place. Fire, Construction and Smoke used to cut to the finished window, and with Liquid the window jumped or stayed clipped.
- Cloth and Paper start opening again. That is the author's design: their worker thread computes a sheet of one size.

**The workspace moved during an effect**
- Opening ends there, and Hyprland itself fades a closing window. A late opening effect used to play on a window already in place, and a window closed during Rotation reappeared and closed a second time. The `during_workspace_switch` option does not cure this.

**The next workspace was asked for before the switch ended**
- The author's plugin plays the first switch to the end of its slow tail, then starts the second from rest. Now nothing waits. The new movement is laid over what is left of the old one, so the speed on screen never jumps, and it always arrives one turn after the last request. The pictures are swapped at the moment a workspace fills the screen.
- Going back bends the movement: the present speed fades while the way back sets off. A workspace further back is reached past the one in between; asked for in the last 3 % of the turn, it comes in one swing.
- A workspace that lies between the two on screen still waits for the landing and then comes from the other side.
- The math is in `Transition::aim`, the change of pairs in `WorkspaceTurn::frame`.
- While a third workspace was waiting, the plugin stopped refreshing the two pictures on screen: the wallpaper and the clock stood still until the landing, then jumped. Both are refreshed now, and on the way back too.

**Liquid**
- The drop takes the colour of the window itself (transparent `color`), is round and has no rim. A finished window is drawn as is, with no extra work for the graphics card.

**Smoke**
- The cloud also fades over the window's shadow. It used to be wiped up to the edge of the shadow at the end of opening, and a light rectangle flashed around the window.
- Only the colours inside the window are blurred. The outline and the shadow used to spread with them, and a staircase of window copies showed around a gathering window, clearly visible on a light theme.

**Fire**
- The window itself burns, from its own edge and along its rounded corners. The flame used to start at the edge of the shadow, 60 points away.
- It plays with fractional scaling (125%).
- Large windows and windows hanging over the edge leave ash too: computing the field became cheaper and fits the WebAssembly limit.
- Ash fades smoothly, whoever left it. The end of one fire used to wipe every trace on the screen in one frame and cut off other burning windows, and a window closed right after dragging took its trace with it.
- It keeps playing however many windows come and go. After about 128 opened and closed windows it used to go silent until the plugin was reloaded, because slots in the trace table were never returned. If there is still no slot, the window burns without leaving a trace on the wallpaper.
- A released window is an ordinary window again. A window moved once used to be redrawn forever and the compositor never went idle: 5% of a core at 60 Hz.
- A window can be dragged while the last sparks of opening are flying: they finish, and the edge is already burning.
- The desktop is clean 2.7 s after closing instead of 3.9 s. `APOGEE_MOVES` sets how long ash lives; the author's defaults are untouched.

**4K and 200% scaling**
- A window filling a 4K screen gets all eight effects: the video memory limits were raised from 128 and 64 MiB to 256 and 256 MiB (build option `HYPRIMATE_LARGE_WINDOWS`). Without it Smoke, Fire, Paper and Swarm refused to play. Tests are built without the option because they check the numbers themselves.
- Corners in Fire and Liquid are as round as the window's. The radius reached the shader in physical pixels and the size in logical ones, so at 200% corners were cut twice as much.
- Smoke does not stop halfway through closing and Cloth does not refuse to play at 144 Hz: the size limit is compared with what is visible on screen.
- Known issue: on 4K, opening a window with Fire while the previous window's ash still glows delays one frame by up to 0.55 s (RTX 3050, the driver is busy all that time). It does not happen at 1440p and below.

**Artwork**
- The author's pictures are not covered by the license, so they are not shipped. Swarm plays with bees and Construction with our own worker and crane. `make-art.py` draws both; `prepare()` puts them in place and drops the originals.

## Updating
```bash
git clone https://github.com/JustinBacher/hyprimate && cd hyprimate
git checkout 0845353d && git apply ../apogee.patch && git add -A && git commit -m apogee
git rebase --onto <new commit> 0845353d
git diff --src-prefix=a/ --dst-prefix=b/ <new commit> > ../apogee.patch
```
Then raise `_commit` and `pkgver` in `PKGBUILD` and build: `tools/build pkgs/hyprimate-apogee`.

`shadowed-close-tests` guards closing in the middle of opening: it runs six effects on a window with a shadow and compares the last opening frame with the first closing frame, both picture and blur. Cloth and Paper compute on a separate thread and are not covered; check them by eye.

To run the author's tests and ours, use the same CMake command with `-DBUILD_TESTING=ON` and without `HYPRIMATE_LARGE_WINDOWS`. The GLES2 tests need glslang, SPIRV-Cross and PicoSHA2: versions and checksums are in `cmake/HyprimateShaderToolchain.cmake` and `cmake/PicoSHA2.cmake`; pass the unpacked directories with `-DFETCHCONTENT_SOURCE_DIR_GLSLANG`, `_SPIRV_CROSS` and `_PICOSHA2`. Build `all` and, separately, `shader-paper-resize-package-replay`, which is excluded from the default build.

Then run `EGL_PLATFORM=surfaceless XDG_CACHE_HOME=<empty directory> ctest -j4` without `WAYLAND_DISPLAY`, `DISPLAY` and `HYPRLAND_INSTANCE_SIGNATURE`, otherwise the tests will see the live desktop. The install test dislikes short paths through a symlink: configure and run from the real directory. As of 2026-12-28 all 181 pass. On a busy machine two Paper tests (`shader-paper-resize-package-replay` and its `-es30` variant) and `shader-window-lifecycle-es30-tests` may fail, because their worker thread has to answer within 200-250 ms. Run those again on their own.

To try it without installing, build with the CMake command from `PKGBUILD` plus `-DCMAKE_INSTALL_PREFIX=<directory>` and pass the path in `APOGEE_HYPRIMATE`. `tools/try` looks for the plugin in `build/hyprimate/out/lib/hyprimate.so`. Shader errors show up only at run time, as a red banner in the top right corner.

## What to check after an update
- Close a window 8, 35, 70, 120, 200 and 340 ms after it appears: the whole window must never flash. Floating and tiled.
- Close a window after 0.3-1.3 s, while the effect is still assembling it: neither the edge nor the picture may jump. For Smoke also after 1.5-2.2 s. Repeat on a light theme, which shows what a dark one hides.
- When tiled, open a second window 0.4 s after the first and close either of them on the move: no jump, no clipping.
- A window with and without a title bar, translucent and white, hanging over the edge, and with a minimum size larger than its tile.
- Scaling at 100, 125, 150 and 200%; a 4K screen at 60 and 144 Hz.
- Window corners up close, at the end of opening and the start of closing: no square shadow at the rounding and no second arc.
- Open and close a window while the workspace is moving; leave the workspace in the middle of an effect and come straight back; close the only window of the special workspace. Nothing may come back or play twice.
- To the dock and back, dragging, switching the interface in the middle of a movement.
- While a window is opening: send it to another monitor, another workspace, the special workspace or the centre, maximize it, set an exact position and size. It must end up where a window at rest does. The same goes for moving it and putting it back half a second later: after three seconds it must still be there.
- Fire: drag a window 1.1-2 s after opening; close it right after dragging; close two windows a second apart and watch the ash until it is gone; open and close more than 150 windows.
- Release a window and check Hyprland's CPU use five seconds later: 0% for every style.
- Choose every style in the settings: the desktop does not freeze.
