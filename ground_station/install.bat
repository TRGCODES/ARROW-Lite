@echo off
rem Installs the Python packages for the ARROW ground station
cd /d "%~dp0"
python --version >nul 2>&1 || (echo Python not found. Install it from python.org and tick "Add Python to PATH". & pause & exit /b 1)
python -m pip install --upgrade pip
python -m pip install -r requirements.txt && (echo. & echo Done. Double-click ARROW.vbs to start.) || (echo. & echo Install failed. See the messages above.)
pause
