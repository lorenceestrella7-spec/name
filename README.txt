StreetlampCones v3 - GTA San Andreas 1.0 US
===========================================

IMPORTANT: this source is UNTESTED in-game. It is written to log everything, so if it
does not work, send back StreetlampCones.log and it can be fixed quickly.

HOW TO GET THE .asi WITHOUT INSTALLING ANYTHING (GitHub, free)
  1. Make a free GitHub account, create a new empty repository.
  2. Upload everything in this folder (including the hidden .github folder - easiest is
     "Add file > Upload files" and drag the whole folder in; make sure the path
     .github/workflows/build.yml exists in the repo).
  3. Open the repo's "Actions" tab > "Build StreetlampCones.asi" > "Run workflow".
  4. When it turns green, open the run and download the "StreetlampCones" artifact (zip).
     It contains StreetlampCones.asi and StreetlampCones.ini.

OR BUILD LOCALLY: install MinGW-w64 (32-bit / i686), then run build.bat.

INSTALL
  - You need an ASI loader (e.g. Ultimate ASI Loader = dinput8.dll in the game folder).
  - Copy StreetlampCones.asi AND StreetlampCones.ini into the GTA San Andreas folder
    (or its "scripts" folder). Both files must have the same name.
  - Delete the OLD StreetlampCones (1).asi / .ini so only one copy loads.
  - Game must be 1.0 US (the log says WRONG GAME VERSION otherwise).

WHAT TO LOOK AT IN THE LOG (StreetlampCones.log, next to the .asi)
  hooked call at 0x53E222 ...    -> plugin installed
  model N light: ... -> WHITE/YELLOW  -> colour detection works
  [5s] ... lampEntities=N conesDrawn=N -> N > 0 means beams are being drawn
  validEntities=0 while standing in the city -> pool addresses/sizes are wrong (tell me)
  Test in daytime with ForceNight=1 in the ini.

HOW IT WORKS
  * Scans the game's building + object pools (not the visible-entity list that v2 used,
    which was empty at the hook point).
  * Reads each lamp model's own 2dfx light effects for position and colour.
  * Draws additive, soft-edged cones (2 nested shells + ground pool) with RenderWare Im3D.
