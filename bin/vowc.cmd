@echo off
rem vowc: the Vow compiler on Windows. Needs Python 3 and gcc (MinGW-w64), both on PATH.
setlocal
set "PYTHONPATH=%~dp0..;%PYTHONPATH%"
python -m vowc %*
exit /b %ERRORLEVEL%
