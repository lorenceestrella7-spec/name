@echo off
REM Needs MinGW-w64 **32-bit** (i686) on PATH, e.g. from MSYS2 "mingw32" shell or winlibs.com
i686-w64-mingw32-g++ -O2 -shared -static -static-libgcc -static-libstdc++ -o StreetlampCones.asi StreetlampCones.cpp -Wl,--kill-at
if errorlevel 1 (echo BUILD FAILED) else (echo Built StreetlampCones.asi)
pause
