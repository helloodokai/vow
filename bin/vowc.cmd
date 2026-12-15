@echo off
rem vowc: the Vow compiler on Windows. Needs Python 3 and gcc (MinGW-w64), both on PATH.
setlocal
set "PYTHONPATH=%~dp0..;%PYTHONPATH%"
rem Not `python -m vowc`: that looks in the current folder first, so a folder there called vowc
rem would run instead of this one. Python's first search folder is made this one.
python -c "import runpy, sys; sys.path[0] = sys.argv.pop(1); runpy.run_module('vowc', run_name='__main__', alter_sys=True)" "%~dp0.." %*
exit /b %ERRORLEVEL%
