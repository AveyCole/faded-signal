@echo off
rem Packages FadedSignal.elf into FadedSignal.cia (run make first).
rem Needs makerom.exe and bannertool.exe in the "tools" folder next to this file.
setlocal
cd /d "%~dp0"
set MAKEROM=tools\makerom.exe
set BANNERTOOL=tools\bannertool.exe

if not exist FadedSignal.elf ( echo FadedSignal.elf not found - run make first. & goto :end )
if not exist "%MAKEROM%" ( echo Missing %MAKEROM% & goto :end )
if not exist "%BANNERTOOL%" ( echo Missing %BANNERTOOL% & goto :end )
if not exist build mkdir build

"%BANNERTOOL%" makebanner -i cia\banner.png -a cia\banner.wav -o build\banner.bnr || goto :fail
"%BANNERTOOL%" makesmdh -s "Faded Signal" -l "Hazy tape-worn synth + groovebox" -p "homebrew" -i icon.png -o build\icon.icn || goto :fail
"%MAKEROM%" -f cia -o FadedSignal.cia -elf FadedSignal.elf -rsf cia\fadedsignal.rsf -target t -exefslogo -icon build\icon.icn -banner build\banner.bnr -major 1 -minor 1 -micro 0 || goto :fail

echo.
echo Built FadedSignal.cia - copy it to your SD card and install it with FBI.
goto :end

:fail
echo.
echo CIA packaging failed.

:end
