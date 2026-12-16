CoffeePort 0.4.23  ·  Windows x64
Para leer las instrucciones en español, abre LEEME.txt.

CREATE YOUR FIRST PORT

Run CoffeePort-Setup-0.4.23.exe and choose Install. The compiler and archive
readers are included. A fresh workspace starts empty. No games, projects
or session logs are bundled. To change the language, open Settings and
choose Language. The app starts in English.

1. In New port, choose Select file or Select folder. You can also drop
   your Wii U copy into the window. For extracted games, select the folder
   containing code, content and meta. Keep all archive parts together.
   See FORMATOS.txt for other formats and conversion options.
2. Check Output folder. Use Browse to choose where finished ZIPs go.
   Keep the output and workspace separate from your original game.
3. Enter an optional Author and Port version for the console menu. Blank
   fields use CoffeePort and the selected engine's release. The version
   takes up to 15 characters. Start with an English letter or digit.
   You can also use dots, hyphens and underscores. The author can use
   up to 255 UTF-8 bytes on one line. These fields apply to the build.
4. Choose Create port. CoffeePort detects the edition, selects an engine
   and checks the required Wii U functions. Use View report to inspect
   the result. Library lets you search for a game by name or title ID.

INSTALL ON SWITCH 2

If you see Package built, open Output folder in the sidebar. Open the
folder named after the game and choose the ZIP for your installation.

  <Title> - Full - <version>.zip     First installation, including game data
  <Title> - Update - <version>.zip   Existing port of the same edition only

An extra suffix distinguishes different builds with the same version.
Use Show in folder on the result screen to locate the latest export.
Back up the entire installed game folder before an update. Extract the
ZIP on your PC, then merge its switch folder into the root of your
microSD. Keep other applications intact. Never merge different editions
with the same folder name.

CoffeePort Launcher 1.3.0 is a separate download with an empty library.
Extract and merge its switch folder into the same microSD root.

  switch/CoffeePort/CoffeePort.nro
  switch/CoffeePort/games/<Title>/<Title>.nro
  switch/CoffeePort/games/<Title>/game/code/
  switch/CoffeePort/games/<Title>/game/content/
  switch/CoffeePort/games/<Title>/game/meta/

Open CoffeePort from homebrew. Press R3 to rescan and A to launch. If
NextLoad is unavailable, open the game's own NRO in application mode.
If the library is empty, check for an extra switch folder inside games,
an unextracted ZIP, a loose NRO or an unconverted Wii U game.

Update needed means the old executable uses another path. Generate an
update for that edition on Windows. After backing up the game, move its
entire folder into switch/CoffeePort/games/. Match the folder name inside
the update ZIP, then apply the update. Keep game, save, logs and caches
together. Store the old executable outside the library with your backup.
Check folder means the launcher found a port under a different name.
Check the edition and use the exact folder name shown by the launcher.

Test startup, graphics, sound, controls and saving on Switch 2. File
checks on the PC cannot confirm playability.

PRELOAD AND SHADERS

Startup runs automatically. On the first launch, the console reads the game
files and checks their hashes. Keep the microSD inserted. The console keeps
the content folder in RAM when it fits the preload budget. For larger games
it starts with small files and favors resources used in earlier sessions.
After a normal exit, coffee-usage.bin stores local file usage by index.
The remaining content streams from the card while you play.

For a compatible port, choose the handheld or docked profile with L/R
in the launcher. Open Startup and press X. On the Load row, press Right
once from Balanced to select Max preload. Press A to save. The runtime
checks available memory after shader preparation and keeps space for
gameplay. Startup may take longer. Choose Balanced to restore the usual
memory budget. An older port also needs an updated game executable.

CoffeePort can extract shader sources from standalone GFDs, embedded
banks and supported LZO packages. With the automatic engine, your PC
compiles up to 4,096 available sources for Switch 2 and embeds the results
in the NRO. Check the report for the actual count. The console uses its
cache first and can compile missing shaders as space allows.
The GFD count includes duplicate and partial programs. It does not show
the percentage of the game compiled.

Later launches reuse the shader cache and preload selected assets. Hold X
at launch for a full check. Press B to skip the remaining preparation.
New effects can still compile as you play. Keep your shader cache.

FOLDERS AND ARTWORK

Settings lets you change the output folder and workspace separately.
Changing the workspace switches libraries. Existing files stay in place.

  %USERPROFILE%\CoffeePort\Ports        Finished ZIPs
  %USERPROFILE%\CoffeePort\Workspace    Projects, conversions and reports
  %LOCALAPPDATA%\CoffeePort             Preferences and artwork cache

On the same NTFS volume, an exported ZIP and its project copy can share
data through a hard link. Never edit either ZIP in place. Make a separate
copy first. Keep game data, packages, workspaces and logs private.

Builds work offline. For previews, CoffeePort uses the game's own images
and cached artwork first. Automatic mode looks up missing images by
product code in Nintendo's European catalog. It sends no local paths or
game files. Availability varies by title and region. To disable downloads,
open Settings and switch Game artwork to Local only.

IF THE GAME DOES NOT BUILD OR RUN

Missing functions means the engine lacks a required service. The report
lists the gaps. ARM64 library is an intermediate result. A standalone
module, update or DLC needs the base game. Keep your complete original.
In Library, open the project and choose Rebuild to create a new revision.
Select the original file or folder again if prompted.

In Diagnostics, open a console .log or the folder
switch/CoffeePort/games/<game>/logs on your microSD.
Read only creates a report. For recognized issues,
CoffeePort may offer a verified update or rebuild from saved game files
or a verified full ZIP. Your previous build stays intact. Test the result
on the console and check the new log. Unknown issues remain in the report.

FIX HISTORY

Open Diagnostics and choose Fix history. My reports checks saved sessions
and previously missing Wii U services against the installed engines. A
renamed log counts only once. If a fault returns on the same executable
after a fix, CoffeePort avoids offering the same repair again.

Repairs lists the issues that CoffeePort can recognize automatically.
All changes includes improvements to the app and both engines. In a new
port's project, Details lists changes included in its engine. Some changes
apply only to specific games.

Each workspace keeps its own history. Keep its Sesiones folder when you
upgrade. New solutions arrive with CoffeePort updates. Logs cannot install
code. Games on the microSD stay unchanged until you install their packages.

GAMEPAD AND LIMITATIONS

In GamePad, select a compatible game and choose TV only, GamePad only,
Picture in picture or Side by side. Export layout creates a separate ZIP.
Extract it and merge its switch folder into the microSD root. Apply one
layout at a time. Where both inputs are detected, you can select Pro
Controller. Some games still require the GamePad.

Press L3 and R3 together to toggle the full GamePad view. Use touch in
handheld mode, or aim with the right stick and press R3 to tap. Hold R3
to drag. In dual views, hold L3 to use the right stick for gameplay.
In TV view, the game receives it directly. Support varies by game.

In GamePad mode the automatic engine reads the motion sensor on a
compatible controller. The right stick stays available for the game in
TV view. The dedicated engine keeps its original stick tilt controls.

The automatic engine supports one player offline. It can provide a
compatible error viewer and keyboard. Games requiring unavailable
functions or additional executable modules may not build. Audio effects
are approximate. Nintendo network services, camera,
active tessellation and Wii Remote infrared tracking are unavailable.

The internal executable is CoffeePort.exe. Keep _internal beside it.
See TERCEROS.txt and the licenses in _internal for third-party components.

WII U COMPATIBILITY

In Diagnostics, select Entire library or a single project and choose Scan.
Open the report in English or Spanish, or save the JSON from the same
page. All three files remain under Diagnostics in the workspace. The scan
reads RPX and RPL files and imported sessions. It preserves saved builds,
game data and preferences.

The inventory groups symbols by module, name and type. Confirmed blockers
come first, even for one title. A resolved lookup does not prove a call.
Use Read only in Diagnostics to import a console log and run Scan again.
Automatic engine 0.4.23 records up to 256 distinct successful lookups
and 128 failed ones per run. Existing ports keep their original logging.
