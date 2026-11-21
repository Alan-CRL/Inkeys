@echo off
rem Elevated GPU trace recorder: writes started.flag, waits for stop.flag (max ~3 min), saves trace.etl.
set "W=%TEMP%\inkeys-gpu-latency\wpr"
if not exist "%W%" mkdir "%W%"
cd /d "%W%" || exit /b 1
wpr -cancel >nul 2>&1
wpr -start GPU -filemode > "%W%\start.txt" 2>&1
echo %ERRORLEVEL%> "%W%\started.flag"
set n=0
:loop
if exist "%W%\stop.flag" goto stop
ping -n 2 127.0.0.1 >nul
set /a n+=1
if %n% GEQ 180 goto stop
goto loop
:stop
wpr -stop "%W%\trace.etl" > "%W%\stop.txt" 2>&1
echo %ERRORLEVEL%> "%W%\done.flag"
